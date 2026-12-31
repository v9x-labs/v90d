/* The marks of the Dialplan page: see dialmark.h. */
#include <string.h>
#include "dialmark.h"
#include "svc.h"

static const srv_t *ports;
static int n_dial;
static dialmark_from_t from;
static int spent;               /* the work done in this step (dialmark.h) */
static int n_list;

/* one line and the rules of its calls */
typedef struct {
    int           line;         /* 0 or 1 */
    const cfg_t  *c;
    srv_dial_t    dial;
    tel_cfg       tel;
} line_t;

/* what connects instead of the number of a row */
typedef struct { int by, index; const char *number; } cause_t;

/* What the numbers of a row come to on one line. The bit of a cause is by * 16 +
 * index; those of the serial ports' numbers (SETTINGS_BY_SERIAL, line *
 * CFG_NUMS_MAX + entry) start at SERIAL_FROM, those of Netstalgia's entries at
 * LISTED_FROM. */
#define SERIAL_FROM (SETTINGS_BY_LIST * 16)
#define LISTED_FROM (SERIAL_FROM + 2 * CFG_NUMS_MAX)
typedef struct {
    int     reached, over;      /* over: there were too many beginnings to remember */
    int     n_cuts, n_all;      /* different causes: those that end the number early, all */
    int     n_patterns;         /* the patterns that take whole numbers */
    cause_t cut, take, pattern; /* the first of each kind in the order of the page */
    uint32_t had[2][(LISTED_FROM + SVC_LIST_MAX + 31) / 32]; /* the causes counted, one bit each */
} result_t;

enum { FORM_NONE, FORM_LOST, FORM_REACHED };

/* Netstalgia's answer. Digits behind some that begin none of its numbers begin
 * none either, so the long list is not asked again for them. */
static srv_svc_fn list_known;
static char list_none[TEL_NUMBER_MAX + 2], list_last[TEL_NUMBER_MAX + 2];
static int list_result;
static int listed(const char *dialed)
{
    if (list_none[0] && strncmp(dialed, list_none, strlen(list_none)) == 0) return 0;
    if (strcmp(dialed, list_last) == 0) return list_result;
    spent += n_list / 16;
    list_result = list_known(dialed);
    strcpy(list_last, dialed);
    if (!list_result) strcpy(list_none, dialed);
    return list_result;
}

static void line_of(line_t *l, const cfg_t *c, int line)
{
    l->line = line; l->c = c;
    srv_dial_of(&ports[line], c, line, &l->dial);
    if (from.clock_set()) l->dial.acts = 1;     /* the next call sets the port's clock */
    list_known = l->dial.listed;
    list_none[0] = list_last[0] = '\0'; list_result = 0;
    if (list_known) l->dial.listed = listed;
    srv_dial_tel(&l->dial, &l->tel);
}

/* where a complete number goes, as a cause */
static cause_t goes(const line_t *l, const char *dialed)
{
    static const struct { int by; const char *number; } fixed[] = {
        [SRV_TO_BBS] = { SETTINGS_BY_BBS, BBS_NUMBER },
        [SRV_TO_PROTOWEB] = { SETTINGS_BY_PROTOWEB, SRV_PROTOWEB },
        [SRV_TO_ACTS] = { SETTINGS_BY_TIME, SRV_ACTS },
    };
    const cfg_service_t *own;
    char board[BBS_NUMBER_LEN + 1];
    cause_t w = { SETTINGS_BY_LINE, l->line, l->dial.number };
    int i, to = srv_dial_where(&l->dial, dialed, &own);
    switch (to) {
    case SRV_TO_OWN: w.by = SETTINGS_BY_OWN; w.index = (int)(own - l->c->services); w.number = own->number; break;
    case SRV_TO_FAR: w.by = SETTINGS_BY_FAR; w.index = !l->line; w.number = l->dial.far; break;
    case SRV_TO_FAX: w.by = SETTINGS_BY_FAX; w.index = 0; w.number = l->c->fax_number; break;
    case SRV_TO_LIST:
        w.by = SETTINGS_BY_LIST;
        for (i = 0; (w.number = from.listed(i)) != NULL && !cfg_svc_number_match(w.number, dialed); i++) { }
        w.index = i;
        if (!w.number) w.number = "";
        break;
    case SRV_TO_BBS: case SRV_TO_PROTOWEB: case SRV_TO_ACTS:
        w.by = fixed[to].by; w.index = 0; w.number = fixed[to].number;
        if (to == SRV_TO_BBS && bbs_number(dialed, board) == BBS_NUM_BOARD) { w.by = SETTINGS_BY_BOARD; w.number = BBS_AREA; }
        break;
    case SRV_TO_SERIAL:
        w.by = SETTINGS_BY_SERIAL; w.number = srv_dial_serial(&l->dial, dialed);
        w.index = l->line * CFG_NUMS_MAX + (int)((w.number - l->dial.serial_num[0]) / (CFG_SVC_NUMBER_MAX + 1));
        break;
    default: break;
    }
    return w;
}

static int same(const cause_t *a, const cause_t *b) { return a->by == b->by && a->index == b->index; }

static void earlier(cause_t *first, cause_t w)
{
    if (!first->number || w.by < first->by || (w.by == first->by && w.index < first->index)) *first = w;
}

static void add(result_t *r, cause_t w, int cuts)
{
    const unsigned at = (unsigned)(w.by == SETTINGS_BY_LIST ? LISTED_FROM + w.index : w.by == SETTINGS_BY_SERIAL ? SERIAL_FROM + w.index : w.by * 16 + w.index);
    const uint32_t bit = 1u << at % 32;
    if (r->had[cuts][at / 32] & bit) return;
    r->had[cuts][at / 32] |= bit;
    if (!(r->had[!cuts][at / 32] & bit)) r->n_all++;
    r->n_cuts += cuts;
    if (!cuts && w.number[0] == '_') { r->n_patterns++; earlier(&r->pattern, w); }
    earlier(cuts ? &r->cut : &r->take, w);
}

/* one number, digit by digit */
static int dial(result_t *r, const line_t *l, const char *number, const cause_t *self)
{
    char d[TEL_NUMBER_MAX + 1];
    size_t n, len = strlen(number);
    cause_t w;
    int m = 0;
    if (!len || len > TEL_NUMBER_MAX) return FORM_NONE;
    for (n = 1; n <= len; n++) {
        memcpy(d, number, n); d[n] = '\0';
        spent++;
        m = tel_dialed(&l->tel, d);
        if (m == 2) break;
    }
    if (n < len) { add(r, goes(l, d), 1); return FORM_LOST; }
    if (m < 2) return FORM_NONE;
    w = goes(l, d);
    if (same(&w, self)) return FORM_REACHED;
    add(r, w, 0);
    return FORM_LOST;
}

/* ---- all numbers of a pattern ---- */
typedef struct { signed char kind[10], pass, k; } level_t;     /* the next digits behind a beginning: -1 = not in the pattern, 1 = begins a single number too */
#define SEEN 512                /* beginnings that no single number continues, a power of two */
typedef struct {
    const line_t *l;
    const char   *pattern;
    const cause_t *self;
    result_t     *r;
    int           open;         /* ends in a dot: any number of digits */
    int           n, enter;     /* the beginning d[0..n) and whether it is still to be asked about */
    char          d[TEL_NUMBER_MAX + 2];
    level_t       level[TEL_NUMBER_MAX + 1];
    uint64_t      seen[SEEN];
    int           n_seen;
} walk_t;

/* 1 the first time for the patterns that match n digits, -1 = no room */
static int first_time(walk_t *w, uint64_t matching, int n)
{
    const uint64_t key = (matching << 5 | (uint32_t)n) + 1u;
    uint32_t at = (uint32_t)(key ^ key >> 32) * 2654435761u >> 23;
    while (w->seen[at % SEEN]) { if (w->seen[at % SEEN] == key) return 0; at++; }
    if (w->n_seen >= SEEN - 1) return -1;
    w->seen[at % SEEN] = key; w->n_seen++;
    return 1;
}

/* the patterns among the numbers of the line that the digits match so far:
 * the owner's, one bit each, the boards' and the serial port's */
static uint64_t matching(const line_t *l, const char *d)
{
    uint64_t bits = 0;
    int i;
    for (i = 0; i < l->c->n_services; i++)
        if (l->c->services[i].number[0] == '_' && cfg_pattern_begins(l->c->services[i].number, d)) bits |= 1u << i;
    for (i = 0; i < l->dial.serial; i++)
        if (l->dial.serial_num[i][0] == '_' && cfg_pattern_begins(l->dial.serial_num[i], d)) bits |= (uint64_t)4 << (CFG_MAX_SERVICES + i);
    if (cfg_pattern_begins("_" BBS_AREA "XXXXXXX", d)) bits |= 1u << CFG_MAX_SERVICES;
    if (cfg_pattern_begins("_1" BBS_AREA "XXXXXXX", d)) bits |= 2u << CFG_MAX_SERVICES;
    return bits;
}

/* whether the digits begin a single number */
static int single(const line_t *l, const char *d)
{
    static const char *const fixed[] = { BBS_NUMBER, SRV_PROTOWEB, SRV_ACTS };
    size_t i;
    for (i = 0; i < (size_t)l->c->n_services; i++)
        if (l->c->services[i].number[0] != '_' && cfg_svc_number_begins(l->c->services[i].number, d)) return 1;
    if (l->dial.number[0] && cfg_svc_number_begins(l->dial.number, d)) return 1;
    for (i = 0; i < (size_t)l->dial.serial; i++)
        if (l->dial.serial_num[i][0] != '_' && cfg_svc_number_begins(l->dial.serial_num[i], d)) return 1;
    /* a pattern of the serial port leaves out the other line's number */
    if (l->dial.serial && l->dial.other[0] && cfg_svc_number_begins(l->dial.other, d)) return 1;
    if (l->c->fax_number[0] && cfg_svc_number_begins(l->c->fax_number, d)) return 1;
    if (l->dial.far[0] && cfg_svc_number_begins(l->dial.far, d)) return 1;
    for (i = 0; i < sizeof fixed / sizeof fixed[0]; i++) if (cfg_svc_number_begins(fixed[i], d)) return 1;
    return l->dial.listed && l->dial.listed(d) ? 1 : 0;
}

/* the beginning d[0..n): 1 = longer ones are to be looked at */
static int visit(walk_t *w)
{
    level_t *v = &w->level[w->n];
    const int n = w->n;
    int k;
    if (n) {
        const int m = tel_dialed(&w->l->tel, w->d), whole = cfg_pattern_begins(w->pattern, w->d) >= 2;
        spent++;
        if (m >= 2 && (m == 2 || whole)) {
            const cause_t to = goes(w->l, w->d);
            const int longer = m == 2 && (!whole || (w->open && n < TEL_NUMBER_MAX));
            if (whole && same(&to, w->self)) w->r->reached = 1;
            else if (!longer) add(w->r, to, 0);
            if (longer && !same(&to, w->self)) add(w->r, to, 1);
            if (m == 2) return 0;
        }
        if (whole && !w->open) return 0;
    }
    if (n >= TEL_NUMBER_MAX) return 0;
    spent += 20;
    w->d[n + 1] = '\0';
    for (k = 0; k < 10; k++) {
        w->d[n] = (char)('0' + k);
        v->kind[k] = (signed char)(cfg_pattern_begins(w->pattern, w->d) ? single(w->l, w->d) : -1);
    }
    v->pass = v->k = 0;
    return 1;
}

static void walk_begin(walk_t *w, const line_t *l, const char *pattern, const cause_t *self, result_t *r)
{
    memset(w, 0, sizeof *w);
    w->l = l; w->pattern = pattern; w->self = self; w->r = r;
    w->open = pattern[strlen(pattern) - 1] == '.';
    w->enter = 1;
}

/* goes on with the walk; 0 = the step is over and the walk is not */
static int walk(walk_t *w)
{
    /* a final dot leaves room for the other numbers: one of its own is enough */
    while (w->n >= 0 && !w->r->over && !(w->open && w->r->reached)) {
        level_t *v = &w->level[w->n];
        int k, f;
        if (w->enter) {
            if (spent >= DIALMARK_STEP) return 0;
            w->enter = 0;
            if (!visit(w)) w->n--;
            continue;
        }
        if (v->k == 10) {
            v->k = 0;
            if (++v->pass == 2) w->n--;
            continue;
        }
        k = v->k++;
        if (v->kind[k] != v->pass) continue;
        w->d[w->n] = (char)('0' + k); w->d[w->n + 1] = '\0';
        if (v->pass == 0) {
            f = first_time(w, matching(w->l, w->d), w->n + 1);
            if (f < 0) w->r->over = 1;
            if (f <= 0) continue;
        }
        w->n++; w->enter = 1;
    }
    return 1;
}

/* ---- a row ---- */

/* whether the line has the number of a row at all */
static int answers(const line_t *l, int row, int i)
{
    if (row == SETTINGS_ROW_LINE) return l->tel.number[0] != '\0';
    if (row == SETTINGS_ROW_FAX) return l->dial.fax;
    if (row == SETTINGS_ROW_FAR) return l->line != i && l->dial.far[0];
    if (row == SETTINGS_ROW_LIST) return l->dial.listed != NULL;
    if (row == SETTINGS_ROW_FIXED) return i == 2 ? l->dial.protoweb : i == 3 ? l->dial.acts : i < 2;
    return i < l->c->n_services;
}

/* The mark of a row that is not reached, or not by all its numbers. A pattern
 * with a final dot (open) has numbers of every length, so that single numbers
 * are always among them: the patterns that take the rest are named. */
static int mark(settings_mark_t *m, int kind, const result_t *r, int many, int open)
{
    const int patterns = open && r->n_patterns, takes = !r->n_cuts || patterns;
    const cause_t *w = patterns ? &r->pattern : takes ? &r->take : &r->cut;
    memset(m, 0, sizeof *m);
    m->kind = kind; m->many = many;
    if (!r->n_all) return 1;
    m->by = w->by; m->index = w->index; m->cuts = !takes; m->number = w->number;
    m->more = (kind == SETTINGS_MARK_CUT ? r->n_cuts : patterns ? r->n_patterns : r->n_all) - 1;
    return 1;
}

/* ---- the marks kept ---- */

/* The rows in the order they are worked out: the owner's, the lines', the fax,
 * the fixed ones, those that ring a line, Netstalgia's, and its list as a whole. */
enum { AT_LINE = CFG_MAX_SERVICES, AT_FAX = AT_LINE + 2, AT_FIXED, AT_FAR = AT_FIXED + 4, AT_LIST = AT_FAR + 2, AT_LISTS = AT_LIST + SVC_LIST_MAX, AT_END };
/* Two marks for each row before AT_LIST, one for the others, as pack() makes them */
static uint32_t kept[2 * AT_LIST + AT_END - AT_LIST];
static uint32_t *kept_at(int at) { return &kept[at < AT_LIST ? 2 * at : AT_LIST + at]; }

/* everything the marks depend on */
typedef struct {
    struct { char number[CFG_SVC_NUMBER_MAX + 1]; int mode; } own[CFG_MAX_SERVICES];
    struct { char number[CFG_NUMBER_MAX + 1]; int service, prefixes, fax, protoweb, acts, listed;
             char far[TEL_NUMBER_MAX + 1], serial[CFG_NUMS_MAX][CFG_SVC_NUMBER_MAX + 1]; } line[2];
    char     fax[CFG_SVC_NUMBER_MAX + 1];
    int      n_own;
    unsigned list;
} inputs_t;
static inputs_t made_from;

static void inputs(const cfg_t *c, inputs_t *in)
{
    srv_dial_t d;
    int i;
    memset(in, 0, sizeof *in);
    in->n_own = c->n_services;
    for (i = 0; i < c->n_services; i++) { strcpy(in->own[i].number, c->services[i].number); in->own[i].mode = c->services[i].mode; }
    strcpy(in->fax, c->fax_number);
    in->list = from.list_gen();
    for (i = 0; i < n_dial; i++) {
        srv_dial_of(&ports[i], c, i, &d);
        strcpy(in->line[i].number, d.number); strcpy(in->line[i].far, d.far);
        if (d.serial) memcpy(in->line[i].serial, d.serial_num, (size_t)d.serial * sizeof d.serial_num[0]);
        in->line[i].service = d.service; in->line[i].prefixes = d.prefixes;
        in->line[i].fax = d.fax; in->line[i].protoweb = d.protoweb;
        in->line[i].acts = d.acts || from.clock_set(); in->line[i].listed = d.listed != NULL;
    }
}

/* The row and the line that are being worked out. A number is dialled in up to
 * three forms: as the row has it or without its 1 (without), with the 1 (with),
 * and behind *69 (dc). */
enum { NEXT_LINE, FORM_WITHOUT, FORM_WITH };
static struct {
    int      at, port, stage;
    int      lines, webtv;      /* lines that have the number, WebTV lines */
    int      n;
    settings_mark_t m[SETTINGS_MARKS];
    int      n_listed, never;   /* Netstalgia's rows so far, those never reached */
    line_t   l;
    int      row, i, one, two, begun, a, b;
    cause_t  self;
    result_t without, with, dc;
    walk_t   w;
} job;

static void work_begins(const cfg_t *c)
{
    inputs(c, &made_from);
    memset(&job, 0, sizeof job);
    for (n_list = 0; n_list < SVC_LIST_MAX && from.listed(n_list); n_list++) { }
}

/* the bits of a mark, from the lowest: kind + 1, line, by + 1 (0 = nothing
 * named), cuts, many, index, more */
static uint32_t pack(const settings_mark_t *m)
{
    return (uint32_t)(m->kind + 1) | (uint32_t)m->line << 4 | (uint32_t)(m->number ? m->by + 1 : 0) << 6 | (uint32_t)m->cuts << 10 |
           (uint32_t)m->many << 11 | (uint32_t)m->index << 12 | (uint32_t)m->more << 22;
}

static void unpack(const cfg_t *c, uint32_t v, settings_mark_t *m)
{
    static const char *const fixed[] = { [SETTINGS_BY_BBS] = BBS_NUMBER, [SETTINGS_BY_BOARD] = BBS_AREA, [SETTINGS_BY_PROTOWEB] = SRV_PROTOWEB,
                                         [SETTINGS_BY_TIME] = SRV_ACTS };
    const int by = (int)(v >> 6 & 15u) - 1;
    memset(m, 0, sizeof *m);
    m->kind = (int)(v & 15u) - 1; m->line = v >> 4 & 3u; m->cuts = v >> 10 & 1u; m->many = v >> 11 & 1u;
    m->index = v >> 12 & 1023u; m->more = v >> 22;
    if (by < 0) return;
    m->by = by;
    m->number = by == SETTINGS_BY_OWN ? c->services[m->index].number : by == SETTINGS_BY_LINE ? (m->index ? c->port2.line_number : c->line_number) :
                by == SETTINGS_BY_FAR ? c->call_number[m->index] :
                by == SETTINGS_BY_SERIAL ? (m->index < CFG_NUMS_MAX ? c->serial_numbers : c->port2.serial_numbers)[m->index % CFG_NUMS_MAX] :
                by == SETTINGS_BY_FAX ? c->fax_number : by == SETTINGS_BY_LIST ? from.listed(m->index) : fixed[by];
}

/* the number of the row job.at, NULL = there is no such row */
static const char *row_number(const cfg_t *c)
{
    static const char *const fixed[] = { BBS_NUMBER, "_" BBS_AREA "XXXXXXX", SRV_PROTOWEB, SRV_ACTS };
    static const int fixed_by[] = { SETTINGS_BY_BBS, SETTINGS_BY_BOARD, SETTINGS_BY_PROTOWEB, SETTINGS_BY_TIME };
    const int at = job.at;
    job.self.index = job.i = 0;
    if (at < AT_LINE) { job.row = SETTINGS_ROW_OWN; job.self.by = SETTINGS_BY_OWN; job.i = job.self.index = at; return at < c->n_services ? c->services[at].number : NULL; }
    if (at < AT_FAX) { job.row = SETTINGS_ROW_LINE; job.self.by = SETTINGS_BY_LINE; job.i = job.self.index = at - AT_LINE; return at == AT_LINE ? c->line_number : c->port2.line_number; }
    if (at < AT_FIXED) { job.row = SETTINGS_ROW_FAX; job.self.by = SETTINGS_BY_FAX; return c->fax_number; }
    if (at < AT_FAR) { job.row = SETTINGS_ROW_FIXED; job.i = at - AT_FIXED; job.self.by = fixed_by[job.i]; return fixed[job.i]; }
    if (at < AT_LIST) { job.row = SETTINGS_ROW_FAR; job.self.by = SETTINGS_BY_FAR; job.i = job.self.index = at - AT_FAR; return c->call_number[job.i]; }
    job.row = SETTINGS_ROW_LIST; job.self.by = SETTINGS_BY_LIST; job.i = job.self.index = at - AT_LIST;
    return at < AT_LIST + n_list ? from.listed(at - AT_LIST) : NULL;
}

static void row_ends(void)
{
    uint32_t *k = kept_at(job.at);
    if (!job.lines && job.webtv && job.row == SETTINGS_ROW_OWN) {
        memset(&job.m[0], 0, sizeof job.m[0]); job.m[0].kind = SETTINGS_MARK_WEBTV; job.n = 1;
    } else if (job.n == 2) {
        const settings_mark_t t = job.m[1];
        if (job.m[0].kind == t.kind && job.m[0].by == t.by && job.m[0].index == t.index && job.m[0].cuts == t.cuts && job.m[0].more == t.more) {
            job.m[0].line = 0; job.n = 1;
        } else if (t.kind < job.m[0].kind) { job.m[1] = job.m[0]; job.m[0] = t; }
    } else if (job.n == 1 && job.lines == 1) job.m[0].line = 0;
    k[0] = job.n ? pack(&job.m[0]) : 0;
    if (job.at < AT_LIST) k[1] = job.n > 1 ? pack(&job.m[1]) : 0;
    else if (job.self.number) { job.n_listed++; job.never += job.n && job.m[0].kind == SETTINGS_MARK_NEVER && !job.m[0].line; }
    job.at++; job.port = job.lines = job.webtv = job.n = 0;
}

/* the mark of the row on the line, from what its forms came to; 0 = none */
static int row_mark(settings_mark_t *m)
{
    const int pattern = job.self.number[0] == '_', a = job.a, b = job.b;
    const result_t *lost;
    if (job.without.over || job.with.over) return mark(m, SETTINGS_MARK_UNKNOWN, &job.without, pattern, 0);
    if (pattern && job.row == SETTINGS_ROW_OWN) {
        const int open = job.w.open;
        if (a == FORM_LOST) {
            (void)mark(m, SETTINGS_MARK_NEVER, &job.without, 1, open);
            /* a Saturn line takes what is dialled as an address, but for some entries */
            if (job.l.dial.service == CFG_SERVICE_SATURN && (job.l.c->services[job.i].mode >= CFG_SVC_PPP || m->by == SETTINGS_BY_LINE)) {
                memset(m, 0, sizeof *m); m->kind = SETTINGS_MARK_SATURN;
            }
            return 1;
        }
        return job.without.n_cuts && !open ? mark(m, SETTINGS_MARK_CUT, &job.without, 1, 0) : 0;
    }
    if (a == FORM_LOST && b == FORM_REACHED) return mark(m, SETTINGS_MARK_WITH1, &job.without, pattern, 0);
    if (a == FORM_REACHED && b == FORM_LOST) return mark(m, SETTINGS_MARK_WITHOUT1, &job.with, pattern, 0);
    if (a != FORM_REACHED && b != FORM_REACHED) {
        char other[TEL_NUMBER_MAX + 4];
        /* the cause for the number as the row shows it */
        lost = job.one ? &job.with : &job.without;
        if (job.row == SETTINGS_ROW_LINE && job.l.dial.prefixes) {
            strcpy(other, "*69"); strcat(other, job.self.number);
            if (dial(&job.dc, &job.l, other, &job.self) == FORM_REACHED) return mark(m, SETTINGS_MARK_PREFIX, lost, 0, 0);
        }
        return mark(m, SETTINGS_MARK_NEVER, lost, pattern, 0);
    }
    if (job.without.n_cuts) return mark(m, SETTINGS_MARK_CUT, &job.without, pattern, 0);
    return job.with.n_cuts ? mark(m, SETTINGS_MARK_CUT, &job.with, pattern, 0) : 0;
}

/* goes on with the row; the step ends inside a pattern at most */
static void row_goes_on(const cfg_t *c)
{
    const char *number = job.self.number;
    const int pattern = number && number[0] == '_', all = pattern && job.row == SETTINGS_ROW_OWN;
    char other[TEL_NUMBER_MAX + 4];
    if (job.stage == NEXT_LINE) {
        if (!job.port && !(job.self.number = row_number(c))) job.port = n_dial;
        else if (!job.self.number[0]) job.port = n_dial;
        if (job.port >= n_dial) { row_ends(); return; }
        line_of(&job.l, c, job.port);
        if (job.row == SETTINGS_ROW_LINE && job.port != job.i) { job.port++; return; }
        if (job.l.dial.service == CFG_SERVICE_WEBTV) { job.webtv++; job.port++; return; }
        if (!answers(&job.l, job.row, job.i)) { job.port++; return; }
        job.lines++;
        memset(&job.with, 0, sizeof job.with); memset(&job.without, 0, sizeof job.without); memset(&job.dc, 0, sizeof job.dc);
        job.a = job.b = FORM_NONE; job.begun = 0;
        job.stage = FORM_WITHOUT;
        number = job.self.number;
        /* the number that rings a line is taken as it is written alone */
        job.one = job.row != SETTINGS_ROW_FAR && strlen(number) == 11 && number[0] == '1';
        other[0] = '1'; strcpy(other + 1, number);
        /* whether the number is taken both ways */
        job.two = job.row == SETTINGS_ROW_FAR ? 0 : job.row == SETTINGS_ROW_LINE ? !job.one && strlen(number) == 10 && number[0] != '1' : job.one || cfg_svc_number_match(number, other);
        return;
    }
    if (pattern) {
        const int first = job.stage == FORM_WITHOUT;
        result_t *r = first ? &job.without : &job.with;
        if (!job.begun) walk_begin(&job.w, &job.l, first ? number : "_1" BBS_AREA "XXXXXXX", &job.self, r);
        job.begun = 1;
        if (!walk(&job.w)) return;
        *(first ? &job.a : &job.b) = r->reached ? FORM_REACHED : FORM_LOST;
        job.begun = 0;
        if (first && !all && !r->over) { job.stage = FORM_WITH; return; }
    } else {
        /* a: without the 1, b: with it */
        other[0] = '1'; strcpy(other + 1, number);
        if (!job.one || job.two) job.a = dial(&job.without, &job.l, job.one ? number + 1 : number, &job.self);
        if (job.one || job.two) job.b = dial(&job.with, &job.l, job.one ? number : other, &job.self);
    }
    if (row_mark(&job.m[job.n])) job.m[job.n++].line = job.port + 1;
    job.port++; job.stage = NEXT_LINE;
}

void dialmark_init(const srv_t *s, int n, const dialmark_from_t *f)
{
    ports = s; n_dial = n; from = *f;
    memset(&made_from, 0xff, sizeof made_from);
    job.at = 0;
}

static int in_force;            /* the marks kept are those of the page being written */
static int up_to_date(const cfg_t *c)
{
    static inputs_t now;
    inputs(c, &now);
    return memcmp(&now, &made_from, sizeof now) == 0;
}
void dialmark_page(const cfg_t *c) { in_force = up_to_date(c); }
int dialmark_wanted(const cfg_t *c) { return job.at < AT_END || !up_to_date(c); }

int dialmark_step(const cfg_t *c)
{
    if (!up_to_date(c)) work_begins(c);
    for (spent = 0; job.at < AT_LISTS && spent < DIALMARK_STEP; ) row_goes_on(c);
    if (job.at == AT_LISTS) {
        settings_mark_t m;
        memset(&m, 0, sizeof m);
        m.kind = SETTINGS_MARK_SUM; m.index = job.n_listed; m.more = job.never;
        *kept_at(AT_LISTS) = job.never ? pack(&m) : 0;
        job.at++;
    }
    return job.at < AT_END;
}

int dialmark_row(const cfg_t *c, int row, int i, settings_mark_t m[SETTINGS_MARKS])
{
    static const int first[] = { [SETTINGS_ROW_OWN] = 0, [SETTINGS_ROW_LINE] = AT_LINE, [SETTINGS_ROW_FAX] = AT_FAX, [SETTINGS_ROW_FIXED] = AT_FIXED,
                                 [SETTINGS_ROW_LIST] = AT_LIST, [SETTINGS_ROW_LISTS] = AT_LISTS, [SETTINGS_ROW_FAR] = AT_FAR };
    const int at = first[row] + i;
    int n = 0;
    if (!in_force || at >= job.at) {
        memset(&m[0], 0, sizeof m[0]); m[0].kind = SETTINGS_MARK_BEING;
        return 1;
    }
    for (; n < (at < AT_LIST ? 2 : 1) && kept_at(at)[n]; n++) unpack(c, kept_at(at)[n], &m[n]);
    return n;
}
