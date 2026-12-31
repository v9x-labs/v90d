/* Multilink (RFC 1990), session level: two server links are driven by one
 * scripted client. It cuts its packets as a test says and is strict with
 * what it receives. The lines carry a number of octets each millisecond. */
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "ppp.h"
#include "gen.h"
#include "far_mppx.h"

#define OUR_IP  PPP_IP4(10, 0, 0, 1)
#define P_LCP   PPP_PROTO_LCP
#define B 0x80u
#define E 0x40u

static ppp_t S[2];
/* inject: what CCP agrees. 1: MPPE, 2: MPPC inside MPPE, 3: Deflate, 4: MPPC alone */
static int up_[2], max_links, inject, took;
static uint8_t key_s[16], key_r[16];

/* ---- the client ---- */
typedef struct {
    unsigned mrru;              /* 0: no multilink */
    int      shortseq;          /* it asks for 12-bit numbers */
    int      naks_short;        /* it wants to send them */
    uint8_t  disc[21]; size_t disc_n;
    const char *user;
    unsigned mru;
    int      bap;               /* it sends option 23 */
} peer_t;
static peer_t peer = { 1500, 0, 0, { 3, 2, 0, 0, 0, 0, 1 }, 7, "alice", 0, 0 };
static int naks_mrru;           /* it takes no more than 1500 as our MRRU */

typedef struct { uint16_t proto; size_t n; uint8_t d[1700]; } frame_t;
#define MAXF 24
static frame_t out[MAXF];       /* what a link has sent, without its fragments */
static int n_out;
static ppp_hdlc_rx_t dec[2];
static int rx_short[2], tx_short[2];
static uint32_t rx_any[2], rx_last[2];      /* fragments seen on the link, the last number */
static uint32_t rx_octets[2];
static uint32_t c_seq;          /* the client's next number */

/* fragments kept by number until their packet is whole */
#define KEEP 4096
static struct { uint8_t have, flags; uint16_t n; uint8_t d[1700]; } keep[KEEP];
static uint32_t c_next;
static int c_bad, c_ip, c_ip_bad, c_last_id, c_most;     /* c_most: the longest IP packet */
static far_t f_tx, f_rx;
static int crypt;               /* inject, once CCP is up */
static ppp_deflate_enc_t z_tx;
static ppp_deflate_dec_t z_rx;
static uint8_t z_win[PPP_DEFLATE_WSIZE];
static unsigned z_tx_seq, z_rx_seq;

/* packet k: 24 octets and more, all made from k; two in three shrink when
 * the test compresses */
static size_t mkp(uint32_t k, uint8_t *p)
{
    gen_t g = { k * 2654435761u + 1 };
    size_t n = 24 + gen_u32(&g) % 1473, i;

    if (k % 5 == 0) n = 1496;
    if (k % 5 == 1) n = 24 + k % 40;
    for (i = 0; i < n; i++) p[i] = (uint8_t)(gen_u32(&g) >> 9 & (inject >= 2 && k % 3 ? 3 : 255));
    p[0] = 0x45; p[9] = 17;
    p[4] = (uint8_t)(k >> 24); p[5] = (uint8_t)(k >> 16); p[6] = (uint8_t)(k >> 8); p[7] = (uint8_t)k;
    return n;
}
/* packet k with n octets instead, for as long as stamp is 1; 2: with octets that do not shrink */
static int stamp;
static size_t stamped(uint32_t k, uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) p[i] = (uint8_t)(k * 31 + i);
    p[0] = 0x45; p[4] = (uint8_t)(k >> 24); p[5] = (uint8_t)(k >> 16); p[6] = (uint8_t)(k >> 8); p[7] = (uint8_t)k; p[9] = 17;
    return n;
}
static int right(const uint8_t *p, size_t n, int *id)
{
    static uint8_t want[1700];
    *id = (int)((unsigned)p[4] << 24 | (unsigned)p[5] << 16 | (unsigned)p[6] << 8 | p[7]);
    if (stamp == 2) {                   /* the rest is made from k as well, by the sender of the packet */
        gen_t g = { (uint32_t)*id };
        size_t i;
        for (i = 10; i < n; i++) if (p[i] != (uint8_t)(gen_u32(&g) >> 9)) return 0;
        return n >= 24;
    }
    if (stamp) return n >= 24 && n <= sizeof want && stamped((uint32_t)*id, want, n) == n && memcmp(want, p, n) == 0;
    return n >= 24 && mkp((uint32_t)*id, want) == n && memcmp(want, p, n) == 0;
}

static void c_packet(const uint8_t *d, size_t n)
{
    static uint8_t t[4000];
    uint16_t proto;
    size_t off;
    int id;

    if (ppp_hdlc_parse(d, n, 1, 1, &proto, &off) != 0) { c_bad++; return; }
    CHECK(d[0] != 0xff);                        /* no Address and Control inside */
    d += off; n -= off;
    if (proto == PPP_PROTO_COMP && crypt == 3) {
        int r = n > 2 && ((unsigned)d[0] << 8 | d[1]) == z_rx_seq++ ? ppp_deflate_decompress(&z_rx, d + 2, n - 2, t, sizeof t) : -1;
        if (r < 1 || t[0] != 0x21) { c_bad++; return; }
        d = t + 1; n = (size_t)r - 1; proto = PPP_PROTO_IP;
    } else if (crypt == 3) {
        static const uint8_t ip = 0x21;
        ppp_deflate_dec_add(&z_rx, &ip, 1, d, n);
        z_rx_seq++;
    } else if (proto == PPP_PROTO_COMP && crypt == 4) {
        const unsigned h = n > 2 ? (unsigned)d[0] << 8 | d[1] : 0;
        int r = (int)n - 2;
        if ((h & 0xfff) != (z_rx_seq++ & 0xfff)) { c_bad++; return; }
        if (h & 0xc000) f_rx.hp = 0;
        if (h & 0x2000) r = far_unpack(&f_rx, d + 2, n - 2, t); else memcpy(t, d + 2, n - 2);
        if (r < 2 || t[1] != 0x21) { c_bad++; return; }
        d = t + 2; n = (size_t)r - 2; proto = PPP_PROTO_IP;
    } else if (proto == PPP_PROTO_COMP && crypt) {
        int r = far_recv(&f_rx, d, n, t);
        if (r < 2 || t[1] != 0x21) { c_bad++; return; }
        d = t + 2; n = (size_t)r - 2; proto = PPP_PROTO_IP;
    }
    CHECK_EQ_I(proto, PPP_PROTO_IP);
    if (n > (size_t)c_most) c_most = (int)n;
    if (!right(d, n, &id) || id <= c_last_id) c_ip_bad++;
    c_last_id = id;
    c_ip++;
}

static void c_whole(void)
{
    static uint8_t t[3200];

    while (keep[c_next % KEEP].have) {
        uint32_t s = c_next;
        size_t n = 0;
        int got = 0;

        CHECK(keep[s % KEEP].flags & B);
        for (; keep[s % KEEP].have; s++) {
            memcpy(t + n, keep[s % KEEP].d, keep[s % KEEP].n);
            n += keep[s % KEEP].n;
            if (keep[s % KEEP].flags & E) { got = 1; break; }
            if (n > (peer.mrru > 1500 ? peer.mrru : 1500) + 1) { c_bad++; return; }
        }
        if (!got) return;
        for (; c_next != s + 1; c_next++) keep[c_next % KEEP].have = 0;
        c_packet(t, n);
    }
}

static void c_fragment(int i, const uint8_t *d, size_t n)
{
    uint32_t seq, mask = rx_short[i] ? 0xfff : 0xffffff;
    size_t h = rx_short[i] ? 2 : 4;

    if (n <= h) { c_bad++; return; }            /* never an empty one */
    seq = rx_short[i] ? (unsigned)(d[0] & 15) << 8 | d[1] : (uint32_t)d[1] << 16 | (unsigned)d[2] << 8 | d[3];
    CHECK((d[0] & (rx_short[i] ? 0x30 : 0x3f)) == 0);
    if (rx_any[i]++) CHECK(((seq - rx_last[i]) & mask) - 1 < mask / 2);
    rx_last[i] = seq;
    CHECK(n <= S[i].peer_mru);
    /* the whole number, near the one due */
    seq = c_next + ((seq - c_next) & mask);
    CHECK(!keep[seq % KEEP].have);
    keep[seq % KEEP].have = 1;
    keep[seq % KEEP].flags = d[0] & (B | E);
    keep[seq % KEEP].n = (uint16_t)(n - h);
    memcpy(keep[seq % KEEP].d, d + h, n - h);
    c_whole();
}

static void pull(int i, size_t max)
{
    static uint8_t w[PPP_TX_BUF];
    size_t n = ppp_output_bytes(&S[i], w, max < sizeof w ? max : sizeof w), k, off;

    rx_octets[i] += (uint32_t)n;
    for (k = 0; k < n; k++) {
        frame_t f;
        if (!ppp_hdlc_rx_byte(&dec[i], w[k]) || ppp_hdlc_parse(dec[i].buf, dec[i].len, 1, 1, &f.proto, &off) != 0)
            continue;
        f.n = dec[i].len - off;
        memcpy(f.d, dec[i].buf + off, f.n);
        if (f.proto == PPP_PROTO_MP) c_fragment(i, f.d, f.n);
        else if (f.proto < 0x4000) { size_t l = f.n; memmove(f.d + 2, f.d, l); f.d[0] = (uint8_t)(f.proto >> 8); f.d[1] = (uint8_t)f.proto; c_packet(f.d, l + 2); }
        else if (n_out < MAXF) out[n_out++] = f;
    }
}

static frame_t *find(uint16_t proto, uint8_t code)
{
    int i;
    for (i = 0; i < n_out; i++)
        if (out[i].proto == proto && (!code || out[i].d[0] == code)) return &out[i];
    return NULL;
}

static void push(int i, uint16_t proto, const uint8_t *d, size_t n)
{
    static uint8_t w[3400];
    uint8_t h[4] = { 0xff, 0x03, (uint8_t)(proto >> 8), (uint8_t)proto };
    ppp_input_bytes(&S[i], w, ppp_hdlc_encode(w, sizeof w, h, 4, d, n, 0xffffffffu, 1));
}
static void push_cp(int i, uint16_t proto, uint8_t code, uint8_t id, const uint8_t *d, size_t n)
{
    uint8_t p[300] = { code, id, (uint8_t)((n + 4) >> 8), (uint8_t)(n + 4) };
    if (n) memcpy(p + 4, d, n);
    push(i, proto, p, n + 4);
}

/* one fragment from the client */
static void frag(int i, uint32_t seq, unsigned flags, const uint8_t *d, size_t n)
{
    uint8_t f[1700];
    size_t h = tx_short[i] ? 2 : 4;

    if (tx_short[i]) { f[0] = (uint8_t)(flags | (seq >> 8 & 15)); f[1] = (uint8_t)seq; }
    else { f[0] = (uint8_t)flags; f[1] = (uint8_t)(seq >> 16); f[2] = (uint8_t)(seq >> 8); f[3] = (uint8_t)seq; }
    if (n) memcpy(f + h, d, n);
    push(i, PPP_PROTO_MP, f, n + h);
}

/* ---- the server's side ---- */
static int s_ip, s_bad, s_last;
static void on_ip(void *ctx, const uint8_t *p, size_t n)
{
    int id;
    (void)ctx;
    if (!right(p, n, &id) || id <= s_last) s_bad++;
    s_last = id;
    s_ip++;
}
static ppp_t *other(void *ctx, unsigned *max)
{
    int i = ctx == &S[1];
    *max = (unsigned)max_links;
    return up_[!i] ? &S[!i] : NULL;
}
static void on_over(void *ctx, void *from) { CHECK(ctx != from); took++; }

static ppp_status_t st;
static ppp_status_t *status(int i) { ppp_get_status(&S[i], &st); return &st; }
static void tick(uint32_t ms)
{
    int i;
    for (i = 0; i < 2; i++) if (up_[i]) ppp_tick(&S[i], ms);
}

/* the memory for fragments: how many are out, and whether there is any */
static int mem_out, mem_none;
static void *mem_get(size_t n) { void *m = mem_none ? NULL : malloc(n); mem_out += m != NULL; if (m) memset(m, 0xa5, n); return m; }
static void mem_put(void *m) { CHECK(m != NULL); mem_out--; free(m); }

static const ppp_user_t users[] = { { "alice", "pw" }, { "bob", "pw" } };
static ppp_config_t cfg;
static void defaults(void)
{
    static const uint8_t mac[7] = { 3, 2, 0, 0, 0, 0, 9 };
    ppp_config_default(&cfg);
    cfg.auth = PPP_AUTH_PAP;
    cfg.users = users; cfg.n_users = 2;
    cfg.our_ip = OUR_IP; cfg.seed = 7;
    cfg.ip_rx = on_ip;
    cfg.comp = 0;
    cfg.multilink = 1;
    cfg.disc_n = 7; memcpy(cfg.disc, mac, 7);
    cfg.other_link = other;
    cfg.took_over = on_over;
    cfg.mp_get = mem_get; cfg.mp_put = mem_put; mem_none = 0;
    max_links = 2; inject = crypt = naks_mrru = 0;
    peer = (peer_t){ 1500, 0, 0, { 3, 2, 0, 0, 0, 0, 1 }, 7, "alice", 0, 0 };
}

/* the carrier and LCP of link i, up to the login */
static void lcp(int i)
{
    uint8_t o[64] = { 5, 6, 1, 2, 3, (uint8_t)(4 + i), 7, 2, 8, 2 };
    size_t n = 10;
    frame_t *f;

    cfg.ctx = &S[i];
    cfg.peer_ip = PPP_IP4(10, 0, 0, 2 + i);
    if (cfg.link_disc) cfg.link_disc = (uint16_t)(i + 1);
    ppp_init(&S[i], &cfg);
    up_[i] = 1;
    if (inject == 1 || inject == 2) {
        S[i].mppe_have = 1;
        memcpy(S[i].mppe_send, key_s, 16);
        memcpy(S[i].mppe_recv, key_r, 16);
    }
    ppp_hdlc_rx_init(&dec[i], PPP_HDLC_BUF);
    dec[i].rx_accm = 0;
    rx_any[i] = 0;
    rx_octets[i] = 0;
    n_out = 0;
    ppp_lower_up(&S[i]);
    pull(i, 9999);
    tx_short[i] = 0;
    if (peer.naks_short && (f = find(P_LCP, PPP_CONF_REQ)) != NULL) {
        static const uint8_t s[2] = { 18, 2 };
        push_cp(i, P_LCP, PPP_CONF_NAK, f->d[1], s, 2);
        n_out = 0;
        pull(i, 9999);
        tx_short[i] = 1;
    }
    if (naks_mrru && (f = find(P_LCP, PPP_CONF_REQ)) != NULL) {
        static const uint8_t m[4] = { 17, 4, 0x05, 0xdc };
        push_cp(i, P_LCP, PPP_CONF_NAK, f->d[1], m, 4);
        n_out = 0;
        pull(i, 9999);
    }
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK(f != NULL);
    if (!f) return;
    push_cp(i, P_LCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    if (peer.mru) { o[n++] = 1; o[n++] = 4; o[n++] = (uint8_t)(peer.mru >> 8); o[n++] = (uint8_t)peer.mru; }
    if (peer.mrru) { o[n++] = 17; o[n++] = 4; o[n++] = (uint8_t)(peer.mrru >> 8); o[n++] = (uint8_t)peer.mrru; }
    if (peer.shortseq) { o[n++] = 18; o[n++] = 2; }
    rx_short[i] = peer.shortseq;
    if (peer.disc_n) { o[n++] = 19; o[n++] = (uint8_t)(peer.disc_n + 2); memcpy(o + n, peer.disc, peer.disc_n); n += peer.disc_n; }
    if (peer.bap) { o[n++] = 23; o[n++] = 4; o[n++] = 0x77; o[n++] = (uint8_t)i; }
    n_out = 0;
    push_cp(i, P_LCP, PPP_CONF_REQ, 1, o, n);
    pull(i, 9999);
    CHECK(find(P_LCP, PPP_CONF_ACK) != NULL);
    /* option 23 brings a second request of ours */
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK_EQ_I(f != NULL, peer.bap && cfg.link_disc);
    if (f) push_cp(i, P_LCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
}

static void login(int i)
{
    uint8_t p[32];
    size_t u = strlen(peer.user);

    p[0] = (uint8_t)u; memcpy(p + 1, peer.user, u); p[1 + u] = 2; memcpy(p + 2 + u, "pw", 2);
    push_cp(i, PPP_PROTO_PAP, 1, 1, p, u + 4);
    n_out = 0;
    pull(i, 9999);
}

static void ipcp(int i)
{
    uint8_t a[6] = { 3, 6, 10, 0, 0, (uint8_t)(2 + i) };
    frame_t *f = find(PPP_PROTO_IPCP, PPP_CONF_REQ);

    CHECK(f != NULL);
    if (!f) return;
    push_cp(i, PPP_PROTO_IPCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    push_cp(i, PPP_PROTO_IPCP, PPP_CONF_REQ, 1, a, 6);
    if (inject) {
        static const uint8_t deflate[4] = { 26, 4, 0x78, 0 };
        uint8_t o[6] = { 18, 6, 0, 0, 0, (uint8_t)(inject == 2 ? 0x41 : inject == 4 ? 1 : 0x40) };
        if (inject == 3) push_cp(i, PPP_PROTO_CCP, PPP_CONF_REQ, 1, deflate, 4);
        else push_cp(i, PPP_PROTO_CCP, PPP_CONF_REQ, 1, o, 6);
        if (inject < 3) n_out = 0;      /* our request for Deflate or MPPC came with IPCP's */
        pull(i, 9999);
        CHECK((f = find(PPP_PROTO_CCP, PPP_CONF_REQ)) != NULL && find(PPP_PROTO_CCP, PPP_CONF_ACK) != NULL);
        if (f) push_cp(i, PPP_PROTO_CCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
        far_begin(&f_tx, key_r, 16, PPP_MPPE_FORCE_NONE, f && (f->d[6] & 1));
        far_begin(&f_rx, key_s, 16, PPP_MPPE_FORCE_NONE, 0);
        f_rx.mppc = inject == 2;
        f_tx.bare = inject == 4;
        ppp_deflate_enc_init(&z_tx, PPP_DEFLATE_RX_MAX_WBITS, NULL);
        ppp_deflate_dec_init(&z_rx, z_win, 15);
        z_tx_seq = z_rx_seq = 0;
        crypt = inject;
    }
    pull(i, 9999);
    CHECK_EQ_I(status(i)->ip_up, 1);
    CHECK_EQ_I(status(i)->comp_tx, inject == 3 ? PPP_COMP_DEFLATE : inject == 4 ? PPP_COMP_MPPC : inject ? PPP_COMP_MPPE : PPP_COMP_NONE);
    CHECK_EQ_I(status(i)->comp_rx, status(i)->comp_tx);
    CHECK_EQ_I(status(i)->counters.mppe_mppc, inject == 2 ? 3 : 0);
}

static void restart(void)
{
    if (up_[0]) ppp_lower_down(&S[0]);
    if (up_[1]) ppp_lower_down(&S[1]);
    CHECK_EQ_I(mem_out, 0);
    up_[0] = up_[1] = 0;
    memset(keep, 0, sizeof keep);
    c_next = c_seq = 0;
    c_bad = c_ip = c_ip_bad = s_ip = s_bad = took = 0;
    s_last = c_last_id = -1;
}

/* both links up and in one bundle */
static void pair(void)
{
    restart();
    lcp(0); login(0); ipcp(0);
    CHECK_EQ_I(status(0)->multilink, 1);
    CHECK_EQ_I(status(0)->links, 1);
    lcp(1); login(1);
    CHECK_EQ_I(status(1)->phase, PPP_PHASE_NETWORK);
    CHECK_EQ_I(status(1)->ip_up, 1);
    CHECK_EQ_I(status(0)->links, 2);
    CHECK_EQ_I(status(1)->links, 2);
    CHECK(find(PPP_PROTO_IPCP, 0) == NULL);
    /* the session began with the first link */
    CHECK_EQ_I(S[1].older_ms, S[0].uptime_ms - S[0].cnt.ip_up_ms - (S[1].uptime_ms - S[1].cnt.ip_up_ms));
}

/* what the settings must allow for inject */
static void with(int what)
{
    inject = what;
    cfg.comp = what == 2 || what == 4 ? PPP_COMP_MPPC : what == 3 ? PPP_COMP_DEFLATE : 0;
}

static void hang(int i) { ppp_lower_down(&S[i]); up_[i] = 0; }

/* ---- the tests ---- */

static void test_options(void)
{
    static const uint8_t want[] = { 17, 4, 0x06, 0x4e, 19, 9, 3, 2, 0, 0, 0, 0, 9 };
    static const uint8_t ask[] = { 17, 4, 0x05, 0xdc, 18, 2, 19, 3, 0 };
    static const uint8_t small[] = { 17, 4, 0, 20 }, big[] = { 17, 4, 0x07, 0x08 }, rej[] = { 17, 4, 0x05, 0xdc };
    static uint8_t odd[] = { 19, 2 };
    frame_t *f;
    int k;

    /* off: nothing asked, everything of it rejected */
    defaults(); restart(); cfg.multilink = 0; cfg.ctx = &S[0];
    ppp_init(&S[0], &cfg); up_[0] = 1; ppp_hdlc_rx_init(&dec[0], PPP_HDLC_BUF);
    n_out = 0; ppp_lower_up(&S[0]); pull(0, 9999);
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK(f && memchr(f->d + 4, 17, f->n - 4) == NULL);
    push_cp(0, P_LCP, PPP_CONF_REQ, 1, ask, sizeof ask); pull(0, 9999);
    f = find(P_LCP, PPP_CONF_REJ);
    CHECK(f && f->n == 4 + sizeof ask && memcmp(f->d + 4, ask, sizeof ask) == 0);

    /* on: the MRRU and the discriminator at the end of the request */
    defaults(); cfg.ctx = &S[0];
    ppp_init(&S[0], &cfg); ppp_hdlc_rx_init(&dec[0], PPP_HDLC_BUF);
    n_out = 0; ppp_lower_up(&S[0]); pull(0, 9999);
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK(f && f->n > sizeof want && memcmp(f->d + f->n - sizeof want, want, sizeof want) == 0);
    push_cp(0, P_LCP, PPP_CONF_REQ, 1, small, 4);
    push_cp(0, P_LCP, PPP_CONF_REQ, 2, odd, 2);
    push_cp(0, P_LCP, PPP_CONF_REQ, 3, ask, sizeof ask);
    n_out = 0; pull(0, 9999);
    CHECK((f = find(P_LCP, PPP_CONF_NAK)) != NULL && memcmp(f->d + 4, rej, 4) == 0);
    CHECK((f = find(P_LCP, PPP_CONF_REJ)) != NULL && f->d[4] == 19);
    CHECK(find(P_LCP, PPP_CONF_ACK) != NULL);
    /* Naks of the MRRU upwards: still 1614, then no more */
    for (k = 0; k < 4; k++) {
        push_cp(0, P_LCP, PPP_CONF_NAK, S[0].lcp.req_id, big, 4);
        CHECK_EQ_I(S[0].w_mrru, k < 3 ? PPP_MAX_MRRU : 0);
    }
    CHECK_EQ_I(S[0].w_disc, 0);

    /* the client rejects it: a plain link */
    defaults(); cfg.ctx = &S[0];
    ppp_init(&S[0], &cfg); ppp_hdlc_rx_init(&dec[0], PPP_HDLC_BUF);
    n_out = 0; ppp_lower_up(&S[0]); pull(0, 9999);
    push_cp(0, P_LCP, PPP_CONF_REJ, out[0].d[1], rej, 4);
    n_out = 0; pull(0, 9999);
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK(f && memchr(f->d + 4, 19, f->n - 4) == NULL);
    CHECK(status(0)->multilink == 0 && !S[0].w_mrru);
}

/* which second link joins, which is a connection of its own, which ends */
static void test_join(void)
{
    static const uint8_t none[21] = { 0 };
    int k;

    for (k = 0; k < 7; k++) {
        defaults(); restart();
        if (k == 4) peer.disc_n = 0;
        lcp(0); login(0); ipcp(0);
        if (k == 1) peer.user = "bob";
        if (k == 2) peer.disc[6] = 2;
        if (k == 3) max_links = 1;
        if (k == 4) { memcpy(peer.disc, none, 21); peer.disc_n = 1; }   /* the null class is as none */
        if (k == 5) peer.mrru = 0;
        if (k == 6) cfg.encrypt = 1, cfg.auth = PPP_AUTH_PAP;
        lcp(1); login(1); tick(10);
        if (k == 0 || k == 4) {
            CHECK_EQ_I(status(1)->links, 2);
            CHECK(find(PPP_PROTO_IPCP, 0) == NULL);
        } else if (k == 3) {
            CHECK_EQ_I(status(1)->end_reason, PPP_END_LINKS);
        } else if (k == 6) {
            CHECK_EQ_I(status(1)->end_reason, PPP_END_ENCRYPT_REQUIRED);
        } else {
            CHECK_EQ_I(status(1)->links, 1);
            CHECK(find(PPP_PROTO_IPCP, PPP_CONF_REQ) != NULL);
        }
        CHECK_EQ_I(status(0)->ip_up, 1);
        CHECK_EQ_I(status(0)->end_reason, PPP_END_NONE);
    }
}

/* What the second login says of encryption holds for the session it joins:
 * the session runs with 128-bit keys, or has none agreed yet. */
static void test_join_lens(void)
{
    static const struct { int enc, need; unsigned lens; int joins; } t[] = {
        { 1, 0, 0, 1 }, { 1, 1, 0, 1 }, { 1, 1, PPP_MPPE_LEN_128, 1 }, { 1, 0, PPP_MPPE_LEN_40, 0 }, { 1, 1, PPP_MPPE_LEN_40, 0 },
        { 0, 0, PPP_MPPE_LEN_40, 1 }, { 0, 1, PPP_MPPE_LEN_40, 0 } };
    static const uint8_t all[6] = { 18, 6, 1, 0, 0, 0xe0 }, want[6] = { 18, 6, 1, 0, 0, 0x20 };
    unsigned i;
    frame_t *f;

    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        defaults(); with(t[i].enc); restart();
        lcp(0);
        S[0].mppe_have = 1;
        login(0); ipcp(0); lcp(1);
        S[1].mppe_have = 1; S[1].login_mppe = (uint8_t)t[i].need; S[1].login_lens = (uint8_t)t[i].lens;
        login(1);
        CHECK_EQ_I(status(0)->links, t[i].joins ? 2 : 1);
        CHECK_EQ_I(status(1)->end_reason, t[i].joins ? PPP_END_NONE : PPP_END_ENCRYPT_REQUIRED);
        CHECK_EQ_I(status(0)->ip_up, 1);
        if (t[i].enc || !t[i].joins) continue;
        /* a client that asks for encryption now is given only what both logins allow */
        push_cp(0, PPP_PROTO_CCP, PPP_CONF_REQ, 9, all, 6);
        n_out = 0; pull(0, 9999); pull(1, 9999);
        CHECK((f = find(PPP_PROTO_CCP, PPP_CONF_NAK)) != NULL && f->n == 10 && memcmp(f->d + 4, want, 6) == 0);
    }
}

/* The memory for fragments is taken when it is needed and goes back when the
 * session ends. Without it a second link is refused, and the first goes on. */
static void test_memory(void)
{
    static uint8_t t[1700] = { 0x21 };
    uint8_t lens;
    size_t n;
    int k;

    for (k = 0; k < 4; k++) {
        defaults(); restart();
        lcp(0); login(0); ipcp(0); CHECK_EQ_I(mem_out, 0);
        n = mkp(1, t + 1) + 1; frag(0, 0, B | E, t, n); CHECK_EQ_I(s_ip, 1); CHECK_EQ_I(mem_out, 0);
        lcp(1); login(1); CHECK_EQ_I(status(1)->links, 2); CHECK_EQ_I(mem_out, 1);
        if (k == 3) { push_cp(0, P_LCP, 5, 9, t, 0); push_cp(1, P_LCP, 5, 9, t, 0); }    /* the client ends both */
        else hang(k & 1);
        CHECK_EQ_I(mem_out, k < 3);
        if (k == 2) { lcp(0); login(0); CHECK_EQ_I(status(0)->links, 2); CHECK_EQ_I(mem_out, 1); hang(1); CHECK_EQ_I(mem_out, 1); }
        hang(k == 2 ? 0 : !(k & 1)); CHECK_EQ_I(mem_out, 0);
    }
    for (k = 0; k < 2; k++) {
        defaults(); restart();
        mem_none = 1;
        if (k) cfg.mp_get = NULL;
        lcp(0); S[0].mppe_have = 1; login(0); ipcp(0); lcp(1); S[1].mppe_have = 1; S[1].login_lens = PPP_MPPE_LEN_128; login(1);
        lens = S[0].own.login_lens;
        CHECK_EQ_I(status(1)->end_reason, PPP_END_MEMORY); CHECK_EQ_I(status(1)->ip_up, 0);
        CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(status(0)->ip_up, 1); CHECK_EQ_I(status(0)->end_reason, PPP_END_NONE);
        CHECK_EQ_I(lens, 0); CHECK_EQ_I(S[0].own.mp.tx_on, 0);
        hang(1);
        /* the first link: a whole packet, one in parts that is lost, and the next */
        n = mkp(1, t + 1) + 1; frag(0, 0, B | E, t, n); CHECK_EQ_I(s_ip, 1);
        n = mkp(2, t + 1) + 1; frag(0, 1, B, t, 10); frag(0, 2, E, t + 10, n - 10); CHECK_EQ_I(s_ip, 1); CHECK_EQ_I(status(0)->counters.mp_lost, 2);
        n = mkp(3, t + 1) + 1; frag(0, 3, B | E, t, n); CHECK_EQ_I(s_ip, 2); CHECK_EQ_I(s_bad, 0);
        if (k) continue;
        /* there is memory again */
        mem_none = 0;
        n = mkp(4, t + 1) + 1; frag(0, 4, B, t, 10); CHECK_EQ_I(mem_out, 1); frag(0, 5, E, t + 10, n - 10); CHECK_EQ_I(s_ip, 3);
        lcp(1); login(1); CHECK_EQ_I(status(1)->links, 2); CHECK_EQ_I(mem_out, 1);
    }
    restart();
}

/* n packets from the server over lines of r0 and r1 octets a millisecond;
 * returns the time it took */
static uint32_t down(uint32_t *id, int n, int r0, int r1)
{
    static uint8_t p[1700];
    uint32_t ms = 0;
    int sent = 0, idle = 0;

    ppp_set_line(&S[0], (uint32_t)r0 * 8000, 0);
    ppp_set_line(&S[1], (uint32_t)r1 * 8000, 0);
    while (idle < 1100 && ms < 1000000) {
        while (sent < n) {
            size_t l = mkp(*id, p);
            if (ppp_send_ip(up_[0] ? &S[0] : &S[1], p, l) != 0) break;
            (*id)++; sent++;
        }
        if (up_[0]) pull(0, (size_t)r0);
        if (up_[1]) pull(1, (size_t)r1);
        idle = sent == n && !ppp_output_pending(&S[0]) && !ppp_output_pending(&S[1]) ? idle + 1 : 0;
        tick(1);
        ms++;
    }
    CHECK_EQ_I(sent, n);
    return ms - 1100;
}

static void test_down(void)
{
    static const struct { int r0, r1, enc, sh; unsigned mru; } t[] = {
        { 6, 6, 0, 0, 0 }, { 6, 2, 0, 0, 0 }, { 2, 6, 0, 1, 0 }, { 6, 4, 1, 0, 0 }, { 6, 5, 0, 1, 300 }, { 4, 4, 1, 1, 128 },
        { 6, 4, 2, 0, 0 }, { 6, 4, 3, 0, 0 }, { 5, 4, 2, 1, 300 }, { 5, 4, 3, 1, 300 } };
    static const char *const how[] = { "", " MPPE", " MPPE+MPPC", " Deflate" };
    unsigned k;

    for (k = 0; k < sizeof t / sizeof t[0]; k++) {
        uint32_t id = 1, a, b;
        defaults();
        with(t[k].enc); peer.shortseq = t[k].sh; peer.mru = t[k].mru;
        pair();
        a = down(&id, 1200, t[k].r0, t[k].r1);
        CHECK_EQ_I(c_ip, 1200); CHECK_EQ_I(c_ip_bad, 0); CHECK_EQ_I(c_bad, 0);
        CHECK(rx_any[0] > 100 && rx_any[1] > 100);
        CHECK(status(0)->counters.mp_tx == rx_any[0] + rx_any[1]);
        /* both lines are full: as much time as the octets need */
        b = (rx_octets[0] + rx_octets[1]) / (uint32_t)(t[k].r0 + t[k].r1);
        CHECK(a < b + b / 20 + 1500);
        printf("  down %d+%d octets/ms%s%s mru %u: %lu ms, %lu at the best, shares %lu:%lu\n", t[k].r0, t[k].r1,
               how[t[k].enc], t[k].sh ? " short" : "", t[k].mru, (unsigned long)a, (unsigned long)b,
               (unsigned long)rx_octets[0], (unsigned long)rx_octets[1]);
    }
}

/* the joined link carries nothing before the first has had its fragment,
 * and before the client has used it or a second has passed */
static void test_first(void)
{
    static uint8_t p[1700];
    uint32_t id;
    int k;

    defaults(); pair();
    for (id = 1; id < 4; id++) CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id, p)), 0);
    CHECK_EQ_I(ppp_output_pending(&S[1]), 0);
    frag(1, 0, B | E, (const uint8_t *)"", 0);          /* the client uses link 2 */
    tick(1);
    CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id, p)), 0); id++;
    CHECK_EQ_I(ppp_output_pending(&S[1]), 0);           /* link 1 has not sent yet */
    pull(0, 9999); tick(1);
    for (k = 0; k < 3; k++, id++) CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id, p)), 0);
    CHECK(ppp_output_pending(&S[1]) > 0);
    pull(0, 9999); pull(1, 9999);
    CHECK_EQ_I(c_ip, 7); CHECK_EQ_I(c_ip_bad + c_bad, 0);

    /* nothing from the client on link 2: a second */
    defaults(); pair();
    id = 5;                                             /* 1496 octets */
    CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id, p)), 0);
    pull(0, 9999); tick(990);
    CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id + 5, p)), 0);
    pull(0, 9999);
    CHECK_EQ_I(ppp_output_pending(&S[1]), 0);
    tick(20);
    /* a packet is shared by the speeds, and by what waits already */
    ppp_set_line(&S[0], 48000, 0); ppp_set_line(&S[1], 16000, 0);
    CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id + 10, p)), 0);
    CHECK_NEAR((double)ppp_output_pending(&S[0]) / (double)ppp_output_pending(&S[1]), 3, 0.3);
    pull(0, 9999); pull(1, 9999);
    ppp_set_line(&S[0], 48000, 3000);
    CHECK_EQ_I(ppp_send_ip(&S[0], p, mkp(id + 15, p)), 0);
    CHECK(ppp_output_pending(&S[1]) > ppp_output_pending(&S[0]));
    pull(0, 9999); pull(1, 9999);
    CHECK_EQ_I(c_ip, 4); CHECK_EQ_I(c_ip_bad + c_bad, 0);
}

/* ---- the client sends ---- */

typedef struct { int pkt; uint32_t seq; unsigned flags; size_t n; uint8_t d[1700]; } piece_t;
static piece_t q[2][4000];
static int qn[2];

/* packets first..first+n-1 cut in pieces and queued on the links */
static void cut(gen_t *g, uint32_t first, int n, const size_t size[2], int empty)
{
    static uint8_t p[1700], t[1700];
    uint32_t k;

    qn[0] = qn[1] = 0;
    for (k = first; k < first + (uint32_t)n; k++) {
        size_t len = mkp(k, p), at = 0, l;
        const uint8_t *d = t;
        if (crypt == 3) {
            static const uint8_t ip = 0x21;
            l = ppp_deflate_compress(&z_tx, &ip, 1, p, len, t + 3, len - 3);
            t[0] = 0xfd; t[1] = (uint8_t)(z_tx_seq >> 8); t[2] = (uint8_t)z_tx_seq;
            z_tx_seq++;
            if (l) l += 3;
            else { t[0] = 0x21; memcpy(t + 1, p, len); l = len + 1; }
        } else if (crypt) {
            static uint8_t in[1700];
            in[0] = 0; in[1] = 0x21; memcpy(in + 2, p, len);
            t[0] = 0xfd;
            l = 1 + far_send(&f_tx, in, len + 2, t + 1, crypt == 2);
        } else if (k % 7 == 3) {        /* Address and Control within: skipped */
            t[0] = 0xff; t[1] = 3; t[2] = 0; t[3] = 0x21; memcpy(t + 4, p, len); l = len + 4;
        } else {
            t[0] = 0x21; memcpy(t + 1, p, len); l = len + 1;
        }
        while (at < l || (empty && gen_u32(g) % 4 == 0)) {
            int i = (int)(gen_u32(g) >> 13 & 1);
            size_t m = size[i] ? size[i] : 1 + (gen_u32(g) >> 5) % 1400;
            piece_t *x = &q[i][qn[i]++];
            if (at == l) m = 0;
            if (empty && gen_u32(g) % 6 == 0) m = 0;
            if (m > l - at) m = l - at;
            x->seq = c_seq++;
            x->n = m;
            x->flags = 0;
            memcpy(x->d, d + at, m);
            x->pkt = (int)k;
            at += m;
        }
    }
}

/* B on the first piece of each packet, E on the last */
static void flag(void)
{
    int a = 0, b = 0, last = -1;
    piece_t *was = NULL;

    while (a < qn[0] || b < qn[1]) {
        piece_t *x = b >= qn[1] || (a < qn[0] && q[0][a].seq < q[1][b].seq) ? &q[0][a++] : &q[1][b++];
        if (x->pkt != last) { x->flags |= B; if (was) was->flags |= E; }
        last = x->pkt;
        was = x;
    }
    if (was) was->flags |= E;
}

/* the queues as two lines deliver them: skew pieces apart at the most, and
 * one in lose is lost. Returns how many packets lost a piece. */
static int deliver(gen_t *g, int skew, unsigned lose)
{
    static uint8_t hurt[100000];
    int a = 0, b = 0, n = 0;

    memset(hurt, 0, sizeof hurt);
    while (a < qn[0] || b < qn[1]) {
        int i = a >= qn[0] ? 1 : b >= qn[1] ? 0 : (int)(gen_u32(g) >> 11 & 1);
        piece_t *x;
        if (a < qn[0] && b < qn[1]) {
            if ((int32_t)(q[0][a].seq - q[1][b].seq) > skew) i = 1;
            if ((int32_t)(q[1][b].seq - q[0][a].seq) > skew) i = 0;
        }
        x = i ? &q[1][b++] : &q[0][a++];
        if (lose && gen_u32(g) % lose == 0) { if (!hurt[x->pkt]) n++; hurt[x->pkt] = 1; continue; }
        frag(i, x->seq, x->flags, x->d, x->n);
        if (gen_u32(g) % 50 == 0) frag(i, x->seq, x->flags, x->d, x->n);    /* and once more */
    }
    return n;
}

static void test_up(void)
{
    static const size_t sizes[][2] = { { 1494, 1494 }, { 0, 0 }, { 700, 200 }, { 1, 900 }, { 97, 97 }, { 1494, 61 } };
    unsigned k;

    for (k = 0; k < 72; k++) {
        gen_t g = { k + 1 };
        int n = sizes[k % 6][0] == 1 ? 60 : 400, enc = k < 48 ? k / 6 & 1 : 2 + (k / 6 & 1), hurt;
        unsigned lose = k >= 24 && k < 48 ? 40 : 0;

        defaults();
        with(enc); peer.naks_short = k / 12 & 1;
        pair();
        cut(&g, 1, n, sizes[k % 6], (int)(k & 1)); flag();
        hurt = deliver(&g, 12, lose);
        /* a last whole packet on each link, so that nothing is left waiting */
        for (int i = 0; i < 2; i++) frag(i, c_seq++, B | E, (const uint8_t *)"", 0);
        CHECK_EQ_I(s_bad, 0);
        if (!enc || !lose) CHECK_EQ_I(s_ip, n - hurt);
        CHECK_EQ_I(status(0)->end_reason, PPP_END_NONE);
        if (!lose) CHECK_EQ_I(status(0)->counters.mp_lost, 0);
        else CHECK(status(0)->counters.mp_lost > 0);
        CHECK_EQ_I(S[0].own.mp.n, 0);
    }
}

/* one link silent for good, a number that never comes, numbers that start
 * elsewhere or over again, more than the buffer holds */
static void test_stuck(void)
{
    static uint8_t t[1700];
    uint32_t k;
    size_t n;
    int i;

#define ONE(id) (t[0] = 0x21, n = 1 + mkp(id, t + 1))
    for (i = 0; i < 2; i++) {
        defaults(); peer.naks_short = i; pair();
        ONE(1); frag(0, 0, B | E, t, n);
        ONE(2); frag(0, 2, B | E, t, n);        /* 1 is missing, link 2 is silent */
        CHECK_EQ_I(s_ip, 1);
        tick(PPP_MP_WAIT_MS - 100); CHECK_EQ_I(s_ip, 1);
        tick(200); CHECK_EQ_I(s_ip, 2);
        CHECK_EQ_I(status(0)->counters.mp_lost, 1);
        ONE(3); frag(0, 4, B | E, t, n);        /* and is not waited for again */
        CHECK_EQ_I(s_ip, 3);
        ONE(4); frag(1, 5, B | E, t, n);        /* it is back */
        ONE(5); frag(0, 6, B | E, t, n);
        CHECK_EQ_I(s_ip, 5); CHECK_EQ_I(s_bad, 0);
        /* past the end of the numbers */
        for (k = 7; k < 9000; k++) { ONE(k); frag((int)(k & 1), k, B | E, t, n); }
        CHECK_EQ_I(s_ip, 5 + 8993); CHECK_EQ_I(s_bad, 0);
        /* the client counts from 0 again */
        if (!i) {
            for (k = 0; k < 70; k++) { ONE(9000 + k); frag((int)(k & 1), k, B | E, t, n); }
            CHECK(s_ip >= 5 + 8993 + 5); CHECK_EQ_I(s_bad, 0);
        }
    }
    /* the first number is not 0 */
    defaults(); pair();
    for (k = 0; k < 10; k++) { ONE(k + 1); frag((int)(k & 1), 0xfffffa + k, B | E, t, n); }
    CHECK_EQ_I(s_ip, 10); CHECK_EQ_I(s_bad, 0);
    /* an endless packet, then more than is kept behind a hole */
    defaults(); pair();
    for (k = 0; k < 300; k++) frag(0, k, k ? 0 : B, t, 1000);
    CHECK_EQ_I(s_ip, 0);
    for (; k < 600; k++) { ONE(k); frag(0, k + 1, B | E, t, n); }
    CHECK(s_ip > 200); CHECK_EQ_I(s_bad, 0);
    CHECK_EQ_I(status(0)->end_reason, PPP_END_NONE);
}

/* the control packets received, as the trace names them */
static struct { uint16_t proto; uint8_t code; size_t len; } traced[8];
static int n_traced;
static void on_trace(void *ctx, int dir, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t n, size_t len)
{
    (void)ctx; (void)ms;
    if (dir || n_traced == 8) return;
    traced[n_traced].proto = proto; traced[n_traced].code = n ? pkt[0] : 0;
    traced[n_traced++].len = len;
}

/* a control packet in fragments is traced once, when it is whole */
static void test_trace(void)
{
    static const uint8_t ack[] = { 0x80, 0x21, 2, 7, 0, 10, 3, 6, 10, 0, 0, 1 }, echo[] = { 0xc0, 0x21, 9, 9, 0, 8, 1, 2, 3, 4 };
    static uint8_t t[1700] = { 0x21 };

    defaults(); cfg.trace = on_trace; pair();
    n_traced = 0;
    frag(0, 0, B, ack, 5);
    CHECK_EQ_I(n_traced, 0);
    frag(1, 1, E, ack + 5, sizeof ack - 5);
    frag(0, 2, B | E, echo, sizeof echo);
    frag(1, 3, B | E, t, 1 + mkp(1, t + 1));    /* IP is not traced */
    CHECK_EQ_I(n_traced, 2);
    CHECK_EQ_I(traced[0].proto, PPP_PROTO_IPCP); CHECK_EQ_I(traced[0].code, PPP_CONF_ACK); CHECK_EQ_I(traced[0].len, 10);
    CHECK_EQ_I(traced[1].proto, P_LCP); CHECK_EQ_I(traced[1].code, 9); CHECK_EQ_I(traced[1].len, 8);
}

/* what does not belong in a fragment, and what may come without one */
static void test_inside(void)
{
    static const uint8_t term[] = { 0xc0, 0x21, 5, 9, 0, 6, 0, 0 }, echo[] = { 0xc0, 0x21, 9, 9, 0, 8, 1, 2, 3, 4 };
    static const uint8_t rej[] = { 0xc0, 0x21, 8, 9, 0, 6, 0xc0, 0x21 }, in[] = { 0x3d, 0xc0, 0, 0, 9, 0x21 };
    static const uint8_t lone[] = { 0 };
    static uint8_t t[1700];
    size_t n;

    defaults(); pair();
    frag(0, 0, B | E, term, sizeof term);
    frag(0, 1, B | E, rej, sizeof rej);
    frag(0, 2, B | E, in, sizeof in);
    frag(0, 3, B | E, lone, 1);
    push(0, PPP_PROTO_MP, lone, 1);             /* no whole header */
    n_out = 0; pull(0, 9999);
    CHECK(find(P_LCP, PPP_TERM_ACK) == NULL);
    frag(0, 4, B | E, echo, sizeof echo);
    n_out = 0; pull(0, 9999);
    CHECK(find(P_LCP, 10) != NULL);
    CHECK_EQ_I(status(0)->links, 2);
    CHECK_EQ_I(status(0)->end_reason, PPP_END_NONE);
    /* IP without a header, on either link */
    n = mkp(1, t); push(1, PPP_PROTO_IP, t, n);
    n = mkp(2, t); push(0, PPP_PROTO_IP, t, n);
    CHECK_EQ_I(s_ip, 2); CHECK_EQ_I(s_bad, 0);
}

/* A link drops while traffic runs both ways, comes back, and the other one
 * drops: the session goes on, encrypted or not. */
static void test_drop(void)
{
    static uint8_t t[1700];
    int enc, turn, i;

    for (enc = 0; enc < 4; enc++) {
        uint32_t id = 1, up = 1;
        gen_t g = { 5 };
        static const size_t size[2] = { 600, 400 };

        defaults(); with(enc);
        pair();
        for (turn = 0; turn < 6; turn++) {
            int gone = turn & 1, had, was;
            down(&id, 60, 6, 6);
            cut(&g, up, 40, size, 0); flag(); deliver(&g, 6, 0); up += 40;
            hang(gone);
            CHECK_EQ_I(took, turn + 1);
            CHECK_EQ_I(status(!gone)->ip_up, 1);
            CHECK_EQ_I(status(!gone)->links, 1);
            CHECK_EQ_I(status(!gone)->peer_ip, PPP_IP4(10, 0, 0, 2));
            CHECK(S[!gone].b == &S[!gone].own && S[!gone].own.link == &S[!gone]);
            /* IPCP answers on the link that is left */
            push_cp(!gone, PPP_PROTO_IPCP, 77, 1, t, 0);
            n_out = 0; pull(!gone, 9999);
            CHECK(find(PPP_PROTO_IPCP, PPP_CODE_REJ) != NULL);
            had = c_ip; was = s_ip;
            down(&id, 30, 6, 6);
            CHECK_EQ_I(c_ip, had + 30);
            for (i = 0; i < 10; i++, up++) {        /* on the link that is left, with headers */
                static const size_t whole[2] = { 1494, 1494 };
                int a, c;
                cut(&g, up, 1, whole, 0); flag();
                for (a = c = 0; a < qn[0] || c < qn[1];) {
                    piece_t *x = c >= qn[1] || (a < qn[0] && q[0][a].seq < q[1][c].seq) ? &q[0][a++] : &q[1][c++];
                    frag(!gone, x->seq, x->flags, x->d, x->n);
                }
            }
            CHECK_EQ_I(s_ip, was + 10);
            lcp(gone); login(gone);
            CHECK_EQ_I(status(gone)->links, 2);
            CHECK_EQ_I(status(gone)->peer_ip, PPP_IP4(10, 0, 0, 2));
        }
        down(&id, 60, 6, 6);
        CHECK_EQ_I(s_bad, 0); CHECK_EQ_I(c_bad, 0); CHECK_EQ_I(c_ip_bad, 0);
        CHECK_EQ_I(c_ip, (int)id - 1);
        CHECK_EQ_I(s_ip, (int)up - 1);
        /* the link that joined goes: nothing moves */
        i = S[0].b == &S[0].own ? 0 : 1; turn = took;
        hang(!i); CHECK_EQ_I(took, turn);
        CHECK_EQ_I(status(i)->ip_up, 1);
        hang(i); CHECK_EQ_I(status(i)->ip_up, 0);
    }
}

/* The longest packet of the session is the MRRU agreed on its first link. It
 * is there before a second link joins, in fragments where that link's MRU is
 * less, and it stays when links join and drop, whatever they say. */
static void test_mru(void)
{
    static const struct { unsigned mru, mrru, second, want; int enc; } t[] = {
        { 0, 1500, 1500, 1500, 0 }, { 576, 1500, 1500, 1500, 0 }, { 128, 1500, 1500, 1500, 1 }, { 576, 1500, 1500, 1500, 2 },
        { 576, 1500, 1500, 1500, 3 }, { 0, 1000, 1000, 1000, 0 }, { 0, 1500, 700, 1500, 0 }, { 576, 1200, 1500, 1200, 0 },
        { 576, 0, 0, 576, 0 }, { 0, 1614, 1614, 1614, 0 }, { 0, 1614, 1614, 1614, 1 }, { 576, 1614, 1614, 1614, 2 }, { 0, 2000, 1614, 1614, 3 } };
    static uint8_t p[1700];
    unsigned k;

    for (k = 0; k < sizeof t / sizeof t[0]; k++) {
        uint32_t id = 1, was;
        int most = (int)t[k].want, ip = most - (t[k].enc == 1 || t[k].enc == 2 ? PPP_MPPE_OVERHEAD : 0), turn;

        defaults(); restart();
        peer.mru = t[k].mru; peer.mrru = t[k].mrru; with(t[k].enc);
        lcp(0); login(0); ipcp(0);
        CHECK_EQ_I(ppp_session_mru(&S[0]), most);
        CHECK_EQ_I(ppp_link_mss(&S[0]), (ip < 1500 ? ip : 1500) - 40);
        for (; id < 60; id++) {
            size_t n = mkp(id, p);
            int fits = (int)n + (t[k].enc == 1 || t[k].enc == 2 ? PPP_MPPE_OVERHEAD : 0) <= most;
            was = status(0)->counters.mp_tx;
            CHECK_EQ_I(ppp_send_ip(&S[0], p, n), fits ? 0 : PPP_ERR_SIZE);
            /* fragments only for what this link cannot take whole */
            if (n + 6 < S[0].peer_mru) CHECK_EQ_I(status(0)->counters.mp_tx, was);
            else if (fits && !t[k].enc && n > S[0].peer_mru) CHECK(status(0)->counters.mp_tx >= was + 2);
            pull(0, 9999); tick(1000);
        }
        CHECK_EQ_I(c_ip_bad + c_bad, 0);
        CHECK(c_ip > (most < 1200 ? 15 : 35));
        peer.mrru = t[k].second;
        if (!t[k].mrru) continue;
        for (turn = 0; turn < 4; turn++) {
            int gone = turn & 1;
            lcp(!gone); login(!gone);
            CHECK_EQ_I(status(!gone)->links, 2);
            CHECK_EQ_I(ppp_session_mru(&S[0]), most);
            CHECK_EQ_I(ppp_session_mru(&S[1]), most);
            hang(gone);
            CHECK_EQ_I(ppp_session_mru(&S[!gone]), most);
            /* the link that is left is used at once, although it is new */
            while ((int)mkp(id, p) + PPP_MPPE_OVERHEAD > most) id++;
            was = (uint32_t)c_ip;
            CHECK_EQ_I(ppp_send_ip(&S[!gone], p, mkp(id, p)), 0);
            id++;
            pull(!gone, 9999); tick(1000);
            CHECK_EQ_I(c_ip, was + 1);
        }
        CHECK_EQ_I(c_ip_bad + c_bad, 0);
    }
}

/* packet k with n octets in Deflate's fixed codes (RFC 1951 3.2.6), without
 * the end of the flush (RFC 1979 2.1): from the 266th octet on it repeats
 * itself after 256 */
static size_t squeezed(uint32_t k, size_t n, uint8_t *o)
{
    static uint8_t p[1700];
    size_t i, at = 0;
    unsigned c, l, v;
#define PUT_LOW(x, w) for (v = 0; v < (unsigned)(w); v++, at++) { if (at % 8 == 0) o[at / 8] = 0; o[at / 8] |= (uint8_t)(((unsigned)(x) >> v & 1) << at % 8); }
#define PUT_CODE(x, w) for (v = (w); v-- > 0; at++) { if (at % 8 == 0) o[at / 8] = 0; o[at / 8] |= (uint8_t)(((unsigned)(x) >> v & 1) << at % 8); }
    p[0] = 0x21;
    n = 1 + stamped(k, p + 1, n);
    PUT_LOW(0, 1); PUT_LOW(1, 2);
    for (i = 0; i < n; ) {
        if (i >= 1 + 10 + 256 && n - i >= 258) {
            PUT_CODE(0xc5, 8);                          /* 258 octets */
            PUT_CODE(15, 5); PUT_LOW(63, 6);            /* from 256 before */
            i += 258;
            continue;
        }
        c = p[i++]; l = c < 144 ? 8 : 9;
        PUT_CODE(c < 144 ? 0x30 + c : 0x190 + c - 144, l);
    }
    PUT_CODE(0, 7); PUT_LOW(0, 3);
    return (at + 7) / 8;
}
/* The client's packet k with n octets of IP, cut in two, the end first. The
 * return value is how many octets the bundle puts together. */
static size_t give(uint32_t k, size_t n, int native)
{
    static uint8_t t[1800], in[1700];
    size_t l, cut;

    if (crypt == 3) {
        t[0] = 0xfd; t[1] = (uint8_t)(z_tx_seq >> 8); t[2] = (uint8_t)z_tx_seq;
        z_tx_seq++;
        l = 3 + squeezed(k, n, t + 3);
        if (native) { t[0] = 0x21; l = 1 + stamped(k, t + 1, n); }
    } else if (crypt) {
        in[0] = 0; in[1] = 0x21; stamped(k, in + 2, n);
        t[0] = 0xfd;
        l = 1 + far_send(&f_tx, in, n + 2, t + 1, crypt != 1 && !native);
    } else {
        t[0] = 0x21; l = 1 + stamped(k, t + 1, n);
    }
    cut = l > 1400 ? 1036 : l / 2;
    frag(0, c_seq + 1, E, t + cut, l - cut); frag(1, c_seq, B, t, cut);
    c_seq += 2;
    return l - 1;
}
/* An MRRU of 1614: what is agreed, and the longest packets both ways */
static void test_mrru(void)
{
    static const struct { unsigned nak, want; } naks[] = { { 1500, 1500 }, { 1550, 1550 }, { 1613, 1613 }, { 1614, 1614 }, { 2000, 1614 }, { 40, 1614 } };
    /* the client's MRRU, the longest IP packet to it without and with 4 octets more */
    static const struct { unsigned mrru, plain, more; } far_[] = { { 1614, 1500, 1500 }, { 1504, 1500, 1500 }, { 1502, 1500, 1498 }, { 1500, 1500, 1496 }, { 4000, 1500, 1500 } };
    static uint8_t p[1700];
    uint32_t id, bad;
    unsigned k;
    int enc, i;

    for (k = 0; k < sizeof naks / sizeof naks[0]; k++) {
        const uint8_t o[4] = { 17, 4, (uint8_t)(naks[k].nak >> 8), (uint8_t)naks[k].nak };
        frame_t *f;
        defaults(); restart(); cfg.ctx = &S[0]; ppp_init(&S[0], &cfg); ppp_hdlc_rx_init(&dec[0], PPP_HDLC_BUF);
        ppp_lower_up(&S[0]); pull(0, 9999); n_out = 0;
        push_cp(0, P_LCP, PPP_CONF_NAK, S[0].lcp.req_id, o, 4); pull(0, 9999);
        f = find(P_LCP, PPP_CONF_REQ);
        CHECK(f != NULL); CHECK_EQ_I(S[0].w_mrru, naks[k].want);
        for (i = 4; f && i + 4 <= (int)f->n && f->d[i] != 17; i += f->d[i + 1]) {}
        CHECK(f && f->d[i] == 17);
        CHECK_EQ_I(f ? f->d[i + 2] << 8 | f->d[i + 3] : 0, (int)naks[k].want);
        CHECK_EQ_I(S[0].mru, 1500);
    }
    for (enc = 0; enc < 5; enc++) {
        const int over = enc && enc != 3 ? 4 : 0;       /* the header and the two octets of the Protocol field */
        /* from the client: put together 1614 octets are taken, one more is dropped, and the next is right */
        defaults(); with(enc); peer.mrru = 1614; pair(); stamp = 1; c_seq = 0; id = 1;
        for (i = 0; i < 40; i++) {
            const size_t n = (size_t)(PPP_MAX_MRRU - over - i % 3);
            CHECK_EQ_I(give(id++, n, 1), PPP_MAX_MRRU - i % 3); CHECK_EQ_I(s_ip, i + 1);
            tick(200);
        }
        bad = S[0].cnt.rx_bad_header;
        if (enc != 3) {
            CHECK_EQ_I(give(id++, (size_t)(PPP_MAX_MRRU - over + 1), 1), PPP_MAX_MRRU + 1); CHECK_EQ_I(s_ip, 40); CHECK_EQ_I(S[0].cnt.rx_bad_header, bad + 1);
        }
        CHECK_EQ_I(s_bad, 0);
        /* compressed: 1614 octets come out, and one more is not taken */
        if (enc > 1) {
            defaults(); with(enc); peer.mrru = 1614; pair(); stamp = 1; c_seq = 0; id = 1;
            for (i = 0; i < 40; i++) { CHECK(give(id++, (size_t)(PPP_MAX_MRRU - i % 3), 0) < 900); CHECK_EQ_I(s_ip, i + 1); tick(200); }
            bad = S[0].cnt.rx_bad_header;
            CHECK(give(id++, PPP_MAX_MRRU + 1, 0) < 900); CHECK_EQ_I(s_ip, 40); CHECK_EQ_I(S[0].cnt.rx_bad_header, bad + 1);
            (void)give(id++, PPP_MAX_MRRU, 0); CHECK_EQ_I(s_ip, 41); CHECK_EQ_I(s_bad, 0);
            CHECK_EQ_I(status(0)->counters.comp_rx_errors, 0);
        }
        /* to the client, on one line and on two */
        for (k = 0; k < 2 * sizeof far_ / sizeof far_[0]; k++) {
            const int most = (int)(over ? far_[k / 2].more : far_[k / 2].plain), mppc = enc == 4;
            defaults(); with(enc); peer.mrru = far_[k / 2].mrru; cfg.comp_rate = 1000; c_most = 0;
            if (k & 1) pair(); else { restart(); lcp(0); login(0); ipcp(0); }
            CHECK_EQ_I(ppp_link_mss(&S[0]), most - 40); CHECK_EQ_I(S[0].peer_mru, 1500);
            stamp = 1;
            for (id = 1; id < 30; id++) {
                size_t n = (size_t)most - id % 3, j;
                stamped(id, p, n);
                /* octets that do not shrink */
                stamp = 2;
                { gen_t g = { id }; for (j = 10; j < n; j++) p[j] = (uint8_t)(gen_u32(&g) >> 9); }
                CHECK_EQ_I(ppp_send_ip(&S[0], p, n), 0);
                for (i = 0; i < 900; i++) { pull(0, 4); if (k & 1) pull(1, 4); tick(1); }
                CHECK_EQ_I(c_ip, (int)id);
            }
            CHECK_EQ_I(c_most, most); CHECK_EQ_I(c_bad + c_ip_bad, 0);
            /* MPPC sends a packet without its header when that would not fit */
            CHECK_EQ_I(ppp_send_ip(&S[0], p, (size_t)(mppc ? far_[k / 2].plain : (unsigned)most) + 1), PPP_ERR_SIZE);
            stamp = 0;
        }
    }
    peer.mrru = 1500;
}

/* a packet of n octets of information in two fragments */
static void two_parts(uint16_t proto, const uint8_t *d, size_t n)
{
    static uint8_t t[1800];
    t[0] = (uint8_t)(proto >> 8); t[1] = (uint8_t)proto; memcpy(t + 2, d, n); n += 2;
    frag(0, c_seq, B, t, n / 2); frag(1, c_seq + 1, E, t + n / 2, n - n / 2);
    c_seq += 2;
}
static uint8_t long_ip[1700];
static size_t long_n;
static void on_long(void *ctx, const uint8_t *p, size_t n) { (void)ctx; long_n = n; memcpy(long_ip, p, n < sizeof long_ip ? n : sizeof long_ip); }
static int long_seen;
static void on_long_cp(void *ctx, int out_, uint32_t ms, uint16_t proto, const uint8_t *d, size_t n, size_t len)
{
    (void)ctx; (void)ms; (void)proto; (void)d;
    CHECK(n <= PPP_TRACE_MAX);
    if (!out_ && len == PPP_MAX_MRRU) long_seen++;
}
/* The longest packets a bundle takes that are not plain IP: control packets,
 * a protocol that is not known, and TCP with Van Jacobson's compression */
static void test_long(void)
{
    static const uint16_t protos[] = { PPP_PROTO_LCP, PPP_PROTO_IPCP, PPP_PROTO_CCP, PPP_PROTO_BACP, PPP_PROTO_BAP, 0x4021 };
    static uint8_t p[1700], v[1700];
    static ppp_vj_t vj;
    gen_t g = { 5 };
    unsigned k, code, i, size;
    uint16_t proto;
    size_t n;

    for (k = 0; k < sizeof protos / sizeof protos[0]; k++) {
        for (code = 1; code < 16; code++) {
            defaults(); peer.mrru = PPP_MAX_MRRU; peer.bap = 1; cfg.link_disc = 1; cfg.trace = on_long_cp;
            pair(); c_seq = 0; n_out = 0; long_seen = 0;
            for (i = 0; i < sizeof p; i++) p[i] = (uint8_t)(gen_u32(&g) >> 11);
            /* options of the longest length, so that a reader goes through all of it */
            if (code & 1) for (i = 4; i + 1 < sizeof p; i += 255) { p[i] = (uint8_t)(200 + i / 255); p[i + 1] = 255; }
            p[0] = (uint8_t)code; p[1] = 77; p[2] = PPP_MAX_MRRU >> 8; p[3] = PPP_MAX_MRRU & 255;
            if (protos[k] == PPP_PROTO_LCP && code < 8) continue;       /* not in a bundle's packet (RFC 1990 section 2) */
            two_parts(protos[k], p, PPP_MAX_MRRU);
            /* BACP and BAP are in the trace of each link */
            CHECK_EQ_I(long_seen, protos[k] == PPP_PROTO_BACP || protos[k] == PPP_PROTO_BAP ? 2 : protos[k] >= 0x8000);
            pull(0, 9999); pull(1, 9999);
            for (i = 0; (int)i < n_out; i++) CHECK(out[i].n <= 1500);
            if (protos[k] == 0x4021) CHECK(find(P_LCP, 8) != NULL && find(P_LCP, 8)->n == 1500);
            if (protos[k] == PPP_PROTO_LCP && code == 9) CHECK(find(P_LCP, 10) != NULL && find(P_LCP, 10)->n == 1500 && !memcmp(find(P_LCP, 10)->d + 8, p + 8, 1492));
        }
    }
    /* TCP: the header is a few octets when compressed, and the IP packet that is made again has 1614 at most */
    for (size = PPP_MAX_MRRU - 2; size <= PPP_MAX_MRRU + 2; size++) {
        defaults(); peer.mrru = PPP_MAX_MRRU; cfg.ip_rx = on_long; pair(); c_seq = 0;
        ppp_vj_tx_init(&vj, PPP_VJ_SLOTS, 0);
        memset(p, 0, 40);
        p[0] = 0x45; p[8] = 64; p[9] = 6; p[12] = p[16] = 10; p[15] = 2; p[19] = 9; p[20] = 4; p[21] = 1; p[23] = 80; p[32] = 0x50; p[33] = 0x10;
        for (i = 40; i < sizeof p; i++) p[i] = (uint8_t)(gen_u32(&g) >> 11);
        for (k = 0; k < 2; k++) {
            uint32_t s = 0;
            n = k ? size : PPP_MAX_MRRU;
            p[2] = (uint8_t)(n >> 8); p[3] = (uint8_t)n; p[5] = (uint8_t)k; p[10] = p[11] = 0;
            if (k) { p[26] = (PPP_MAX_MRRU - 40) >> 8; p[27] = (PPP_MAX_MRRU - 40) & 255; }
            for (i = 0; i < 20; i += 2) s += (uint32_t)(p[i] << 8 | p[i + 1]);
            s = (s & 0xffff) + (s >> 16); s = ~(s + (s >> 16));
            p[10] = (uint8_t)(s >> 8); p[11] = (uint8_t)s;
            proto = ppp_vj_compress(&vj, p, n, v, sizeof v, &n);
            CHECK_EQ_I(proto, k ? PPP_PROTO_VJC : PPP_PROTO_VJUC); CHECK(k ? n < size - 30 : n == PPP_MAX_MRRU);
            long_n = 0;
            two_parts(proto, v, n);
            n = k ? size : PPP_MAX_MRRU;
            CHECK_EQ_I(long_n, n <= PPP_MAX_MRRU ? n : 0); CHECK(!long_n || !memcmp(long_ip, p, n));
        }
        CHECK_EQ_I(S[0].own.cnt.vj_errors, size > PPP_MAX_MRRU);
    }
    /* a client that has Naked our MRRU down to 1500 and sends more all the same */
    defaults(); naks_mrru = 1; pair(); stamp = 1; c_seq = 0;
    CHECK_EQ_I(S[0].w_mrru, 1500);
    (void)give(1, 1501, 0); (void)give(2, PPP_MAX_MRRU, 0); CHECK_EQ_I(s_ip, 2);
    (void)give(3, PPP_MAX_MRRU + 1, 0); CHECK_EQ_I(s_ip, 2); CHECK_EQ_I(s_bad, 0);
    stamp = 0;
}

/* the end of the session ends every link; Windows 98 has its IP on the
 * first link alone */
static void test_end(void)
{
    static const uint8_t t[4] = { 0 };

    defaults(); pair();
    push_cp(1, PPP_PROTO_IPCP, PPP_TERM_REQ, 5, t, 0);      /* IPCP on either link */
    tick(10); tick(10000); tick(10);
    CHECK_EQ_I(status(0)->end_reason, PPP_END_IPCP_FAILED);
    CHECK_EQ_I(status(1)->end_reason, PPP_END_IPCP_FAILED);
    defaults(); pair();
    S[0].cnt.win98 = 1;
    hang(0); tick(10);
    CHECK_EQ_I(status(1)->end_reason, PPP_END_LOWER_DOWN);
    /* the decompressor's window is the one of the storage it is in */
    defaults(); pair();
    S[0].own.rx_alg = PPP_COMP_DEFLATE;
    S[0].own.cdec.d.s.win = S[0].own.cdec.d.win;
    hang(0);
    CHECK(S[1].own.cdec.d.s.win == S[1].own.cdec.d.win);
}

/* any fragments at all: nothing hangs, and nothing leaves its buffer */
static void test_random(void)
{
    static uint8_t t[1700];
    gen_t g = { 99 };
    int i, k;

    for (k = 0; k < 6; k++) {
        defaults(); peer.naks_short = k & 1; pair();
        gen_fill(&g, GEN_RANDOM, t, sizeof t);
        for (i = 0; i < 40000; i++) {
            uint32_t r = gen_u32(&g), seq = S[0].own.mp.next + (gen_u32(&g) >> 9) % (k < 2 ? 8 : k < 4 ? 90 : 3000) - (k < 4 ? 2 : 1000);
            t[0] = 0; t[1] = 0x57;
            frag((int)(r >> 5 & 1), seq, r >> 7 & 0xff, t, r >> 16 & 3 ? (r >> 18) % 200 : (r >> 18) % 1500);
            if (i % 16 == 0) { tick(r >> 20 & 1 ? 1 : 700); pull(0, 9999); pull(1, 9999); n_out = 0; }
            CHECK(S[0].own.mp.n <= PPP_MP_FRAGS && S[0].own.mp.used <= PPP_MP_BUF);
        }
        CHECK_EQ_I(status(0)->end_reason, PPP_END_NONE);
        CHECK_EQ_I(status(0)->links, 2);
    }
}

/* the modem of one link retrains: dce.c does not tick its PPP then. The
 * connection goes on over the other link, with its timers, at their speed */
static void tick_one(int i, int ms) { while (ms--) ppp_tick(&S[i], 1); }
static void test_retrain(void)
{
    static uint8_t t[1700];
    uint32_t id, w;
    size_t n;
    int i, k, ms;

    for (i = 0; i < 2; i++) {
        /* a fragment that is on the silent link is given up after the wait */
        defaults(); pair();
        ONE(1); frag(i, 0, B | E, t, n);
        ONE(2); frag(!i, 2, B | E, t, n);
        CHECK_EQ_I(s_ip, 1);
        tick_one(!i, PPP_MP_WAIT_MS - 100); CHECK_EQ_I(s_ip, 1);
        tick_one(!i, 200); CHECK_EQ_I(s_ip, 2);
        /* the compressor has its time: packets are taken all along */
        for (k = 1; k < 4; k++) {
            defaults(); with(k); cfg.comp_rate = 8; pair(); id = 1; down(&id, 40, 4, 4);
            ppp_set_line(&S[0], 32000, 0); ppp_set_line(&S[1], 32000, 0);
            for (w = 0, ms = 0; ms < 10000; ms++) {
                while (ppp_send_ip(&S[0], t, mkp(id, t)) == 0) { id++; if (ms >= 8000) w++; }
                pull(!i, 4); tick_one(!i, 1);
            }
            CHECK(w > 0);
        }
    }
    /* both links tick, in blocks: the wait is no shorter for it */
    defaults(); pair();
    ONE(1); frag(0, 0, B | E, t, n);
    ONE(2); frag(0, 2, B | E, t, n);
    for (ms = 0; ms < (int)PPP_MP_WAIT_MS - 100; ms += 10) { tick_one(0, 10); tick_one(1, 10); }
    CHECK_EQ_I(s_ip, 1);
    for (ms = 0; ms < 200; ms += 10) { tick_one(0, 10); tick_one(1, 10); }
    CHECK_EQ_I(s_ip, 2);
}

/* packet k in two fragments, numbers seq and seq + 1: the beginning on link 1 comes gap ms after the end on link 0 */
static void halves(uint32_t k, uint32_t seq, uint32_t gap)
{
    static uint8_t t[1700];
    size_t n;
    ONE(5 * k); CHECK(n == 1497);           /* these are 1496 octets long */
    frag(0, seq + 1, E, t + 1036, n - 1036); tick(gap);
    frag(1, seq, B, t, 1036);
}
/* Link 1 stops for longer than it is waited for, and goes on. What it brings late is
 * lost, and nothing after that, though the end of each packet still comes first. */
static void test_late(void)
{
    static uint8_t t[1700];
    uint32_t k, seq;
    size_t n;
    const uint32_t late = PPP_MP_WAIT_MS / 100 + 5;     /* in packets, one each 100 ms */
    int i, ms, most;

    for (i = 0; i < 2; i++) {
        defaults(); peer.naks_short = i; pair();
        for (k = 1, seq = 0; k <= 5; k++, seq += 2) { halves(k, seq, 140); CHECK_EQ_I(s_ip, (int)k); tick(900); }
        halves(k++, seq, PPP_MP_WAIT_MS + 100); seq += 2; tick(2000);
        CHECK_EQ_I(s_ip, 5); CHECK_EQ_I(status(0)->counters.mp_lost, 1);
        for (; k <= 2500; k++, seq += 2) { halves(k, seq, 140); tick(100); }
        CHECK_EQ_I(s_ip, 2499); CHECK_EQ_I(status(0)->counters.mp_lost, 1); CHECK_EQ_I(s_bad, 0);
        /* again, and the first that comes on link 1 is one that it has brought before */
        ONE(5 * k); frag(0, seq + 1, E, t + 1036, n - 1036); tick(PPP_MP_WAIT_MS + 100); CHECK_EQ_I(status(0)->counters.mp_lost, 2);
        frag(1, seq - 2, B, t, 1036); CHECK_EQ_I(s_ip, 2499);
        for (k++, seq += 2; k <= 2600; k++, seq += 2) { halves(k, seq, 140); tick(100); }
        CHECK_EQ_I(s_ip, 2598); CHECK_EQ_I(status(0)->counters.mp_lost, 2); CHECK_EQ_I(s_bad, 0);
    }
    /* link 1 stays behind by more than the wait: what comes on link 0 is held up for the wait and no longer */
    defaults(); pair();
    for (k = 0, most = 0; k < 400; k++) {
        ONE(5 * k + 1); frag(0, 2 * k + 1, B | E, t, n);
        if (k >= late) { ONE(5 * k + 2); frag(1, 2 * (k - late), B | E, t, n); }
        for (ms = 0; ms < 100; ms += 10) tick(10);
        if (k > late && (int)(5 * k + 1) - s_last > most) most = (int)(5 * k + 1) - s_last;
    }
    CHECK(most > 0 && most <= 5 * (int)(PPP_MP_WAIT_MS / 100 + 1)); CHECK(s_ip >= 390 - (int)late); CHECK_EQ_I(s_bad, 0);
    printf("  a link that stays %u ms behind: %d of 400 packets of the other one arrived, held up for %d ms at most\n", (unsigned)late * 100, s_ip, most / 5 * 100);
}

/* Link 0 brings packets of size octets without a pause at rate bit/s, while
 * the fragment before them comes on link 1 only after stop ms. Returns the
 * time at which that fragment was given up, 0 when it was in time. */
static int load(int rate, size_t size, int stop, int *held, int *used)
{
    static uint8_t t[1700];
    uint32_t k = 1, seq = 1;
    int ms, gave = 0;
    long sent = 0;
    size_t n;

    defaults(); pair(); *held = *used = 0; stamp = 1;
    for (ms = 0; ms < 2 * stop; ms++) {
        while (sent + (long)(size + 4) * 8000 <= (long)ms * rate) {
            sent += (long)(size + 4) * 8000;
            n = stamped(k, t + 1, size - 1) + 1; t[0] = 0x21; k++;
            frag(0, seq, B | E, t, n); seq++;
            if (S[0].own.mp.n > *held) *held = S[0].own.mp.n;
            if (S[0].own.mp.used > *used) *used = S[0].own.mp.used;
        }
        if (ms == stop) { n = stamped(0, t + 1, size - 1) + 1; t[0] = 0x21; frag(1, 0, B | E, t, n); }
        tick(1);
        if (!gave && status(0)->counters.mp_lost) gave = ms + 1;
    }
    /* what was held up is there, in its order, but for the one fragment, and both links serve again */
    CHECK_EQ_I(status(0)->counters.mp_lost, gave != 0); CHECK_EQ_I(s_ip, (int)k - (gave != 0)); CHECK_EQ_I(s_bad, 0);
    for (n = 0; n < 40; n++, seq += 2) {
        size_t m = stamped(k++, t + 1, size - 1) + 1; t[0] = 0x21; frag(0, seq + 1, E, t + m / 2, m - m / 2); tick(100); frag(1, seq, B, t, m / 2);
    }
    CHECK_EQ_I(status(0)->counters.mp_lost, gave != 0); CHECK_EQ_I(s_ip, (int)k - (gave != 0)); CHECK_EQ_I(s_bad, 0);
    stamp = 0;
    return gave;
}
/* the wait, the octets and the number of the fragments that are kept: which comes first */
static void test_load(void)
{
    /* a renegotiation of 2.8 s, 1 s until error control repeats, its window and a whole packet at 31200 bit/s */
    static const int stop = 2800 + 1000 + 15 * 128 * 8000 / 31200 + 1500 * 8000 / 31200;
    static const struct { int rate; size_t size; int stop, from, to; } l[] = {
        { 31200, 1497, stop, 0, 0 }, { 33600, 1497, stop, 0, 0 }, { 33600, 1497, 4900, 0, 0 },
        { 31200, 1497, 6000, 5000, 5500 }, { 33600, 1497, 6000, 5000, 5500 },
        { 48000, 1497, 6000, 3900, 4400 },              /* the octets run out */
        { 33600, 384, 6000, 5000, 5500 }, { 33600, 300, 6000, 5000, 5500 },
        { 33600, 128, 6000, 3900, 4200 }, { 33600, 41, 6000, 1200, 1500 } };
    unsigned i;
    int held, used;

    for (i = 0; i < sizeof l / sizeof l[0]; i++) {
        int gave = load(l[i].rate, l[i].size, l[i].stop, &held, &used);
        char when[40];
        snprintf(when, sizeof when, "given up after %d ms", gave);
        CHECK(gave >= l[i].from && gave <= l[i].to);
        CHECK(held <= PPP_MP_FRAGS && used <= PPP_MP_BUF);
        printf("  %d bit/s, packets of %d, the other line stops for %d ms: %s, %d fragments and %d octets kept at most\n", l[i].rate, (int)l[i].size, l[i].stop,
               gave ? when : "nothing lost", held, used);
    }
}

/* the caller starts LCP again on the first link and logs in as someone else:
 * the connection has kept the address, so the new one has the other */
static void test_relogin(void)
{
    static const uint8_t a[6] = { 3, 6, 10, 0, 0, 3 };
    uint8_t o[10] = { 5, 6, 1, 2, 3, 9, 7, 2, 8, 2 };
    frame_t *f;

    defaults(); restart();
    cfg.peer_ip = PPP_IP4(10,0,0,2); lcp(0); login(0); ipcp(0);
    cfg.peer_ip = PPP_IP4(10,0,0,3); lcp(1); login(1);
    CHECK_EQ_I(status(1)->links, 2); CHECK_EQ_I(status(1)->peer_ip, PPP_IP4(10,0,0,2));
    n_out = 0;
    push_cp(0, PPP_PROTO_LCP, PPP_CONF_REQ, 77, o, 10);
    pull(0, 9999);
    CHECK_EQ_I(took, 1);
    CHECK((f = find(PPP_PROTO_LCP, PPP_CONF_REQ)) != NULL);
    if (!f) return;
    push_cp(0, PPP_PROTO_LCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    peer.user = "bob"; login(0);
    CHECK((f = find(PPP_PROTO_IPCP, PPP_CONF_REQ)) != NULL);
    if (!f) return;
    push_cp(0, PPP_PROTO_IPCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    push_cp(0, PPP_PROTO_IPCP, PPP_CONF_REQ, 1, a, 6);
    CHECK_EQ_I(status(0)->ip_up, 1); CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(status(0)->peer_ip, PPP_IP4(10,0,0,3));
    CHECK_EQ_I(status(1)->ip_up, 1); CHECK_EQ_I(status(1)->links, 1); CHECK_EQ_I(status(1)->peer_ip, PPP_IP4(10,0,0,2));
}

/* two users whose names the log shows alike */
static void test_names(void)
{
    static const ppp_user_t two[] = { { "j\xc3\xa4n", "pw" }, { "j\xc3\xb6n", "pw" } };

    defaults(); cfg.users = two; restart();
    peer.user = two[0].name; lcp(0); login(0); ipcp(0);
    peer.user = two[1].name; lcp(1); login(1);
    CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(status(1)->links, 1);
    CHECK(!strcmp(S[0].peer_name, S[1].peer_name));
    restart();
    peer.user = two[0].name; lcp(0); login(0); ipcp(0); lcp(1); login(1);
    CHECK_EQ_I(status(1)->links, 2);
}

/* ---- BACP and BAP (RFC 2125) ---- */

static int bap_n, bap_settled, bap_code, bap_unique, bap_type, bap_status;
static const char *bap_number;
static char bap_given[64];              /* the numbers of the last request, "unique:number " */
static void on_bap(void *ctx, const ppp_bap_request_t *q, ppp_bap_answer_t *a)
{
    char number[PPP_BAP_NUMBER_MAX + 1];
    size_t pos = 0;
    unsigned u;
    CHECK(ctx == &S[0] || ctx == &S[1]);
    bap_n++; bap_type = q->type; bap_settled = q->settled; bap_status = q->status;
    bap_given[0] = 0;
    while (ppp_bap_number(q, &pos, number, &u)) snprintf(bap_given + strlen(bap_given), sizeof bap_given - strlen(bap_given), "%u:%s ", u, number);
    if (q->settled) return;
    a->code = (uint8_t)bap_code; a->unique = (uint8_t)bap_unique;
    strcpy(a->number, bap_number);
}
static void bap_defaults(void)
{
    defaults();
    cfg.link_disc = 1; cfg.bap_cb = on_bap; peer.bap = 1;
    bap_n = 0; bap_code = PPP_BAP_ACK; bap_unique = 1; bap_number = "2";
}
/* what link i has sent since the last call */
static void take(int i) { n_out = 0; pull(i, 9999); }
/* BACP up, on a client whose first link is up */
static uint32_t bacp_up(int i)
{
    static const uint8_t o[6] = { 1, 6, 0, 0, 0, 5 };
    uint32_t v = 0;
    frame_t *f;
    push_cp(i, PPP_PROTO_BACP, PPP_CONF_REQ, 1, o, 6);
    take(i);
    f = find(PPP_PROTO_BACP, PPP_CONF_ACK);
    CHECK(f && f->n == 10 && !memcmp(f->d + 4, o, 6));
    f = find(PPP_PROTO_BACP, PPP_CONF_REQ);
    CHECK(f && f->n == 10 && f->d[4] == 1 && f->d[5] == 6);
    if (f) {
        v = (uint32_t)f->d[6] << 24 | (uint32_t)f->d[7] << 16 | (unsigned)f->d[8] << 8 | f->d[9];
        push_cp(i, PPP_PROTO_BACP, PPP_CONF_ACK, f->d[1], f->d + 4, 6);
    }
    CHECK(ppp_bacp_open(&S[i]));
    return v;
}
static void bap_one(void) { restart(); lcp(0); login(0); ipcp(0); }
/* a request on link i: the code of the answer, -1 without one; *f is the answer */
static int bap_ask(int i, uint8_t type, uint8_t id, const uint8_t *o, size_t n, frame_t **f)
{
    push_cp(i, PPP_PROTO_BAP, type, id, o, n);
    take(i);
    *f = find(PPP_PROTO_BAP, 0);
    if (!*f) return -1;
    CHECK_EQ_I((*f)->d[0], type + 1);
    CHECK_EQ_I((*f)->d[1], id);
    CHECK_EQ_I((*f)->d[2] << 8 | (*f)->d[3], (int)(*f)->n);
    CHECK((*f)->n >= 5);
    return (*f)->d[4];
}
static const uint8_t modem[] = { 1, 5, 0, 56, 4 };

static void test_bap_option(void)
{
    frame_t *f;
    static const uint8_t bacp[] = { 1, 6, 0, 0, 0, 5 };
    static uint8_t with23[] = { 17, 4, 0x05, 0xdc, 23, 4, 0, 1 }, odd[] = { 17, 4, 0x05, 0xdc, 23, 3, 0 };
    uint8_t first[80];
    size_t n;

    /* a client without it gets the same request as from a server without it */
    defaults(); restart(); cfg.ctx = &S[0];
    ppp_init(&S[0], &cfg); up_[0] = 1; ppp_hdlc_rx_init(&dec[0], PPP_HDLC_BUF);
    ppp_lower_up(&S[0]); take(0);
    f = find(P_LCP, PPP_CONF_REQ); CHECK(f && f->n < sizeof first); if (!f) return;
    n = f->n; memcpy(first, f->d, n);
    push_cp(0, P_LCP, PPP_CONF_REQ, 1, with23, sizeof with23); take(0);
    f = find(P_LCP, PPP_CONF_REJ); CHECK(f && f->n == 8 && f->d[4] == 23);
    CHECK(find(P_LCP, PPP_CONF_REQ) == NULL);
    bap_defaults(); cfg.ctx = &S[0];
    ppp_init(&S[0], &cfg); ppp_hdlc_rx_init(&dec[0], PPP_HDLC_BUF);
    ppp_lower_up(&S[0]); take(0);
    f = find(P_LCP, PPP_CONF_REQ); CHECK(f && f->n == n && !memcmp(f->d, first, n));
    /* a wrong length is rejected; the client has shown the option, though */
    push_cp(0, P_LCP, PPP_CONF_REQ, 1, odd, sizeof odd); take(0);
    f = find(P_LCP, PPP_CONF_REJ); CHECK(f && f->d[4] == 23);
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK(f && f->n == n + 4 && f->d[1] != first[1] && f->d[n] == 23 && f->d[n + 1] == 4 && f->d[n + 2] == 0 && f->d[n + 3] == 1);
    push_cp(0, P_LCP, PPP_CONF_REQ, 2, with23, sizeof with23); take(0);
    CHECK(find(P_LCP, PPP_CONF_ACK) != NULL && find(P_LCP, PPP_CONF_REQ) == NULL);
    /* rejected all the same: it is left out */
    push_cp(0, P_LCP, PPP_CONF_REJ, S[0].lcp.req_id, with23 + 4, 4); take(0);
    f = find(P_LCP, PPP_CONF_REQ); CHECK(f && f->n == n);

    /* not agreed, or a user with one link: BACP and BAP are unknown */
    bap_defaults(); peer.bap = 0; bap_one();
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_REQ, 1, bacp, 6); push_cp(0, PPP_PROTO_BAP, 1, 1, modem, 5); take(0);
    CHECK_EQ_I(n_out, 2); CHECK(out[0].d[0] == 8 && out[1].d[0] == 8);
    bap_defaults(); max_links = 1; bap_one();
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_REQ, 1, bacp, 6); take(0);
    CHECK((f = find(P_LCP, 8)) != NULL && f->d[4] == 0xc0 && f->d[5] == 0x2b);
    CHECK_EQ_I(bap_n, 0);
}

static void test_bacp(void)
{
    static const uint8_t zero[] = { 1, 6, 0, 0, 0, 0 }, ones[] = { 1, 6, 255, 255, 255, 255 }, other_opt[] = { 9, 3, 1, 1, 6, 0, 0, 0, 7 };
    static const uint8_t nak[] = { 1, 6, 0, 0, 1, 2 };
    frame_t *f;

    bap_defaults(); bap_one();
    CHECK_EQ_I(S[0].own.bacp.state, PPP_FSM_INITIAL);       /* nothing before the client's request */
    CHECK(bacp_up(0) == 0xffffffffu);
    cfg.caller = 1; bap_one(); CHECK(bacp_up(0) == 1); cfg.caller = 0;
    bap_one();
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_REQ, 1, zero, 6); take(0);
    f = find(PPP_PROTO_BACP, PPP_CONF_NAK); CHECK(f && f->n == 10 && f->d[4] == 1 && memcmp(f->d + 6, zero + 2, 4));
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_REQ, 2, ones, 6); take(0);
    f = find(PPP_PROTO_BACP, PPP_CONF_NAK); CHECK(f && memcmp(f->d + 6, ones + 2, 4));
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_REQ, 3, other_opt, 9); take(0);
    f = find(PPP_PROTO_BACP, PPP_CONF_REJ); CHECK(f && f->n == 7 && f->d[4] == 9);
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_NAK, S[0].own.bacp.req_id, nak, 6); take(0);
    f = find(PPP_PROTO_BACP, PPP_CONF_REQ); CHECK(f && !memcmp(f->d + 4, nak, 6));
    push_cp(0, PPP_PROTO_BACP, PPP_CONF_REJ, S[0].own.bacp.req_id, nak, 6); take(0);
    f = find(PPP_PROTO_BACP, PPP_CONF_REQ); CHECK(f && f->n == 4);
    /* BAP before it is open: silence */
    CHECK_EQ_I(bap_ask(0, 1, 1, modem, 5, &f), -1); CHECK_EQ_I(n_out, 0);
    /* and after it was closed */
    bap_one(); (void)bacp_up(0);
    CHECK_EQ_I(bap_ask(0, 1, 1, modem, 5, &f), PPP_BAP_ACK);
    push_cp(0, PPP_PROTO_BACP, PPP_TERM_REQ, 9, NULL, 0); take(0);
    CHECK(find(PPP_PROTO_BACP, PPP_TERM_ACK) != NULL);
    CHECK_EQ_I(bap_ask(0, 1, 2, modem, 5, &f), -1);
    CHECK_EQ_I(status(0)->ip_up, 1);
    /* the client has no BAP after all: the link goes on */
    bap_one(); (void)bacp_up(0);
    { static const uint8_t r[] = { 0xc0, 0x2d, 2, 1, 0, 5, 0 }; push_cp(0, P_LCP, 8, 9, r, sizeof r); }
    CHECK(!ppp_bacp_open(&S[0])); CHECK_EQ_I(status(0)->ip_up, 1);
}

static void test_bap_call(void)
{
    static const uint8_t isdn[] = { 1, 5, 0, 64, 1 }, quiet[] = { 1, 5, 0, 56, 4, 3, 2 }, longer[] = { 1, 7, 0, 56, 4, 9, 9, 99, 3, 1 };
    static const uint8_t delta[] = { 2, 9, 1, 3, 1, 2, 3, '2' }, bad[] = { 1, 5, 0, 56 };
    static const uint8_t wants[] = { 1, 5, 0, 56, 4, 2, 12, 1, 3, 4, 2, 7, '5', '5', '1', '2', '3', 2, 7, 2, 5, '7', '7', '8' };
    uint8_t ip[1700], pad[] = { 1, 7, 0, 9, 1, 5, 0, 56, 4, 0, 0, 0 };
    frame_t *f;
    int k;

    bap_defaults(); bap_one(); (void)bacp_up(0);
    CHECK_EQ_I(bap_ask(0, 1, 1, modem, 5, &f), PPP_BAP_ACK);
    CHECK(f && f->n == 13 && !memcmp(f->d + 5, (const uint8_t[]){ 2, 8, 1, 3, 1, 2, 3, '2' }, 8));
    CHECK_EQ_I(bap_n, 1);
    /* the same again: the same answer, and nobody is asked */
    bap_code = PPP_BAP_NAK;
    CHECK_EQ_I(bap_ask(0, 1, 1, modem, 5, &f), PPP_BAP_ACK); CHECK(f && f->n == 13); CHECK_EQ_I(bap_n, 1);
    CHECK_EQ_I(bap_ask(0, 1, 2, modem, 5, &f), PPP_BAP_NAK); CHECK(f && f->n == 5); CHECK_EQ_I(bap_n, 2);
    /* much later it is a new one */
    for (k = 0; k < 95; k++) tick(1000);
    bap_code = PPP_BAP_REJ;
    CHECK_EQ_I(bap_ask(0, 1, 2, modem, 5, &f), PPP_BAP_REJ); CHECK_EQ_I(bap_n, 3);
    bap_code = PPP_BAP_ACK;
    CHECK_EQ_I(bap_ask(0, 1, 3, quiet, 7, &f), PPP_BAP_ACK); CHECK(f && f->n == 5);
    CHECK_EQ_I(bap_ask(0, 1, 4, longer, 10, &f), PPP_BAP_ACK); CHECK(f && f->n == 13);
    CHECK_EQ_I(bap_ask(0, 1, 5, isdn, 5, &f), PPP_BAP_NAK); CHECK(f && f->n == 5); CHECK(bap_settled);
    /* padding behind the Length; a Length and an option that are too long */
    push(0, PPP_PROTO_BAP, pad, sizeof pad); take(0); CHECK((f = find(PPP_PROTO_BAP, 2)) != NULL && f->d[1] == 7);
    pad[3] = 200; pad[1] = 8; push(0, PPP_PROTO_BAP, pad, sizeof pad); take(0); CHECK_EQ_I(n_out, 0);
    CHECK_EQ_I(bap_ask(0, 1, 9, bad, 4, &f), -1);
    push(0, PPP_PROTO_BAP, pad, 3); push(0, PPP_PROTO_BAP, pad, 0); take(0); CHECK_EQ_I(n_out, 0);
    /* answers that nobody asked for, and types that do not exist */
    for (k = 0; k < 256; k++) if (k > 7 || !(k & 1)) push_cp(0, PPP_PROTO_BAP, (uint8_t)k, 50, delta, 0);
    take(0); CHECK_EQ_I(n_out, 0);
    /* the longest number, every octet escaped, in front of the data that waits */
    bap_number = "12345678901234567890"; bap_unique = 20;
    for (k = 0; k < 3; k++) CHECK_EQ_I(ppp_send_ip(&S[0], ip, mkp((uint32_t)(k + 1) * 5, ip)), 0);
    push_cp(0, PPP_PROTO_BAP, 1, 10, modem, 5);
    { size_t w = ppp_output_pending(&S[0]); take(0); CHECK(w > 4000); }
    CHECK((f = find(PPP_PROTO_BAP, 2)) != NULL && f->n == 32 && !memcmp(f->d + 12, bap_number, 20));

    /* a Callback-Request and its numbers */
    CHECK_EQ_I(bap_ask(0, 3, 11, wants, sizeof wants, &f), PPP_BAP_ACK); CHECK(f && f->n == 5);
    CHECK(!strcmp(bap_given, "4:55123 0:778 "));
    CHECK_EQ_I(bap_ask(0, 3, 12, modem, 5, &f), PPP_BAP_ACK); CHECK(!strcmp(bap_given, ""));
    /* no owner: refused for good */
    cfg.bap_cb = NULL; bap_one(); (void)bacp_up(0);
    CHECK_EQ_I(bap_ask(0, 1, 1, modem, 5, &f), PPP_BAP_REJ);
    CHECK_EQ_I(bap_ask(0, 3, 2, modem, 5, &f), PPP_BAP_REJ);
}

/* the order in the transmit buffer: behind the frame that is going out */
static void test_bap_order(void)
{
    uint8_t ip[1700];
    int k, before;
    frame_t *f;

    bap_defaults(); bap_one(); (void)bacp_up(0);
    bap_number = "12345678901234567890"; bap_unique = 20;
    for (k = 0; k < 4; k++) CHECK_EQ_I(ppp_send_ip(&S[0], ip, mkp((uint32_t)k * 5, ip)), 0);
    before = c_ip; n_out = 0;
    pull(0, 10);
    push_cp(0, PPP_PROTO_BAP, 1, 1, modem, 5);
    while (!(f = find(PPP_PROTO_BAP, 2)) && ppp_output_pending(&S[0])) pull(0, 1);
    CHECK(f != NULL && c_ip - before == 1);
    pull(0, 9999); CHECK_EQ_I(c_ip - before, 4); CHECK_EQ_I(c_ip_bad, 0);
}

static void test_bap_status(void)
{
    frame_t *f;
    static const uint8_t ok[] = { 0 }, how[] = { 6, 4, 17, 1 };
    int k, n;

    bap_defaults(); bap_one(); (void)bacp_up(0);
    ppp_bap_called(&S[0], 0); take(0); CHECK_EQ_I(n_out, 0);        /* none was promised */
    CHECK_EQ_I(bap_ask(0, 3, 40, modem, 5, &f), PPP_BAP_ACK);
    ppp_bap_called(&S[0], 19); take(0);
    f = find(PPP_PROTO_BAP, 7);
    CHECK(f && f->n == 8 && f->d[1] == 40 && !memcmp(f->d + 4, (const uint8_t[]){ 6, 4, 19, 0 }, 4));
    /* again until it is answered */
    tick(2990); take(0); CHECK_EQ_I(n_out, 0);
    tick(20); take(0); CHECK((f = find(PPP_PROTO_BAP, 7)) != NULL && f->d[1] == 40);
    push_cp(0, PPP_PROTO_BAP, 8, 41, ok, 1); tick(3000); take(0); CHECK(find(PPP_PROTO_BAP, 7) != NULL);
    push_cp(0, PPP_PROTO_BAP, 8, 40, ok, 1); tick(9000); take(0); CHECK_EQ_I(n_out, 0);
    ppp_bap_called(&S[0], 0); take(0); CHECK_EQ_I(n_out, 0);        /* told once */
    /* ten times in all */
    CHECK_EQ_I(bap_ask(0, 3, 42, modem, 5, &f), PPP_BAP_ACK);
    ppp_bap_called(&S[0], 255); take(0);
    for (n = find(PPP_PROTO_BAP, 7) != NULL, k = 0; k < 30; k++) { tick(3000); take(0); n += find(PPP_PROTO_BAP, 7) != NULL; }
    CHECK_EQ_I(n, 10);
    /* the client's own */
    CHECK_EQ_I(bap_ask(0, 7, 43, how, 4, &f), PPP_BAP_ACK);
    CHECK(f && f->n == 5); CHECK(bap_type == 7 && bap_status == 17 && bap_settled);
    CHECK_EQ_I(bap_ask(0, 7, 44, NULL, 0, &f), PPP_BAP_ACK);
}

static void test_bap_two(void)
{
    static const uint8_t first[] = { 5, 4, 0, 1 }, second[] = { 5, 4, 0, 2 }, none[] = { 5, 4, 0, 3 };
    uint8_t ip[1700];
    frame_t *f;
    int k;
    uint32_t id = 100;

    bap_defaults(); bap_one(); (void)bacp_up(0);
    CHECK_EQ_I(bap_ask(0, 5, 1, first, 4, &f), PPP_BAP_FULL_NAK);
    lcp(1); login(1); CHECK_EQ_I(status(1)->links, 2);
    CHECK_EQ_I(bap_ask(0, 1, 2, modem, 5, &f), PPP_BAP_FULL_NAK);
    CHECK_EQ_I(bap_ask(0, 3, 3, modem, 5, &f), PPP_BAP_FULL_NAK);
    /* idle: either may go */
    ppp_set_line(&S[0], 33600, 0); ppp_set_line(&S[1], 33600, 0);
    for (k = 0; k < 25; k++) { tick(1000); pull(0, 9999); pull(1, 9999); }
    CHECK_EQ_I(bap_ask(0, 5, 4, second, 4, &f), PPP_BAP_ACK);
    CHECK_EQ_I(bap_ask(0, 5, 5, first, 4, &f), PPP_BAP_ACK);
    CHECK_EQ_I(bap_ask(0, 5, 6, none, 4, &f), PPP_BAP_NAK);
    CHECK_EQ_I(bap_ask(0, 5, 7, NULL, 0, &f), PPP_BAP_NAK);
    /* 6000 octets a second need both */
    for (k = 0; k < 250; k++) {
        if (k % 5 < 4) (void)ppp_send_ip(&S[0], ip, mkp(5 * id++, ip));
        tick(200); pull(0, 9999); pull(1, 9999);
    }
    CHECK_EQ_I(bap_ask(0, 5, 8, second, 4, &f), PPP_BAP_NAK);
    /* the first link goes: BACP stays open on the other, and a request that came on
     * the first has its answer there */
    CHECK_EQ_I(bap_ask(0, 1, 9, modem, 5, &f), PPP_BAP_FULL_NAK);
    hang(0);
    CHECK_EQ_I(status(1)->links, 1); CHECK(ppp_bacp_open(&S[1])); CHECK(!ppp_bacp_open(&S[0]));
    CHECK_EQ_I(bap_ask(1, 1, 10, modem, 5, &f), PPP_BAP_ACK);
    CHECK_EQ_I(bap_ask(1, 3, 11, modem, 5, &f), PPP_BAP_ACK);
    ppp_bap_called(&S[1], 0); take(1); CHECK(find(PPP_PROTO_BAP, 7) != NULL);
    push_cp(1, PPP_PROTO_BACP, PPP_CONF_REQ, 60, (const uint8_t[]){ 1, 6, 0, 0, 0, 5 }, 6); take(1);
    CHECK(find(PPP_PROTO_BACP, PPP_CONF_REQ) != NULL && find(PPP_PROTO_BACP, PPP_CONF_ACK) != NULL);
    /* and the port that is free again takes a new link */
    lcp(0); login(0); CHECK_EQ_I(status(0)->links, 2);
    CHECK_EQ_I(status(0)->phase, PPP_PHASE_NETWORK);
}

/* the trace has the numbers and not the text of a Reason */
static uint8_t seen[64]; static size_t seen_n;
static int bap_seen[2][2];              /* BAP packets in a link's trace, in and out */
static void on_bap_trace(void *ctx, int o, uint32_t ms, uint16_t proto, const uint8_t *p, size_t n, size_t len)
{
    (void)ms; (void)len;
    if (proto == PPP_PROTO_BAP) bap_seen[ctx == &S[1]][o]++;
    if (proto == PPP_PROTO_BAP && !o) { memcpy(seen, p, n); seen_n = n; }
}
static void test_bap_trace(void)
{
    static const uint8_t why[] = { 1, 5, 0, 56, 4, 4, 6, 't', 'e', 'x', 't' }, r[] = { 0, 4, 5, 'a', 'b', 'c' };
    frame_t *f;
    bap_defaults(); cfg.trace = on_bap_trace; bap_one(); (void)bacp_up(0);
    CHECK_EQ_I(bap_ask(0, 1, 1, why, sizeof why, &f), PPP_BAP_ACK);
    CHECK_EQ_I(seen_n, 9);
    push_cp(0, PPP_PROTO_BAP, 2, 1, r, sizeof r); CHECK_EQ_I(seen_n, 5);
    push_cp(0, PPP_PROTO_BAP, 2, 1, NULL, 0); CHECK_EQ_I(seen_n, 4);
    push_cp(0, PPP_PROTO_BAP, 3, 1, modem, 5); CHECK_EQ_I(seen_n, 9);
    /* one link has it once. With two, both have the request and its answer, whichever it came on. */
    memset(bap_seen, 0, sizeof bap_seen); (void)bap_ask(0, 1, 2, modem, 5, &f); CHECK(bap_seen[0][0] == 1 && bap_seen[0][1] == 1 && !bap_seen[1][0] && !bap_seen[1][1]);
    pair(); (void)bacp_up(0);
    memset(bap_seen, 0, sizeof bap_seen); push_cp(1, PPP_PROTO_BAP, 5, 3, (const uint8_t[]){ 5, 4, 0, 2 }, 4); tick(10); take(0); take(1);
    CHECK(bap_seen[0][0] == 1 && bap_seen[0][1] == 1 && bap_seen[1][0] == 1 && bap_seen[1][1] == 1);
    cfg.trace = NULL;
}

int main(void)
{
    int i;
    for (i = 0; i < 16; i++) { key_s[i] = (uint8_t)(i * 5 + 1); key_r[i] = (uint8_t)(i * 3 + 101); }
    test_options();
    test_join();
    test_join_lens();
    test_memory();
    test_first();
    test_down();
    test_up();
    test_stuck();
    test_retrain();
    test_late();
    test_load();
    test_relogin();
    test_names();
    test_inside();
    test_trace();
    test_drop();
    test_mru();
    test_mrru();
    test_long();
    test_end();
    test_random();
    test_bap_option();
    test_bacp();
    test_bap_call();
    test_bap_order();
    test_bap_status();
    test_bap_two();
    test_bap_trace();
    restart();
    T_REPORT("test_mp");
}
