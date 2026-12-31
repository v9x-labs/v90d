/* Service class 2.0 (class2.h). Ours; written for this project. */
#include <stdio.h>
#include <string.h>
#include "dialout.h"

/* The settings with values: their names behind the +F, where their n values
 * are, and what each may be: ranges and lists in brackets, as the test command
 * shows them. NULL: read only. */
static const char CAPS[] = "(0-3),(0-5),(0-2),(0-2),(0,1),(0),(0),(0-7),(0)", ONE[] = "(0,1)", ZERO[] = "(0),(0),(0),(0)";
static const struct { char name[3]; uint8_t at, n; const char *may; } SET[] = {
    { "CC", C2_CC, 9, CAPS }, { "IS", C2_IS, 9, CAPS }, { "CS", C2_CS, 9, NULL },
    { "NR", C2_NR, 4, "(0,1),(0,1),(0,1),(0,1)" }, { "AP", C2_AP, 3, "(0,1),(0,1),(0,1)" },
    { "CR", C2_CR, 1, ONE }, { "PS", C2_PS, 1, "(1-3)" }, { "CQ", C2_CQ, 2, "(0,1),(0)" }, { "RQ", C2_RQ, 2, "(0-64),(0-FF)" },
    { "AA", C2_AA, 1, ONE }, { "CT", C2_CT, 1, "(1-FF)" }, { "BO", C2_BO, 1, ONE }, { "BU", C2_ZERO, 1, ZERO }, { "ND", C2_ND, 1, ONE },
    { "IT", C2_IT, 2, "(0-FF),(0)" }, { "LO", C2_LO, 1, "(0-2)" }, { "HS", C2_HS, 1, NULL },
    { "LP", C2_ZERO, 1, ZERO }, { "SP", C2_ZERO, 1, ZERO }, { "IE", C2_ZERO, 1, ZERO }, { "RY", C2_ZERO, 1, ZERO },
    { "EA", C2_ZERO, 1, ZERO }, { "MS", C2_ZERO, 1, ZERO }, { "PP", C2_ZERO, 1, ZERO }, { "FC", C2_ZERO, 4, ZERO },
};
#define SETS (sizeof SET / sizeof SET[0])

#define RING 0x4000u            /* octets of a page held for the computer: +FBS, 9 s at 14400 bit/s */
#define DC1 0x11
#define DC2 0x12
#define DC3 0x13
#define DLE 0x10
#define ETX 0x03
#define CAN 0x18

/* what the computer has been told, and what it may say */
enum {
    ANSWERING,                  /* ATA: nothing yet */
    COMMAND,                    /* OK: commands */
    WAITING,                    /* +FDR: the next page has not begun */
    READY,                      /* CONNECT: its DC2 is awaited */
    DATA,
    ENDING                      /* the fax machine has been told to end the call */
};
enum { GOT_NSS = 1, GOT_SID = 2, GOT_SUB = 4, GOT_TSI = 8, GOT_DCS = 16 };
/* +FHS (T.32, Table 20) */
enum { HS_NORMAL = 0, HS_NO_FAX = 0x01, HS_ABORTED = 0x02, HS_PHASE_B = 0x70, HS_PHASE_C = 0x90, HS_PHASE_D = 0xA0 };

typedef struct class2_run {
    faxcall_t call;             /* the callbacks' user, so it is first */
    class2_t *c;
    int       state;
    int       has_line, fco;    /* the fax machine has begun; it has heard the sender: 1, and the computer knows: 2 */
    int       got;              /* GOT_*: frames that the computer has not been told of */
    int       begun, over;      /* a page has begun, one is over, and the computer has not been told */
    int       phase;            /* HS_PHASE_* */
    int       stopped;
    int       go, paused, caught_up;    /* DC2 came; after DC3; DC1 came and "the buffer is empty" is still to be said */
    int       fet;              /* what the sender says after the page, as +FET has it */
    int       cut;              /* octets were lost behind the ring's last one */
    long      lost, rows, bad, run;     /* of the page: octets lost, rows, bad ones, the most of those in a row */
    unsigned  quiet;            /* blocks of 10 ms that the computer has kept the call waiting */
    uint8_t   nss[64]; int nss_n;
    uint32_t  in, out, end;     /* octets put into q and taken out; where the page that is over ends */
    uint8_t   q[RING];
} class2_run_t;
/* the fax machine's memory is behind it, aligned as malloc's */
#define RUN_SIZE ((sizeof(class2_run_t) + 15) & ~(size_t)15)
size_t class2_memory(void) { return RUN_SIZE + v90mfax_size(); }

void class2_defaults(class2_t *c)
{
    static const uint8_t caps[9] = { 3, 5, 2, 2, 1, 0, 0, 0, 0 };
    memset(c->v, 0, sizeof c->v); memset(c->id, 0, sizeof c->id);
    memcpy(c->v + C2_CC, caps, sizeof caps); memcpy(c->v + C2_IS, caps, sizeof caps);
    c->v[C2_CR] = c->v[C2_PS] = c->v[C2_CQ] = 1;
    c->v[C2_CT] = 30;
    c->v[C2_LO] = 2;
}

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : (c |= 0x20) >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
/* a number, at most 9999 hexadecimal; -1: there is none */
static int number(const char **p)
{
    int k, x = -1;
    while (**p == ' ') (*p)++;
    for (; (k = hex(**p)) >= 0; (*p)++) x = x < 0 ? k : x > 0x999 ? 0x9999 : x * 16 + k;
    while (**p == ' ') (*p)++;
    return x;
}

/* x is in the i-th pair of brackets */
static int allowed(const char *may, int i, int x)
{
    int lo, hi;
    for (; i; i--) may = strchr(may, ')') + 2;
    do {
        may++;
        lo = hi = number(&may);
        if (*may == '-') { may++; hi = number(&may); }
        if (x >= lo && x <= hi) return 1;
    } while (*may == ',');
    return 0;
}

/* values with commas between; one left out keeps what it was */
static int set(uint8_t *to, int n, const char *may, const char **p)
{
    uint8_t v[9];
    int i, x;
    memcpy(v, to, (size_t)n);
    for (i = 0; ; i++, (*p)++) {
        if ((x = number(p)) >= 0) {
            if (i >= n || !allowed(may, i, x)) return -1;
            v[i] = (uint8_t)x;
        }
        if (**p != ',') break;
    }
    if (**p && **p != ';') return -1;
    memcpy(to, v, (size_t)n);
    return 0;
}

/* n values as text behind what b has */
static void values(char *b, const uint8_t *v, int n)
{
    int i;
    b += strlen(b);
    for (i = 0; i < n; i++) b += sprintf(b, i ? ",%X" : "%X", v[i]);
}

static int set_id(char *to, const char **p)
{
    char id[21];
    size_t n = 0;
    if (*(*p)++ != '"') return -1;
    for (; **p != '"'; (*p)++) {
        if (n == 20 || !**p || !strchr("0123456789+ ", **p)) return -1;
        id[n++] = **p;
    }
    (*p)++;
    id[n] = 0;
    memcpy(to, id, sizeof id);
    return 0;
}

static int fclass(dialout_t *d, const char **p)
{
    if (**p == '?') { (*p)++; dialout_line(d, d->fax.run ? "2.0" : "0"); return 0; }
    if (*(*p)++ != '=') return -1;
    if (**p == '?') { (*p)++; dialout_line(d, d->line ? "0,2.0" : "0"); return 0; }
    if (d->in_call) return -1;
    if (d->line && !strncmp(*p, "2.0", 3) && (!(*p)[3] || (*p)[3] == ';')) {
        *p += 3;
        if (!d->fax.run) d->fax.run = d->line->memory(d->ctx, 1);
        return d->fax.run ? 0 : -1;
    }
    if (**p != '0') return -1;
    (*p)++;
    class2_off(d);
    return 0;
}

void class2_off(dialout_t *d)
{
    if (d->fax.run) (void)d->line->memory(d->ctx, 0);
    d->fax.run = NULL;
}

/* ---- the fax machine's side: inside faxcall_tick ---- */

static void page_begin(void *user, const v90mfax_page *p)
{
    class2_run_t *r = user;
    (void)p;
    r->begun = 1; r->fet = 0; r->lost = 0;
    r->phase = HS_PHASE_C;
}

/* once something is lost the rest is too, until the computer has all that is
 * there: the gap then has one place */
static void page_write(void *user, const uint8_t *b, int n)
{
    class2_run_t *r = user;
    for (; n; n--, b++) {
        if (r->in - r->out == RING) r->cut = 1;
        if (r->cut) r->lost++;
        else r->q[r->in++ % RING] = *b;
    }
}

/* T.32's judgement of the page (8.5.2.3, 8.5.2.4) goes to +FPS */
static void page_end(void *user, int good, long rows, long bad)
{
    class2_run_t *r = user;
    uint8_t *v = r->c->v;
    v90mfax_status st;
    if (r->over) { v90mfax_stop(r->call.fax); return; }     /* the computer has not read the one before */
    st.size = sizeof st;
    v90mfax_get_status(r->call.fax, &st);
    r->over = 1; r->end = r->in;
    r->rows = rows; r->bad = bad; r->run = st.reserved[V90MFAX_ST_BAD_RUN];
    r->phase = HS_PHASE_D;
    if (!v[C2_CQ] || v[C2_ND]) good = 1;
    else if (v[C2_RQ] || v[C2_RQ + 1])
        good = (rows - bad) * 100 >= v[C2_RQ] * rows && (!v[C2_RQ + 1] || r->run <= v[C2_RQ + 1]);
    v[C2_PS] = good && !r->lost ? V90MFAX_MCF : V90MFAX_RTN;
}

/* what the sender has chosen, as +FCS */
static void got_dcs(uint8_t *v, const v90mfax_event *e)
{
    v90mfax_caps p;
    p.size = sizeof p;
    if (v90mfax_read_caps(&p, e->fif, e->fif_len, 1)) return;
    memset(v, 0, 9);
    v[0] = p.resolutions & V90MFAX_RES_SFINE ? 2 : p.resolutions & V90MFAX_RES_FINE ? 1 : 0;
    v[1] = (uint8_t)(p.bitrate / 2400 - 1);
    v[2] = p.width == 2432 ? 2 : p.width == 2048;
    v[3] = p.length_mm == 297 ? 0 : p.length_mm ? 1 : 2;
    v[4] = (p.codings >> V90MFAX_MR & 1u) != 0;
    v[7] = p.scan_ms >= 40 ? 7 : p.scan_ms >= 20 ? 5 : p.scan_ms >= 10 ? 3 : p.scan_ms >= 5;
}

static void event(faxcall_t *call, const v90mfax_event *e)
{
    class2_run_t *r = (class2_run_t *)call;
    if (e->type != V90MFAX_EV_FRAME || e->tx) return;
    if (!r->fco) r->fco = 1;
    switch (e->fcf & 0x7F) {
    case 0x41: got_dcs(r->c->v + C2_CS, e); r->got |= GOT_DCS; r->phase = HS_PHASE_B; break;
    case 0x42: r->got |= GOT_TSI; break;
    case 0x43: r->got |= GOT_SUB; break;
    case 0x44:
        r->nss_n = e->fif_len > (int)sizeof r->nss ? (int)sizeof r->nss : e->fif_len;
        if (r->nss_n) memcpy(r->nss, e->fif, (size_t)r->nss_n);
        r->got |= GOT_NSS;
        break;
    case 0x45: r->got |= GOT_SID; break;
    /* MPS, EOM, EOP, and the same with a call for the operator */
    case 0x72: case 0x7A: r->fet = 0; break;
    case 0x71: case 0x79: r->fet = 1; break;
    case 0x74: case 0x7C: r->fet = 2; break;
    }
}

static void setup(faxcall_t *call, v90mfax_cfg *cfg)
{
    static const int width[3] = { 1728, 2048, 2432 };
    class2_run_t *r = (class2_run_t *)call;
    const uint8_t *v = r->c->v + C2_IS;
    cfg->ecm = 0;
    cfg->reserved[V90MFAX_CFG_HOLD] = 1;
    cfg->codings = 1u << V90MFAX_MH | (v[4] ? 1u << V90MFAX_MR : 0);
    cfg->resolutions = (v[0] & 1 ? V90MFAX_RES_FINE : 0) | (v[0] & 2 ? V90MFAX_RES_SFINE : 0);
    cfg->max_width = width[v[2]];
    memcpy(cfg->id, r->c->id[0], sizeof cfg->id);
    cfg->page_begin = page_begin; cfg->write = page_write; cfg->page_end = page_end;
    r->has_line = 1;
}

/* ---- the computer's side ---- */

faxcall_t *class2_begin(dialout_t *d)
{
    class2_run_t *r = d->fax.run;
    memset(r, 0, offsetof(class2_run_t, q));
    faxcall_init(&r->call, NULL, (uint8_t *)r + RUN_SIZE, 1);
    r->call.setup = setup; r->call.event = event;
    r->call.max_rate = (d->fax.v[C2_IS + 1] + 1) * 2400;
    r->c = &d->fax;
    r->phase = HS_PHASE_B;
    d->fax.v[C2_HS] = HS_NORMAL;
    return &r->call;
}

int class2_has_line(const dialout_t *d) { return d->fax.run && d->fax.run->has_line; }

static void octets(dialout_t *d, uint8_t a, uint8_t b)
{
    uint8_t o[2] = { a, b };
    d->out(d->ctx, o, 2);
}

void class2_stop(dialout_t *d)
{
    class2_run_t *r = d->fax.run;
    if (r->state == ENDING) return;
    if (r->state == READY || r->state == DATA) octets(d, DLE, ETX);
    r->state = ENDING; r->stopped = 1;
    d->line->hangup(d->ctx);
}

int class2_octet(dialout_t *d, uint8_t c)
{
    class2_run_t *r = d->fax.run;
    r->quiet = 0;
    if (r->state == COMMAND) return 0;
    if (r->state == ANSWERING) {
        if (!d->key_wait) class2_stop(d);
        return 1;
    }
    if (r->state == ENDING) return 1;
    switch (c) {
    case DC2: r->go = 1; break;
    case DC3: r->paused = 1; break;
    case DC1: r->caught_up |= r->paused; r->paused = 0; break;
    case CAN: class2_stop(d); break;
    case '?': if (r->state == DATA) octets(d, DLE, (uint8_t)('0' + (r->in - r->out) * 10 / (RING + 1))); break;
    }
    return 1;
}

/* +FDR: the sender gets its answer, and the page after it is waited for */
static int receive(dialout_t *d)
{
    class2_run_t *r = d->fax.run;
    if (!r || d->state != DIALOUT_FAX || !d->fax.v[C2_CR]) return -1;
    /* the values of +FPS are the library's. Before the first page it is the
     * training that is confirmed, and nothing waits for an answer when the
     * sender has gone on by itself */
    (void)v90mfax_answer(r->call.fax, r->phase == HS_PHASE_D ? d->fax.v[C2_PS] : V90MFAX_OWN);
    r->state = WAITING;
    r->go = r->paused = r->caught_up = 0;
    return 1;
}

/* a number of the sender's: digits as a rule, but it may be anything */
static void ident(dialout_t *d, const char *name, const fax_ident_t *id)
{
    char b[40];
    int i, n = sprintf(b, "%s\"", name);
    for (i = 0; i < id->n; i++) b[n++] = id->s[i] < 0x20 || id->s[i] > 0x7e || id->s[i] == '"' ? '?' : (char)id->s[i];
    b[n++] = '"'; b[n] = 0;
    dialout_line(d, b);
}

/* the frames that came, as +FNR and +FAP want them told */
static void reports(dialout_t *d)
{
    class2_run_t *r = d->fax.run;
    const uint8_t *v = d->fax.v;
    const fax_rec_t *rec = &r->call.last.rec;
    char b[8 + 3 * sizeof r->nss];
    int i, n;
    if (r->got & GOT_NSS && v[C2_NR + 3]) {
        n = sprintf(b, "+FNS:");
        for (i = 0; i < r->nss_n; i++) n += sprintf(b + n, i ? " %02X" : "%02X", r->nss[i]);
        dialout_line(d, b);
    }
    if (r->got & GOT_SID && v[C2_AP + 2]) ident(d, "+FPW:", &rec->sid);
    if (r->got & GOT_SUB && v[C2_AP]) ident(d, "+FSA:", &rec->sub);
    if (r->got & GOT_TSI && v[C2_NR + 2]) ident(d, "+FTI:", &rec->tsi);
    if (r->got & GOT_DCS && v[C2_NR + 1]) { strcpy(b, "+FCS:"); values(b, v + C2_CS, 9); dialout_line(d, b); }
    r->got = 0;
}

static uint8_t turned(uint8_t c)
{
    c = (uint8_t)(c >> 4 | c << 4);
    c = (uint8_t)((c & 0xCC) >> 2 | (c & 0x33) << 2);
    return (uint8_t)((c & 0xAA) >> 1 | (c & 0x55) << 1);
}

/* the page's octets, as many as the way to the computer has room for. 1: all
 * of the page is there */
static int deliver(dialout_t *d, class2_run_t *r)
{
    uint8_t b[256];
    size_t n = 0, room = d->line->room(d->ctx);
    uint32_t end = r->over ? r->end : r->in;
    if (r->paused) return 0;
    if (room > sizeof b) room = sizeof b;
    while (r->out != end && n + 2 <= room) {
        uint8_t c = r->q[r->out++ % RING];
        if (d->fax.v[C2_BO]) c = turned(c);
        if (c == DLE) b[n++] = DLE;
        b[n++] = c;
    }
    if (n) { d->out(d->ctx, b, n); r->quiet = 0; }
    if (r->out != end) return 0;
    if (r->cut && r->out == r->in) { octets(d, DLE, 'O'); r->cut = 0; }
    if (r->caught_up) { octets(d, DLE, DC2); r->caught_up = 0; }
    return r->over;
}

/* the call has ended */
static void ended(dialout_t *d, class2_run_t *r)
{
    uint8_t *v = d->fax.v;
    int why = r->call.st.ended;
    char b[12];
    v[C2_HS] = (uint8_t)(r->stopped ? HS_ABORTED : !r->fco ? HS_NO_FAX : why == V90MFAX_DONE || why == V90MFAX_PAGE_LOST ? HS_NORMAL : r->phase);
    sprintf(b, "+FHS:%02X", v[C2_HS]);
    dialout_line(d, b);
    memcpy(v + C2_IS, v + C2_CC, 9); memset(v + C2_CS, 0, 9);
    v[C2_ND] = 0;
}

int class2_block(dialout_t *d, int up)
{
    class2_run_t *r = d->fax.run;
    const uint8_t *v = d->fax.v;
    unsigned limit = v[C2_IT] && v[C2_IT] < v[C2_CT] ? v[C2_IT] : v[C2_CT];
    int whole = 1;
    char b[64];
    if (r->fco == 1 && r->state != ENDING) { r->fco = 2; dialout_line(d, "+FCO"); }
    if (r->state == ANSWERING && r->got & GOT_DCS) { reports(d); r->state = COMMAND; r->quiet = 0; dialout_result(d, 1); }
    if (r->state == WAITING && r->begun) {
        r->begun = 0;
        reports(d);
        dialout_line(d, "CONNECT");
        r->state = READY; r->quiet = 0;
    }
    if (r->state == READY && r->go) r->state = DATA;
    if ((r->state == DATA || r->state == READY) && !up && !r->over) { whole = 0; r->over = 1; r->end = r->in; }
    if (r->state == DATA && deliver(d, r)) {
        octets(d, DLE, ETX);
        r->state = COMMAND; r->over = 0;
        if (whole) {
            sprintf(b, "+FPS:%X,%lX,%lX,%lX,%lX", v[C2_PS], r->rows, r->bad, r->run, r->lost); dialout_line(d, b);
            sprintf(b, "+FET:%d", r->fet); dialout_line(d, b);
            if (up) dialout_result(d, v[C2_PS] != V90MFAX_RTN);
        }
    }
    /* the computer has the call waiting: for a command, or to take the page */
    if (r->state == COMMAND || r->state == READY || (r->state == DATA && r->out != r->in)) {
        if (++r->quiet >= limit * 100) class2_stop(d);
    }
    if (up || r->state == READY || r->state == DATA) return 0;
    ended(d, r);
    return 1;
}

int class2_command(dialout_t *d, const char *name, const char **p)
{
    class2_t *c = &d->fax;
    char b[48] = "";
    size_t i;
    if (!strcmp(name, "CLASS")) return fclass(d, p);
    if (!d->line) return -1;
    if (!strcmp(name, "DR")) return receive(d);
    if (!strcmp(name, "KS")) {
        if (d->state == DIALOUT_FAX) { class2_stop(d); return 1; }
        if (d->in_call) return -1;
        class2_off(d);
        return 0;
    }
    if (!strcmp(name, "IP")) {
        if (**p == '=' && *++*p != '0') return -1;
        if (**p == '0') (*p)++;
        class2_defaults(c);
        return 0;
    }
    if (!strcmp(name, "BS")) { if (*(*p)++ != '?') return -1; dialout_line(d, "1000,4000"); return 0; }
    if (!strcmp(name, "LI") || !strcmp(name, "PI")) {
        char *id = c->id[*name == 'P'];
        if (**p == '?') { (*p)++; snprintf(b, sizeof b, "\"%s\"", id); dialout_line(d, b); return 0; }
        if (*(*p)++ != '=') return -1;
        if (**p != '?') return set_id(id, p);
        (*p)++;
        dialout_line(d, "(20,2B,30-39)");
        return 0;
    }
    for (i = 0; i < SETS && strcmp(SET[i].name, name); i++) ;
    if (i == SETS) return -1;
    if (**p == '?') {
        (*p)++;
        if (SET[i].at == C2_HS) sprintf(b, "%02X", c->v[C2_HS]); else values(b, c->v + SET[i].at, SET[i].n);
        dialout_line(d, b);
        return 0;
    }
    if (*(*p)++ != '=' || !SET[i].may) return -1;
    if (**p == '?') {
        (*p)++;
        /* as many brackets as there are values: "(0)," each in ZERO */
        snprintf(b, sizeof b, "%.*s", SET[i].may == ZERO ? 4 * SET[i].n - 1 : (int)sizeof b, SET[i].may);
        dialout_line(d, b);
        return 0;
    }
    if (set(c->v + SET[i].at, SET[i].n, SET[i].may, p)) return -1;
    if (SET[i].at == C2_CC) memcpy(c->v + C2_IS, c->v + C2_CC, 9);
    return 0;
}
