/* A Hayes-style modem on an FXO line (dialout.h). Ours; written for this
 * project. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "dialout.h"
#include "srv.h"     /* srv_neg_record and the rest: a line of history as the ports' */
#include "sintab.h"    /* tel/: the same table as the telephony layer's tones */

#define FS          8000
#define BLOCK       80              /* 10 ms */
#define MS(x)       ((uint32_t)(x) * (FS / 1000))
#define S_RINGS     0               /* rings before answering, 0 = never */
#define S_RINGCNT   1
#define S_ESC       2
#define S_CR        3
#define S_LF        4
#define S_BS        5
#define S_CARRIER   7               /* seconds for the modem to connect */
#define S_COMMA     8               /* seconds of a ',' */
#define S_GUARD     12              /* fiftieths of a second around "+++" */
/* a dial tone: this much power (mean square, -35 dBm0 on the G.711 tables'
 * scale, 0 dBm0 = 15770 RMS) for DIALTONE_MS running */
#define DIALTONE_POW    78600
#define DIALTONE_MS     500
#define DIALTONE_MAX_MS 5000        /* then NO DIALTONE */
#define DTMF_ON         MS(100)
#define DTMF_OFF        MS(100)
#define HANGUP_MAX      MS(10000)   /* an orderly end that takes longer is cut */
#define RING_RESET      MS(8000)    /* no ring this long: the count starts again */

/* AT+MS: a modulation and those below it; over: the ones above it */
#define OVER_V90  (V90M_MOD_V92)
#define OVER_V34  (OVER_V90 | V90M_MOD_V90 | V90M_MOD_X2 | V90M_MOD_K56)
#define OVER_V32B (OVER_V34 | V90M_MOD_V34 | V90M_MOD_VFC)
#define OVER_V22B (OVER_V32B | V90M_MOD_V32BIS | V90M_MOD_V32TERBO | V90M_MOD_HST)
#define OVER_V21  (OVER_V22B | V90M_MOD_V22 | V90M_MOD_BELL212A | V90M_MOD_V23)
enum { MS_V92, MS_V90, MS_V34, MS_V32B, MS_V32, MS_V22B, MS_V22, MS_V21, MS_N };
static const struct { const char *name; unsigned over; } MS[MS_N] = {
    { "V92", 0 }, { "V90", OVER_V90 }, { "V34", OVER_V34 }, { "V32B", OVER_V32B }, { "V32", OVER_V32B },
    { "V22B", OVER_V22B }, { "V22", OVER_V22B }, { "V21", OVER_V21 },
};

enum { R_OK = 0, R_CONNECT = 1, R_RING = 2, R_NOCARRIER = 3, R_ERROR = 4, R_NODIALTONE = 6, R_BUSY = 7, R_NOANSWER = 8 };
static const char *const RTEXT[] = { "OK", "CONNECT", "RING", "NO CARRIER", "ERROR", "", "NO DIALTONE", "BUSY", "NO ANSWER" };

static void out(dialout_t *d, const char *s, size_t n) { if (n) d->out(d->ctx, (const uint8_t *)s, n); }
static void outs(dialout_t *d, const char *s) { out(d, s, strlen(s)); }

static void logm(dialout_t *d, const char *fmt, ...)
{
    char m[160];
    va_list ap;
    if (!d->log) return;
    va_start(ap, fmt);
    vsnprintf(m, sizeof m, fmt, ap);
    va_end(ap);
    d->log(d->ctx, m);
}

/* AT\V1's CONNECT names, as the common single-line form has them (US
 * Robotics' "CONNECT 49333/ARQ/V90/LAPM/V42BIS"); NULL: none. It names
 * the V.32 family "V32", V.32 and V.32terbo too (the rate before it tells
 * them apart), so it takes dce_status_t.modulation, not .conn */
static const char *conn_name(int m)
{
    switch (m) {
    case V90M_CONN_V21: return "V21";
    case V90M_CONN_V22: return "V22";
    case V90M_CONN_V22BIS: return "V22BIS";
    case V90M_CONN_V23: return "V23";
    case V90M_CONN_V32BIS: return "V32";
    case V90M_CONN_V34: return "V34";
    case V90M_CONN_V90: return "V90";
    case V90M_CONN_V92: return "V92";
    case V90M_CONN_BELL103: return "B103";
    case V90M_CONN_BELL212A: return "B212";
    case V90M_CONN_X2: return "X2";
    case V90M_CONN_K56FLEX: return "K56";
    case V90M_CONN_HST: return "HST";
    case V90M_CONN_VFC: return "VFC";
    default: return NULL;
    }
}

/* a line of text as V.250 5.7.1 has it: S3 and S4 around it, S3 and S4 alone
 * after it with V0 */
static void line(dialout_t *d, const char *s)
{
    char e[3] = { (char)d->v.s[S_CR], (char)d->v.s[S_LF], 0 };
    if (d->v.verbose) outs(d, e);
    outs(d, s);
    outs(d, e);
}

static void result(dialout_t *d, int code)
{
    char b[96];
    if (d->v.quiet || d->silent) return;
    if (!d->v.verbose) { snprintf(b, sizeof b, "%d%c", code, d->v.s[S_CR]); outs(d, b); return; }
    if (code == R_CONNECT && d->rate > 0 && d->v.xlevel && d->v.detail) {
        /* rate[/ARQ]/modulation[/LAPM[/V42BIS|V44]] or [/MNP[/MNP5]] */
        const dce_status_t *s = &d->ds;
        const char *name = conn_name(s->modulation);
        snprintf(b, sizeof b, "CONNECT %d%s%s%s%s%s", d->rate,
                 s->error_control ? "/ARQ" : "", name ? "/" : "", name ? name : "",
                 s->error_control ? (s->ec_protocol == V90M_EC_PROTO_MNP ? "/MNP" : "/LAPM") : "",
                 !s->error_control || !(s->comp_tx || s->comp_rx) ? "" : s->comp_alg == V90M_EC_COMP_V44 ? "/V44" :
                 s->comp_alg == V90M_EC_COMP_MNP5 ? "/MNP5" : "/V42BIS");
    }
    else if (code == R_CONNECT && d->rate > 0 && d->v.xlevel) snprintf(b, sizeof b, "CONNECT %d", d->rate);
    else snprintf(b, sizeof b, "%s", RTEXT[code]);
    line(d, b);
}

/* +MR, +ER and +DR: what was agreed, before CONNECT */
static void reports(dialout_t *d)
{
    const dce_status_t *s = &d->ds;
    const char *name = conn_name(s->modulation);
    char b[48];
    int dir = (s->comp_tx != 0) | (s->comp_rx != 0) << 1;
    if (d->v.quiet || d->silent) return;
    if (d->v.rep_mod) {
        if (s->conn == V90M_CONN_V22BIS) name = "V22B";
        if (s->conn == V90M_CONN_V32BIS) name = "V32B";
        snprintf(b, sizeof b, "+MCR: %s", name ? name : ""); line(d, b);
        snprintf(b, sizeof b, "+MRR: %d,%d", s->bitrate, s->rx_bitrate); line(d, b);
    }
    if (d->v.rep_ec) line(d, !s->error_control ? "+ER: NONE" : s->ec_protocol == V90M_EC_PROTO_MNP ? "+ER: ALT" : "+ER: LAPM");
    if (d->v.rep_comp) {
        static const char *const way[4] = { "", " TD", " RD", "" };
        snprintf(b, sizeof b, "+DR: %s%s", !s->error_control || !dir ? "NONE" : s->comp_alg == V90M_EC_COMP_V44 ? "V44" :
                 s->comp_alg == V90M_EC_COMP_MNP5 ? "MNP5" : "V42B",
                 s->error_control ? way[dir] : "");
        line(d, b);
    }
}

static void defaults(dialout_t *d)
{
    memset(&d->v, 0, sizeof d->v);
    d->v.s[S_ESC] = '+'; d->v.s[S_CR] = 13; d->v.s[S_LF] = 10; d->v.s[S_BS] = 8;
    d->v.s[6] = 2; d->v.s[S_CARRIER] = 50; d->v.s[S_COMMA] = 2; d->v.s[10] = 14; d->v.s[S_GUARD] = 50;
    d->v.echo = 1; d->v.verbose = 1; d->v.xlevel = 4; d->v.dcd_mode = 1; d->v.dtr_mode = 2; d->v.detail = 1;
    d->v.ec_call = d->v.ec_ans = DIALOUT_EC_TRY;
    d->v.comp = d->v.comp44 = 3;
    /* V.34 and below: a calling V.90 modem that finds no PCM
     * constellation to fit the line clears the call down rather than
     * falling back to V.34 (BOARDS.md), so on an unknown line V.34 is the
     * one that connects; AT+MS=V90 offers it */
    d->v.ms = d->line ? MS_V92 : MS_V34;
}

void dialout_init(dialout_t *d, const dce_cfg_t *base, dce_t *dce, callspec_t *spec, dialout_out_fn o, dialout_log_fn log, void *ctx)
{
    memset(d, 0, sizeof *d);
    d->base = *base;
    d->dce = dce; d->spec = spec;
    d->out = o; d->log = log; d->ctx = ctx;
    defaults(d);
    d->kept = d->v; d->dtr = 1;
}

void dialout_init_port(dialout_t *d, const dialout_line_t *line, dce_t *dce, dialout_out_fn o, dialout_log_fn log, void *ctx)
{
    memset(d, 0, sizeof *d);
    d->line = line; d->dce = dce;
    d->out = o; d->log = log; d->ctx = ctx;
    defaults(d);
    d->kept = d->v; d->dtr = 1;
}

void dialout_restore(dialout_t *d, const dialout_set_t *kept) { d->v = d->kept = *kept; }

static void lower(int *max, int to) { if (to && (!*max || to < *max)) *max = to; }

void dialout_narrow(void *ctx, dce_cfg_t *c)
{
    const dialout_t *d = ctx;
    const dialout_set_t *v = &d->v;
    int ec = c->originate ? v->ec_call : v->ec_ans;
    c->modulations &= ~MS[v->ms].over;
    if (v->ms == MS_V22) { c->modulations &= V90M_MOD_V22; c->force_v22 = c->modulations != 0; }
    lower(&c->max_down, v->max_tx);
    lower(&c->max_up, v->max_rx ? v->max_rx : v->max_tx);
    if (v->ms == MS_V32) { lower(&c->max_down, 9600); lower(&c->max_up, 9600); }
    if (ec == DIALOUT_EC_OFF) { c->v42.detect = 1; c->v42.fallback = 1; c->v42.t400_ms = 1; }  /* straight to start-stop */
    if (ec >= DIALOUT_EC_MUST) c->v42.fallback = 0;
    if (ec == DIALOUT_EC_OFF || ec == DIALOUT_EC_LAPM) {
        c->v42.mnp.enable = 0;
        c->modulations &= ~V90M_MOD_HST;        /* it runs on MNP */
    }
    if (ec == DIALOUT_EC_OFF) c->modulations &= ~V90M_MOD_V92;      /* it counts on LAPM (srv.c) */
    if (!(c->modulations & V90M_MOD_HST)) c->options &= ~V90M_OPT_HST_XID;
    if (!(c->modulations & V90M_MOD_V32BIS)) c->modulations &= ~V90M_MOD_V32TERBO;
    if (v->comp != 3) c->mnp5 = 0;                  /* it is both ways or not at all */
    if (!(v->comp & 1)) c->v42.lapm.v42bis_tx = 0;
    if (!(v->comp & 2)) c->v42.lapm.v42bis_rx = 0;
    if (!(v->comp44 & 1)) c->v42.lapm.v44_tx = 0;
    if (!(v->comp44 & 2)) c->v42.lapm.v44_rx = 0;
}

void dialout_purge(dialout_t *d) { d->tx_head = d->tx_n = 0; d->plus = 0; }

void dialout_rx(void *ctx, const uint8_t *oct, size_t n)
{
    dialout_t *d = ctx;
    d->chars_rx += n;
    if (d->state == DIALOUT_ONLINE) d->out(d->ctx, oct, n);
    /* commands (after +++) or ending: the far end's octets are dropped */
}

/* the modem of a call on the FXO line */
static void start_modem(dialout_t *d, int answer)
{
    dce_cfg_t c = d->base;
    c.originate = !answer;
    dialout_narrow(d, &c);
    /* the line is analogue at our end: no PCM modulation answering on it */
    if (answer) c.modulations &= ~(unsigned)(V90M_MOD_V90 | V90M_MOD_V92 | V90M_MOD_X2 | V90M_MOD_K56);
    c.raw_rx = dialout_rx;
    c.raw_ec = 1;
    c.ppp_detect = 0;
    c.ppp.ctx = d;
    dce_init(d->dce, &c);
    d->offered = c.modulations;
    callspec_begin(d->spec, d->dce->line.modem);
    d->spec_last = 0;
}

static void begin_call(dialout_t *d, int answer, int state)
{
    d->in_call = 1;
    d->answering = answer;
    d->gave_up = 0;
    d->tx_head = d->tx_n = 0;
    d->plus = 0;
    d->rate = 0;
    d->chars_tx = d->chars_rx = 0;
    d->snr_db10 = -1;
    d->ec_seen = d->comp_seen = 0;
    d->state = state;
    d->st_n = 0;
    d->deadline = MS((uint32_t)d->v.s[S_CARRIER] * 1000u);
}

/* 0, or -1: a phone port that nobody is calling */
static int start_call(dialout_t *d, int answer)
{
    if (!d->line) start_modem(d, answer);
    else if (d->line->answer(d->ctx) < 0) return -1;
    begin_call(d, answer, DIALOUT_CONNECTING);
    return 0;
}

/* the modem told to end the call; the call is over later */
static void end_call(dialout_t *d)
{
    if (d->line) d->line->hangup(d->ctx);
    else dce_hangup(d->dce);
    d->state = DIALOUT_HANGUP;
    d->st_n = 0;
}

/* back on hook, with a result (or none: -1) */
static void idle(dialout_t *d, int code)
{
    d->in_call = d->calling = 0;
    d->hook = 0;
    d->state = DIALOUT_IDLE;
    d->at = 0; d->cmd_n = 0;
    d->rings = 0;
    if (code >= 0) result(d, code);
    d->silent = 0; d->gave_up = 0;      /* host_gone's silence and a give-up last for that call only */
}

static void hang_up(dialout_t *d)
{
    if (d->in_call) end_call(d);
    else idle(d, -1);
}

/* ---- commands ---- */

static void hms(char *b, size_t n, uint32_t ms)
{
    uint32_t t = ms / 1000;
    snprintf(b, n, "%02u:%02u:%02u", (unsigned)(t / 3600), (unsigned)(t / 60 % 60), (unsigned)(t % 60));
}

/* ATI6: the call, this one or the last, laid out as US Robotics' link
 * diagnostics. Chars are the host's octets, octets the line's (V.42's frames
 * and all), blocks LAPM's I frames. */
static void ati6(dialout_t *d)
{
    const dce_status_t *s = &d->ds;
    dce_stop_t st;
    char b[128], t1[16], t2[16];
    unsigned stops = d->ds.call_ms || d->in_call ? d->line ? d->ds.retrains : dce_last_stop(d->dce, &st) : 0;
    const char *comp = d->comp_seen == 3 ? "MNP 5" : d->comp_seen == 2 ? "V.44" : d->comp_seen == 1 ? "V.42bis" : "None";
    if (!d->in_call && !s->call_ms) { outs(d, "\r\nNo call yet\r\n"); return; }
    snprintf(b, sizeof b, "\r\nChars sent    %10lu      Chars received   %10lu\r\n", d->chars_tx, d->chars_rx); outs(d, b);
    snprintf(b, sizeof b, "Octets sent   %10lu      Octets received  %10lu\r\n",
             (unsigned long)(s->line_bits_tx / 8), (unsigned long)(s->line_bits_rx / 8)); outs(d, b);
    snprintf(b, sizeof b, "Blocks sent   %10lu      Blocks received  %10lu\r\n", s->lapm_tx_i, s->lapm_rx_i); outs(d, b);
    snprintf(b, sizeof b, "Blocks resent %10lu\r\n\r\n", s->lapm_retx); outs(d, b);
    snprintf(b, sizeof b, "Retrains      %10u      Blers            %10lu\r\n", stops, s->lapm_rx_bad); outs(d, b);
    snprintf(b, sizeof b, "Link timeouts %10lu\r\n\r\n", s->lapm_t401_expiries); outs(d, b);
    snprintf(b, sizeof b, "Modulation      %s\r\n", s->conn ? v90m_conn_name(s->conn) : "None"); outs(d, b);
    snprintf(b, sizeof b, "Protocol        %s\r\n", d->ec_seen == V90M_EC_PROTO_MNP ? "MNP" : d->ec_seen ? "LAPM" : "None"); outs(d, b);
    snprintf(b, sizeof b, "Data compression %s\r\n", comp); outs(d, b);
    snprintf(b, sizeof b, "Speed           %d/%d\r\n", s->rx_bitrate, s->bitrate); outs(d, b);
    if (d->snr_db10 >= 0) { snprintf(b, sizeof b, "SNR             %d.%d dB\r\n", d->snr_db10 / 10, d->snr_db10 % 10); outs(d, b); }
    if (s->rtd > 0) { snprintf(b, sizeof b, "Round trip      %d ms\r\n", s->rtd / 8); outs(d, b); }
    hms(t1, sizeof t1, s->call_ms); hms(t2, sizeof t2, s->online_ms);
    snprintf(b, sizeof b, "%s    %s\r\n\r\nOnline          %s\r\n", d->in_call && d->state != DIALOUT_HANGUP ? "Current call" : "Last call   ", t1, t2);
    outs(d, b);
    if (!d->in_call) { snprintf(b, sizeof b, "Disconnect reason is %s\r\n", dce_end_name(s->end_reason)); outs(d, b); }
}

static int number(const char **p)
{
    int v = 0, any = 0;
    while (**p >= '0' && **p <= '9') { v = v * 10 + (**p - '0'); if (v > 255) v = 255; (*p)++; any = 1; }
    return any ? v : 0;
}
/* a command's number, 0 to max; -1 for another */
static int upto(const char **p, int max) { int v = number(p); return v <= max ? v : -1; }

static void dial(dialout_t *d, const char *p)
{
    size_t n = 0;
    for (; *p && n < DIALOUT_NUM_MAX; p++) {
        char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
        if ((c >= '0' && c <= '9') || c == '*' || c == '#' || (c >= 'A' && c <= 'D') || c == ',' || c == 'W')
            d->num[n++] = c;
        /* T, P, R, spaces, dashes, brackets, ';' ... : nothing to send */
    }
    d->num[n] = 0;
    d->ni = 0;
    d->hook = 1;
    d->state = DIALOUT_DIALTONE;
    d->st_n = 0; d->heard_ms = 0; d->pow = 0; d->pow_n = 0;
    logm(d, "dial-out: dialling \"%s\"", d->num);
}

/* a phone port's D: the digits alone, the box knows its ports by them */
static void dial_port(dialout_t *d, const char *p)
{
    size_t n = 0;
    int r;
    for (; *p && n < DIALOUT_NUM_MAX; p++)
        if ((*p >= '0' && *p <= '9') || *p == '*' || *p == '#') d->num[n++] = *p;
    d->num[n] = 0;
    r = d->line->dial(d->ctx, d->num);
    if (r) { result(d, r > 0 ? R_BUSY : R_ERROR); return; }
    memset(&d->ds, 0, sizeof d->ds);
    begin_call(d, 0, DIALOUT_DIALING);
    d->calling = 1;
}

void dialout_dialed(dialout_t *d, int far)
{
    if (!d->calling) return;
    d->calling = 0;
    if (far == DIALOUT_FAR_ANSWERED) {
        if (d->state == DIALOUT_DIALING) d->state = DIALOUT_CONNECTING;
        return;
    }
    if (d->state == DIALOUT_HANGUP) idle(d, d->gave_up ? R_NOCARRIER : R_OK);
    else idle(d, far == DIALOUT_FAR_BUSY ? R_BUSY : far == DIALOUT_FAR_SILENT ? R_NOANSWER : R_NOCARRIER);
}

/* ---- V.250's extended commands: +NAME, +NAME?, +NAME=?, +NAME=values ---- */

/* n numbers with commas between, up to ';' or the end, into v; one left out
 * keeps what v has. 0, or -1 for anything else */
static int values(const char **p, int *v, int n)
{
    int i = 0;
    for (;;) {
        while (**p == ' ') (*p)++;
        if (**p >= '0' && **p <= '9') {
            int x = 0;
            if (i >= n) return -1;
            while (**p >= '0' && **p <= '9') { x = x * 10 + (*(*p)++ - '0'); if (x > 1000000) x = 1000000; }
            v[i] = x;
            while (**p == ' ') (*p)++;
        }
        if (**p == ',') { (*p)++; i++; continue; }
        return **p && **p != ';' ? -1 : 0;
    }
}

static int rate_ok(int r) { return r == 0 || (r >= 300 && r <= 56000); }

static int set_ms(dialout_t *d, const char **p)
{
    char n[8]; size_t k = 0; int i, v[5] = { 1, 0, d->v.max_tx, 0, d->v.max_rx };
    while (**p && **p != ',' && **p != ';' && k < sizeof n - 1) { n[k++] = **p >= 'a' && **p <= 'z' ? (char)(**p - 32) : **p; (*p)++; }
    n[k] = 0;
    for (i = 0; i < MS_N && strcmp(MS[i].name, n) != 0; i++) ;
    if (!k) i = d->v.ms;                /* left out: as it is */
    if (i == MS_N) return -1;
    if (k) v[2] = v[4] = 0;             /* another modulation: its own rates unless given */
    if (**p == ',') (*p)++;
    /* the automatic choice is always on, and every connection has 300 bit/s */
    if (values(p, v, 5) || v[0] != 1 || v[1] > 300 || v[3] > 300 || !rate_ok(v[2]) || !rate_ok(v[4])) return -1;
    d->v.ms = i; d->v.max_tx = v[2]; d->v.max_rx = v[4];
    return 0;
}

static int set_es(dialout_t *d, const char **p)
{
    static const int8_t of_call[] = { DIALOUT_EC_TRY, 0, DIALOUT_EC_MUST, DIALOUT_EC_LAPM },
                        of_ans[] = { 0, DIALOUT_EC_OFF, DIALOUT_EC_TRY, 0, DIALOUT_EC_MUST, DIALOUT_EC_LAPM };
    int v[3] = { 3, 0, 2 };
    if (values(p, v, 3) || (v[0] != 1 && v[0] != 3) || v[1] > 3 || !of_call[v[1]] || v[2] > 5 || !of_ans[v[2]]) return -1;
    d->v.ec_call = v[0] == 1 ? DIALOUT_EC_OFF : of_call[v[1]];
    d->v.ec_ans = of_ans[v[2]];
    return 0;
}

/* p behind the '+'. 0, or -1: an error */
static int extended(dialout_t *d, const char **p)
{
    enum { X_MS, X_ES, X_DS, X_DS44, X_MR, X_ER, X_DR, X_VCID, X_FCLASS, X_IFC, X_ILRR, X_IPR, X_SET, X_GMI = X_SET, X_GMM, X_GMR, X_GCAP, X_N };
    static const char *const name[X_N] = { "MS", "ES", "DS", "DS44", "MR", "ER", "DR", "VCID", "FCLASS", "IFC", "ILRR", "IPR", "GMI", "GMM", "GMR", "GCAP" };
    static const char *const may[X_SET] = { "(V21,V22,V22B,V32,V32B,V34,V90,V92),(1),(0,300),(0,300-56000),(0,300),(0,300-56000)",
        "(1,3),(0,2,3),(1,2,4,5)", "(0-3),(0)", "(0-3),(0)", "(0,1)", "(0,1)", "(0,1)", "(0-2)", "0", "(2),(2)", "(0)", "(0,300-921600)" };
    char n[8], b[112]; size_t k = 0; int x, v[2] = { 0, 0 };
    dialout_set_t *s = &d->v;
    while ((**p >= 'A' && **p <= 'Z') || (**p >= 'a' && **p <= 'z') || (**p >= '0' && **p <= '9')) {
        if (k == sizeof n - 1) return -1;
        n[k++] = **p >= 'a' ? (char)(**p - 32) : **p;
        (*p)++;
    }
    n[k] = 0;
    for (x = 0; x < X_N && strcmp(name[x], n) != 0; x++) ;
    if (x == X_N || (x == X_VCID && !d->line)) return -1;
    if (**p == '=' && (*p)[1] == '?') {
        *p += 2;
        if (x == X_FCLASS) line(d, may[x]);
        else if (x < X_SET) { snprintf(b, sizeof b, "+%s: %s", name[x], may[x]); line(d, b); }
        return 0;
    }
    if (x >= X_SET) {
        if (**p && **p != ';' && **p != ' ') return -1;
        if (x == X_GMI) snprintf(b, sizeof b, "v90d");
        else if (x == X_GMM) snprintf(b, sizeof b, d->line ? "phone port" : "dial-out modem");
        else if (x == X_GMR) snprintf(b, sizeof b, "libv90modem %d.%d.%d", V90M_VERSION_MAJOR, V90M_VERSION_MINOR, V90M_VERSION_PATCH);
        else snprintf(b, sizeof b, "+GCAP: +MS,+ES,+DS");
        line(d, b);
        return 0;
    }
    if (**p == '?') {
        static const uint8_t call_fbk[] = { 0, 0, 0, 2, 3 }, ans_fbk[] = { 0, 1, 2, 4, 5 };
        (*p)++;
        k = (size_t)snprintf(b, sizeof b, "+%s: ", name[x]);
        switch (x) {
        case X_MS: snprintf(b + k, sizeof b - k, "%s,1,0,%d,0,%d", MS[s->ms].name, s->max_tx, s->max_rx); break;
        case X_ES: snprintf(b + k, sizeof b - k, "%d,%d,%d", s->ec_call == DIALOUT_EC_OFF ? 1 : 3, call_fbk[s->ec_call], ans_fbk[s->ec_ans]); break;
        case X_DS: snprintf(b + k, sizeof b - k, "%d,0", s->comp); break;
        case X_DS44: snprintf(b + k, sizeof b - k, "%d,0", s->comp44); break;
        case X_FCLASS: snprintf(b, sizeof b, "0"); break;
        case X_IPR: snprintf(b + k, sizeof b - k, "%d", s->ipr); break;
        case X_IFC: snprintf(b + k, sizeof b - k, "2,2"); break;
        default: snprintf(b + k, sizeof b - k, "%d", x == X_MR ? s->rep_mod : x == X_ER ? s->rep_ec : x == X_DR ? s->rep_comp : x == X_VCID ? s->vcid : 0); break;
        }
        line(d, b);
        return 0;
    }
    if (*(*p) != '=') return -1;
    (*p)++;
    if (x == X_MS) return set_ms(d, p);
    if (x == X_ES) return set_es(d, p);
    if (x == X_IFC) { v[0] = v[1] = 2; return values(p, v, 2) || v[0] != 2 || v[1] != 2 ? -1 : 0; }
    if (x == X_DS || x == X_DS44) {
        v[0] = 3;
        if (values(p, v, 2) || v[0] > 3 || v[1]) return -1;
        if (x == X_DS) s->comp = v[0]; else s->comp44 = v[0];
        return 0;
    }
    if (x == X_IPR) {               /* the network has no rate of its own: kept for the answer */
        if (values(p, v, 1) || (v[0] && v[0] < 300) || v[0] > 921600) return -1;
        s->ipr = v[0];
        return 0;
    }
    if (values(p, v, 1) || v[0] > (x == X_VCID ? 2 : x == X_MR || x == X_ER || x == X_DR)) return -1;
    if (x == X_MR) s->rep_mod = v[0];
    if (x == X_ER) s->rep_ec = v[0];
    if (x == X_DR) s->rep_comp = v[0];
    if (x == X_VCID) s->vcid = v[0];
    return 0;
}

/* one command line, without its "AT" */
static void command(dialout_t *d, const char *p)
{
    char b[64];

    while (*p) {
        char c = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
        int v;
        p++;
        switch (c) {
        case ' ': break;
        case 'A':
            if (d->in_call) { result(d, R_ERROR); return; }
            if (start_call(d, 1) < 0) { idle(d, R_NOCARRIER); return; }
            d->hook = 1;
            d->key_wait = MS(125);
            logm(d, "dial-out: answering");
            return;
        case 'D':
            if (d->in_call) { result(d, R_ERROR); return; }
            if (d->line) dial_port(d, p); else dial(d, p);
            d->key_wait = MS(125);
            return;
        case 'E': case 'Q': case 'V':
            if ((v = upto(&p, 1)) < 0) { result(d, R_ERROR); return; }
            *(c == 'E' ? &d->v.echo : c == 'Q' ? &d->v.quiet : &d->v.verbose) = v;
            break;
        case 'X':
            if ((v = upto(&p, 7)) < 0) { result(d, R_ERROR); return; }
            d->v.xlevel = v;
            break;
        case 'H':
            if (upto(&p, 0) < 0) { result(d, R_ERROR); return; }
            if (d->in_call) { hang_up(d); return; }         /* OK once the call has ended */
            break;
        case 'O':
            (void)number(&p);
            if (d->state != DIALOUT_ONLINE_CMD) { result(d, R_ERROR); return; }
            d->state = DIALOUT_ONLINE;
            d->plus = 0; d->idle_n = 0;
            result(d, R_CONNECT);
            return;
        case 'Z':
            (void)number(&p);
            d->v = d->kept;
            if (d->in_call) { hang_up(d); return; }         /* OK once the call has ended */
            break;
        case 'I':
            v = number(&p);
            if (v == 6) { ati6(d); break; }
            snprintf(b, sizeof b, "%s", v == 0 ? "v90d" : d->line ? "v90d phone port" : "v90d dial-out modem, HT813 FXO");
            line(d, b);
            break;
        case 'L': case 'M': case 'B': case 'N': case 'W': case 'Y': case 'P': case 'T':
            (void)number(&p);
            break;
        case 'S': {
            int r = number(&p);
            if (r >= (int)sizeof d->v.s) { result(d, R_ERROR); return; }
            if (*p == '=') {
                p++;
                v = number(&p);
                if ((r >= S_CR && r <= S_BS && v > 127) || (r == S_CARRIER && !v)) { result(d, R_ERROR); return; }
                d->v.s[r] = (uint8_t)v;
            }
            else if (*p == '?') { p++; snprintf(b, sizeof b, "%03d", d->v.s[r]); line(d, b); }
            else { result(d, R_ERROR); return; }
            break;
        }
        case '&': {
            char e = *p >= 'a' && *p <= 'z' ? (char)(*p - 32) : *p;
            if (!e) { result(d, R_ERROR); return; }
            p++;
            v = number(&p);
            if ((e == 'C' && v > 1) || (e == 'D' && v > 3)) { result(d, R_ERROR); return; }
            if (e == 'F') { if (d->in_call) { result(d, R_ERROR); return; } defaults(d); }
            else if (e == 'C') d->v.dcd_mode = v;
            else if (e == 'D') d->v.dtr_mode = v;
            else if (e == 'W') d->kept = d->v;
            break;
        }
        case '\\':
            if (*p == 'V' || *p == 'v') { p++; d->v.detail = number(&p) != 0; break; }
            if (*p == 'N' || *p == 'n') {
                static const uint8_t ec[] = { DIALOUT_EC_OFF, DIALOUT_EC_OFF, DIALOUT_EC_MUST, DIALOUT_EC_TRY, DIALOUT_EC_LAPM };
                p++;
                if ((v = upto(&p, 4)) < 0) { result(d, R_ERROR); return; }
                d->v.ec_call = d->v.ec_ans = ec[v];
                break;
            }
            if (*p) p++;
            (void)number(&p);
            break;
        case '%':
            if (*p == 'C' || *p == 'c') { p++; d->v.comp = d->v.comp44 = number(&p) ? 3 : 0; break; }
            if (*p) p++;
            (void)number(&p);
            break;
        case '+':
            if (extended(d, &p) < 0) { result(d, R_ERROR); return; }
            while (*p == ' ') p++;
            if (*p && *p++ != ';') { result(d, R_ERROR); return; }
            break;
        default:
            result(d, R_ERROR);
            return;
        }
    }
    result(d, R_OK);
}

static void command_octet(dialout_t *d, uint8_t c)
{
    char u = c >= 'a' && c <= 'z' ? (char)(c - 32) : (char)c;

    if (d->v.echo) out(d, (const char *)&c, 1);
    if (d->at < 2) {
        if (u == 'A') d->at = 1;
        else if (d->at == 1 && u == 'T') { d->at = 2; d->cmd_n = 0; }
        else if (d->at == 1 && u == '/') {
            d->at = 0;
            if (d->v.echo) outs(d, "\r");
            command(d, d->last);
        }
        else d->at = 0;
        return;
    }
    if (c == d->v.s[S_CR]) {
        d->cmd[d->cmd_n] = 0;
        memcpy(d->last, d->cmd, d->cmd_n + 1);
        d->at = 0;
        if (d->v.echo) outs(d, "\n");
        command(d, d->cmd);
        return;
    }
    if (c == d->v.s[S_BS] || c == 127) { if (d->cmd_n) d->cmd_n--; return; }
    if (c == d->v.s[S_LF] || c == 0) return;
    if (d->cmd_n >= DIALOUT_CMD_MAX) { d->at = 0; result(d, R_ERROR); return; }
    d->cmd[d->cmd_n++] = (char)c;
}

size_t dialout_room(const dialout_t *d)
{
    return d->state == DIALOUT_ONLINE ? DIALOUT_TXQ - d->tx_n : DIALOUT_CMD_MAX;
}

size_t dialout_host(dialout_t *d, const uint8_t *in, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        uint8_t c = in[i];
        switch (d->state) {
        case DIALOUT_ONLINE: {
            uint32_t guard = (uint32_t)d->v.s[S_GUARD] * (FS / 50);
            if (d->tx_n >= DIALOUT_TXQ) return i;
            if (c == d->v.s[S_ESC] && d->v.s[S_ESC] < 128 &&
                ((d->plus == 0 && d->idle_n >= guard) || (d->plus > 0 && d->plus < 3))) {
                if (++d->plus == 3) d->plus_n = 0;
            } else {
                d->plus = 0;
            }
            d->idle_n = 0;
            d->txq[(d->tx_head + d->tx_n++) % DIALOUT_TXQ] = c;
            break;
        }
        case DIALOUT_DIALTONE: case DIALOUT_DIALING: case DIALOUT_CONNECTING:
            /* a key while the call is being made gives up on it */
            if (d->key_wait) break;
            logm(d, "dial-out: given up by the host");
            if (d->in_call) { hang_up(d); d->gave_up = 1; }         /* NO CARRIER once it has ended */
            else idle(d, R_NOCARRIER);
            return i + 1;
        case DIALOUT_HANGUP:
            break;                  /* until the call has ended */
        default:
            command_octet(d, c);
            if (d->state != DIALOUT_IDLE && d->state != DIALOUT_ONLINE_CMD) return i + 1;
        }
    }
    return n;
}

void dialout_dtr(dialout_t *d, int on)
{
    d->dtr = on;
    if (on || d->v.dtr_mode == 0) return;
    if (d->v.dtr_mode == 1) {
        if (d->state == DIALOUT_ONLINE) { d->state = DIALOUT_ONLINE_CMD; result(d, R_OK); }
        return;
    }
    if (d->v.dtr_mode == 3) d->v = d->kept;
    if (d->state != DIALOUT_IDLE && d->state != DIALOUT_HANGUP) {
        logm(d, "dial-out: the host dropped DTR");
        hang_up(d);
    }
}

void dialout_host_gone(dialout_t *d)
{
    if (d->in_call) {
        end_call(d);
        d->silent = 1;              /* nobody to tell */
    } else {
        idle(d, -1);
    }
    d->at = 0; d->cmd_n = 0;
    d->v = d->kept; d->dtr = 1;
}

int dialout_dcd(const dialout_t *d) { return !d->v.dcd_mode || d->state == DIALOUT_ONLINE || d->state == DIALOUT_ONLINE_CMD; }
int dialout_ri(const dialout_t *d) { return d->ring_was; }

/* ---- the line ---- */

static int16_t tone(dialout_t *d)
{
    int32_t v = 0;
    /* 2^32 / 8000 = 536870.912; the low group a little quieter (twist) */
    if (d->f1) { d->ph1 += (uint32_t)d->f1 * 536871u; v += (int32_t)sintab[d->ph1 >> 22] * 6000 >> 15; }
    if (d->f2) { d->ph2 += (uint32_t)d->f2 * 536871u; v += (int32_t)sintab[d->ph2 >> 22] * 7500 >> 15; }
    return (int16_t)v;
}

static void dtmf_of(char c, int *f1, int *f2)
{
    static const char keys[] = "123A456B789C*0#D";
    static const int row[4] = { 697, 770, 852, 941 }, col[4] = { 1209, 1336, 1477, 1633 };
    const char *k = strchr(keys, c);
    if (!k || !c) { *f1 = *f2 = 0; return; }
    *f1 = row[(k - keys) / 4]; *f2 = col[(k - keys) % 4];
}

/* the dial tone heard: power over 10 ms blocks, how long it has run */
static void listen(dialout_t *d, int16_t rx)
{
    d->pow += (int32_t)rx * rx;
    if (++d->pow_n < BLOCK) return;
    if (d->pow / BLOCK >= DIALTONE_POW) d->heard_ms += 10; else d->heard_ms = 0;
    d->pow = 0; d->pow_n = 0;
}

static void next_digit(dialout_t *d)
{
    char c;
    d->f1 = d->f2 = 0;
    d->st_n = 0;
    if (d->ni >= strlen(d->num)) { start_call(d, 0); return; }
    c = d->num[d->ni++];
    if (c == ',') { d->step = 2; return; }
    if (c == 'W') { d->step = 3; d->heard_ms = 0; return; }
    dtmf_of(c, &d->f1, &d->f2);
    d->step = 0;
}

/* the caller ID, once a call, after the first RING */
static void caller_id(dialout_t *d)
{
    char b[256];
    if (!d->v.vcid || !d->line || d->v.quiet || d->silent || !d->line->caller(d->ctx, b, sizeof b, d->v.vcid == 2)) return;
    if (d->v.verbose) outs(d, "\r\n");
    outs(d, b);
}

/* the line's status bits, n samples of it */
static void ringing(dialout_t *d, int line, uint32_t n)
{
    int r = (line & DIALOUT_LINE_RINGING) != 0;
    if (r && !d->ring_was && d->state == DIALOUT_IDLE) {
        d->rings++;
        d->v.s[S_RINGCNT] = (uint8_t)(d->rings > 255 ? 255 : d->rings);
        result(d, R_RING);
        if (d->rings == 1) caller_id(d);
        if (d->v.s[S_RINGS] && d->rings >= d->v.s[S_RINGS] && (d->dtr || d->v.dtr_mode < 2)) {
            if (start_call(d, 1) < 0) return;
            d->hook = 1;
            logm(d, "dial-out: answering after %d rings", d->rings);
        }
    }
    if (r) d->ring_quiet = 0;
    else if (d->ring_quiet < RING_RESET && (d->ring_quiet += n) >= RING_RESET) d->rings = 0;
    d->ring_was = r;
}

/* the call has had S7 seconds */
static void no_carrier_in_time(dialout_t *d)
{
    logm(d, "dial-out: no carrier after %d s", d->v.s[S_CARRIER]);
    end_call(d);
    d->gave_up = 1;
}

static void call_block(dialout_t *d)
{
    /* a phone port's runs beside two modems: its figures once a second */
    if (!d->line || dce_now(d->dce)->state != d->ds.state || d->st_n % FS == 0) dce_get_status(d->dce, &d->ds);
    /* what the status forgets at the end, kept for ATI6 */
    if (d->ds.snr_db10 >= 0) d->snr_db10 = d->ds.snr_db10;
    if (d->ds.error_control) {
        d->ec_seen = d->ds.ec_protocol;
        if (d->ds.comp_tx || d->ds.comp_rx) d->comp_seen = d->ds.comp_alg == V90M_EC_COMP_V44 ? 2 : d->ds.comp_alg == V90M_EC_COMP_MNP5 ? 3 : 1;
    }
    if (d->state == DIALOUT_CONNECTING && d->ds.state >= DCE_ONLINE && d->ds.state < DCE_CLOSING) {
        d->rate = d->ds.rx_bitrate > 0 ? d->ds.rx_bitrate : d->ds.bitrate;
        d->state = DIALOUT_ONLINE;
        d->idle_n = 0;
        reports(d);
        result(d, R_CONNECT);
        logm(d, "dial-out: connected, modulation %s, %d / %d bit/s (from / to the far end), SNR %d.%d dB%s",
             v90m_conn_name(d->ds.conn), d->ds.rx_bitrate, d->ds.bitrate, d->ds.snr_db10 / 10, d->ds.snr_db10 % 10,
             d->ds.ec_protocol == V90M_EC_PROTO_MNP ? (d->ds.comp_tx || d->ds.comp_rx ? ", MNP with compression" : ", MNP") :
             d->ds.error_control ? (d->ds.comp_tx || d->ds.comp_rx ? ", LAPM with compression" : ", LAPM") : ", no error control");
    }
    if (d->state == DIALOUT_CONNECTING && d->st_n >= d->deadline) no_carrier_in_time(d);
    if (d->state == DIALOUT_ONLINE || d->state == DIALOUT_ONLINE_CMD) {
        /* the host's octets towards the line, as the call takes them */
        while (d->tx_n) {
            size_t run = DIALOUT_TXQ - d->tx_head, k;
            if (run > d->tx_n) run = d->tx_n;
            k = d->line ? d->line->write(d->ctx, d->txq + d->tx_head, run) : dce_raw_write(d->dce, d->txq + d->tx_head, run);
            if (!k) break;
            d->tx_head = (d->tx_head + k) % DIALOUT_TXQ;
            d->tx_n -= k;
            d->chars_tx += k;
        }
    }
}

/* the call that ended (d->ds as it ended), as a line of history */
static void record(dialout_t *d)
{
    st_call_t *h = &d->call;
    size_t i, k = 0;
    int up = d->ds.connect_ms != 0;     /* the modem connected, at some point */
    memset(h, 0, sizeof *h);
    h->outgoing = !d->answering;
    h->tel_result = d->answering ? ST_TEL_ANSWERED : ST_TEL_DIALED;
    if (!d->answering)          /* the number as dialed, printable */
        for (i = 0; d->num[i] && k < STATUS_DIALED_MAX; i++)
            if (d->num[i] > 0x20 && d->num[i] < 0x7f) h->dialed[k++] = d->num[i];
    h->duration_s = d->ds.call_ms / 1000u;
    h->modulation = up ? srv_mod_of(d->ds.conn) : ST_MOD_NONE;
    /* down: what came from the far end, as for the ports' calls */
    h->down_bps = up ? (uint32_t)d->ds.rx_bitrate : 0;
    h->up_bps = up ? (uint32_t)d->ds.bitrate : 0;
    /* given up (no carrier in time, a key) or ended by ATH or DTR: ours */
    h->end = d->gave_up && !up ? ST_END_TRAIN_FAILED
           : d->gave_up || d->ds.end_reason == DCE_END_LOCAL ? ST_END_LOCAL : srv_end_of(&d->ds);
    srv_neg_record(d->dce, srv_offered_of(d->offered), &h->neg);
    callspec_end(d->spec);
    d->spec_last = d->spec->kept;
    d->calls_ended++;
}

static void call_ended(dialout_t *d)
{
    dce_neg_t ng;
    unsigned i;
    dce_get_neg(d->dce, &ng);
    logm(d, "dial-out: start-up: V.8 %s, furthest %s, chose %s, error %s", ng.used_v8 ? "yes" : "no",
         ng.phase ? ng.phase : "-", ng.selected ? ng.selected : "-", ng.error ? ng.error : "-");
    for (i = 0; i < ng.n_events && i < DCE_NEG_EVENTS; i++)
        logm(d, "dial-out:   %5u ms %s, %s", (unsigned)ng.events[i].at_ms, ng.events[i].phase ? ng.events[i].phase : "-",
             ng.events[i].selected ? ng.events[i].selected : "-");
    dce_get_status(d->dce, &d->ds);
    logm(d, "dial-out: call ended (%s) after %u ms: state %d, modulation %d, %d / %d bit/s, SNR %d.%d dB, "
         "V.42 state %d reason %d, link data frames %lu / %lu, bad frames %lu",
         dce_end_name(d->ds.end_reason), (unsigned)d->ds.call_ms, d->ds.state, d->ds.modulation,
         d->ds.rx_bitrate, d->ds.bitrate, d->ds.snr_db10 / 10, d->ds.snr_db10 % 10,
         d->ds.v42_state, d->ds.v42_reason, d->ds.lapm_rx_i, d->ds.lapm_tx_i, d->ds.lapm_rx_bad);
    record(d);
    /* after ATH (or DTR): OK; otherwise the carrier went, or never came */
    idle(d, d->state == DIALOUT_HANGUP && !d->gave_up ? R_OK : R_NOCARRIER);
}

int16_t dialout_dcblock(int64_t *dc, int16_t rx)
{
    int32_t v, o;
    *dc += ((int64_t)rx * 65536 - *dc) / 2048;
    o = (int32_t)(*dc >= 0 ? (*dc + 32768) / 65536 : -((-*dc + 32768) / 65536));     /* to the nearest */
    v = rx - o;
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* n samples have passed */
static void pass(dialout_t *d, int line, uint32_t n)
{
    d->st_n += n;
    if (d->idle_n < 0x7FFFFFFF) d->idle_n += n;
    d->key_wait -= d->key_wait < n ? d->key_wait : n;
    ringing(d, line, n);
    if (d->in_call && d->plus == 3 && d->state == DIALOUT_ONLINE && (d->plus_n += n) >= (uint32_t)d->v.s[S_GUARD] * (FS / 50)) {
        d->plus = 0;
        d->state = DIALOUT_ONLINE_CMD;
        d->at = 0; d->cmd_n = 0;
        result(d, R_OK);
    }
}

void dialout_block(dialout_t *d, int line, int up)
{
    int had = d->in_call;       /* up is about a call answered before this block */
    pass(d, line, BLOCK);
    if (!had) return;
    if (d->calling) {           /* until dialout_dialed */
        if (d->state == DIALOUT_DIALING && d->st_n >= d->deadline) no_carrier_in_time(d);
        return;
    }
    if (up) { call_block(d); return; }
    dce_get_status(d->dce, &d->ds);
    idle(d, d->state == DIALOUT_HANGUP && !d->gave_up ? R_OK : R_NOCARRIER);
}

uint8_t dialout_tick(dialout_t *d, int line, int16_t rx)
{
    int16_t lin = 0;
    uint8_t tx;

    rx = dialout_dcblock(&d->dc, rx);           /* the line interface's offset out (dialout.h) */

    pass(d, line, 1);

    if (d->in_call) {
        if (!dce_tick_lin(d->dce, rx, &tx)) { call_ended(d); return v90m_g711_encode(d->base.alaw, 0); }
        callspec_watch(d->spec, d->dce->line.now.state);
        if (d->st_n % BLOCK == 0) call_block(d);
        /* an orderly end that takes too long is cut; the call object is left */
        if (d->state == DIALOUT_HANGUP && d->st_n >= HANGUP_MAX) call_ended(d);
        return tx;
    }

    switch (d->state) {
    case DIALOUT_DIALTONE:
        listen(d, rx);
        if (d->st_n >= MS(1000) && !(line & DIALOUT_LINE_PRESENT)) {
            logm(d, "dial-out: no line (no loop current)");
            idle(d, R_NODIALTONE);
        } else if (d->heard_ms >= DIALTONE_MS) {
            d->state = DIALOUT_DIALING;
            next_digit(d);
        } else if (d->st_n >= MS(DIALTONE_MAX_MS)) {
            logm(d, "dial-out: no dial tone");
            idle(d, R_NODIALTONE);
        }
        break;
    case DIALOUT_DIALING:
        switch (d->step) {
        case 0: lin = tone(d); if (d->st_n >= DTMF_ON) { d->f1 = d->f2 = 0; d->step = 1; d->st_n = 0; } break;
        case 1: if (d->st_n >= DTMF_OFF) next_digit(d); break;
        case 2: if (d->st_n >= MS((uint32_t)d->v.s[S_COMMA] * 1000u)) next_digit(d); break;
        case 3:
            listen(d, rx);
            if (d->heard_ms >= DIALTONE_MS) next_digit(d);
            else if (d->st_n >= MS(DIALTONE_MAX_MS)) idle(d, R_NODIALTONE);
            break;
        }
        break;
    default:
        break;
    }
    return v90m_g711_encode(d->base.alaw, lin);
}

int dialout_spec(const dialout_t *d, const callspec_t **p)
{
    if (!d->spec_last) return 0;
    *p = d->spec;
    return 1;
}
