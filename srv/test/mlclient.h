/* A computer with two modems that joins both lines with multilink (RFC 1990),
 * for the tests: it logs in with PAP and takes the address it is given. The
 * test includes this once, gives each modem its samples (client_sample) and
 * says what becomes of an IP packet that has arrived (arrived). */
#ifndef MLCLIENT_H
#define MLCLIENT_H
#include <math.h>
#include <string.h>
#include "test.h"
#include "ppp.h"
#include "ppp_hdlc.h"
#include "v90modem.h"

#define FS 8000
#define MS(ms) ((long)(ms) * 8)
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void arrived(const uint8_t *p, size_t n);

/* what stands on a port */
typedef struct {
    int off;                    /* the loop is closed */
    int16_t say, hear;
    v90m_t *m; v90m_async_t *a;
} phone_t;
static phone_t P[2];

static int  get_(void *u) { return v90m_async_getbit(u); }
static void put_(void *u, int b) { v90m_async_putbit(u, b); }

static void modem(phone_t *p, int role, unsigned mods)
{
    v90m_cfg c; int err;
    p->a = v90m_async_create(&err);
    v90m_cfg_default(&c);
    c.role = role; c.modulations = mods; c.getbit = get_; c.putbit = put_; c.user = p->a;
    p->m = v90m_create(&c, &err);
    CHECK(p->m && p->a);
}

static struct {
    const char *digits; int at;     /* being dialled, its samples so far */
    ppp_hdlc_rx_t rx;
    int asked, acked, login, network, ended, frags;     /* seen on this line */
    uint32_t ip;
    uint8_t out[8192]; size_t n;    /* what waits for the modem */
    int disc_seen;                  /* the server's last LCP request had option 23 */
} L[2];
/* back: asks for a callback at this number; pap: it takes no other login */
static struct { const char *user, *back; uint8_t disc; int multilink; unsigned mru, mrru; int bap, pap; } K;
/* bandwidth allocation, with K.bap: BACP is open; the last BAP packet that came
 * and how many; the server's Call-Status-Indications are answered */
static struct { int open, n, status; uint8_t p[60]; } B;
#define KEEP 1024
static struct { int have; uint8_t flags; size_t n; uint8_t d[1600]; } keep[KEEP];
static uint32_t c_next, c_seq;

static void put(int i, uint16_t proto, const uint8_t *p, size_t n)
{
    uint8_t h[4] = { 0xff, 3, (uint8_t)(proto >> 8), (uint8_t)proto };
    n = ppp_hdlc_encode(L[i].out + L[i].n, sizeof L[i].out - L[i].n, h, 4, p, n, 0xffffffffu, 1);
    CHECK(n > 0);
    L[i].n += n;
}
static void put_cp(int i, uint16_t proto, uint8_t code, uint8_t id, const uint8_t *d, size_t n)
{
    uint8_t p[300] = { code, id, 0, (uint8_t)(n + 4) };
    if (n) memcpy(p + 4, d, n);
    put(i, proto, p, n + 4);
}

static void whole(void)
{
    static uint8_t t[3200];
    while (keep[c_next % KEEP].have) {
        uint32_t s = c_next; size_t n = 0;
        CHECK(keep[s % KEEP].flags & 0x80);
        for (;; s++) {
            if (!keep[s % KEEP].have || n > 1600) return;
            memcpy(t + n, keep[s % KEEP].d, keep[s % KEEP].n); n += keep[s % KEEP].n;
            if (keep[s % KEEP].flags & 0x40) break;
        }
        for (; c_next != s + 1; c_next++) keep[c_next % KEEP].have = 0;
        arrived(t + 1 + !t[0], n - 1 - !t[0]);
    }
}

static void log_in(int i)
{
    uint8_t o[40]; size_t u = strlen(K.user);
    o[0] = (uint8_t)u; memcpy(o + 1, K.user, u); o[1 + u] = 2; memcpy(o + 2 + u, "pw", 2);
    put_cp(i, PPP_PROTO_PAP, 1, 1, o, u + 4);
}

static void frame(int i)
{
    static const uint8_t none[4];
    uint16_t proto; size_t off, n; const uint8_t *d; uint8_t o[60];
    if (ppp_hdlc_parse(L[i].rx.buf, L[i].rx.len, 1, 1, &proto, &off) != 0) return;
    d = L[i].rx.buf + off; n = L[i].rx.len - off;
    if (proto == PPP_PROTO_MP && n > 4) {
        uint32_t s = ((uint32_t)d[1] << 16 | (uint32_t)d[2] << 8 | d[3]) % KEEP;
        CHECK(!keep[s].have); L[i].frags++;
        keep[s].have = 1; keep[s].flags = d[0]; keep[s].n = n - 4; memcpy(keep[s].d, d + 4, n - 4);
        whole();
        return;
    }
    if (proto == PPP_PROTO_IP) { arrived(d, n); return; }
    n = (size_t)(d[2] << 8 | d[3]);
    if (proto == PPP_PROTO_BACP) {
        if (d[0] == PPP_CONF_REQ) put_cp(i, proto, PPP_CONF_ACK, d[1], d + 4, n - 4);
        else if (d[0] == PPP_CONF_ACK) B.open = 1;
    } else if (proto == PPP_PROTO_BAP) {
        B.n++; memcpy(B.p, d, n < sizeof B.p ? n : sizeof B.p);
        if (d[0] == PPP_BAP_CALL_STATUS) { B.status = d[6]; put_cp(i, proto, PPP_BAP_CALL_STATUS + 1, d[1], none, 1); }
    } else if (proto == PPP_PROTO_LCP && d[0] == PPP_CONF_REQ) {
        size_t at = 4;
        if (K.pap) {
            while (at + 4 <= n && d[at] != 3 && d[at + 1] >= 2) at += d[at + 1];
            if (at + 4 <= n && d[at + 2] != 0xc0) { put_cp(i, proto, PPP_CONF_NAK, d[1], (const uint8_t *)"\x03\x04\xc0\x23", 4); return; }
            at = 4;
        }
        put_cp(i, proto, PPP_CONF_ACK, d[1], d + 4, n - 4);
        while (at + 2 <= n && d[at] != 23 && d[at + 1] >= 2) at += d[at + 1];
        L[i].disc_seen = at + 4 <= n;
        if (K.bap && L[i].acked && L[i].disc_seen) log_in(i);
        if (!L[i].asked++) {
            size_t k = 6;
            memcpy(o, "\x05\x06\x01\x02\x03", 5); o[5] = (uint8_t)i;
            if (K.mru) { o[k++] = 1; o[k++] = 4; o[k++] = (uint8_t)(K.mru >> 8); o[k++] = (uint8_t)K.mru; }
            if (K.multilink) {
                o[k++] = 17; o[k++] = 4; o[k++] = (uint8_t)(K.mrru >> 8); o[k++] = (uint8_t)K.mrru;
                memcpy(o + k, "\x13\x09\x03\x02\0\0\0\0", 8); o[k + 8] = K.disc; k += 9;
            }
            if (K.bap) { o[k++] = 23; o[k++] = 4; o[k++] = 0; o[k++] = (uint8_t)(i + 7); }
            if (K.back) { const size_t m = strlen(K.back); o[k++] = 13; o[k++] = (uint8_t)(3 + m); o[k++] = PPP_CB_E164; memcpy(o + k, K.back, m); k += m; }
            put_cp(i, proto, PPP_CONF_REQ, 1, o, k);
        }
    } else if (proto == PPP_PROTO_LCP && d[0] == PPP_CONF_ACK) {
        L[i].acked = 1;
        if (!K.bap || L[i].disc_seen) log_in(i);
    } else if (proto == PPP_PROTO_LCP && d[0] == PPP_TERM_REQ) {
        put_cp(i, proto, PPP_TERM_ACK, d[1], NULL, 0); L[i].ended = 1;
    } else if (proto == PPP_PROTO_LCP && d[0] == 9) {
        put_cp(i, proto, 10, d[1], none, 4);
    } else if (proto == PPP_PROTO_PAP) {
        L[i].login = d[0];
    } else if (proto == PPP_PROTO_IPCP && d[0] == PPP_CONF_REQ) {
        put_cp(i, proto, PPP_CONF_ACK, d[1], d + 4, n - 4);
        if (L[i].network++) return;
        put_cp(i, proto, PPP_CONF_REQ, 1, (const uint8_t *)"\x03\x06\0\0\0\0", 6);
        if (K.bap) put_cp(i, PPP_PROTO_BACP, PPP_CONF_REQ, 1, (const uint8_t *)"\x01\x06\0\0\0\x05", 6);
    } else if (proto == PPP_PROTO_IPCP && d[0] == PPP_CONF_NAK) {
        L[i].ip = (uint32_t)d[6] << 24 | (uint32_t)d[7] << 16 | (uint32_t)d[8] << 8 | d[9];
        put_cp(i, proto, PPP_CONF_REQ, 2, d + 4, n - 4);
    }
}

/* the tone pair of the digit being dialled, 80 ms, then 80 ms of silence */
static int16_t digit(int p)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double row[4] = { 697, 770, 852, 941 }, col[4] = { 1209, 1336, 1477, 1633 };
    int t = L[p].at++, at;
    if (!L[p].digits || t < MS(500)) return 0;
    t -= MS(500); at = t / MS(160);
    if (at >= (int)strlen(L[p].digits)) { L[p].digits = NULL; return 0; }
    if (t % MS(160) >= MS(80)) return 0;
    at = (int)(strchr(keys, L[p].digits[at]) - keys);
    return (int16_t)(2500 * sin(2 * M_PI * row[at / 4] * t / FS) + 2500 * sin(2 * M_PI * col[at % 4] * t / FS));
}

/* the next sample that line p says, after the one it has heard */
static void client_sample(int p)
{
    phone_t *h = &P[p];
    if (h->m && h->off && !L[p].digits) v90m_process_linear(h->m, &h->hear, &h->say, 1);
    else h->say = digit(p);
}
/* once a block: what the modem has received and what waits for it */
static void client_block(int p)
{
    uint8_t b[256]; size_t n, i;
    phone_t *h = &P[p];
    v90m_state st;
    if (!h->m) return;
    v90m_get_state(h->m, &st);
    if (st.connected) while ((n = v90m_async_read(h->a, b, sizeof b)) > 0)
        for (i = 0; i < n; i++) if (ppp_hdlc_rx_byte(&L[p].rx, b[i])) frame(p);
    n = L[p].n ? v90m_async_write(h->a, L[p].out, L[p].n) : 0;
    memmove(L[p].out, L[p].out + n, L[p].n -= n);
}

static void client_reset(void)
{
    int i;
    for (i = 0; i < 2; i++) if (P[i].m) { v90m_destroy(P[i].m); v90m_async_destroy(P[i].a); }
    memset(P, 0, sizeof P); memset(L, 0, sizeof L); memset(keep, 0, sizeof keep);
    c_next = c_seq = 0;
    K.user = "alice"; K.back = NULL; K.disc = 1; K.multilink = 1; K.mru = 0; K.mrru = 1500; K.bap = K.pap = 0; memset(&B, 0, sizeof B);
}
/* the modem on line p, a new one */
static void client_modem(int p, int role, unsigned mods)
{
    if (P[p].m) { v90m_destroy(P[p].m); v90m_async_destroy(P[p].a); }
    memset(&P[p], 0, sizeof P[p]); memset(&L[p], 0, sizeof L[p]);
    ppp_hdlc_rx_init(&L[p].rx, PPP_HDLC_BUF);
    modem(&P[p], role, mods);
    P[p].off = 1;
}
/* line p goes off hook and dials */
static void client_dial(int p, unsigned mods, const char *number)
{
    client_modem(p, V90M_ROLE_ORIGINATE, mods);
    L[p].digits = number;
}
/* an IP packet to the server, in as many pieces as there are lines up;
 * lost: the line loses the last one */
static void client_send(const uint8_t *ip, size_t n, int lost)
{
    static uint8_t w[1700];
    int up = P[0].off + P[1].off, i; size_t at = 0;
    w[4] = 0x21; memcpy(w + 5, ip, n);
    for (i = 0; i < 2; i++) if (P[i].off) {
        uint8_t f[1700]; size_t m = up == 2 && !at ? (n + 1) / 2 : n + 1 - at;
        f[0] = (uint8_t)((at ? 0 : 0x80) | (at + m == n + 1 ? 0x40 : 0)); f[1] = 0; f[2] = (uint8_t)(c_seq >> 8); f[3] = (uint8_t)c_seq;
        memcpy(f + 4, w + 4 + at, m); if (!lost || at + m != n + 1) put(i, PPP_PROTO_MP, f, m + 4);
        c_seq++; at += m;
    }
}

#endif
