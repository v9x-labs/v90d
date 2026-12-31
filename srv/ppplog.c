/* The PPP log: see ppplog.h. */
#include "ppplog.h"
#include <stdlib.h>
#include <string.h>
#include "ppp.h"
#include "ppp_fsm.h"
#include "ppptext.h"

enum { LCP_PROTOCOL_REJECT = 8, LCP_ECHO_REQUEST, LCP_ECHO_REPLY, LCP_DISCARD, LCP_IDENTIFICATION };
enum { BAP_LINK_TYPE = 1, BAP_NUMBER, BAP_NO_NUMBER, BAP_REASON, BAP_LINK, BAP_STATUS };
enum { REC_HEAD = 8, REC_MAX = REC_HEAD + PPP_TRACE_MAX, REC_OUT = 1 };

/* Records one after the other in d: ms (4 octets, high first), protocol (2),
 * octets kept, REC_* flags, then the octets. With protocol 0 the octets are
 * the name of the user who logged in. The records up to head stay;
 * when the log is full, those after it make room, oldest first. */
typedef struct {
    uint8_t *d;
    size_t   size, used, head;
    uint32_t call, seq;         /* seq: the order in which the logs began, 0 = no log */
    ppplog_count_t n;
    ppplog_sum_t sum;           /* when ended is 1 */
    uint8_t  ended;
} log_t;

static log_t    log_[PPPLOG_PORTS][PPPLOG_CALLS];
static uint32_t next_seq;
static int    (*have_spare)(void);

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }

static void drop(log_t *g)
{
    free(g->d);
    memset(g, 0, sizeof *g);
}

void ppplog_init(int (*spare)(void))
{
    int k;
    for (k = 0; k < PPPLOG_PORTS * PPPLOG_CALLS; k++) drop(&log_[0][0] + k);
    next_seq = 0;
    have_spare = spare;
}

size_t ppplog_memory(void)
{
    size_t n = 0;
    int k;
    for (k = 0; k < PPPLOG_PORTS * PPPLOG_CALLS; k++) n += (&log_[0][0] + k)->size;
    return n;
}

/* the log of the oldest call that has ended: not the newest of its port */
static log_t *oldest_ended(void)
{
    log_t *old = NULL, *g;
    int p, k;
    for (p = 0; p < PPPLOG_PORTS; p++) {
        uint32_t newest = 0;
        for (k = 0; k < PPPLOG_CALLS; k++) if (log_[p][k].seq > newest) newest = log_[p][k].seq;
        for (k = 0; k < PPPLOG_CALLS; k++) {
            g = &log_[p][k];
            if (g->size && g->seq != newest && (!old || g->seq < old->seq)) old = g;
        }
    }
    return old;
}

/* one more block for a log, if need be from the oldest call that has ended */
static void grow(log_t *g)
{
    int may = !have_spare || have_spare();
    log_t *old;
    uint8_t *d;
    while (g->size < PPPLOG_BLOCKS * PPPLOG_BLOCK) {
        d = may ? realloc(g->d, g->size + PPPLOG_BLOCK) : NULL;
        if (d) { g->d = d; g->size += PPPLOG_BLOCK; return; }
        old = oldest_ended();
        if (!old) return;
        drop(old);
        may = 1;
    }
}

/* room for the longest record at d + used: 1, or 0 if there is none */
static int make_room(log_t *g)
{
    size_t to = g->head;
    if (g->used + REC_MAX > g->size) grow(g);
    if (g->used + REC_MAX <= g->size) return 1;
    if (g->head + REC_MAX > g->size) { g->n.lost++; return 0; }
    while (g->used - to + g->head + REC_MAX > g->size) {
        to += REC_HEAD + (size_t)g->d[to + 6];
        g->n.lines--;
        g->n.lost++;
    }
    memmove(g->d + g->head, g->d + to, g->used - to);
    g->used -= to - g->head;
    return 1;
}

/* ---- the options that are known ------------------------------------------- */

/* PLAIN to ADDRESS take a value of exactly `keep` octets (0: of any length, and
 * it is not looked at); the others are longer or shorter as they need. */
enum { PLAIN, ACCM, VJ, DEFLATE, ADDRESS, MPPE, LOGIN, CALLBACK, ENDPOINT };
typedef struct {
    uint16_t proto;
    uint8_t  type, keep, kind;  /* keep: octets of the value that may be kept: they hold no text */
    const char *name;
} option_t;
static const option_t options[] = {
    { PPP_PROTO_LCP, 1, 2, PLAIN, "MTU" }, { PPP_PROTO_LCP, 2, 4, ACCM, "ACCM" }, { PPP_PROTO_LCP, 3, 3, LOGIN, "Auth" },
    { PPP_PROTO_LCP, 4, 0, PLAIN, "LQR" }, { PPP_PROTO_LCP, 5, 0, PLAIN, "Magic" }, { PPP_PROTO_LCP, 7, 0, PLAIN, "PFC" }, { PPP_PROTO_LCP, 8, 0, PLAIN, "ACFC" },
    { PPP_PROTO_LCP, 13, 1, CALLBACK, "Callback" }, { PPP_PROTO_LCP, 17, 2, PLAIN, "MRRU" }, { PPP_PROTO_LCP, 18, 0, PLAIN, "Short sequence" },
    { PPP_PROTO_LCP, 19, 1, ENDPOINT, "Endpoint" }, { PPP_PROTO_LCP, 23, 2, PLAIN, "Link number" }, { PPP_PROTO_BACP, 1, 4, PLAIN, "Favored-Peer" },
    { PPP_PROTO_IPCP, 2, 4, VJ, "VJ" }, { PPP_PROTO_IPCP, 3, 4, ADDRESS, "IP" }, { PPP_PROTO_IPCP, 129, 4, ADDRESS, "DNS 1" },
    { PPP_PROTO_IPCP, 130, 4, ADDRESS, "WINS 1" }, { PPP_PROTO_IPCP, 131, 4, ADDRESS, "DNS 2" }, { PPP_PROTO_IPCP, 132, 4, ADDRESS, "WINS 2" },
    { PPP_PROTO_CCP, 18, 4, MPPE, "MPPE" }, { PPP_PROTO_CCP, 21, 0, PLAIN, "BSD" }, { PPP_PROTO_CCP, 24, 2, DEFLATE, "Deflate draft" },
    { PPP_PROTO_CCP, 26, 2, DEFLATE, "Deflate" },
};

static const option_t *option_of(uint16_t proto, uint8_t type)
{
    size_t i;
    for (i = 0; i < sizeof options / sizeof options[0]; i++)
        if (options[i].proto == proto && options[i].type == type) return &options[i];
    return NULL;
}

/* 1: the packet is a list of options */
static int has_options(uint16_t proto, uint8_t code)
{
    if (proto == PPP_PROTO_CBCP) return code >= 1 && code <= 3;
    if (proto == PPP_PROTO_BAP) return code >= PPP_BAP_CALL && code <= PPP_BAP_CALL_STATUS + 1;
    return (proto == PPP_PROTO_LCP || proto == PPP_PROTO_IPCP || proto == PPP_PROTO_CCP || proto == PPP_PROTO_BACP) && code >= PPP_CONF_REQ && code <= PPP_CONF_REJ;
}

/* where a packet's options begin: BAP's responses have a code before them */
static size_t options_at(uint16_t proto, uint8_t code) { return proto == PPP_PROTO_BAP && !(code & 1) ? 5 : 4; }

/* ---- what is kept of a packet --------------------------------------------- */

/* How many octets of an option's value may be kept; the rest is stored as 0. */
static size_t value_kept(uint16_t proto, uint8_t type, const uint8_t *val, size_t n)
{
    const option_t *o = option_of(proto, type);
    size_t k = o ? o->keep : 0;
    if (proto == PPP_PROTO_BAP) return type == BAP_REASON ? 0 : n;
    /* CBCP has a delay and a telephone number; so have two kinds of LCP's callback */
    if (proto == PPP_PROTO_CBCP || (o && o->kind == CALLBACK && n && (val[0] == 1 || val[0] == 3))) return n;
    return k < n ? k : n;
}

/* The octets of pkt that are kept, written to out. */
static size_t keep(uint16_t proto, const uint8_t *pkt, size_t n, uint8_t *out)
{
    size_t pos = 4, vlen, k;

    if (n > PPP_TRACE_MAX) n = PPP_TRACE_MAX;
    if (n >= 4 && be16(pkt + 2) >= 4 && be16(pkt + 2) < n) n = be16(pkt + 2);
    if (n <= 4) { memcpy(out, pkt, n); return n; }
    memcpy(out, pkt, 4);
    if (!has_options(proto, pkt[0])) {
        if (proto != PPP_PROTO_LCP) return 4;
        if (pkt[0] == PPP_CODE_REJ) k = 5;                      /* the code it is about */
        else if (pkt[0] == LCP_PROTOCOL_REJECT) k = 6;          /* the protocol it is about */
        else if (pkt[0] == PPP_TERM_REQ && n == 16 && be32(pkt + 8) == 0x003ccd74u) k = 16;
        else if (pkt[0] == LCP_IDENTIFICATION && ppp_ident_version(pkt, n)) {
            memcpy(out + 4, pkt + 4, n - 4);
            memset(out + 4, 0, 4);                              /* not the magic number */
            return n;
        }
        else k = 4;
        if (k > n) k = 4;
        memcpy(out + 4, pkt + 4, k - 4);
        return k;
    }
    pos = options_at(proto, pkt[0]);
    out[4] = pkt[4];
    while (n - pos >= 2 && pkt[pos + 1] >= 2 && pkt[pos + 1] <= n - pos) {
        vlen = pkt[pos + 1] - 2u;
        k = value_kept(proto, pkt[pos], pkt + pos + 2, vlen);
        out[pos] = pkt[pos]; out[pos + 1] = pkt[pos + 1];
        memcpy(out + pos + 2, pkt + pos + 2, k);
        memset(out + pos + 2 + k, 0, vlen - k);
        pos += 2 + vlen;
    }
    return pos;
}

void ppplog_add(int port, uint32_t call, int out, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t n)
{
    uint8_t *r;
    log_t *g;
    size_t k;

    if (port < 0 || port >= PPPLOG_PORTS || proto < 0x8000) return;
    g = &log_[port][call % PPPLOG_CALLS];
    if (!g->seq || g->call != call) {
        drop(g);
        g->call = call;
        g->seq = ++next_seq;
    }
    if (proto == PPP_PROTO_LCP && n && pkt[0] >= LCP_ECHO_REQUEST && pkt[0] <= LCP_DISCARD) {
        if (out && pkt[0] == LCP_ECHO_REQUEST) g->n.echo_out++;
        if (!out && pkt[0] == LCP_ECHO_REPLY) g->n.echo_in++;
        return;
    }
    if (!make_room(g)) return;
    r = g->d + g->used;
    for (k = 0; k < 4; k++) r[k] = (uint8_t)(ms >> (24 - 8 * k));
    r[4] = (uint8_t)(proto >> 8); r[5] = (uint8_t)proto;
    k = keep(proto, pkt, n, r + REC_HEAD);
    r[6] = (uint8_t)k;
    r[7] = out ? REC_OUT : 0;
    g->used += REC_HEAD + k;
    if (g->used <= PPPLOG_BLOCK) g->head = g->used;
    g->n.lines++;
}

void ppplog_end(int port, uint32_t call, const ppplog_sum_t *sum, const char *user)
{
    log_t *g;
    uint8_t *r;
    size_t n = strlen(user);

    if (!ppplog_count(port, call)) return;
    g = &log_[port][call % PPPLOG_CALLS];
    g->sum = *sum;
    g->ended = 1;
    if (n > PPP_NAME_MAX) n = PPP_NAME_MAX;
    if (!n || !make_room(g)) return;
    r = g->d + g->used;
    memset(r, 0, REC_HEAD);
    r[6] = (uint8_t)n;
    memcpy(r + REC_HEAD, user, n);
    g->used += REC_HEAD + n;
}

/* ---- reading ---------------------------------------------------------------- */

static const log_t *find_log(int port, uint32_t call)
{
    const log_t *g;
    if (port < 0 || port >= PPPLOG_PORTS) return NULL;
    g = &log_[port][call % PPPLOG_CALLS];
    return g->seq && g->call == call ? g : NULL;
}

const ppplog_count_t *ppplog_count(int port, uint32_t call)
{
    const log_t *g = find_log(port, call);
    return g ? &g->n : NULL;
}

int ppplog_next(int port, uint32_t call, size_t *at, ppplog_line_t *l)
{
    const log_t *g = find_log(port, call);
    const uint8_t *r;

    while (g && *at < g->used && !be16(g->d + *at + 4)) *at += REC_HEAD + (size_t)g->d[*at + 6];
    if (!g || *at >= g->used) return 0;
    r = g->d + *at;
    l->gap = g->n.lost && *at == g->head;
    l->ms = be32(r);
    l->proto = (uint16_t)be16(r + 4);
    l->n = r[6];
    l->out = r[7];
    l->pkt = r + REC_HEAD;
    *at += REC_HEAD + (size_t)l->n;
    return 1;
}

const ppplog_sum_t *ppplog_sum(int port, uint32_t call, char *user)
{
    const log_t *g = find_log(port, call);
    size_t at, n;
    user[0] = 0;
    if (!g || !g->ended) return NULL;
    for (at = 0; at < g->used; at += REC_HEAD + n) {
        n = g->d[at + 6];
        if (be16(g->d + at + 4)) continue;
        memcpy(user, g->d + at + REC_HEAD, n);
        user[n] = 0;
    }
    return &g->sum;
}

uint16_t ppplog_about(const ppplog_line_t *l)
{
    return l->proto == PPP_PROTO_LCP && l->n >= 6 && l->pkt[0] == LCP_PROTOCOL_REJECT ? (uint16_t)be16(l->pkt + 4) : l->proto;
}

int ppplog_group(uint16_t proto)
{
    return proto == PPP_PROTO_LCP ? PPPLOG_LCP : proto == PPP_PROTO_CCP ? PPPLOG_CCP : proto == PPP_PROTO_IPCP ? PPPLOG_IPCP : proto == PPP_PROTO_CBCP ? PPPLOG_CBCP :
           proto == PPP_PROTO_BACP || proto == PPP_PROTO_BAP ? PPPLOG_BAP :
           proto >= 0xc000 ? PPPLOG_LOGIN : PPPLOG_ALL;
}

/* ---- the text of a line ------------------------------------------------------ */

/* a telephone number as the client sent it, up to a NUL */
static void put_number(sbuf_t *b, const uint8_t *s, size_t n)
{
    for (; n && *s; s++, n--) {
        int c = *s;
        int ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("+*#-()., ", c);
        sb_putc(b, ok ? (char)c : '?');
    }
}

static void put_cbcp(sbuf_t *b, int type, const uint8_t *v, size_t n)
{
    static const char *const what[] = { "No callback", "Client's number", "Number set by the server", "Number from list" };
    sb_puts(b, what[type - 1]);
    if (type == 1) return;
    /* the delay in seconds, the kind of address, the number */
    if (n > 2 && v[2]) { sb_putc(b, '='); put_number(b, v + 2, n - 2); }
    if (n && v[0]) ppp_put(b, ";Delay=%u s", v[0]);
}

/* an option of BAP (RFC 2125 section 6) */
static void put_bap(sbuf_t *b, int type, const uint8_t *v, size_t n)
{
    size_t i;
    unsigned last = 0;
    if (type == BAP_LINK_TYPE && n == 3) ppp_put(b, "Link=%s %u kbit/s", v[2] & 4 ? "modem" : v[2] & 1 ? "ISDN" : "other", be16(v));
    else if (type == BAP_NUMBER) {
        sb_puts(b, "Number=");
        for (i = 0; n - i >= 2 && v[i + 1] >= 2 && v[i + 1] <= n - i; i += v[i + 1]) {
            if (v[i] == 1 && v[i + 1] == 3) last = v[i + 2];
            if (v[i] == 2) put_number(b, v + i + 2, v[i + 1] - 2u);
        }
        if (last) ppp_put(b, " (last %u)", last);
    } else if (type == BAP_NO_NUMBER) sb_puts(b, "Number known");
    else if (type == BAP_REASON) ppp_put(b, "Reason=%u octets", (unsigned)n);
    else if (type == BAP_LINK && n == 2) ppp_put(b, "Link number=%u", be16(v));
    else if (type == BAP_STATUS && n == 2) {
        const char *s = !v[0] ? "joined" : v[0] == 17 ? "busy" : v[0] == 19 ? "no answer" : NULL;
        if (s) ppp_put(b, "Status=%s", s); else ppp_put(b, "Status=failed (%u)", v[0]);
        if (v[1]) sb_puts(b, ";Tries again");
    } else ppp_put(b, "Option %u=%u octets", (unsigned)type, (unsigned)n);
}

/* the login method in LCP's option 3, n is 2 or more */
static const char *login_name(const uint8_t *v, size_t n, char pr[8])
{
    const unsigned alg = be16(v) == PPP_PROTO_CHAP && n >= 3 ? v[2] : 0;
    return alg == 0x80 ? "MS-CHAP v1" : alg == 0x81 ? "MS-CHAP v2" : ppp_proto_name((uint16_t)be16(v), pr);
}

/* An option as "name" or "name=value". */
static void put_option(sbuf_t *b, const ppplog_line_t *l, uint8_t type, const uint8_t *v, size_t n)
{
    const uint16_t proto = l->proto;
    const option_t *o = option_of(proto, type);
    uint32_t x = n == 2 ? be16(v) : n == 4 ? be32(v) : 0;
    char pr[8];

    if (proto == PPP_PROTO_CBCP && type >= 1 && type <= 4) { put_cbcp(b, type, v, n); return; }
    if (proto == PPP_PROTO_BAP) { put_bap(b, type, v, n); return; }
    /* RFC 1144's own form of VJ, before RFC 1332: without the number of slots */
    if (o && o->kind == VJ && n == 2 && x == 0x002d) { sb_puts(b, o->name); return; }
    if (o && (o->kind > MPPE ? n < (o->kind == LOGIN ? 2u : 1u) : o->keep && n != o->keep)) o = NULL;
    if (o && o->kind == VJ && x >> 16 != 0x002d) o = NULL;
    if (!o) { ppp_put(b, "Option %u=%u octets", type, (unsigned)n); return; }
    if (o->kind == MPPE) {
        if (x & OPT18_MPPC) sb_puts(b, x & OPT18_KEYS ? "MPPC;" : "MPPC");
        else if (!(x & OPT18_KEYS)) sb_puts(b, "MPPE=none");
        if (!(x & OPT18_KEYS)) return;
        sb_puts(b, "MPPE=");
        for (n = 0; n < 3; n++) {
            static const uint8_t bit[] = { OPT18_128, OPT18_56, OPT18_40 };
            static const char *const key[] = { "128", "56", "40" };
            if (!(x & bit[n])) continue;
            sb_puts(b, key[n]);
            x &= ~(uint32_t)bit[n];
            if (x & OPT18_KEYS) sb_putc(b, '/');
        }
        sb_puts(b, x & OPT18_STATELESS ? " stateless" : " stateful");
        return;
    }
    /* The address belongs to the side that sent the request: for an Ack, Nak
     * or Reject that is the side it is sent to. Only of a server that asks for
     * a DNS or WINS server the name says so. */
    if (o->kind == ADDRESS) {
        const int client = (l->pkt[0] == PPP_CONF_REQ) != !!l->out;
        if (type == 3 || !client) sb_puts(b, client ? "Client " : "Server ");
        ppp_put(b, "%s=%i", o->name, x);
        return;
    }
    sb_puts(b, o->name);
    if (!o->keep) return;
    sb_putc(b, '=');
    switch (o->kind) {
    case ACCM:
        if (x) ppp_put(b, "%x", x); else sb_putc(b, '0');
        if (l->pkt[0] == PPP_CONF_REQ && (!x || x == 0xffffffffu)) sb_puts(b, x ? " (all escaped)" : " (none escaped)");
        break;
    case VJ: sb_u64(b, v[2] + 1u); break;
    case DEFLATE: sb_u64(b, 256u << (v[0] >> 4)); break;
    case ENDPOINT: ppp_put(b, "%u octets", (unsigned)n - 1u); break;
    case LOGIN: sb_puts(b, login_name(v, n, pr)); break;
    case CALLBACK:
        if ((v[0] == 1 || v[0] == 3) && n > 1) put_number(b, v + 1, n - 1);
        else if (v[0] == 6 || !v[0]) sb_puts(b, v[0] ? "CBCP" : "number set by the server");
        else ppp_put(b, "type %u", v[0]);
        break;
    default: sb_u64(b, x); break;
    }
}

int ppplog_text(const ppplog_line_t *l, char *message, char *buf, size_t n)
{
    const uint8_t *p = l->pkt;
    const char *name;
    size_t pos = 4, len;
    int kind = PPPLOG_PLAIN;
    char pr[8];
    sbuf_t b;

    sb_init(&b, message, PPPLOG_MESSAGE);
    if (l->n < 4) { sb_puts(&b, "Broken"); sb_end(&b); buf[0] = 0; return PPPLOG_BAD; }
    name = ppp_code_name(l->proto, p[0]);
    if (name) {
        const char *last = strrchr(name, '-');
        if (last && (!strncmp(name, "Conf", 4) || !strncmp(name, "Auth", 4))) name = last + 1;
        ppp_put(&b, "%s", name);
        if (!strcmp(name, "Ack") || !strcmp(name, "Success")) kind = PPPLOG_GOOD;
        else if (!strcmp(name, "Failure") || strstr(name, "Reject") || (l->proto == PPP_PROTO_PAP && p[0] == 3)) kind = PPPLOG_BAD;
        else if (!strcmp(name, "Nak")) kind = PPPLOG_NAK;
    } else ppp_put(&b, "Code %u", p[0]);
    sb_end(&b);

    sb_init(&b, buf, n);
    len = be16(p + 2);
    if (has_options(l->proto, p[0])) {
        const size_t from = pos = options_at(l->proto, p[0]);
        if (from == 5) {
            static const char *const answer[] = { "Ack", "Nak", "Reject", "Full-Nak" };
            static const int kinds[] = { PPPLOG_GOOD, PPPLOG_NAK, PPPLOG_BAD, PPPLOG_NAK };
            if (l->n < 5) pos = l->n;
            else if (p[4] < 4) { sb_puts(&b, answer[p[4]]); kind = kinds[p[4]]; }
            else ppp_put(&b, "Code=%u", p[4]);
        }
        while ((size_t)l->n - pos >= 2 && p[pos + 1] >= 2 && p[pos + 1] <= l->n - pos) {
            if (b.len) sb_putc(&b, ';');
            put_option(&b, l, p[pos], p + pos + 2, p[pos + 1] - 2u);
            pos += p[pos + 1];
        }
        if (len > pos) sb_puts(&b, b.len ? ";More, not kept" : "More, not kept");
    } else if (l->proto != PPP_PROTO_LCP) ;
    else if (p[0] == PPP_CODE_REJ && l->n >= 5) {
        name = ppp_code_name(l->proto, p[4]);
        if (name) sb_puts(&b, name); else ppp_put(&b, "Code=%u", p[4]);
    }
    else if (p[0] == LCP_PROTOCOL_REJECT && l->n >= 6) sb_puts(&b, ppp_proto_name((uint16_t)be16(p + 4), pr));
    else if (p[0] == PPP_TERM_REQ && l->n == 16) ppp_put(&b, "Windows error=%u", be32(p + 12));
    else if (p[0] == LCP_IDENTIFICATION && ppp_ident_version(p, l->n)) for (pos = 8; pos < l->n; pos++) sb_putc(&b, (char)p[pos]);
    else if (p[0] == LCP_IDENTIFICATION && len >= 8) ppp_put(&b, "Text=%u octets", (unsigned)(len - 8));
    sb_end(&b);
    return kind;
}

/* ---- what came of it ---------------------------------------------------------- */

typedef enum { NEVER, ASKED, REFUSED, AGREED } state_t;
typedef struct {
    state_t state;
    const uint8_t *v, *first;   /* the value that was asked last or agreed, and the one asked first */
    size_t  n, first_n;
    int     whole;              /* 1: refused with a Protocol-Reject */
    int     ended;              /* 1: the other side ended the protocol instead of answering */
} found_t;

/* the bits of an option with four octets, for a mask */
static uint32_t bits(const uint8_t *v, size_t n) { return n == 4 ? be32(v) : 0; }

/* the value of an option in a packet's list, NULL if it is not there; mask:
 * only an option with one of these bits counts, 0 = any */
static const uint8_t *in_list(const ppplog_line_t *l, uint8_t type, uint32_t mask, size_t *n)
{
    const uint8_t *p = l->pkt;
    size_t pos;
    for (pos = 4; (size_t)l->n >= pos + 2 && p[pos + 1] >= 2 && p[pos + 1] <= l->n - pos; pos += p[pos + 1]) {
        *n = p[pos + 1] - 2u;
        if (p[pos] == type && (!mask || (bits(p + pos + 2, *n) & mask))) return p + pos + 2;
    }
    return NULL;
}

/* What came of an option that one side requested. An option that is left out
 * of the next request after a Nak was refused with that Nak. */
static found_t find(int port, uint32_t call, int by_client, uint16_t proto, uint8_t type, uint32_t mask)
{
    found_t f;
    ppplog_line_t l;
    size_t at = 0, n = 0;
    int nak = 0, closing = 0;   /* closing: the side that asks has ended the protocol, and the answer is an Ack */
    memset(&f, 0, sizeof f);
    while (ppplog_next(port, call, &at, &l)) {
        const int request = !!l.out != by_client;      /* else an answer to it */
        const uint8_t *v;
        if (l.n < 4) continue;
        if (l.proto == PPP_PROTO_LCP && l.pkt[0] == LCP_PROTOCOL_REJECT && l.n >= 6 && be16(l.pkt + 4) == proto && !request && f.state != NEVER) { f.state = REFUSED; f.whole = 1; }
        if (l.proto != proto) continue;
        if (l.pkt[0] == PPP_TERM_REQ || l.pkt[0] == PPP_TERM_ACK) {
            if (request) closing |= l.pkt[0] == PPP_TERM_REQ;
            else if (f.state == ASKED && proto != PPP_PROTO_LCP && (l.pkt[0] == PPP_TERM_REQ || !closing)) f.ended = 1;
            continue;
        }
        if (l.pkt[0] >= PPP_CONF_ACK && l.pkt[0] <= PPP_CONF_REJ && !request) f.ended = 0;
        v = in_list(&l, type, mask, &n);
        if (l.pkt[0] == PPP_CONF_REQ && request) {
            closing = 0;
            if (v) {
                f.state = ASKED; f.v = v; f.n = n; f.whole = 0;
                if (!f.first) { f.first = v; f.first_n = n; }
            }
            else if (f.state != REFUSED) f.state = nak ? REFUSED : NEVER;
            nak = 0;
        } else if (!request && l.pkt[0] == PPP_CONF_NAK) nak = f.state == ASKED && in_list(&l, type, 0, &n);
        else if (!request && v && l.pkt[0] == PPP_CONF_ACK) { f.state = AGREED; f.v = v; f.n = n; }
        else if (!request && v && l.pkt[0] == PPP_CONF_REJ) f.state = REFUSED;
    }
    if (f.state == ASKED && f.ended) f.state = REFUSED;
    return f;
}

/* An option's value as text, "yes" for one without. mask: the bits of
 * option 18 that count, 0 = all. */
static void put_value(sbuf_t *b, uint16_t proto, uint8_t type, uint8_t mask, const uint8_t *v, size_t n)
{
    static const uint8_t ack[] = { PPP_CONF_ACK };
    char text[64];
    const char *value;
    uint8_t w[4];
    ppplog_line_t l;
    sbuf_t s;

    /* the older form of VJ does not name the slots: 16 */
    if (proto == PPP_PROTO_IPCP && type == 2 && n == 2) { sb_puts(b, "16"); return; }
    if (proto == PPP_PROTO_LCP && type == 23 && n == 2) { ppp_put(b, "link number %u", be16(v)); return; }
    if (mask && n == 4) { memcpy(w, v, 4); w[3] &= mask; v = w; }
    memset(&l, 0, sizeof l);
    l.proto = proto;
    l.pkt = ack;
    sb_init(&s, text, sizeof text);
    put_option(&s, &l, type, v, n);
    sb_end(&s);
    value = strchr(text, '=');
    sb_puts(b, value ? value + 1 : "yes");
}

/* The rows of the result, in their order. */
enum { G_LINK, G_LOGIN, G_ADDRESS, G_COMPRESSION, G_OTHER };
enum { R_OPTION, R_UNKNOWN, R_SOFTWARE, R_LOGIN, R_PROTOCOL };
/* WAYS: each side's option is about the packets that it receives; VALUE: what
 * is agreed is always written out; SEEN: no row when nobody asked; PAIR: one row
 * with the next when both say the same */
enum { CLIENT = 1, SERVER = 2, WAYS = 4, VALUE = 8, SEEN = 16, PAIR = 32, BOTH = CLIENT | SERVER };
typedef struct { uint8_t group, kind, type, mask, flags; const char *label, *pair; } row_t;
static const uint16_t row_proto[] = { PPP_PROTO_LCP, PPP_PROTO_LCP, PPP_PROTO_IPCP, PPP_PROTO_CCP };
static const row_t rows[] = {
    { G_LINK, R_OPTION, 1, 0, BOTH | WAYS | VALUE, "MTU (MRU)", 0 }, { G_LINK, R_OPTION, 2, 0, BOTH | WAYS | VALUE, "ACCM", 0 },
    { G_LINK, R_OPTION, 5, 0, BOTH, "Magic", 0 }, { G_LINK, R_OPTION, 7, 0, BOTH | WAYS | PAIR, "PFC", "PFC, ACFC" },
    { G_LINK, R_OPTION, 8, 0, BOTH | WAYS, "ACFC", 0 }, { G_LINK, R_OPTION, 13, 0, BOTH, "Callback (CBCP)", 0 },
    { G_LINK, R_OPTION, 17, 0, BOTH | WAYS | VALUE, "Multilink (MRRU)", 0 }, { G_LINK, R_OPTION, 18, 0, BOTH | WAYS, "Short sequence", 0 },
    { G_LINK, R_OPTION, 23, 0, BOTH | SEEN, "Bandwidth (BAP)", 0 },
    { G_LINK, R_OPTION, 19, 0, BOTH, "Endpoint", 0 }, { G_LINK, R_OPTION, 4, 0, BOTH, "Link quality (LQR)", 0 },
    { G_LINK, R_UNKNOWN, 0, 0, BOTH | SEEN, 0, 0 }, { G_LINK, R_SOFTWARE, 0, 0, SEEN, "Client software", 0 },
    { G_LOGIN, R_LOGIN, 3, 0, 0, "Method", 0 }, { G_LOGIN, R_OPTION, 3, 0, CLIENT | SEEN, "Login of the server", 0 },
    { G_ADDRESS, R_OPTION, 3, 0, CLIENT, "Client IP", 0 }, { G_ADDRESS, R_OPTION, 3, 0, SERVER, "Server IP", 0 },
    { G_ADDRESS, R_OPTION, 129, 0, CLIENT, "DNS 1", 0 }, { G_ADDRESS, R_OPTION, 131, 0, CLIENT, "DNS 2", 0 },
    { G_ADDRESS, R_OPTION, 130, 0, CLIENT | PAIR, "WINS 1", "WINS 1, 2" }, { G_ADDRESS, R_OPTION, 132, 0, CLIENT, "WINS 2", 0 },
    { G_ADDRESS, R_OPTION, 2, 0, BOTH | WAYS, "VJ header compression", 0 }, { G_ADDRESS, R_UNKNOWN, 0, 0, BOTH | SEEN, 0, 0 },
    { G_COMPRESSION, R_OPTION, 18, OPT18_KEYS, BOTH | WAYS | VALUE, "MPPE", 0 }, { G_COMPRESSION, R_OPTION, 18, OPT18_MPPC, BOTH | WAYS, "MPPC", 0 },
    { G_COMPRESSION, R_OPTION, 26, 0, BOTH | WAYS, "Deflate", 0 }, { G_COMPRESSION, R_OPTION, 24, 0, BOTH | WAYS | SEEN, "Deflate draft", 0 },
    { G_COMPRESSION, R_OPTION, 21, 0, BOTH | WAYS, "BSD Compress", 0 }, { G_COMPRESSION, R_UNKNOWN, 0, 0, BOTH | WAYS | SEEN, 0, 0 },
    { G_OTHER, R_PROTOCOL, 0, 0, SEEN, 0, 0 } };
enum { ROWS = sizeof rows / sizeof rows[0] };

/* why the server refused what the client asked, NULL when the log cannot tell */
static const char *why(int port, uint32_t call, const row_t *r, const found_t *c)
{
    const uint16_t proto = row_proto[r->group];
    const uint8_t type = r->type;
    char pr[8];
    if (proto == PPP_PROTO_LCP) {
        if (type == 13) return find(port, call, 0, PPP_PROTO_LCP, 3, 0).first ? "callback is off" : "it needs a login";
        if ((type >= 17 && type <= 19) || type == 23) return "multilink is off";
        if (type == 7 || type == 8) return "turned off";
        return type == 1 || type == 2 || type == 5 ? NULL : "not supported";
    }
    if (proto == PPP_PROTO_IPCP) {
        if (type >= 129 && type <= 132) return "none set";
        if (type == 3) return "none to give";
        return type == 2 && c->n >= 2 && be16(c->v) == 0x002d ? "turned off" : "not supported";
    }
    if (r->mask == OPT18_KEYS) {
        const found_t a = find(port, call, 0, PPP_PROTO_LCP, 3, 0);
        return a.state != AGREED || a.n < 2 || strncmp(login_name(a.v, a.n, pr), "MS", 2) ? "it needs an MS-CHAP login" : NULL;
    }
    if (type != 18 && type != 24 && type != 26) return "not supported";
    if (type != 18 && (find(port, call, 1, proto, 18, OPT18_KEYS).state != NEVER || find(port, call, 0, proto, 18, OPT18_KEYS).state != NEVER)) return "not with encryption";
    if ((type != 18 && find(port, call, 1, proto, 18, OPT18_MPPC).state == AGREED) || (type != 24 && find(port, call, 1, proto, 24, 0).state == AGREED) ||
        (type != 26 && find(port, call, 1, proto, 26, 0).state == AGREED)) return "another one is used";
    return "turned off";
}

/* whether the client was allowed a further line: an Ack to its Call-Request or Callback-Request */
static int line_allowed(int port, uint32_t call)
{
    ppplog_line_t l;
    size_t at = 0;
    while (ppplog_next(port, call, &at, &l))
        if (l.out && l.proto == PPP_PROTO_BAP && l.n >= 5 && (l.pkt[0] == PPP_BAP_CALL + 1 || l.pkt[0] == PPP_BAP_CALLBACK + 1) && l.pkt[4] == PPP_BAP_ACK) return 1;
    return 0;
}

/* the row of one option, 0 when it is not to be shown */
static int option_row(int port, uint32_t call, const row_t *r, uint8_t type, int other, ppplog_option_t *o)
{
    const uint16_t proto = row_proto[r->group];
    const int mtu = proto == PPP_PROTO_LCP && type == 1, accm = proto == PPP_PROTO_LCP && type == 2;
    char *const asked[] = { o->server, o->client };
    char value[2][64];          /* agreed, as asked by the server and by the client */
    const char *reason;
    found_t f[2];
    row_t at = *r;
    sbuf_t b;
    int k, on, changed = 0, dropped;    /* dropped: asked for, then left out though not refused */

    at.type = type;
    for (k = 0; k < 2; k++) {
        memset(&f[k], 0, sizeof f[k]);
        if (r->flags & (k ? CLIENT : SERVER)) f[k] = find(port, call, k, proto, type, r->mask);
        if (f[k].first) {
            sb_init(&b, asked[k], sizeof o->client); put_value(&b, proto, type, r->mask, f[k].first, f[k].first_n); sb_end(&b);
        }
        sb_init(&b, value[k], sizeof value[k]);
        if (f[k].state == AGREED) put_value(&b, proto, type, r->mask, f[k].v, f[k].n);
        else if (mtu) sb_u64(&b, PPP_MAX_MRU);
        sb_end(&b);
        if (f[k].state != AGREED) continue;
        changed |= strcmp(value[k], asked[k]) != 0;
        if (accm && f[k].n == 4 && (!be32(f[k].v) || be32(f[k].v) == 0xffffffffu)) strcpy(value[k], be32(f[k].v) ? "all escaped" : "none escaped");
    }
    dropped = (f[0].state == NEVER && f[0].first) || (f[1].state == NEVER && f[1].first);
    if (f[0].state == NEVER && f[1].state == NEVER && !dropped && (r->flags & SEEN)) return 0;
    o->callback = proto == PPP_PROTO_LCP && type == 13;
    on = f[0].state == AGREED || f[1].state == AGREED;
    o->result = on ? changed ? PPPLOG_CHANGED : PPPLOG_GRANTED : f[0].state == REFUSED || f[1].state == REFUSED ? PPPLOG_REFUSED :
                f[0].state == ASKED || f[1].state == ASKED ? PPPLOG_NO_ANSWER : dropped ? PPPLOG_NOT_USED : PPPLOG_NOT_ASKED;
    sb_init(&b, o->note, sizeof o->note);
    if (on) {
        const int both = mtu || (f[0].state == AGREED && f[1].state == AGREED), one = f[1].state == AGREED;
        const int show = changed || (r->flags & VALUE);
        if (proto == PPP_PROTO_LCP && type == 17) sb_puts(&b, "packets up to ");
        if (both && !strcmp(value[0], value[1])) sb_puts(&b, show ? value[0] : r->flags & WAYS ? "both ways" : "");
        else if (both && (r->flags & WAYS)) ppp_put(&b, "%s to client, %s from client", value[1], value[0]);
        else if (!both) {
            if (show) sb_puts(&b, value[one]);
            if (r->flags & WAYS) ppp_put(&b, "%s%s client only", show ? " " : "", one ? "to" : "from");
        }
    }
    for (k = 1; k >= 0; k--) {
        if (f[k].state != REFUSED) continue;
        reason = f[k].ended ? proto == PPP_PROTO_CCP ? "ended CCP" : "ended IPCP" : k ? why(port, call, &at, &f[k]) : f[k].whole ? "CCP not supported" : NULL;
        if (b.len) sb_puts(&b, "; ");
        if (on) ppp_put(&b, "%s client refused ", k ? "to" : "from");
        ppp_put(&b, k ? "by server%s%s" : "by client%s%s", reason ? ": " : "", reason ? reason : "");
    }
    if (on && proto == PPP_PROTO_LCP && type == 23 && other && line_allowed(port, call)) ppp_put(&b, "%sline %u added", b.len ? "; " : "", (unsigned)other);
    if (o->result == PPPLOG_NOT_USED && proto == PPP_PROTO_LCP && (type == 18 || type == 19) &&
        find(port, call, !f[0].first, PPP_PROTO_LCP, 17, 0).state != AGREED) sb_puts(&b, "no multilink");
    if (mtu && !on) sb_puts(&b, b.len ? "; 1500 by default" : "1500 by default");
    sb_end(&b);
    return 1;
}

static void add_method(sbuf_t *b, const uint8_t *v, size_t n, uint32_t *seen, int *count)
{
    const uint32_t id = n >= 2 ? (uint32_t)be16(v) << 8 | (be16(v) == PPP_PROTO_CHAP && n > 2 ? v[2] : 0u) : 0u;
    char pr[8];
    int i;
    for (i = 0; i < *count; i++) if (seen[i] == id) return;
    if (!id || *count == 5) return;
    if (*count) sb_puts(b, ", ");
    seen[(*count)++] = id;
    sb_puts(b, login_name(v, n, pr));
}

static int login_row(int port, uint32_t call, const char *user, ppplog_option_t *o)
{
    const found_t f = find(port, call, 0, PPP_PROTO_LCP, 3, 0);
    uint32_t seen[2][5];
    int count[2] = { 0, 0 }, end = 0;           /* end: 1 accepted, 2 refused */
    ppplog_line_t l;
    size_t at = 0, n;
    sbuf_t s, c, b;
    char pr[8];

    sb_init(&s, o->server, sizeof o->server);
    sb_init(&c, o->client, sizeof o->client);
    while (ppplog_next(port, call, &at, &l)) {
        const int chap = l.proto == PPP_PROTO_CHAP;
        const uint8_t *v;
        if (l.n < 4) continue;
        if (l.proto == PPP_PROTO_LCP && l.pkt[0] == (l.out ? PPP_CONF_REQ : PPP_CONF_NAK) && (v = in_list(&l, 3, 0, &n)) != NULL)
            add_method(l.out ? &s : &c, v, n, seen[!l.out], &count[!l.out]);
        if (l.out && (chap || l.proto == PPP_PROTO_PAP)) {
            if (l.pkt[0] == 2 + chap) end = 1;
            else if (l.pkt[0] == 3 + chap) end = 2;
        }
    }
    sb_end(&s); sb_end(&c);
    sb_init(&b, o->note, sizeof o->note);
    if (f.state != AGREED || f.n < 2) {
        o->result = f.state == NEVER ? PPPLOG_NOT_ASKED : f.state == REFUSED ? PPPLOG_REFUSED : PPPLOG_NO_ANSWER;
        if (f.state == REFUSED) sb_puts(&b, "by client");
    } else {
        o->result = end == 2 ? PPPLOG_REFUSED : !end ? PPPLOG_NO_ANSWER : count[0] > 1 ? PPPLOG_CHANGED : PPPLOG_GRANTED;
        if (count[0] > 1) ppp_put(&b, "%s, ", login_name(f.v, f.n, pr));
        if (end == 1 && *user) ppp_put(&b, "user %s accepted", user);
        else sb_puts(&b, end == 2 ? "by server: name or password" : end ? "accepted" : "login not finished");
    }
    sb_end(&b);
    return 1;
}

/* the version that the client gave of itself */
static int software_row(int port, uint32_t call, ppplog_option_t *o)
{
    ppplog_line_t l;
    size_t at = 0;
    while (ppplog_next(port, call, &at, &l)) {
        if (l.out || l.proto != PPP_PROTO_LCP || !ppp_ident_version(l.pkt, l.n) || l.n - 8u >= sizeof o->client) continue;
        memcpy(o->client, l.pkt + 8, l.n - 8u);
        o->client[l.n - 8] = 0;
        o->result = PPPLOG_INFO;
        return 1;
    }
    return 0;
}

/* the first option type from *type on that this program does not know and a request of the group's protocol has */
static int unknown_option(int port, uint32_t call, uint16_t proto, unsigned *type)
{
    unsigned best = 256;
    ppplog_line_t l;
    size_t at = 0, pos;
    while (ppplog_next(port, call, &at, &l)) {
        if (l.proto != proto || l.n < 4 || l.pkt[0] != PPP_CONF_REQ) continue;
        for (pos = 4; (size_t)l.n >= pos + 2 && l.pkt[pos + 1] >= 2 && l.pkt[pos + 1] <= l.n - pos; pos += l.pkt[pos + 1])
            if (l.pkt[pos] >= *type && l.pkt[pos] < best && !option_of(proto, l.pkt[pos])) best = l.pkt[pos];
    }
    *type = best;
    return best < 256;
}

/* the first protocol from *proto on that has no rows of its own: network
 * protocols that were asked for, and all that got a Protocol-Reject */
static int protocol_row(int port, uint32_t call, unsigned *proto, ppplog_option_t *o)
{
    unsigned best = 0x10000, no = 0;            /* no: bit 0 refused by the client, bit 1 by the server */
    int out = 0, in = 0;
    ppplog_line_t l;
    size_t at = 0;
    char pr[8];
    sbuf_t b;
    while (ppplog_next(port, call, &at, &l)) {
        const unsigned q = ppplog_about(&l);
        const int reject = q != l.proto;
        if (q < *proto || q > best || q == PPP_PROTO_LCP || q == PPP_PROTO_IPCP || q == PPP_PROTO_CCP || q == PPP_PROTO_CBCP || (q >= 0xc000 && !reject)) continue;
        if (q < best) { best = q; no = 0; out = in = 0; }
        if (reject) no |= 1u << !!l.out;
        if (!!l.out == reject) in = 1; else out = 1;       /* a reject names what the other side asked */
    }
    *proto = best;
    if (best > 0xffff) return 0;
    sb_init(&b, o->label, sizeof o->label);
    sb_puts(&b, best == 0x8057 ? "IPv6 (IPv6CP)" : "Protocol ");
    if (best != 0x8057) sb_puts(&b, ppp_proto_name((uint16_t)best, pr));
    sb_end(&b);
    if (in) strcpy(o->client, "yes");
    if (out) strcpy(o->server, "yes");
    o->result = no ? PPPLOG_REFUSED : PPPLOG_NO_ANSWER;
    if (no) strcpy(o->note, no & 2 ? "by server: not supported" : "by client: not supported");
    return 1;
}

/* the row that *at stands for, 0 when it is not to be shown; *at then stands for the next */
static int make_row(int port, uint32_t call, unsigned *at, const char *user, int other, ppplog_option_t *o)
{
    const row_t *r = &rows[*at >> 16];
    unsigned sub = *at & 0xffffu;
    int have;
    sbuf_t b;

    memset(o, 0, sizeof *o);
    o->group = r->group;
    if (r->label) strcpy(o->label, r->label);
    *at = ((*at >> 16) + 1u) << 16;
    switch (r->kind) {
    case R_OPTION: return option_row(port, call, r, r->type, other, o);
    case R_LOGIN: return login_row(port, call, user, o);
    case R_SOFTWARE: return software_row(port, call, o);
    case R_PROTOCOL: have = protocol_row(port, call, &sub, o); break;
    default:
        have = unknown_option(port, call, row_proto[r->group], &sub) && option_row(port, call, r, (uint8_t)sub, other, o);
        sb_init(&b, o->label, sizeof o->label); ppp_put(&b, "Option %u", sub); sb_end(&b);
        break;
    }
    if (have && sub < 0xffff) *at = (unsigned)(r - rows) << 16 | (sub + 1u);
    return have;
}

int ppplog_option(int port, uint32_t call, unsigned *at, const char *user, int other, ppplog_option_t *o)
{
    while (*at >> 16 < ROWS) {
        const row_t *r = &rows[*at >> 16];
        ppplog_option_t two;
        unsigned next;
        if (!make_row(port, call, at, user, other, o)) continue;
        next = *at;
        if ((r->flags & PAIR) && make_row(port, call, &next, user, other, &two) && o->result == two.result &&
            !strcmp(o->client, two.client) && !strcmp(o->server, two.server) && !strcmp(o->note, two.note)) {
            strcpy(o->label, r->pair);
            *at = next;
        }
        return 1;
    }
    return 0;
}

int ppplog_mtu(int port, uint32_t call, int by_client)
{
    const state_t s = find(port, call, by_client, PPP_PROTO_LCP, 1, 0).state;
    return s == AGREED ? 0 : s == NEVER ? 1 : 2;
}
