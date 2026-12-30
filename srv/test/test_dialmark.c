/* The marks of the Dialplan page (dialmark.c) against dialling: tables of
 * numbers made at random, every number of every row dialled with tones on both
 * lines of the server, and where the calls went compared with the marks: the
 * kind, the line, the number named and how many more. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "srv.h"
#include "dialmark.h"
#include "svc.h"

#define N(a) (int)(sizeof (a) / sizeof (a)[0])
#define KEY 480                 /* samples of a tone and of the pause behind it */
#define KINDS (SETTINGS_BY_SERIAL + 1)
#define EACH 600                /* most entries of one kind */
static srv_t S, ports[2];
static cfg_t C, view[2];
static faxstore_t store;
static faxcall_t fax;
static uint8_t mem[1 << 20];
static int16_t wave[12][KEY];
static const char keys[] = "0123456789*#";

static const char *list[EACH];
static int n_list, use_fax, use_web, use_far;
static uint32_t clock_now;
static const char *list_at(int i) { return i < n_list ? list[i] : NULL; }
static unsigned list_no;
static unsigned list_gen(void) { return list_no; }
static int clock_set(void) { return clock_now != 0; }
static const dialmark_from_t from = { list_at, list_gen, clock_set };
static int known(const char *d)
{
    int i, m, best = 0;
    for (i = 0; i < n_list && best < 2; i++) if ((m = cfg_svc_number_begins(list[i], d)) > best) best = m;
    return best;
}

static uint32_t rs = 1;
static int rnd(int n) { rs = rs * 1103515245u + 12345u; return (int)((rs >> 16) % (unsigned)n); }

/* ---- dialling ---- */
static void server(srv_t *s, int line)
{
    srv_init(s, &view[line], 7, NULL, NULL);
    srv_set_svc_lookup(s, known); srv_set_protoweb(s, use_web); srv_set_clock(s, clock_now);
    if (use_fax) srv_set_fax(s, &fax);
    srv_far_number(s, use_far ? C.call_number[!line] : "");
}

typedef struct { int by, index; } to_t;         /* by = -1: no connection */

/* the number accepted by t: ring, answer, and see what the call is */
static to_t answered(int line, const tel_t *t)
{
    to_t to = { SETTINGS_BY_LINE, 0 };
    const cfg_service_t *e;
    uint32_t a;
    int on, link, i;
    to.index = line;
    server(&S, line);
    S.tel = *t; S.last_tel = TEL_DIALING;
    (void)srv_tick_lin(&S, 1, 0);
    if (S.joined) { to.by = SETTINGS_BY_FAR; to.index = !line; return to; }
    if (srv_host(&S) == SRV_HOST_CALLING) {     /* it rings for the computer on the serial port */
        i = cfg_number_in(view[line].serial_numbers, cfg_serial_count(&view[line]), t->dialed, &on);
        CHECK(i >= 0);
        to.by = SETTINGS_BY_SERIAL; to.index = line * CFG_NUMS_MAX + i;
        return to;
    }
    S.tel.hold_answer = S.tel.will_busy = 0; S.tel.t = 50 * 8000;
    (void)srv_tick_lin(&S, 1, 0);
    link = srv_link(&S, &a, &on);
    if (S.fax_call) { faxcall_stop(&fax); to.by = SETTINGS_BY_FAX; to.index = 0; return to; }
    if (S.lent || (link == SRV_LINK_SVC && !S.dc_remote && srv_svc_number(&S, S.tel.dialed) == SRV_SVC_OWN)) {
        e = cfg_route(&C, S.tel.dialed, NULL);
        CHECK(e != NULL);
        to.by = SETTINGS_BY_OWN; to.index = e ? (int)(e - C.services) : 0;
        return to;
    }
    if (link == SRV_LINK_BBS) { to.by = strstr(S.tel.dialed, "8002273425") ? SETTINGS_BY_BBS : SETTINGS_BY_BOARD; to.index = 0; }
    else if (link == SRV_LINK_SVC && !S.dc_remote) {
        for (i = 0; i < n_list && !cfg_svc_number_match(list[i], S.tel.dialed); i++) { }
        to.by = SETTINGS_BY_LIST; to.index = i;
    } else if (link == SRV_LINK_ACTS) { to.by = SETTINGS_BY_TIME; to.index = 0; }
    else if (S.protoweb) { to.by = SETTINGS_BY_PROTOWEB; to.index = 0; }
    return to;
}

/* The line after each digit of the last number, so that the next number goes on
 * from where the two part. */
static tel_t at[24];
static char last[24];
static int last_line, last_n, ended;    /* ended: the digit at which the number was accepted, 0 = not */
static to_t ended_to;
static long keys_sent, calls;
static void begin(int line)
{
    static srv_t s;
    int i;
    server(&s, line);
    for (i = 0; i < 800; i++) (void)tel_tick(&s.tel, 1, 0);
    CHECK(s.tel.state == TEL_DIALTONE);
    at[0] = s.tel; at[0].cfg.more_ctx = &S;
    server(&S, line);
    last_line = line; last[0] = '\0'; last_n = 0; ended = 0;
}

/* dial number: how many digits went in before it connected, and where to */
static int call(const char *number, to_t *to)
{
    int n = 0, i, k;
    tel_t t;
    while (n < last_n && last[n] == number[n]) n++;
    if (ended && ended <= n) { *to = ended_to; return ended; }
    ended = 0;
    t = at[n];
    last_n = n;
    while (number[n]) {
        k = (int)(strchr(keys, number[n]) - keys);
        for (i = 0; i < KEY; i++) (void)tel_tick(&t, 1, wave[k][i]);
        for (i = 0; i < KEY; i++) (void)tel_tick(&t, 1, 0);
        keys_sent++;
        last[n] = number[n]; last_n = ++n; at[n] = t;
        if (t.state != TEL_DIALING) break;
    }
    if (t.state == TEL_CONNECTING) {
        ended = n; ended_to = *to = answered(last_line, &t); calls++;
        server(&S, last_line);
        return n;
    }
    CHECK(t.state == TEL_DIALING && t.ndialed == n);
    /* the pause behind the last digit: 2 s for a wrong number, 3 s for one that may go on */
    t.idle = 15990; for (i = 0; i < 20 && t.state == TEL_DIALING; i++) (void)tel_tick(&t, 1, 0);
    if (t.state == TEL_DIALING) { t.idle = 23990; for (i = 0; i < 20 && t.state == TEL_DIALING; i++) (void)tel_tick(&t, 1, 0); }
    to->by = -1; to->index = 0;
    if (t.state == TEL_CONNECTING) { *to = answered(last_line, &t); calls++; server(&S, last_line); }
    return n;
}

/* ---- what the calls say about a row ---- */
typedef struct { int kind, by, index, cuts, more; } want_t;
typedef struct { int reached, open; unsigned char cut[KINDS][EACH], take[KINDS][EACH]; } seen_t;
static seen_t form[2];

static const char *only;         /* a pattern: numbers that do not match it are left out */
static void one(seen_t *f, const char *number, to_t self)
{
    to_t to;
    int n, whole;
    if (only && cfg_pattern_begins(only, number) < 2) return;
    n = call(number, &to);
    whole = n == (int)strlen(number);
    if (to.by < 0) return;
    if (whole && to.by == self.by && to.index == self.index) f->reached = 1;
    /* what connects at once also ends the longer numbers of a final dot */
    else if (!whole || (f->open && ended == n)) f->cut[to.by][to.index] = 1;
    else f->take[to.by][to.index] = 1;
}

/* every number of the pattern p; for a final dot up to extra digits, until one
 * number is reached */
static void every(seen_t *f, const char *p, char *d, int n, to_t self, int extra)
{
    int k, lo = 0, hi = 9;
    if (!*p) { d[n] = '\0'; one(f, d, self); return; }
    if (*p == '.') {
        for (k = 0; k < 10 && !f->reached; k++) {
            d[n] = (char)('0' + k); d[n + 1] = '\0';
            one(f, d, self);
            if (extra > 1) every(f, p, d, n + 1, self, extra - 1);
        }
        return;
    }
    if (*p >= '0' && *p <= '9') lo = hi = *p - '0';
    else if (*p == 'Z') lo = 1;
    else if (*p == 'N') lo = 2;
    else if (*p == '[') { lo = p[1] - '0'; hi = p[3] - '0'; p += 4; }
    for (k = lo; k <= hi; k++) { d[n] = (char)('0' + k); every(f, p + 1, d, n + 1, self, extra); }
}

/* whether what takes the numbers is a pattern of the owner's */
static int by_pattern(int b, int i)
{
    if (b == SETTINGS_BY_SERIAL) return view[i / CFG_NUMS_MAX].serial_numbers[i % CFG_NUMS_MAX][0] == '_';
    return b == SETTINGS_BY_OWN && C.services[i].number[0] == '_';
}

/* the first cause in the order of the page, one that ends the number early
 * before one that takes it whole, and the count of the others */
static want_t name(int kind, const seen_t *f, int cuts_only)
{
    want_t w = { 0, 0, 0, 0, 0 };
    int b, i, cuts = 0, patterns = 0, all = 0, first_cut = -1, first_take = -1, first_pattern = -1;
    w.kind = kind;
    for (b = 0; b < KINDS; b++) for (i = 0; i < EACH; i++) {
        if (f->cut[b][i]) { cuts++; if (first_cut < 0) first_cut = b * EACH + i; }
        if (f->take[b][i] && first_take < 0) first_take = b * EACH + i;
        if (f->take[b][i] && by_pattern(b, i)) { patterns++; if (first_pattern < 0) first_pattern = b * EACH + i; }
        all += f->cut[b][i] || f->take[b][i];
    }
    if (!all) return w;
    /* a final dot: the patterns that take its numbers, not the single numbers among them */
    if (f->open && patterns) { cuts = 0; first_cut = first_pattern; all = patterns; }
    if (first_cut < 0) first_cut = first_take;
    w.by = first_cut / EACH; w.index = first_cut % EACH; w.cuts = cuts > 0; w.more = (cuts_only ? cuts : all) - 1;
    return w;
}

static const char *text_of(int row, int i)
{
    static const char *const fixed[] = { "8002273425", "_227XXXXXXX", "7768693200", "3034944774" };
    return row == SETTINGS_ROW_OWN ? C.services[i].number : row == SETTINGS_ROW_LINE ? view[i].line_number :
           row == SETTINGS_ROW_FAR ? C.call_number[i] : row == SETTINGS_ROW_FAX ? C.fax_number : row == SETTINGS_ROW_FIXED ? fixed[i] : list[i];
}

/* a board's number with and without the 1 */
static void board(const char *number, to_t self)
{
    char x[32];
    one(&form[0], number, self);
    sprintf(x, "1%s", number);
    one(&form[1], x, self);
}

/* The boards: the numbers that begin like one of the table, and some others. */
static void boards(int line, to_t self)
{
    static const char *const some[] = { "2275550100", "2278353422", "2270000000", "2271111111", "2277777777", "2279999999", "2272222222" };
    const char *z, *y;
    char x[24];
    int k, q;
    for (k = 0; k < N(some); k++) board(some[k], self);
    for (k = -2; k < C.n_services + n_list; k++) {
        z = k == -2 ? C.fax_number : k == -1 ? view[line].line_number : k < C.n_services ? C.services[k].number : list[k - C.n_services];
        for (q = 0; q < 2; q++) {
            y = q && z[0] == '1' ? z + 1 : z;
            if (strncmp(y, "227", 3) != 0 || strlen(y) > 10 || strspn(y, "0123456789") != strlen(y)) continue;
            sprintf(x, "%s%.*s", y, 10 - (int)strlen(y), "4444444");
            board(x, self);
        }
    }
}

/* 1 = the row has a mark on the line, *w */
static int expect(int line, int row, int i, want_t *w)
{
    static const int by[] = { SETTINGS_BY_OWN, SETTINGS_BY_LINE, SETTINGS_BY_FAX, 0, SETTINGS_BY_LIST, 0, SETTINGS_BY_FAR };
    const char *t = text_of(row, i);
    char d[32], other[40];
    const int len = (int)strlen(t), pattern = t[0] == '_';
    int has_other = 0, with1 = 0, a, b, k;
    to_t self;
    self.by = row == SETTINGS_ROW_FIXED ? SETTINGS_BY_BBS + i : by[row];
    self.index = row == SETTINGS_ROW_FIXED ? 0 : i;
    memset(form, 0, sizeof form);
    if (last_line != line) begin(line);
    if (pattern && row == SETTINGS_ROW_OWN) {
        form[0].open = t[len - 1] == '.';
        every(&form[0], t + 1, d, 0, self, 3);
        /* behind a final dot also the numbers of the other patterns, which may be longer */
        only = t;
        for (k = 0; k < C.n_services + cfg_serial_count(&view[line]) && form[0].open && !form[0].reached; k++) {
            const char *q = k < C.n_services ? C.services[k].number : view[line].serial_numbers[k - C.n_services];
            if (q[0] == '_' && q[strlen(q) - 1] != '.') every(&form[0], q + 1, d, 0, self, 0);
        }
        only = NULL;
        if (!form[0].reached) {
            *w = name(SETTINGS_MARK_NEVER, &form[0], 0);
            if (view[line].service == CFG_SERVICE_SATURN && (C.services[i].mode >= CFG_SVC_PPP || w->by == SETTINGS_BY_LINE)) { memset(w, 0, sizeof *w); w->kind = SETTINGS_MARK_SATURN; }
            return 1;
        }
        *w = name(SETTINGS_MARK_CUT, &form[0], 1);
        return !form[0].open && w->cuts;
    }
    /* form[0]: the number as the row shows it, form[1]: with or without the 1 */
    if (pattern) { boards(line, self); has_other = 1; }
    else {
        one(&form[0], t, self);
        if (len == 11 && t[0] == '1' && row != SETTINGS_ROW_LINE && row != SETTINGS_ROW_FAR) { strcpy(other, t + 1); has_other = with1 = 1; }
        if (len == 10 && row != SETTINGS_ROW_FAR && (row != SETTINGS_ROW_LINE || t[0] != '1')) { sprintf(other, "1%s", t); has_other = 1; }
        if (has_other) one(&form[1], other, self);
    }
    a = form[0].reached; b = has_other && form[1].reached;
    if (!a && !b) {
        if (row == SETTINGS_ROW_LINE && view[line].service == CFG_SERVICE_DREAMCAST && view[line].dc.prefixes) {
            memset(&form[1], 0, sizeof form[1]);
            sprintf(other, "*69%s", t); one(&form[1], other, self);
            if (form[1].reached) { *w = name(SETTINGS_MARK_PREFIX, &form[0], 0); return 1; }
        }
        *w = name(SETTINGS_MARK_NEVER, &form[0], 0);
        return 1;
    }
    if (has_other && a != b) {
        *w = name(a == with1 ? SETTINGS_MARK_WITH1 : SETTINGS_MARK_WITHOUT1, a ? &form[1] : &form[0], 0);
        return 1;
    }
    *w = name(SETTINGS_MARK_CUT, &form[0], 1); if (w->cuts) return 1;
    *w = name(SETTINGS_MARK_CUT, &form[1], 1); return w->cuts;
}

static int rows_checked, marks_seen[SETTINGS_MARK_BEING + 1], wrong;
static char table[4000];

/* whether the line has the number of the row at all */
static int has_row(int line, int row, int i)
{
    const int s = view[line].service, web = s == CFG_SERVICE_INTERNET || s == CFG_SERVICE_ARCHIVE;
    if (s == CFG_SERVICE_WEBTV) return 0;
    if (row == SETTINGS_ROW_LINE) return line == i && view[line].line_number[0] && s != CFG_SERVICE_SATURN;
    if (row == SETTINGS_ROW_FAX) return use_fax && s != CFG_SERVICE_SATURN;
    if (row == SETTINGS_ROW_FAR) return line != i && use_far && C.call_number[i][0] && s != CFG_SERVICE_SATURN;
    if (row == SETTINGS_ROW_LIST) return C.svc_netstalgia;
    if (row == SETTINGS_ROW_FIXED) return i == 2 ? use_web && web : i == 3 ? clock_now != 0 : 1;
    return 1;
}

static void check_row(int row, int i)
{
    settings_mark_t m[SETTINGS_MARKS];
    int p, k, n = dialmark_row(&C, row, i, m);
    rows_checked++;
    for (k = 0; k < n; k++) marks_seen[m[k].kind]++;
    if (n == 2) CHECK(m[0].kind <= m[1].kind && m[0].line && m[1].line);
    if (view[0].service == CFG_SERVICE_WEBTV && view[1].service == CFG_SERVICE_WEBTV) {
        CHECK(row == SETTINGS_ROW_OWN ? n == 1 && m[0].kind == SETTINGS_MARK_WEBTV : n == 0);
        return;
    }
    for (p = 0; p < 2; p++) {
        const settings_mark_t *g = NULL;
        want_t w = { 0, 0, 0, 0, 0 };
        int have, bad;
        for (k = 0; k < n; k++) if (m[k].line == p + 1 || !m[k].line) g = &m[k];
        if (!has_row(p, row, i)) { CHECK(!g || !g->line); continue; }
        have = expect(p, row, i, &w);
        /* one mark is kept for a row of the list, the strongest */
        if (row == SETTINGS_ROW_LIST && have && !g && n) { CHECK(m[0].line == 2 - p && m[0].kind <= w.kind); continue; }
        bad = have != (g != NULL) ||
              (g && (g->kind != w.kind || g->more != w.more || g->cuts != w.cuts || g->by != w.by || g->index != w.index));
        CHECK(!bad);
        if (!bad || wrong++ >= 5) continue;
        printf("    line %d, %s: want %d kind %d by %d.%d cuts %d more %d, got %d", p + 1, text_of(row, i), have,
               w.kind, w.by, w.index, w.cuts, w.more, g != NULL);
        if (g) printf(" kind %d by %d.%d cuts %d more %d", g->kind, g->by, g->index, g->cuts, g->more);
        printf("\n%s    list:", table);
        for (k = 0; k < n_list; k++) printf(" %s", list[k]);
        printf("; fax %d web %d clock %u\n", use_fax, use_web, (unsigned)clock_now);
    }
}

/* ---- tables ---- */
static const char *const some_numbers[] = {
    "555", "5550100", "55501001", "5550199", "5551", "151", "1555", "511", "5115", "303", "3034", "800", "1800", "227", "2275",
    "1227", "776", "7768693200", "17768693200", "5555550100", "15555550100", "3034944", "800227", "77686932", "22755", "15555",
    "1303", "2275550" };
static const char *const some_patterns[] = {
    "_X.", "_XX", "_XXX", "_5XX", "_[5-9]XX", "_5550XXX", "_55501XX", "_555.", "_1X.", "_1XX", "_2275550XXX", "_80022734XX",
    "_180022734XX", "_776869320X", "_776.", "_30349447XX", "_NXX", "_1Z.", "_5.", "_5X", "_[1-5]X", "_55.", "_ZXX", "_151XX",
    "_15555550XXX", "_5555550XX", "_227.", "_2[2-7]X" };

static void number(char *out)
{
    int i, n;
    if (rnd(3)) { strcpy(out, some_numbers[rnd(N(some_numbers))]); return; }
    n = 3 + rnd(4);
    for (i = 0; i < n; i++) out[i] = rnd(2) ? '5' : '1';
    out[n] = '\0';
}

/* 1 = the settings check takes the table */
static int make(void)
{
    static const char *const service[] = { "internet", "dreamcast", "archive", "saturn", "webtv" };
    char x[32], err[CFG_ERR_MAX];
    const int rows = 1 + rnd(5);
    int p, i, k, n;
    n = sprintf(table, "[status]\nadmin_password = secret12\n[radius]\nenabled = on\nserver = 192.0.2.10\nsecret = example\n"
                       "require_message_authenticator = on\n[services]\nnetstalgia = %s\nlns = 192.0.2.7\n", rnd(4) ? "on" : "off");
    for (i = 0; i < rows; i++) {
        if (rnd(5) < 3) strcpy(x, some_patterns[rnd(N(some_patterns))]); else number(x);
        k = rnd(CFG_SVC_COUNT);
        n += sprintf(table + n, "service = %s %s %s x\n", x, k <= CFG_SVC_TELNET ? "a.example:23" : "-", cfg_modes[k]);
    }
    if (rnd(2)) { number(x); n += sprintf(table + n, "[fax]\nnumber = %s\n", x); }
    for (p = 0; p < 2; p++) {
        if (rnd(6)) number(x); else strcpy(x, "any");
        k = rnd(3) ? rnd(3) : rnd(5);
        n += sprintf(table + n, "[%s]\nservice = %s\nnumber = %s\ndreamcast_prefixes = %s\n", p ? "line2" : "line", service[k], x, rnd(3) ? "on" : "off");
        if (rnd(3)) continue;
        k = 1 + rnd(3);
        for (i = 0; i < k; i++) {
            if (rnd(2)) strcpy(x, some_patterns[rnd(N(some_patterns))]); else number(x);
            n += sprintf(table + n, "%s%s", i ? ", " : "serial_port = 2300\nserial_numbers = ", x);
        }
        n += sprintf(table + n, "\n");
    }
    use_far = !rnd(3);
    if (use_far) {
        char y[32];
        number(x); number(y);
        n += sprintf(table + n, "[calling]\nenabled = on\nport1_number = %s\nport2_number = %s\n", x, y);
    }
    n_list = rnd(4);
    for (i = 0; i < n_list; i++) list[i] = some_numbers[rnd(N(some_numbers))];
    clock_now = rnd(5) ? 1800000000u : 0; use_web = rnd(5) != 0;
    if (cfg_parse(&C, "table", table, strlen(table), err, sizeof err) != CFG_OK) return 0;
    use_fax = C.fax_number[0] && rnd(6);
    return 1;
}

/* the marks for C, worked out; how many steps it took */
static int work(void)
{
    int n = 1;
    while (dialmark_step(&C)) n++;
    CHECK(!dialmark_wanted(&C));
    dialmark_page(&C);
    return n;
}
static void both_lines(void) { int i; for (i = 0; i < 2; i++) { cfg_for_port(&C, i, &view[i]); server(&ports[i], i); } }

/* the marks of all rows as the page gets them */
typedef struct { int n[60]; settings_mark_t m[60][SETTINGS_MARKS]; } all_t;
static void all(all_t *a)
{
    int i, k = 0;
    memset(a, 0, sizeof *a);
#define ROW(row, i) do { a->n[k] = dialmark_row(&C, row, i, a->m[k]); k++; } while (0)
    for (i = 0; i < C.n_services; i++) ROW(SETTINGS_ROW_OWN, i);
    for (i = 0; i < 2; i++) ROW(SETTINGS_ROW_LINE, i);
    ROW(SETTINGS_ROW_FAX, 0);
    for (i = 0; i < 4; i++) ROW(SETTINGS_ROW_FIXED, i);
    for (i = 0; i < 2; i++) ROW(SETTINGS_ROW_FAR, i);
    for (i = 0; i < n_list; i++) ROW(SETTINGS_ROW_LIST, i);
    ROW(SETTINGS_ROW_LISTS, 0);
#undef ROW
}
static int alike(const all_t *a, const all_t *b)
{
    int i, k;
    for (i = 0; i < 60; i++) {
        if (a->n[i] != b->n[i]) return 0;
        for (k = 0; k < a->n[i]; k++) {
            const settings_mark_t *x = &a->m[i][k], *y = &b->m[i][k];
            if (x->kind != y->kind || x->line != y->line || x->by != y->by || x->index != y->index || x->cuts != y->cuts ||
                x->more != y->more || x->many != y->many || !x->number != !y->number || (x->number && strcmp(x->number, y->number))) return 0;
        }
    }
    return 1;
}
static void anew(all_t *a) { dialmark_init(ports, 2, &from); (void)work(); all(a); }

/* Each thing the marks depend on, changed alone: the page shows no mark until
 * they are worked out again, and then the same as from nothing. */
static const char base[] = "[status]\nadmin_password = secret12\n[services]\nnetstalgia = on\nlns = 192.0.2.7\nservice = 5550 a.example:23 raw x\nservice = _555XXXX - ppp x\n"
    "service = _6XX - ppp x\nservice = 303 a.example:23 raw x\nservice = 776 a.example:23 raw x\n[fax]\nnumber = 7770123\n"
    "[line]\nnumber = 5550199\n[line2]\nservice = dreamcast\ndreamcast_prefixes = on\nnumber = 5550155\n"
    "[calling]\nenabled = on\nport1_number = 888\nport2_number = 80022\n";
enum { IN_NUMBER, IN_MODE, IN_ENTRIES, IN_LINE1, IN_LINE2, IN_SERVICE1, IN_SERVICE2, IN_PREFIXES, IN_FAX, IN_MACHINE, IN_PROTOWEB, IN_CLOCK,
       IN_NETSTALGIA, IN_LIST, IN_SERIAL, IN_RING1, IN_RING2, IN_CAN_RING1, IN_CAN_RING2, IN_COUNT };
static void change(int which)
{
    switch (which) {
    case IN_NUMBER: strcpy(C.services[0].number, "5551"); break;
    case IN_MODE: C.services[1].mode = CFG_SVC_TELNET; break;
    case IN_ENTRIES: C.n_services--; break;
    case IN_LINE1: strcpy(C.line_number, "604"); break;
    case IN_LINE2: strcpy(C.port2.line_number, "555"); break;
    case IN_SERVICE1: C.service = CFG_SERVICE_SATURN; break;
    case IN_SERVICE2: C.port2.service = CFG_SERVICE_INTERNET; break;
    case IN_PREFIXES: C.port2.dc.prefixes = 0; break;
    case IN_FAX: strcpy(C.fax_number, "5550123"); break;   /* 5550 begins it now and waits for more digits */
    case IN_MACHINE: srv_set_fax(&ports[0], NULL); srv_set_fax(&ports[1], NULL); break;
    case IN_PROTOWEB: srv_set_protoweb(&ports[0], 0); srv_set_protoweb(&ports[1], 0); break;
    case IN_CLOCK: clock_now = 1800000000u; break;
    case IN_NETSTALGIA: C.svc_netstalgia = 0; break;
    case IN_SERIAL: C.port2.serial_port = 2300; strcpy(C.port2.serial_numbers[0], "3035550100"); break;
    case IN_RING1: strcpy(C.call_number[0], "444"); srv_far_number(&ports[1], C.call_number[0]); break;
    case IN_RING2: strcpy(C.call_number[1], "3034"); srv_far_number(&ports[0], C.call_number[1]); break;
    case IN_CAN_RING1: srv_far_number(&ports[1], ""); break;
    case IN_CAN_RING2: srv_far_number(&ports[0], ""); break;
    default: list[0] = "6045550100"; list_no++; break;
    }
}
static void start_from_base(int which)
{
    char err[CFG_ERR_MAX];
    strcpy(table, base);
    CHECK_EQ_I(cfg_parse(&C, "table", table, strlen(table), err, sizeof err), CFG_OK);
    if (which == IN_MODE) C.service = CFG_SERVICE_SATURN;       /* there it matters whether an entry is for PPP */
    if (which == IN_MACHINE) strcpy(C.fax_number, "5550123");
    n_list = 2; list[0] = "3035550100"; list[1] = "8885550100"; list_no++;
    use_far = use_fax = 1; use_web = which != IN_SERVICE2;               /* without the gateway only the prefixes tell the two services apart */
    clock_now = which == IN_CLOCK ? 0 : 1800000000u;
    both_lines();
}
static void dependence(void)
{
    static all_t before, after, fresh;
    static srv_t was;
    static cfg_t c0;
    unsigned char *octet;
    size_t k;
    int i, changed;
    for (i = 0; i < IN_COUNT; i++) {
        start_from_base(i);
        anew(&before);
        CHECK(!dialmark_wanted(&C));
        change(i);
        CHECK(dialmark_wanted(&C));
        dialmark_page(&C); all(&after);
        for (k = 0, changed = 1; k < 60 && after.n[k]; k++) changed &= after.n[k] == 1 && after.m[k][0].kind == SETTINGS_MARK_BEING;
        CHECK(changed && k > 10);
        (void)work(); all(&after);
        anew(&fresh);
        CHECK(alike(&after, &fresh));
        CHECK(!alike(&after, &before));
    }
    /* no other octet of the settings matters */
    start_from_base(-1); anew(&before); c0 = C;
#define IS(f) (k >= (size_t)((char *)&C.f - (char *)&C) && k < (size_t)((char *)&C.f - (char *)&C) + sizeof C.f)
    for (k = 0, changed = 0; k < sizeof C; k++) {
        int known_one = IS(n_services) || IS(line_number) || IS(port2.line_number) || IS(service) || IS(port2.service) || IS(dc.prefixes) ||
                        IS(port2.dc.prefixes) || IS(fax_number) || IS(svc_netstalgia) || IS(call_number);
        for (i = 0; i < CFG_MAX_SERVICES; i++) known_one |= IS(services[i].number) || IS(services[i].mode);
        if (known_one) continue;
        octet = (unsigned char *)&C + k; *octet ^= 1; changed++;
        CHECK(!dialmark_wanted(&C));
        anew(&fresh);
        CHECK(alike(&before, &fresh));
        *octet ^= 1;
    }
#undef IS
    CHECK(memcmp(&c0, &C, sizeof C) == 0);
    printf("  %d of %d octets of the settings change no mark;", changed, (int)sizeof C);
    /* nor one of a port's state that dialmark_wanted() does not see */
    anew(&before); was = ports[0];
    for (k = 0, changed = 0; k < sizeof was; k++) {
        srv_dial_t a, b;
        srv_dial_of(&was, &C, 0, &a);
        octet = (unsigned char *)&ports[0] + k; *octet ^= 0x55;
        srv_dial_of(&ports[0], &C, 0, &b);
        if (a.fax != b.fax || a.protoweb != b.protoweb || a.acts != b.acts || !a.listed != !b.listed || a.service != b.service ||
            a.prefixes != b.prefixes || a.cfg != b.cfg || strcmp(a.number, b.number) || strcmp(a.far, b.far)) { changed++; CHECK(dialmark_wanted(&C) || a.acts != b.acts); }
        *octet ^= 0x55;
    }
    printf(" %d of %d octets of a port change the rules\n", changed, (int)sizeof was);
}

/* a list in full length, and patterns that differ at every digit */
static void longest(void)
{
    static const char *const hard[] = { "_NXXNXXXXXX", "_1NXXNXXXXXX", "_2[2-5]X555XXXX", "_1[3-7]X[2-8]XX", "_Z[0-4]X[3-8]XX", "_N[2-6]XXXXXXXX",
        "_1X[1-5]X[2-7]X", "_[2-8]X[4-9]XXX", "_XX[3-6]XXXXXXX", "_[5-9][1-4]XXXX" };
    static char numbers[SVC_LIST_MAX][16];
    settings_mark_t m[SETTINGS_MARKS];
    char err[CFG_ERR_MAX];
    int i, n = 0;
    n += sprintf(table, "[services]\nnetstalgia = on\n");
    for (i = 0; i < N(hard); i++) n += sprintf(table + n, "service = %s - ppp x\n", hard[i]);
    CHECK_EQ_I(cfg_parse(&C, "table", table, strlen(table), err, sizeof err), CFG_OK);
    n_list = SVC_LIST_MAX; list_no++; use_fax = use_far = 0;
    for (i = 0; i < n_list; i++) { sprintf(numbers[i], "1%03d555%04d", 200 + i, i); list[i] = numbers[i]; }
    both_lines();
    printf("  the longest list and %d patterns: %d steps\n", N(hard), work());
    for (i = 0; i < C.n_services; i++) CHECK(!dialmark_row(&C, SETTINGS_ROW_OWN, i, m) || m[0].kind != SETTINGS_MARK_UNKNOWN);
    CHECK_EQ_I(dialmark_row(&C, SETTINGS_ROW_LISTS, 0, m), 1);
    CHECK(m[0].kind == SETTINGS_MARK_SUM && m[0].index == SVC_LIST_MAX && m[0].more == SVC_LIST_MAX);
    /* the last entries: the marks hold their numbers */
    CHECK(dialmark_row(&C, SETTINGS_ROW_LIST, SVC_LIST_MAX - 1, m) == 1 && m[0].kind == SETTINGS_MARK_NEVER);
    C.n_services = 0; strcpy(C.line_number, "5550100"); strcpy(C.port2.line_number, "5550199");
    list[SVC_LIST_MAX - 1] = list[SVC_LIST_MAX - 2]; list_no++;
    both_lines(); (void)work();
    CHECK(dialmark_row(&C, SETTINGS_ROW_LISTS, 0, m) == 1 && m[0].index == SVC_LIST_MAX);
    CHECK(dialmark_row(&C, SETTINGS_ROW_LIST, SVC_LIST_MAX - 1, m) == 1 && m[0].by == SETTINGS_BY_LIST && m[0].index == SVC_LIST_MAX - 2 &&
          m[0].number && !strcmp(m[0].number, numbers[SVC_LIST_MAX - 2]));
}

int main(int argc, char **argv)
{
    static const double row_hz[4] = { 697, 770, 852, 941 }, col_hz[3] = { 1209, 1336, 1477 };
    static const char pad[] = "123456789*0#";
    int tables = argc > 1 ? atoi(argv[1]) : 150, t, i, k, refused = 0;
    if (argc > 2) rs = (uint32_t)strtoul(argv[2], NULL, 0);
    for (k = 0; k < 12; k++) for (i = 0; i < KEY; i++)
        wave[strchr(keys, pad[k]) - keys][i] = (int16_t)(4000 * (sin(6.283185307 * row_hz[k / 3] * i / 8000) + sin(6.283185307 * col_hz[k % 3] * i / 8000)));
    fax_init(&store, mem, sizeof mem, malloc(v90mfax_dec_size()));
    faxcall_init(&fax, &store, malloc(v90mfax_size()), 1);
    dialmark_init(ports, 2, &from);
    for (t = 0; t < tables; t++) {
        while (!make()) refused++;
        list_no++;
        both_lines();
        last_line = -1;
        (void)work();
        for (i = 0; i < C.n_services; i++) check_row(SETTINGS_ROW_OWN, i);
        for (i = 0; i < 2; i++) check_row(SETTINGS_ROW_LINE, i);
        for (i = 0; i < 2 && use_far; i++) check_row(SETTINGS_ROW_FAR, i);
        if (C.fax_number[0]) check_row(SETTINGS_ROW_FAX, 0);
        for (i = 0; i < 4; i++) check_row(SETTINGS_ROW_FIXED, i);
        for (i = 0; i < n_list; i++) check_row(SETTINGS_ROW_LIST, i);
    }
    printf("  %d tables (%d refused), %d rows, %ld digits dialled, %ld calls\n  marks:", tables, refused, rows_checked, keys_sent, calls);
    for (k = 0; k <= SETTINGS_MARK_BEING; k++) printf(" %d", marks_seen[k]);
    printf("\n");
    CHECK(marks_seen[SETTINGS_MARK_UNKNOWN] == 0);
    dependence();
    longest();
    T_REPORT("dialmark");
}
