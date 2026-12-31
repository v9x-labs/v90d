/* Multilink (RFC 1990), session level: two server links are driven by one
 * scripted client. It cuts its packets as a test says and is strict with
 * what it receives. The lines carry a number of octets each millisecond. */
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "any_fcs.h"
#include "ppp.h"
#include "gen.h"
#include "far_mppx.h"

#define OUR_IP  PPP_IP4(10, 0, 0, 1)
#define P_LCP   PPP_PROTO_LCP
#define B 0x80u
#define E 0x40u

static ppp_t S[2];
/* inject: what CCP agrees. 1: MPPE, 2: MPPC inside MPPE, 3: Deflate */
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
} peer_t;
static peer_t peer = { 1500, 0, 0, { 3, 2, 0, 0, 0, 0, 1 }, 7, "alice", 0 };

typedef struct { uint16_t proto; size_t n; uint8_t d[1600]; } frame_t;
#define MAXF 24
static frame_t out[MAXF];       /* what a link has sent, without its fragments */
static int n_out;
static ppp_hdlc_rx_t dec[2];
static any_rx_t any[2];
static uint8_t alt[2];         /* option 9 of each link, 0 = not asked for */
static int fcs_got[2][3];      /* frames with 0, 2 and 4 octets of FCS */
static int rx_short[2], tx_short[2];
static uint32_t rx_any[2], rx_last[2];      /* fragments seen on the link, the last number */
static uint32_t rx_octets[2];
static uint32_t c_seq;          /* the client's next number */
static uint8_t pad;             /* it asks for Self-Describing-Padding with this maximum */
static uint8_t compound;        /* and for Compound-Frames */
static unsigned pads;           /* frames that came with one */

/* fragments kept by number until their packet is whole */
#define KEEP 4096
static struct { uint8_t have, flags; uint16_t n; uint8_t d[1600]; } keep[KEEP];
static uint32_t c_next;
static int c_bad, c_ip, c_ip_bad, c_last_id;
static far_t f_tx, f_rx;
static int crypt;               /* inject, once CCP is up */
static ppp_deflate_enc_t z_tx;
static ppp_deflate_dec_t z_rx;
static uint8_t z_win[PPP_DEFLATE_WSIZE];
static unsigned z_tx_seq, z_rx_seq;

/* packet k: 24 octets and more, all made from k; two in three shrink when
 * the test compresses */
static int escaped;             /* its octets are all escaped */
static size_t mkp(uint32_t k, uint8_t *p)
{
    gen_t g = { k * 2654435761u + 1 };
    size_t n = 24 + gen_u32(&g) % 1473, i;

    if (k % 5 == 0) n = 1496;
    if (k % 5 == 1) n = 24 + k % 40;
    for (i = 0; i < n; i++) p[i] = (uint8_t)(gen_u32(&g) >> 9 & (inject >= 2 && k % 3 ? 3 : 255));
    if (escaped)
        for (i = 0; i < n; i++) p[i] = (uint8_t)(p[i] & 0x1f);
    p[0] = 0x45; p[9] = 17;
    p[4] = (uint8_t)(k >> 24); p[5] = (uint8_t)(k >> 16); p[6] = (uint8_t)(k >> 8); p[7] = (uint8_t)k;
    return n;
}
static int right(const uint8_t *p, size_t n, int *id)
{
    static uint8_t want[1600];
    *id = (int)((unsigned)p[4] << 24 | (unsigned)p[5] << 16 | (unsigned)p[6] << 8 | p[7]);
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
    } else if (proto == PPP_PROTO_COMP && crypt) {
        int r = far_recv(&f_rx, d, n, t);
        if (r < 2 || t[1] != 0x21) { c_bad++; return; }
        d = t + 2; n = (size_t)r - 2; proto = PPP_PROTO_IP;
    }
    CHECK_EQ_I(proto, PPP_PROTO_IP);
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
            if (n > 1510) { c_bad++; return; }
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
        const uint8_t *b = alt[i] ? any[i].buf : dec[i].buf;
        size_t len;
        if (alt[i]) {
            int kind = any_rx_byte(&any[i], w[k]);
            if (kind < 0) continue;
            fcs_got[i][kind / 2]++;
            len = any[i].len;
        } else {
            if (!ppp_hdlc_rx_byte(&dec[i], w[k])) continue;
            fcs_got[i][1]++;
            len = dec[i].len;
        }
        if (ppp_hdlc_parse(b, len, 1, 1, &f.proto, &off) != 0) continue;
        f.n = len - off;
        memcpy(f.d, b + off, f.n);
        if (pad && (f.proto == PPP_PROTO_MP || f.proto == PPP_PROTO_COMP || (alt[i] && compound && S[i].tx_compound))) {
            uint8_t v = f.d[f.n - 1];
            CHECK(f.n <= S[i].pend_mru);
            if (alt[i] && compound) CHECK_EQ_I(v, 1);
            if (v && v <= pad) { CHECK_EQ_I(v, 1); f.n--; pads++; }
        }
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
    memcpy(p + 4, d, n);
    push(i, proto, p, n + 4);
}

/* one fragment from the client */
static void frag(int i, uint32_t seq, unsigned flags, const uint8_t *d, size_t n)
{
    uint8_t f[1600];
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
    max_links = 2; inject = crypt = 0; pad = compound = 0;
    peer = (peer_t){ 1500, 0, 0, { 3, 2, 0, 0, 0, 0, 1 }, 7, "alice", 0 };
}

/* the carrier and LCP of link i, up to the login */
static void lcp(int i)
{
    uint8_t o[64] = { 5, 6, 1, 2, 3, (uint8_t)(4 + i), 7, 2, 8, 2 };
    size_t n = 10;
    frame_t *f;

    cfg.ctx = &S[i];
    cfg.peer_ip = PPP_IP4(10, 0, 0, 2 + i);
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
    f = find(P_LCP, PPP_CONF_REQ);
    CHECK(f != NULL);
    if (!f) return;
    push_cp(i, P_LCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    if (peer.mru) { o[n++] = 1; o[n++] = 4; o[n++] = (uint8_t)(peer.mru >> 8); o[n++] = (uint8_t)peer.mru; }
    if (peer.mrru) { o[n++] = 17; o[n++] = 4; o[n++] = (uint8_t)(peer.mrru >> 8); o[n++] = (uint8_t)peer.mrru; }
    if (alt[i]) { o[n++] = 9; o[n++] = 3; o[n++] = alt[i]; }
    if (peer.shortseq) { o[n++] = 18; o[n++] = 2; }
    if (pad) { o[n++] = 10; o[n++] = 3; o[n++] = pad; }
    if (compound) { o[n++] = 15; o[n++] = 2; }
    rx_short[i] = peer.shortseq;
    if (peer.disc_n) { o[n++] = 19; o[n++] = (uint8_t)(peer.disc_n + 2); memcpy(o + n, peer.disc, peer.disc_n); n += peer.disc_n; }
    push_cp(i, P_LCP, PPP_CONF_REQ, 1, o, n);
    pull(i, 9999);
    CHECK(find(P_LCP, PPP_CONF_ACK) != NULL);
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
        uint8_t o[6] = { 18, 6, 0, 0, 0, (uint8_t)(inject == 2 ? 0x41 : 0x40) };
        if (inject == 3) push_cp(i, PPP_PROTO_CCP, PPP_CONF_REQ, 1, deflate, 4);
        else push_cp(i, PPP_PROTO_CCP, PPP_CONF_REQ, 1, o, 6);
        if (inject != 3) n_out = 0;     /* our request for Deflate came with IPCP's */
        pull(i, 9999);
        CHECK((f = find(PPP_PROTO_CCP, PPP_CONF_REQ)) != NULL && find(PPP_PROTO_CCP, PPP_CONF_ACK) != NULL);
        if (f) push_cp(i, PPP_PROTO_CCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
        far_begin(&f_tx, key_r, 16, PPP_MPPE_FORCE_NONE, f && (f->d[6] & 1));
        far_begin(&f_rx, key_s, 16, PPP_MPPE_FORCE_NONE, 0);
        f_rx.mppc = inject == 2;
        ppp_deflate_enc_init(&z_tx, PPP_DEFLATE_RX_MAX_WBITS, NULL);
        ppp_deflate_dec_init(&z_rx, z_win, 15);
        z_tx_seq = z_rx_seq = 0;
        crypt = inject;
    }
    pull(i, 9999);
    CHECK_EQ_I(status(i)->ip_up, 1);
    CHECK_EQ_I(status(i)->comp_tx, inject == 3 ? PPP_COMP_DEFLATE : inject ? PPP_COMP_MPPE : PPP_COMP_NONE);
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
    cfg.comp = what == 2 ? PPP_COMP_MPPC : what == 3 ? PPP_COMP_DEFLATE : 0;
}

static void hang(int i) { ppp_lower_down(&S[i]); up_[i] = 0; }

/* ---- the tests ---- */

static void test_options(void)
{
    static const uint8_t want[] = { 17, 4, 0x05, 0xdc, 19, 9, 3, 2, 0, 0, 0, 0, 9 };
    static const uint8_t ask[] = { 17, 4, 0x05, 0xdc, 18, 2, 19, 3, 0 };
    static const uint8_t small[] = { 17, 4, 0, 20 }, big[] = { 17, 4, 0x06, 0x4e }, rej[] = { 17, 4, 0x05, 0xdc };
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
    /* Naks of the MRRU upwards: still 1500, then no more */
    for (k = 0; k < 4; k++) {
        push_cp(0, P_LCP, PPP_CONF_NAK, S[0].lcp.req_id, big, 4);
        CHECK_EQ_I(S[0].w_mrru, k < 3 ? 1500 : 0);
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
    static uint8_t t[1600] = { 0x21 };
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
    static uint8_t p[1600];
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

/* the client takes pads off fragments and compressed packets */
static void test_pad(void)
{
    static const struct { uint8_t pad; int enc, sh; unsigned mru; } t[] = {
        { 1, 0, 0, 0 }, { 8, 0, 1, 300 }, { 255, 1, 0, 0 }, { 8, 2, 1, 128 }, { 255, 3, 0, 300 }, { 255, 0, 1, 576 } };
    static uint8_t p[1600];
    unsigned k;

    for (k = 0; k < sizeof t / sizeof t[0]; k++) {
        uint32_t id = 1;
        int sent = 0;
        defaults();
        with(t[k].enc); peer.shortseq = t[k].sh; peer.mru = t[k].mru; pad = t[k].pad; pads = 0;
        pair();
        down(&id, 400, 6, 4);
        CHECK_EQ_I(c_ip, 400); CHECK_EQ_I(c_ip_bad, 0); CHECK_EQ_I(c_bad, 0); CHECK(pads > 0);
        /* one link without fragments: a packet goes whole or is refused */
        restart(); peer.mrru = 0; pads = 0;
        lcp(0); login(0); ipcp(0);
        for (id = 1; id < 1200; id++) {
            int r = ppp_send_ip(&S[0], p, mkp(id, p));
            CHECK(r == 0 || r == PPP_ERR_SIZE);
            sent += r == 0;
            pull(0, 9999); tick(1000);
        }
        CHECK(sent > 50); CHECK_EQ_I(c_ip, sent); CHECK_EQ_I(c_ip_bad, 0); CHECK_EQ_I(c_bad, 0);
        CHECK(t[k].enc ? pads > 0 : pads == 0);
    }
}

/* the joined link carries nothing before the first has had its fragment,
 * and before the client has used it or a second has passed */
static void test_first(void)
{
    static uint8_t p[1600];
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

typedef struct { int pkt; uint32_t seq; unsigned flags; size_t n; uint8_t d[1600]; } piece_t;
static piece_t q[2][4000];
static int qn[2];

/* packets first..first+n-1 cut in pieces and queued on the links */
static void cut(gen_t *g, uint32_t first, int n, const size_t size[2], int empty)
{
    static uint8_t p[1600], t[1600];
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
            static uint8_t in[1600];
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

/* each link has the FCS that was agreed on it, and no fragment is without one */
static void test_fcs(void)
{
    static const uint8_t t[][2] = { { 4, 0 }, { 0, 4 }, { 5, 3 }, { 4, 5 }, { 1, 2 }, { 7, 4 } };
    unsigned k, i;

    for (k = 0; k < 36; k++) {
        const unsigned e = k / 6 % 3;
        uint32_t id = 0;

        defaults(); with((int)(e == 2 ? 3 : e));
        if (k >= 18) { pad = 8; compound = 1; }
        memcpy(alt, t[k % 6], 2);
        memset(any, 0, sizeof any);
        pair();
        memset(fcs_got, 0, sizeof fcs_got);
        down(&id, 200, 4, 4);
        CHECK_EQ_I(c_ip, 200); CHECK_EQ_I(c_bad, 0); CHECK_EQ_I(c_ip_bad, 0);
        for (i = 0; i < 2; i++) {
            const int is32 = (alt[i] & 6) == 4;
            CHECK_EQ_I(fcs_got[i][0], 0); CHECK_EQ_I(fcs_got[i][is32 ? 1 : 2], 0); CHECK(fcs_got[i][is32 ? 2 : 1] > 50);
        }
        CHECK_EQ_I(status(0)->counters.tx_dropped, 0);
        alt[0] = alt[1] = 0;
    }
}

/* the longest packet with every octet escaped, with just the room left that is
 * asked for: it goes out whole, and the room counts the 32-bit FCS */
static void test_fcs_room(void)
{
    static uint8_t p[1600];
    static ppp_t was[2];
    size_t q, most[3], n;
    unsigned k, e;

    for (e = 0; e < 2; e++) {
        for (k = 0; k < 3; k++) {
            defaults(); with(e ? 1 : 0);
            escaped = 1;
            alt[0] = alt[1] = k ? 4 : 2;
            if (k == 2) { pad = 8; compound = 1; }
            memset(any, 0, sizeof any);
            pair();
            tick(1000); pull(0, 9999); pull(1, 9999);
            n_out = 0;
            n = mkp(5, p);
            CHECK_EQ_I(n, 1496);
            memcpy(was, S, sizeof S);
            for (q = PPP_TX_BUF; q > 0; q--) {
                memcpy(S, was, sizeof S);
                for (int i = 0; i < 2; i++) {
                    S[i].tx_head = 0; S[i].tx_tail = q;
                    memset(S[i].txbuf, PPP_FLAG, q);
                }
                if (ppp_send_ip(&S[0], p, n) == 0) break;
            }
            CHECK(q > 3000);
            most[k] = q;
            pull(0, 9999); pull(1, 9999);
            CHECK_EQ_I(c_ip, 1); CHECK_EQ_I(c_ip_bad, 0); CHECK_EQ_I(c_bad, 0);
            CHECK_EQ_I(status(0)->counters.tx_dropped, 0);
            alt[0] = alt[1] = 0;
            escaped = 0;
        }
        CHECK(most[0] - most[1] >= 4 && (most[0] - most[1]) % 4 == 0);
        CHECK(most[2] <= most[1]);
    }
}

/* one link silent for good, a number that never comes, numbers that start
 * elsewhere or over again, more than the buffer holds */
static void test_stuck(void)
{
    static uint8_t t[1600];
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
    static uint8_t t[1600] = { 0x21 };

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
    static uint8_t t[1600];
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
    static uint8_t t[1600];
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
        { 576, 0, 0, 576, 0 } };
    static uint8_t p[1600];
    unsigned k;

    for (k = 0; k < sizeof t / sizeof t[0]; k++) {
        uint32_t id = 1, was;
        int most = (int)t[k].want, turn;

        defaults(); restart();
        peer.mru = t[k].mru; peer.mrru = t[k].mrru; with(t[k].enc);
        lcp(0); login(0); ipcp(0);
        CHECK_EQ_I(ppp_session_mru(&S[0]), most);
        CHECK_EQ_I(ppp_link_mss(&S[0]), most - 40 - (t[k].enc == 1 || t[k].enc == 2 ? PPP_MPPE_OVERHEAD : 0));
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
    static uint8_t t[1600];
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
    static uint8_t t[1600];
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
    test_pad();
    test_up();
    test_fcs_room();
    test_stuck();
    test_retrain();
    test_relogin();
    test_names();
    test_fcs();
    test_inside();
    test_trace();
    test_drop();
    test_mru();
    test_end();
    test_random();
    restart();
    T_REPORT("test_mp");
}
