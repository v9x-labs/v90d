/* CCP (RFC 1962) and the compressed data path, session level: the server
 * is driven by a scripted peer with hand-built frames, and what it sends
 * is checked octet by octet. The peer's side of the data is done with the
 * coders of ppp_deflate.c, ppp_mppc.c and ppp_bsd.c, which test_deflate,
 * test_mppc, test_bsd and zlib_check.py verify on their own. */
#include <string.h>
#include "test.h"
#include "ppp.h"
#include "ppp_vj.h"
#include "ppp_md5.h"
#include "gen.h"
#include "far_mppx.h"
#include "far_step.h"

#define OUR_IP   PPP_IP4(10, 0, 0, 1)
#define PEER_IP  PPP_IP4(10, 0, 0, 2)
#define P_CCP    PPP_PROTO_CCP
#define P_COMP   PPP_PROTO_COMP
#define RESET_REQ 14
#define RESET_ACK 15

static ppp_t S;

/* MPPE keys injected after ppp_init (this harness authenticates with PAP,
 * which does not derive them; MS-CHAPv2 would). inject_mppe turns it on. */
static int inject_mppe;
static uint8_t inj_must, inj_lens;   /* with them: what the login says of encryption */
static int peer_vj;          /* the peer asks for VJ header compression in IPCP */
static uint8_t inj_s[16], inj_r[16];

/* test data: IP packets with a moving 40-octet header in front of the
 * payload; the random kind is random throughout (it must not compress) */
static uint32_t pk_seq;
#define gen_init(g, seed) ((g)->s = (seed))
#define gen_next(g) (gen_u32(g) >> 8)
static void mk(gen_t *g, int kind, uint8_t *p, size_t n)
{
    if (n >= 40 && kind != GEN_RANDOM) {
        gen_packet(g, kind, pk_seq, p, n);
        pk_seq += (uint32_t)n;
    } else {
        gen_fill(g, kind, p, n);
    }
}

/* ---- capture of what the server transmits ---- */
typedef struct {
    uint16_t proto;
    size_t   n;
    uint8_t  d[1600];
} frame_t;
#define MAXF 24
static frame_t out[MAXF];
static int n_out;
static ppp_hdlc_rx_t dec;
static uint8_t wire[PPP_TX_BUF];
static size_t wire_n;
static frame_t scr;                 /* the server's latest CCP Configure-Request */
static int scr_new;

static uint8_t peer_pad;            /* the peer asks for Self-Describing-Padding with this maximum */
static unsigned pads, plain_ends;   /* compressed frames with one pad octet, and with none */

/* As RFC 1570 2.2 has a receiver do it: the last octet says how many are
 * padding, 1, 2, 3 and so on. We never need more than one. */
static void unpad(frame_t *f)
{
    uint8_t v = f->n ? f->d[f->n - 1] : 0;
    CHECK(f->n <= S.pend_mru);
    if (v < 1 || v > peer_pad) { plain_ends++; return; }
    CHECK_EQ_I(v, 1);
    pads++;
    f->n--;
}

static void pull(void)
{
    n_out = 0;
    wire_n = ppp_output_bytes(&S, wire, sizeof wire);
    for (size_t i = 0; i < wire_n; i++) {
        if (ppp_hdlc_rx_byte(&dec, wire[i]) && n_out < MAXF) {
            frame_t *f = &out[n_out];
            size_t off;
            if (ppp_hdlc_parse(dec.buf, dec.len, 1, 1, &f->proto, &off) == 0) {
                f->n = dec.len - off;
                memcpy(f->d, dec.buf + off, f->n);
                if (peer_pad && f->proto == P_COMP) unpad(f);
                if (f->proto == P_CCP && f->d[0] == PPP_CONF_REQ) {
                    scr = *f;
                    scr_new = 1;
                }
                n_out++;
            }
        }
    }
}

static frame_t *find(uint16_t proto, uint8_t code)
{
    for (int i = 0; i < n_out; i++)
        if (out[i].proto == proto && (code == 0 || out[i].d[0] == code))
            return &out[i];
    return NULL;
}

static int count(uint16_t proto)
{
    int k = 0;
    for (int i = 0; i < n_out; i++)
        if (out[i].proto == proto) k++;
    return k;
}

/* ---- injection ---- */
static void push(uint16_t proto, const uint8_t *d, size_t n)
{
    static uint8_t w[3400];
    uint8_t h[4] = { 0xff, 0x03, (uint8_t)(proto >> 8), (uint8_t)proto };
    size_t k = ppp_hdlc_encode(w, sizeof w, h, 4, d, n, 0xffffffffu, 1);
    ppp_input_bytes(&S, w, k);
}

static void push2(uint16_t proto, const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
    static uint8_t t[1700];
    memcpy(t, a, an);
    memcpy(t + an, b, bn);
    push(proto, t, an + bn);
}

static void push_cp(uint16_t proto, uint8_t code, uint8_t id, const uint8_t *d, size_t n)
{
    uint8_t p[1600];
    p[0] = code; p[1] = id; p[2] = (uint8_t)((n + 4) >> 8); p[3] = (uint8_t)(n + 4);
    if (n) memcpy(p + 4, d, n);
    push(proto, p, n + 4);
}

static uint8_t ip_got[1600];
static size_t ip_len;
static int ip_count;
static void on_ip(void *ctx, const uint8_t *pkt, size_t len)
{
    (void)ctx;
    ip_count++;
    ip_len = len;
    memcpy(ip_got, pkt, len);
}

static const ppp_user_t users[] = { { "alice", "wonderland" } };

static void base_cfg(ppp_config_t *c)
{
    ppp_config_default(c);
    c->auth = PPP_AUTH_PAP;
    c->users = users;
    c->n_users = 1;
    c->our_ip = OUR_IP;
    c->peer_ip = PEER_IP;
    c->seed = 0x1234abcd;
    c->ip_rx = on_ip;
}

static ppp_status_t st;
static ppp_status_t *status(void)
{
    ppp_get_status(&S, &st);
    return &st;
}

static int ends_at_login;      /* the server has to end the link after this login */

/* LCP, PAP and IPCP by hand; the server's first CCP request is left in scr */
static void up_mru(const ppp_config_t *c, unsigned mru)
{
    static const uint8_t pap[] = { 5, 'a','l','i','c','e', 10, 'w','o','n','d','e','r','l','a','n','d' };
    static const uint8_t ip[] = { 3, 6, 10, 0, 0, 2, 2, 6, 0x00, 0x2d, 0x0f, 0x01 };
    uint8_t lcp[13] = { 5, 6, 0x11, 0x22, 0x33, 0x44 };
    size_t n = 6;
    frame_t *cr;

    ppp_init(&S, c);
    if (inject_mppe) {
        S.mppe_have = 1;
        memcpy(S.mppe_send, inj_s, 16);
        memcpy(S.mppe_recv, inj_r, 16);
        memcpy(S.mppe_short_send, inj_s, 8);     /* as MS-CHAPv2 has them (RFC 3079 3.3) */
        memcpy(S.mppe_short_recv, inj_r, 8);
        S.login_mppe = inj_must;
        S.login_lens = inj_lens;
    }
    ppp_hdlc_rx_init(&dec, PPP_HDLC_BUF);
    dec.rx_accm = 0;
    ip_count = 0;
    scr_new = 0;
    ppp_lower_up(&S);
    pull();
    cr = find(PPP_PROTO_LCP, PPP_CONF_REQ);
    CHECK(cr != NULL);
    if (!cr) return;
    push_cp(PPP_PROTO_LCP, PPP_CONF_ACK, cr->d[1], cr->d + 4, cr->n - 4);
    if (mru) { lcp[n++] = 1; lcp[n++] = 4; lcp[n++] = (uint8_t)(mru >> 8); lcp[n++] = (uint8_t)mru; }
    if (peer_pad) { lcp[n++] = 10; lcp[n++] = 3; lcp[n++] = peer_pad; }
    push_cp(PPP_PROTO_LCP, PPP_CONF_REQ, 1, lcp, n);
    push_cp(PPP_PROTO_PAP, 1, 1, pap, sizeof pap);
    pull();
    if (ends_at_login) { CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED); CHECK(!status()->ip_up); return; }
    CHECK_EQ_I(status()->phase, PPP_PHASE_NETWORK);
    cr = find(PPP_PROTO_IPCP, PPP_CONF_REQ);
    CHECK(cr != NULL);
    if (!cr) return;
    push_cp(PPP_PROTO_IPCP, PPP_CONF_ACK, cr->d[1], cr->d + 4, cr->n - 4);
    push_cp(PPP_PROTO_IPCP, PPP_CONF_REQ, 1, ip, peer_vj ? sizeof ip : 6);
    pull();
    CHECK_EQ_I(status()->ip_up, 1);
}

static void up(const ppp_config_t *c) { up_mru(c, 0); }

/* ================================================================== */
/* negotiation, table-driven                                           */

#define O26(w)  26, 4, (uint8_t)((((w) - 8) << 4) | 8), 0
#define O24(w)  24, 4, (uint8_t)((((w) - 8) << 4) | 8), 0
/* the window the server asks for by default: what its decompressor holds */
#define RXW     PPP_DEFLATE_RX_MAX_WBITS
#define OBSD    21, 3, 0x2f
#define O21(b)  21, 3, (uint8_t)(0x20 | (b))
#define OMPPC   18, 6, 0, 0, 0, 1
#define OMPPE   18, 6, 0x01, 0, 0, 0x61   /* MPPC, 40 and 128 bit keys, stateless */

typedef struct {
    char    who;            /* 'P': the peer requests; 'S': the server's request is answered */
    uint8_t n;              /* 'P': options the peer sends; 'S': options the server must have sent */
    uint8_t opts[16];
    uint8_t code;           /* 'P': the reply expected; 'S': the reply given */
    uint8_t rn;             /* its options ('S' with Ack: the request is echoed) */
    uint8_t ropts[16];
} step_t;

typedef struct {
    const char *name;
    unsigned comp;          /* cfg.comp */
    uint8_t  wbits;         /* cfg.deflate_wbits, 0 = default */
    step_t   steps[10];
    unsigned tx, rx;        /* in force at the end */
    unsigned tx_w, rx_w;
    int      opened;
} case_t;

#define BOTH (PPP_COMP_DEFLATE | PPP_COMP_MPPC)
#define ALL  (BOTH | PPP_COMP_BSD)

static const case_t cases[] = {
    { "pppd: deflate 15, deflate-draft 15, bsd", BOTH, 0, {
        { 'P', 11, { O26(15), O24(15), OBSD }, PPP_CONF_REJ, 7, { O24(15), OBSD } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
    { "pppd, the other order on the wire", BOTH, 0, {
        { 'P', 11, { OBSD, O24(15), O26(15) }, PPP_CONF_REJ, 7, { OBSD, O24(15) } },
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
    { "old pppd: the draft number only", BOTH, 0, {
        { 'P', 7, { O24(15), OBSD }, PPP_CONF_REJ, 3, { OBSD } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 4, { O24(15) }, PPP_CONF_ACK, 4, { O24(15) } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
#if PPP_DEFLATE_RX_MAX_WBITS >= 10      /* the cases with window 10 */
    { "pppd with a small window each way", BOTH, 0, {
        { 'P', 4, { O26(9) }, PPP_CONF_ACK, 4, { O26(9) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_NAK, 4, { O26(10) } },
        { 'S', 4, { O26(10) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 9, 10, 1 },
#endif
    { "window 8 is taken as offered", BOTH, 0, {
        { 'P', 4, { O26(8) }, PPP_CONF_ACK, 4, { O26(8) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_NAK, 4, { O26(8) } },
        { 'S', 4, { O26(8) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 8, 8, 1 },
#if PPP_DEFLATE_RX_MAX_WBITS >= 10
    { "our window limited by configuration", BOTH, 10, {
        { 'S', 4, { O26(10) }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, 10, 1 },
    { "a Nak for more window than we have", BOTH, 10, {
        { 'S', 4, { O26(10) }, PPP_CONF_NAK, 4, { O26(15) } },
        { 'S', 4, { O24(10) }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_NONE, PPP_COMP_DEFLATE, 0, 10, 1 },
#endif
    { "a configured window over what the decompressor holds", BOTH, 15, {
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
#if PPP_DEFLATE_RX_MAX_WBITS < 15
    /* a peer that will compress towards us only with more window than our
     * decompressor holds: MPPC that way, or nothing; its own direction and
     * the link are not affected */
    { "a peer that insists on a larger window: MPPC towards us", BOTH, 0, {
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_NAK, 4, { O26(15) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_NAK, 4, { O24(15) } },
        { 'S', 6, { OMPPC }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_MPPC, 15, 0, 1 },
    { "a peer that insists on a larger window, Deflate only", PPP_COMP_DEFLATE, 0, {
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_NAK, 4, { O26(15) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_NAK, 4, { O24(15) } },
        { 'S', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_NONE, 15, 0, 1 },
#endif
    { "Deflate options that are not valid get a Nak", BOTH, 0, {
        { 'P', 4, { 26, 4, 0x79, 0 }, PPP_CONF_NAK, 4, { O26(15) } },      /* method 9 */
        { 'P', 4, { 26, 4, 0x58, 1 }, PPP_CONF_NAK, 4, { O26(13) } },      /* check method 1 */
        { 'P', 3, { 26, 3, 0x78 }, PPP_CONF_NAK, 4, { O26(15) } },         /* "Length 3" of the RFC's text */
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
    { "Windows: MPPC only", BOTH, 0, {
        { 'P', 6, { OMPPC }, PPP_CONF_ACK, 6, { OMPPC } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_REJ, 4, { O24(RXW) } },
        { 'S', 6, { OMPPC }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_MPPC, PPP_COMP_MPPC, 0, 0, 1 },
    { "Windows: MPPC with MPPE bits, Nak down to MPPC", BOTH, 0, {
        { 'P', 6, { OMPPE }, PPP_CONF_NAK, 6, { OMPPC } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'P', 6, { OMPPC }, PPP_CONF_ACK, 6, { OMPPC } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_REJ, 4, { O24(RXW) } },
        { 'S', 6, { OMPPC }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_MPPC, PPP_COMP_MPPC, 0, 0, 1 },
    { "a peer that insists on encryption towards it", BOTH, 0, {
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_REJ, 4, { O24(RXW) } },
        { 'S', 6, { OMPPC }, PPP_CONF_NAK, 6, { OMPPE } },
        { 'S', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 6, { OMPPC }, PPP_CONF_ACK, 6, { OMPPC } },
      }, PPP_COMP_MPPC, PPP_COMP_NONE, 0, 0, 1 },
    { "Deflate before MPPC when both are offered", BOTH, 0, {
        { 'P', 10, { OMPPC, O26(15) }, PPP_CONF_REJ, 6, { OMPPC } },
        { 'P', 4, { O26(15) }, PPP_CONF_ACK, 4, { O26(15) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
    { "the two directions differ", BOTH, 0, {
        { 'P', 6, { OMPPC }, PPP_CONF_ACK, 6, { OMPPC } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_MPPC, PPP_COMP_DEFLATE, 0, RXW, 1 },
    { "options nobody here knows", BOTH, 0, {
        { 'P', 9, { 99, 2, 17, 5, 1, 2, 3, 1, 2 }, PPP_CONF_REJ, 9, { 99, 2, 17, 5, 1, 2, 3, 1, 2 } },
        { 'P', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_NONE, PPP_COMP_DEFLATE, 0, RXW, 1 },
    { "MPPC with a wrong length is not MPPC", BOTH, 0, {
        { 'P', 5, { 18, 5, 0, 0, 1 }, PPP_CONF_REJ, 5, { 18, 5, 0, 0, 1 } },
      }, PPP_COMP_NONE, PPP_COMP_NONE, 0, 0, 0 },
    { "the peer rejects everything of ours", BOTH, 0, {
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_REJ, 4, { O24(RXW) } },
        { 'S', 6, { OMPPC }, PPP_CONF_REJ, 6, { OMPPC } },
        { 'S', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_NONE, PPP_COMP_NONE, 0, 0, 1 },
    { "a Nak that names another algorithm", BOTH, 0, {
        { 'S', 4, { O26(RXW) }, PPP_CONF_NAK, 6, { OMPPC } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_NAK, 6, { OMPPC } },
        { 'S', 6, { OMPPC }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_NONE, PPP_COMP_MPPC, 0, 0, 1 },
    { "configured for Deflate only", PPP_COMP_DEFLATE, 0, {
        { 'P', 6, { OMPPC }, PPP_CONF_REJ, 6, { OMPPC } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_REJ, 4, { O24(RXW) } },
        { 'S', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_NONE, PPP_COMP_NONE, 0, 0, 1 },
    { "configured for MPPC only", PPP_COMP_MPPC, 0, {
        { 'S', 6, { OMPPC }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 10, { O26(15), OMPPC }, PPP_CONF_REJ, 4, { O26(15) } },
        { 'P', 6, { OMPPC }, PPP_CONF_ACK, 6, { OMPPC } },
      }, PPP_COMP_MPPC, PPP_COMP_MPPC, 0, 0, 1 },
    { "BSD Compress alone, as pppd asks without Deflate: 15 bits down to 14", ALL, 0, {
        { 'P', 3, { O21(15) }, PPP_CONF_NAK, 3, { O21(14) } },
        { 'P', 3, { O21(14) }, PPP_CONF_ACK, 3, { O21(14) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_REJ, 4, { O26(RXW) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_REJ, 4, { O24(RXW) } },
        { 'S', 6, { OMPPC }, PPP_CONF_REJ, 6, { OMPPC } },
        { 'S', 3, { O21(10) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_BSD, PPP_COMP_BSD, 14, 10, 1 },
    { "BSD Compress: a smaller code size either way", ALL, 0, {
        { 'P', 3, { O21(9) }, PPP_CONF_ACK, 3, { O21(9) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_NAK, 3, { O21(12) } },
        { 'S', 4, { O24(RXW) }, PPP_CONF_NAK, 3, { O21(12) } },
        { 'S', 6, { OMPPC }, PPP_CONF_NAK, 3, { O21(12) } },
        { 'S', 3, { O21(10) }, PPP_CONF_NAK, 3, { O21(9) } },
        { 'S', 3, { O21(9) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_BSD, PPP_COMP_BSD, 9, 9, 1 },
    { "BSD Compress: not valid, and a Nak for more than we have", PPP_COMP_BSD, 0, {
        { 'P', 3, { 21, 3, 0x28 }, PPP_CONF_NAK, 3, { O21(14) } },      /* 8 bits */
        { 'P', 3, { 21, 3, 0x4c }, PPP_CONF_NAK, 3, { O21(14) } },      /* version 2 */
        { 'P', 4, { 21, 4, 0x2c, 0 }, PPP_CONF_NAK, 3, { O21(14) } },
        { 'P', 2, { 21, 2 }, PPP_CONF_NAK, 3, { O21(14) } },
        { 'P', 3, { O21(16) }, PPP_CONF_NAK, 3, { O21(14) } },
        { 'S', 3, { O21(10) }, PPP_CONF_NAK, 3, { O21(12) } },
        { 'S', 0, { 0 }, PPP_CONF_ACK, 0, { 0 } },
        { 'P', 3, { O21(12) }, PPP_CONF_ACK, 3, { O21(12) } },
      }, PPP_COMP_BSD, PPP_COMP_NONE, 12, 0, 1 },
    { "BSD Compress after the others", ALL, 0, {
        { 'P', 9, { O21(12), OMPPC }, PPP_CONF_REJ, 3, { O21(12) } },
        { 'P', 7, { O21(12), O24(15) }, PPP_CONF_REJ, 3, { O21(12) } },
        { 'P', 4, { O24(15) }, PPP_CONF_ACK, 4, { O24(15) } },
        { 'S', 4, { O26(RXW) }, PPP_CONF_ACK, 0, { 0 } },
      }, PPP_COMP_DEFLATE, PPP_COMP_DEFLATE, 15, RXW, 1 },
};

static int same(const frame_t *f, const uint8_t *o, size_t n)
{
    return f && f->n == n + 4 && (n == 0 || memcmp(f->d + 4, o, n) == 0) &&
           (((size_t)f->d[2] << 8) | f->d[3]) == n + 4;
}

static void run_case(const case_t *c)
{
    ppp_config_t cfg;
    uint8_t id = 1;
    int bad = 0;

    base_cfg(&cfg);
    cfg.comp = c->comp;
    if (c->wbits) cfg.deflate_wbits = c->wbits;
    up(&cfg);
    for (int i = 0; i < 10 && c->steps[i].who; i++) {
        const step_t *s = &c->steps[i];
        if (s->who == 'P') {
            frame_t *r;
            push_cp(P_CCP, PPP_CONF_REQ, ++id, s->opts, s->n);
            pull();
            r = find(P_CCP, s->code);
            if (!(r && r->d[1] == id && same(r, s->ropts, s->rn))) bad = 10 + i;
            CHECK(r && r->d[1] == id && same(r, s->ropts, s->rn));
            /* one reply to one request, never two */
            CHECK_EQ_I(!!find(P_CCP, PPP_CONF_ACK) + !!find(P_CCP, PPP_CONF_NAK) + !!find(P_CCP, PPP_CONF_REJ), 1);
        } else {
            if (!(scr_new && same(&scr, s->opts, s->n))) bad = 30 + i;
            CHECK(scr_new);
            CHECK(same(&scr, s->opts, s->n));
            scr_new = 0;
            if (s->code == PPP_CONF_ACK)
                push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
            else
                push_cp(P_CCP, s->code, scr.d[1], s->ropts, s->rn);
            pull();
        }
    }
    if (c->opened) CHECK_EQ_I(scr_new, 0);
    CHECK_EQ_I(status()->ccp_state == PPP_FSM_OPENED, c->opened);
    CHECK_EQ_I(status()->comp_tx, c->opened ? c->tx : 0);
    CHECK_EQ_I(status()->comp_rx, c->opened ? c->rx : 0);
    if (c->opened && c->tx != PPP_COMP_MPPC && c->tx) CHECK_EQ_I(status()->counters.comp_tx_wbits, c->tx_w);
    if (c->opened && c->rx != PPP_COMP_MPPC && c->rx) CHECK_EQ_I(status()->counters.comp_rx_wbits, c->rx_w);
    CHECK_EQ_I(status()->ip_up, 1);
    if (bad) printf("  case \"%s\": step %d\n", c->name, bad % 10);
}

static void test_negotiation(void)
{
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        run_case(&cases[i]);
}

/* ================================================================== */
/* the scripted peer's data side                                       */

static ppp_deflate_enc_t penc;      /* peer -> server */
static ppp_deflate_dec_t pdec;      /* server -> peer */
static uint8_t pdec_win[PPP_DEFLATE_WSIZE];
static ppp_mppc_enc_t pmenc;
static ppp_mppc_dec_t pmdec;
static uint16_t ptx_seq, prx_seq;
static uint8_t cbuf[1700], dbuf[1700];

/* bring CCP up with one algorithm both ways (the server configured for
 * both: what it asks for and the peer does not want is rejected) */
static void ccp_open(unsigned alg, int w, unsigned mru)
{
    ppp_config_t cfg;
    const uint8_t d[] = { O26(w) };
    const uint8_t m[] = { OMPPC };
    int i;

    base_cfg(&cfg);
    cfg.deflate_wbits = (uint8_t)w;
    up_mru(&cfg, mru);
    CHECK(scr_new);
    for (i = 0; i < 2 && scr.n > 4 && scr.d[4] != (alg == PPP_COMP_DEFLATE ? 26 : 18); i++) {
        push_cp(P_CCP, PPP_CONF_REJ, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
    }
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    if (alg == PPP_COMP_DEFLATE) push_cp(P_CCP, PPP_CONF_REQ, 7, d, 4);
    else push_cp(P_CCP, PPP_CONF_REQ, 7, m, 6);
    pull();
    scr_new = 0;
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_tx, alg);
    CHECK_EQ_I(status()->comp_rx, alg);
    /* the peer compresses with the window the server asked for, which is
     * no more than its decompressor holds */
    ppp_deflate_enc_init(&penc, w < RXW ? w : RXW, NULL);
    ppp_deflate_dec_init(&pdec, pdec_win, w);
    ppp_mppc_enc_init(&pmenc);
    ppp_mppc_dec_init(&pmdec);
    ptx_seq = prx_seq = 0;
}

/* the peer sends one IP packet through Deflate; `lose` drops it on the way */
static void peer_send_deflate(const uint8_t *pkt, size_t n, int lose)
{
    static const uint8_t pf[1] = { 0x21 };
    uint8_t h[2] = { (uint8_t)(ptx_seq >> 8), (uint8_t)ptx_seq };
    size_t cn = ppp_deflate_compress(&penc, pf, 1, pkt, n, cbuf, n > 3 ? n - 3 : 0);

    ptx_seq++;
    if (lose) return;
    if (cn) push2(P_COMP, h, 2, cbuf, cn);
    else push(PPP_PROTO_IP, pkt, n);
}

/* take the server's next data frame apart; returns the IP length or -1 */
static int peer_recv_deflate(const frame_t *f)
{
    static const uint8_t pf[1] = { 0x21 };
    int r;

    if (f->proto == PPP_PROTO_IP) {
        ppp_deflate_dec_add(&pdec, pf, 1, f->d, f->n);
        prx_seq++;
        memcpy(dbuf, f->d, f->n);
        return (int)f->n;
    }
    if (f->proto != P_COMP || f->n < 3) return -1;
    if ((((unsigned)f->d[0] << 8) | f->d[1]) != prx_seq) return -1;
    r = ppp_deflate_decompress(&pdec, f->d + 2, f->n - 2, cbuf, sizeof cbuf);
    /* RFC 1979 2.1: the Protocol field in its one-octet form */
    if (r < 1 || cbuf[0] != 0x21) return -1;
    prx_seq++;
    memcpy(dbuf, cbuf + 1, (size_t)r - 1);
    return r - 1;
}

static void up_login(int must, unsigned lens);

static void tick(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10) ppp_tick(&S, 10);
}

/* one packet from the server to the peer, checked */
static frame_t *server_send(const uint8_t *pkt, size_t n)
{
    frame_t *f;
    tick(40);
    CHECK_EQ_I(ppp_send_ip(&S, pkt, n), 0);
    pull();
    f = find(P_COMP, 0);
    if (!f) f = find(PPP_PROTO_IP, 0);
    CHECK(f != NULL);
    return f;
}

static void test_deflate_data(void)
{
    static uint8_t pkt[1500], rnd[1500];
    gen_t g;
    frame_t *f;
    int r, native = 0;
    unsigned long in = 0;
    ppp_counters_t *c;

    for (int w = 8; w <= 15; w += 7) {
        ccp_open(PPP_COMP_DEFLATE, w, 0);
        gen_init(&g, 77 + (uint32_t)w);
        native = 0; in = 0;
        for (int i = 0; i < 300; i++) {
            int kind = i % 10 == 9 ? GEN_RANDOM : i % 3 ? GEN_HTML : GEN_TEXT;
            size_t n = i % 7 == 0 ? 1500 : 40 + (size_t)(gen_next(&g) % 1400);
            mk(&g, kind, pkt, n);
            /* server -> peer */
            f = server_send(pkt, n);
            if (!f) break;
            if (f->proto == PPP_PROTO_IP) native++;
            else CHECK(f->n < n);                    /* never longer than the packet */
            CHECK_EQ_I(count(P_COMP) + count(PPP_PROTO_IP), 1);
            r = peer_recv_deflate(f);
            CHECK(r == (int)n && memcmp(dbuf, pkt, n) == 0);
            in += n;
            /* peer -> server */
            mk(&g, kind, pkt, n);
            ip_len = 0;
            peer_send_deflate(pkt, n, 0);
            CHECK(ip_len == n && memcmp(ip_got, pkt, n) == 0);
        }
        /* the random packets went out as they were, and both histories
         * kept step through them */
        if (!(native >= 25 && native <= 45)) printf("  native %d\n", native);
        CHECK(native >= 25 && native <= 45);
        c = &status()->counters;
        CHECK_EQ_I(c->comp_tx_native, native);
        CHECK_EQ_I(c->comp_tx_in, in);
        CHECK(c->comp_tx_out < c->comp_tx_in);
        CHECK(c->comp_rx_out > c->comp_rx_in);
        CHECK_EQ_I(c->comp_rx_errors, 0);
        CHECK_EQ_I(c->comp_tx, PPP_COMP_DEFLATE);
        CHECK_EQ_I(c->comp_tx_wbits, w);
        CHECK_EQ_I(ip_count, 300);
        pull();
        CHECK_EQ_I(n_out, 0);
    }

    /* a packet sent native is in the history: the same one again is a
     * handful of octets */
    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    gen_init(&g, 5);
    mk(&g, GEN_RANDOM, rnd, 1200);
    f = server_send(rnd, 1200);
    CHECK(f && f->proto == PPP_PROTO_IP);
    if (f) CHECK_EQ_I(peer_recv_deflate(f), 1200);
    f = server_send(rnd, 1200);
    CHECK(f && f->proto == P_COMP && f->n < 40);
    /* the sequence number counted the native one (RFC 1979 section 2) */
    if (f) CHECK(f->d[0] == 0 && f->d[1] == 1);
    if (f) CHECK(peer_recv_deflate(f) == 1200 && memcmp(dbuf, rnd, 1200) == 0);
    /* and the same from the peer */
    ip_len = 0;
    peer_send_deflate(rnd, 1200, 0);
    CHECK(ip_len == 1200);
    ip_len = 0;
    peer_send_deflate(rnd, 1200, 0);
    CHECK(ip_len == 1200 && memcmp(ip_got, rnd, 1200) == 0);
    CHECK_EQ_I(status()->counters.comp_rx_errors, 0);

    /* tiny packets: one octet, and the empty one, which is never compressed */
    pkt[0] = 0x45;
    f = server_send(pkt, 1);
    CHECK(f && f->proto == PPP_PROTO_IP && f->n == 1);
    if (f) CHECK_EQ_I(peer_recv_deflate(f), 1);
    CHECK_EQ_I(ppp_send_ip(&S, pkt, 0), 0);
    pull();
    CHECK(find(PPP_PROTO_IP, 0) && find(PPP_PROTO_IP, 0)->n == 0);
    f = server_send(rnd, 1200);
    if (f) CHECK(peer_recv_deflate(f) == 1200);

    /* a two-octet Protocol field inside is taken as well */
    {
        static const uint8_t pf2[2] = { 0x00, 0x21 };
        uint8_t h[2] = { (uint8_t)(ptx_seq >> 8), (uint8_t)ptx_seq };
        size_t cn;
        mk(&g, GEN_TEXT, pkt, 700);
        cn = ppp_deflate_compress(&penc, pf2, 2, pkt, 700, cbuf, sizeof cbuf);
        ptx_seq++;
        ip_len = 0;
        push2(P_COMP, h, 2, cbuf, cn);
        CHECK(ip_len == 700 && memcmp(ip_got, pkt, 700) == 0);
    }
}

/* ---- BSD Compress (RFC 1977) ---- */
static ppp_bsd_t pbenc, pbdec;
static uint16_t pbenc_tab[PPP_BSD_TAB(16)], pbdec_tab[PPP_BSD_TAB(16)];

static void bsd_open(int to, int from)
{
    const uint8_t ask[] = { O21(to) }, nak[] = { O21(from) };
    ppp_config_t cfg;

    base_cfg(&cfg);
    cfg.comp = PPP_COMP_BSD;
    up(&cfg);
    CHECK(scr_new && scr.n == 7 && scr.d[4] == 21);
    if (from != PPP_BSD_RX_BITS) { push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], nak, 3); pull(); }
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    push_cp(P_CCP, PPP_CONF_REQ, 7, ask, 3);
    pull();
    scr_new = 0;
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_BSD); CHECK_EQ_I(status()->comp_rx, PPP_COMP_BSD);
    CHECK_EQ_I(status()->counters.comp_tx_wbits, to); CHECK_EQ_I(status()->counters.comp_rx_wbits, from);
    ppp_bsd_init(&pbenc, pbenc_tab, from);
    ppp_bsd_init(&pbdec, pbdec_tab, to);
    ptx_seq = prx_seq = 0;
}

static void peer_send_bsd(const uint8_t *pkt, size_t n, int lose)
{
    static const uint8_t pf[1] = { 0x21 };
    uint8_t h[2] = { (uint8_t)(ptx_seq >> 8), (uint8_t)ptx_seq };
    size_t cn = ppp_bsd_compress(&pbenc, pbenc_tab, pf, 1, pkt, n, cbuf, n > 3 ? n - 3 : 0);

    ptx_seq++;
    if (lose) return;
    if (cn) push2(P_COMP, h, 2, cbuf, cn);
    else push(PPP_PROTO_IP, pkt, n);
}

static int peer_recv_bsd(const frame_t *f)
{
    static const uint8_t pf[1] = { 0x21 };
    int r;

    if (f->proto == PPP_PROTO_IP) {
        ppp_bsd_compress(&pbdec, pbdec_tab, pf, 1, f->d, f->n, NULL, 0);
        prx_seq++;
        memcpy(dbuf, f->d, f->n);
        return (int)f->n;
    }
    if (f->proto != P_COMP || f->n < 3 || (((unsigned)f->d[0] << 8) | f->d[1]) != prx_seq) return -1;
    r = ppp_bsd_decompress(&pbdec, pbdec_tab, f->d + 2, f->n - 2, cbuf, sizeof cbuf);
    if (r < 1 || cbuf[0] != 0x21) return -1;        /* one octet (RFC 1977 2.1) */
    prx_seq++;
    memcpy(dbuf, cbuf + 1, (size_t)r - 1);
    return r - 1;
}

static void test_bsd(void)
{
    static uint8_t pkt[1500];
    static const int size[][2] = { { 9, 9 }, { 12, 10 }, { 14, 10 } };
    gen_t g;
    frame_t *f;
    uint8_t id;
    int i, k;

    /* both ways over text, noise and text again: packets in their native
     * form count on both sides, and the dictionaries are cleared together */
    for (k = 0; k < 3; k++) {
        unsigned long native = 0;
        bsd_open(size[k][0], size[k][1]);
        gen_init(&g, 91 + (uint32_t)k);
        for (i = 0; i < 600; i++) {
            const int kind = i / 50 % 3 == 1 ? GEN_RANDOM : GEN_HTML;
            const size_t n = i % 7 == 0 ? 1500 : 40 + (size_t)(gen_next(&g) % 1400);
            mk(&g, kind, pkt, n);
            f = server_send(pkt, n);
            if (!f) break;
            native += f->proto == PPP_PROTO_IP;
            CHECK(f->proto == PPP_PROTO_IP || f->n < n);
            CHECK(peer_recv_bsd(f) == (int)n && memcmp(dbuf, pkt, n) == 0);
            mk(&g, kind, pkt, n);
            ip_len = 0;
            peer_send_bsd(pkt, n, 0);
            CHECK(ip_len == n && memcmp(ip_got, pkt, n) == 0);
        }
        CHECK_EQ_I(ip_count, 600);
        CHECK(native >= 100); CHECK_EQ_I(status()->counters.comp_tx_native, native);
        CHECK_EQ_I(status()->counters.comp_rx_errors, 0);
        CHECK(pbenc.clears > 0 && pbdec.clears > 0);
    }

    /* one lost packet: Reset-Request, all that comes is discarded, also
     * when it is asked again; then number 0 and an empty dictionary */
    mk(&g, GEN_HTML, pkt, 800); peer_send_bsd(pkt, 800, 1);
    mk(&g, GEN_HTML, pkt, 800); peer_send_bsd(pkt, 800, 0);
    pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f && f->n == 4);
    id = f ? f->d[1] : 0;
    k = ip_count;
    mk(&g, GEN_HTML, pkt, 800); peer_send_bsd(pkt, 800, 0);
    pull();
    CHECK_EQ_I(n_out, 0); CHECK_EQ_I(ip_count, k);
    tick(3100); pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f && f->d[1] == id);
    push_cp(P_CCP, RESET_ACK, (uint8_t)(id + 1), NULL, 0);
    peer_send_bsd(pkt, 800, 0);
    CHECK_EQ_I(ip_count, k);
    ppp_bsd_reset(&pbenc, pbenc_tab); ptx_seq = 0;
    push_cp(P_CCP, RESET_ACK, id, NULL, 0);
    for (i = 0; i < 5; i++) {
        mk(&g, GEN_HTML, pkt, 800); ip_len = 0;
        peer_send_bsd(pkt, 800, 0);
        CHECK(ip_len == 800 && memcmp(ip_got, pkt, 800) == 0);
    }
    /* a damaged one with the right number */
    {
        uint8_t junk[20];
        bsd_open(14, 10);
        memset(junk, 0xff, sizeof junk);        /* code 511: not in an empty dictionary */
        junk[0] = junk[1] = 0;
        push(P_COMP, junk, sizeof junk);
        pull();
        f = find(P_CCP, RESET_REQ);
        CHECK(f && f->n == 4);
        if (f) push_cp(P_CCP, RESET_ACK, f->d[1], NULL, 0);
        ip_len = 0;
        peer_send_bsd(pkt, 800, 0);
        CHECK_EQ_I(ip_len, 800);
    }
    /* the other direction: every Reset-Request is answered */
    push_cp(P_CCP, RESET_REQ, 0x5a, NULL, 0);
    push_cp(P_CCP, RESET_REQ, 0x5a, NULL, 0);
    pull();
    CHECK_EQ_I(count(P_CCP), 2);
    f = find(P_CCP, RESET_ACK);
    CHECK(f && f->d[1] == 0x5a && f->n == 4);
    ppp_bsd_reset(&pbdec, pbdec_tab); prx_seq = 0;
    for (i = 0; i < 4; i++) {
        mk(&g, GEN_TEXT, pkt, 700);
        f = server_send(pkt, 700);
        CHECK(f && peer_recv_bsd(f) == 700 && memcmp(dbuf, pkt, 700) == 0);
    }
    CHECK_EQ_I(status()->phase, PPP_PHASE_NETWORK);
}

/* ---- what goes compressed and what does not ---- */
static void test_only_ip_is_compressed(void)
{
    static uint8_t pkt[600];
    static const uint8_t magic[4] = { 0x11, 0x22, 0x33, 0x44 };
    static const uint8_t ip[] = { 3, 6, 10, 0, 0, 2 };
    static const uint8_t pf_lcp[2] = { 0xc0, 0x21 }, pf_ipcp[2] = { 0x80, 0x21 }, pf_x[1] = { 0x2b };
    uint8_t h[2];
    size_t cn;
    gen_t g;
    frame_t *f;

    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    gen_init(&g, 9);
    mk(&g, GEN_TEXT, pkt, 600);
    f = server_send(pkt, 600);
    CHECK(f && f->proto == P_COMP);
    if (f) CHECK_EQ_I(peer_recv_deflate(f), 600);

    /* LCP Echo: the reply is an LCP frame as ever */
    push_cp(PPP_PROTO_LCP, 9, 40, magic, 4);
    pull();
    CHECK(find(PPP_PROTO_LCP, 10) != NULL);
    CHECK_EQ_I(count(P_COMP), 0);
    /* IPCP renegotiated while CCP stays up: plain IPCP frames */
    push_cp(PPP_PROTO_IPCP, PPP_CONF_REQ, 9, ip, sizeof ip);
    pull();
    CHECK(find(PPP_PROTO_IPCP, PPP_CONF_ACK) != NULL);
    f = find(PPP_PROTO_IPCP, PPP_CONF_REQ);
    CHECK(f != NULL);
    CHECK_EQ_I(count(P_COMP), 0);
    if (f) push_cp(PPP_PROTO_IPCP, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    pull();
    CHECK_EQ_I(status()->ip_up, 1);
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    /* a CCP packet: Code-Reject for an unknown code, as CCP */
    push_cp(P_CCP, 77, 3, NULL, 0);
    pull();
    CHECK(find(P_CCP, 7) != NULL);
    CHECK_EQ_I(count(P_COMP), 0);
    /* and the histories are still in step after all that */
    f = server_send(pkt, 600);
    CHECK(f && f->proto == P_COMP);
    if (f) CHECK_EQ_I(peer_recv_deflate(f), 600);

    /* A control protocol inside a compressed packet is not acted on (RFC
     * 1979 section 2: LCP and NCP packets are never compressed). */
    h[0] = (uint8_t)(ptx_seq >> 8); h[1] = (uint8_t)ptx_seq; ptx_seq++;
    memset(pkt, 0, 8); pkt[0] = 5; pkt[1] = 1; pkt[3] = 4;      /* LCP Terminate-Request */
    cn = ppp_deflate_compress(&penc, pf_lcp, 2, pkt, 4, cbuf, sizeof cbuf);
    push2(P_COMP, h, 2, cbuf, cn);
    pull();
    CHECK_EQ_I(n_out, 0);
    CHECK_EQ_I(status()->phase, PPP_PHASE_NETWORK);
    h[0] = (uint8_t)(ptx_seq >> 8); h[1] = (uint8_t)ptx_seq; ptx_seq++;
    cn = ppp_deflate_compress(&penc, pf_ipcp, 2, pkt, 4, cbuf, sizeof cbuf);
    push2(P_COMP, h, 2, cbuf, cn);
    pull();
    CHECK_EQ_I(n_out, 0);
    CHECK_EQ_I(status()->ip_up, 1);
    CHECK_EQ_I(status()->counters.rx_bad_header, 2);
    /* a network protocol we do not have, compressed: Protocol-Reject */
    h[0] = (uint8_t)(ptx_seq >> 8); h[1] = (uint8_t)ptx_seq; ptx_seq++;
    cn = ppp_deflate_compress(&penc, pf_x, 1, pkt, 4, cbuf, sizeof cbuf);
    push2(P_COMP, h, 2, cbuf, cn);
    pull();
    f = find(PPP_PROTO_LCP, 8);
    CHECK(f && f->d[4] == 0x00 && f->d[5] == 0x2b);
    /* the same protocol sent native is counted by Deflate (it went through
     * the peer's compressor): the next compressed packet has the number
     * after it */
    push(0x002b, pkt, 4);
    ppp_deflate_compress(&penc, pf_x, 1, pkt, 4, cbuf, 0);
    ptx_seq++;
    pull();
    CHECK(find(PPP_PROTO_LCP, 8) != NULL);
    mk(&g, GEN_TEXT, pkt, 500);
    ip_len = 0;
    peer_send_deflate(pkt, 500, 0);
    CHECK(ip_len == 500 && memcmp(ip_got, pkt, 500) == 0);
    CHECK_EQ_I(status()->counters.comp_rx_errors, 0);
}

/* A peer that Acked our window and then compresses with a larger one: a
 * match further back than the window is an error like any other, with a
 * Reset-Request, and after the Reset-Ack the link goes on. And what this
 * buys: the decompressor and its window take no more room in ppp_t than
 * MPPC's history does (they share it). */
static void test_deflate_window(void)
{
    static uint8_t a[1000], f[1500], p[1100];
    gen_t g;
    frame_t *fr;
    int i;

#if PPP_DEFLATE_RX_MAX_WBITS <= 12
    CHECK(sizeof S.own.cdec.d <= sizeof S.own.cdec.m);
#endif
#if PPP_DEFLATE_RX_MAX_WBITS < 15
    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    CHECK_EQ_I(status()->counters.comp_rx_wbits, RXW);
    /* the peer ignores what it agreed */
    ppp_deflate_enc_init(&penc, 15, NULL);
    gen_init(&g, 33);
    mk(&g, GEN_RANDOM, a, sizeof a);
    peer_send_deflate(a, sizeof a, 0);
    for (i = 0; i < 2; i++) {                   /* 3002 octets in between */
        mk(&g, GEN_RANDOM, f, sizeof f);
        peer_send_deflate(f, sizeof f, 0);
    }
    CHECK_EQ_I(ip_count, 3);
    pull();
    CHECK_EQ_I(n_out, 0);
    /* new octets in front, then the first packet again: matches from
     * 4103 octets back, which the history still holds (4096 octets, and
     * the 101 of this packet before them) */
    mk(&g, GEN_RANDOM, p, 100);
    memcpy(p + 100, a, sizeof a);
    ip_len = 0;
    peer_send_deflate(p, sizeof p, 0);
    CHECK_EQ_I(ip_len, 0);
    CHECK_EQ_I(ip_count, 3);
    CHECK_EQ_I(status()->counters.comp_rx_errors, 1);
    pull();
    fr = find(P_CCP, RESET_REQ);
    CHECK(fr != NULL);
    /* the peer starts afresh (still with its own window, but nothing in
     * the history to reach back to) and is understood again */
    ppp_deflate_enc_reset(&penc);
    ptx_seq = 0;
    if (fr) push_cp(P_CCP, RESET_ACK, fr->d[1], NULL, 0);
    ip_len = 0;
    peer_send_deflate(p, sizeof p, 0);
    CHECK(ip_len == sizeof p && memcmp(ip_got, p, sizeof p) == 0);
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    CHECK_EQ_I(status()->ip_up, 1);
#else
    (void)a; (void)f; (void)p; (void)g; (void)fr; (void)i;
#endif
}

/* ---- loss, garbage and the reset exchange (RFC 1962 3.1, RFC 1979 2) ---- */
static void test_deflate_reset(void)
{
    static uint8_t pkt[800];
    gen_t g;
    frame_t *f;
    uint8_t id;
    int i;

    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    gen_init(&g, 21);
    for (i = 0; i < 5; i++) {
        mk(&g, GEN_HTML, pkt, 800);
        peer_send_deflate(pkt, 800, 0);
    }
    CHECK_EQ_I(ip_count, 5);
    /* one packet lost on the line: the next one has the wrong number */
    mk(&g, GEN_HTML, pkt, 800);
    peer_send_deflate(pkt, 800, 1);
    mk(&g, GEN_HTML, pkt, 800);
    peer_send_deflate(pkt, 800, 0);
    pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f != NULL && f->n == 4);
    id = f ? f->d[1] : 0;
    CHECK_EQ_I(ip_count, 5);
    CHECK_EQ_I(status()->counters.comp_rx_errors, 1);
    /* everything compressed is discarded until the Reset-Ack, quietly */
    for (i = 0; i < 3; i++) {
        mk(&g, GEN_HTML, pkt, 800);
        peer_send_deflate(pkt, 800, 0);
    }
    pull();
    CHECK_EQ_I(n_out, 0);
    CHECK_EQ_I(ip_count, 5);
    CHECK_EQ_I(status()->counters.comp_rx_dropped, 4);
    CHECK_EQ_I(status()->counters.comp_rx_errors, 1);
    /* the request is repeated with the same identifier */
    tick(2900);
    pull();
    CHECK_EQ_I(n_out, 0);
    tick(200);
    pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f != NULL && f->d[1] == id);
    /* a Reset-Ack with another identifier is not the answer */
    push_cp(P_CCP, RESET_ACK, (uint8_t)(id + 1), NULL, 0);
    mk(&g, GEN_HTML, pkt, 800);
    peer_send_deflate(pkt, 800, 0);
    CHECK_EQ_I(ip_count, 5);
    /* the right one: history cleared on both sides, number 0 again */
    ppp_deflate_enc_reset(&penc);
    ptx_seq = 0;
    push_cp(P_CCP, RESET_ACK, id, NULL, 0);
    for (i = 0; i < 5; i++) {
        mk(&g, GEN_HTML, pkt, 800);
        ip_len = 0;
        peer_send_deflate(pkt, 800, 0);
        CHECK(ip_len == 800 && memcmp(ip_got, pkt, 800) == 0);
    }
    CHECK_EQ_I(ip_count, 10);
    pull();
    CHECK_EQ_I(n_out, 0);
    /* a second, unsolicited Reset-Ack changes nothing */
    push_cp(P_CCP, RESET_ACK, id, NULL, 0);
    mk(&g, GEN_HTML, pkt, 800);
    peer_send_deflate(pkt, 800, 0);
    CHECK_EQ_I(ip_count, 11);

    /* garbage with the right number */
    {
        uint8_t junk[40];
        for (i = 0; i < 40; i++) junk[i] = (uint8_t)(gen_next(&g) >> 8);
        junk[0] = (uint8_t)(ptx_seq >> 8); junk[1] = (uint8_t)ptx_seq;
        junk[2] = 0x07;         /* block type 3, which does not exist */
        push(P_COMP, junk, 40);
        pull();
        f = find(P_CCP, RESET_REQ);
        CHECK(f != NULL && f->d[1] != id);
        id = f ? f->d[1] : 0;
        /* a compressed frame too short to hold anything, while waiting */
        push(P_COMP, junk, 2);
        pull();
        CHECK_EQ_I(n_out, 0);
    }
    /* no answer at all: after three requests CCP is negotiated anew */
    tick(3100);
    pull();
    CHECK(find(P_CCP, RESET_REQ) != NULL);
    tick(3100);
    pull();
    CHECK(find(P_CCP, RESET_REQ) != NULL);
    scr_new = 0;
    tick(3100);
    pull();
    CHECK(find(P_CCP, RESET_REQ) == NULL);
    CHECK(scr_new);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_NONE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_NONE);
    /* IP goes on in its native form in the meantime */
    CHECK_EQ_I(ppp_send_ip(&S, pkt, 800), 0);
    pull();
    CHECK(find(PPP_PROTO_IP, 0) != NULL);
    ip_len = 0;
    push(PPP_PROTO_IP, pkt, 800);
    CHECK_EQ_I(ip_len, 800);
    /* and compressed again once the peer has answered */
    {
        const uint8_t d[] = { O26(15) };
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        push_cp(P_CCP, PPP_CONF_REQ, 50, d, 4);
        pull();
        CHECK_EQ_I(status()->comp_rx, PPP_COMP_DEFLATE);
        CHECK_EQ_I(status()->counters.ccp_opens, 2);
        ppp_deflate_enc_init(&penc, RXW, NULL);
        ppp_deflate_dec_init(&pdec, pdec_win, 15);
        ptx_seq = prx_seq = 0;
        mk(&g, GEN_HTML, pkt, 800);
        ip_len = 0;
        peer_send_deflate(pkt, 800, 0);
        CHECK(ip_len == 800 && memcmp(ip_got, pkt, 800) == 0);
        f = server_send(pkt, 800);
        if (f) CHECK_EQ_I(peer_recv_deflate(f), 800);
    }

    /* The other direction: the peer lost one of ours and asks. Reset-Ack
     * with its identifier, then number 0 and an empty history. */
    for (i = 0; i < 4; i++) {
        mk(&g, GEN_TEXT, pkt, 700);
        f = server_send(pkt, 700);
        if (f && i < 2) CHECK_EQ_I(peer_recv_deflate(f), 700);
    }
    CHECK_EQ_I(f ? peer_recv_deflate(f) : 0, -1);
    push_cp(P_CCP, RESET_REQ, 0x5a, NULL, 0);
    pull();
    f = find(P_CCP, RESET_ACK);
    CHECK(f != NULL && f->d[1] == 0x5a && f->n == 4);
    ppp_deflate_dec_reset(&pdec);
    prx_seq = 0;
    for (i = 0; i < 4; i++) {
        mk(&g, GEN_TEXT, pkt, 700);
        f = server_send(pkt, 700);
        if (f) CHECK(f->proto == P_COMP && f->d[0] == 0 && f->d[1] == i);
        if (f) CHECK(peer_recv_deflate(f) == 700 && memcmp(dbuf, pkt, 700) == 0);
    }
    /* the request repeated (our Ack was lost): answered every time */
    push_cp(P_CCP, RESET_REQ, 0x5a, NULL, 0);
    push_cp(P_CCP, RESET_REQ, 0x5a, NULL, 0);
    pull();
    CHECK_EQ_I(count(P_CCP), 2);
    CHECK_EQ_I(status()->counters.comp_tx_resets, 3);
    ppp_deflate_dec_reset(&pdec);
    prx_seq = 0;
    f = server_send(pkt, 700);
    if (f) CHECK_EQ_I(peer_recv_deflate(f), 700);

    /* a peer that Code-Rejects Reset-Request: renegotiation right away */
    {
        uint8_t rej[4] = { RESET_REQ, 1, 0, 4 };
        mk(&g, GEN_HTML, pkt, 800);
        peer_send_deflate(pkt, 800, 1);
        peer_send_deflate(pkt, 800, 0);
        pull();
        CHECK(find(P_CCP, RESET_REQ) != NULL);
        push_cp(P_CCP, 7, 9, rej, 4);
        scr_new = 0;
        tick(3100);
        pull();
        tick(3100);
        pull();
        tick(3100);
        pull();
        CHECK(scr_new);
        CHECK_EQ_I(status()->phase, PPP_PHASE_NETWORK);
    }
}

/* ---- CCP going down and up in mid-call ---- */
static void test_down_up(void)
{
    static uint8_t pkt[600];
    const uint8_t d[] = { O26(15) }, m[] = { OMPPC };
    gen_t g;
    frame_t *f;

    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    gen_init(&g, 31);
    mk(&g, GEN_TEXT, pkt, 600);
    f = server_send(pkt, 600);
    CHECK(f && f->proto == P_COMP);
    /* the peer closes CCP: Terminate-Ack, and IP goes on uncompressed */
    push_cp(P_CCP, 5, 20, NULL, 0);
    pull();
    CHECK(find(P_CCP, 6) != NULL);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_NONE);
    CHECK_EQ_I(status()->ip_up, 1);
    f = server_send(pkt, 600);
    CHECK(f && f->proto == PPP_PROTO_IP && f->n == 600);
    ip_len = 0;
    push(PPP_PROTO_IP, pkt, 600);
    CHECK_EQ_I(ip_len, 600);
    /* a compressed datagram now is dropped: CCP is not Opened (RFC 1962 2.1) */
    ip_len = 0;
    peer_send_deflate(pkt, 600, 0);
    pull();
    CHECK_EQ_I(ip_len, 0);
    CHECK_EQ_I(n_out, 0);
    /* what the algorithm was stays readable after the fact */
    CHECK_EQ_I(status()->counters.comp_tx, PPP_COMP_DEFLATE);

    /* the peer opens it again, with MPPC this time. (We are in Stopping
     * until the restart timer has run once, RFC 1661 4.2; a request that
     * comes earlier is the peer's to repeat.) */
    tick(3100);
    pull();
    CHECK_EQ_I(n_out, 0);
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 21, m, 6);
    pull();
    CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
    CHECK(scr_new);
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPC);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_DEFLATE);
    f = server_send(pkt, 600);
    /* RFC 2118 3.1: the first packet has the count 0 and FLUSHED set */
    CHECK(f && f->proto == P_COMP && (f->d[0] & 0xe0) == 0xe0 && (f->d[0] & 0x0f) == 0 && f->d[1] == 0);

    /* renegotiation from Opened (a new Configure-Request, RFC 1661 4.1):
     * down, and up again with what is agreed now, both sides from zero */
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 22, d, 4);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_NONE);
    f = server_send(pkt, 600);
    CHECK(f && f->proto == PPP_PROTO_IP);
    CHECK(scr_new && find(P_CCP, PPP_CONF_ACK));
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_DEFLATE);
    ppp_deflate_dec_init(&pdec, pdec_win, 15);
    prx_seq = 0;
    f = server_send(pkt, 600);
    CHECK(f && f->proto == P_COMP);
    if (f) CHECK(peer_recv_deflate(f) == 600 && memcmp(dbuf, pkt, 600) == 0);
    CHECK_EQ_I(status()->counters.ccp_opens, 3);

    /* the peer has no CCP at all: Protocol-Reject, and that is the end of it */
    {
        ppp_config_t cfg;
        uint8_t rej[12] = { 0x80, 0xfd };
        base_cfg(&cfg);
        up(&cfg);
        CHECK(scr_new);
        memcpy(rej + 2, scr.d, 8);
        push_cp(PPP_PROTO_LCP, 8, 30, rej, 10);
        scr_new = 0;
        tick(10000);
        pull();
        CHECK_EQ_I(scr_new, 0);
        CHECK_EQ_I(count(P_CCP), 0);
        CHECK_EQ_I(status()->ip_up, 1);
        f = server_send(pkt, 600);
        CHECK(f && f->proto == PPP_PROTO_IP);
    }
    /* compression switched off: CCP is an unknown protocol, and so are
     * compressed datagrams */
    {
        ppp_config_t cfg;
        base_cfg(&cfg);
        cfg.comp = 0;
        up(&cfg);
        CHECK_EQ_I(scr_new, 0);
        push_cp(P_CCP, PPP_CONF_REQ, 1, d, 4);
        pull();
        f = find(PPP_PROTO_LCP, 8);
        CHECK(f && f->d[4] == 0x80 && f->d[5] == 0xfd);
        CHECK_EQ_I(count(P_CCP), 0);
        push(P_COMP, pkt, 20);
        pull();
        f = find(PPP_PROTO_LCP, 8);
        CHECK(f && f->d[4] == 0x00 && f->d[5] == 0xfd);
        tick(10000);
        pull();
        CHECK_EQ_I(count(P_CCP), 0);
    }
    /* no answer to CCP at all (a peer that just drops it): we stop asking
     * after Max-Configure and the call is not harmed */
    {
        ppp_config_t cfg;
        base_cfg(&cfg);
        up(&cfg);
        tick(60000);
        pull();
        scr_new = 0;
        tick(10000);
        pull();
        CHECK_EQ_I(scr_new, 0);
        CHECK_EQ_I(status()->ip_up, 1);
        CHECK_EQ_I(status()->phase, PPP_PHASE_NETWORK);
        f = server_send(pkt, 600);
        CHECK(f && f->proto == PPP_PROTO_IP);
        /* ... and a late Configure-Request still gets CCP up */
        push_cp(P_CCP, PPP_CONF_REQ, 1, d, 4);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
        CHECK(scr_new);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_DEFLATE);
    }
    /* LCP going down takes CCP with it; the next call starts clean */
    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    push_cp(PPP_PROTO_LCP, 5, 77, NULL, 0);
    pull();
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_NONE);
    CHECK(status()->ccp_state != PPP_FSM_OPENED);
}

/* ================================================================== */
/* MPPC at session level                                               */

static void peer_send_mppc(const uint8_t *pkt, size_t n, int lose, int pfc)
{
    static const uint8_t pf[2] = { 0x00, 0x21 };
    size_t pl = pfc ? 1 : 2;
    unsigned bits;
    uint8_t h[4];
    size_t cn = ppp_mppc_compress(&pmenc, pf + 2 - pl, pl, pkt, n, cbuf, n + pl - 1, &bits);

    h[0] = (uint8_t)((bits | ptx_seq) >> 8); h[1] = (uint8_t)ptx_seq;
    ptx_seq = (ptx_seq + 1) & 0xfff;
    if (lose) return;
    if (cn) { push2(P_COMP, h, 2, cbuf, cn); return; }
    memcpy(h + 2, pf + 2 - pl, pl);
    memcpy(cbuf, h, 2 + pl);
    memcpy(cbuf + 2 + pl, pkt, n);
    push(P_COMP, cbuf, 2 + pl + n);
}

static int mppc_wait;       /* the peer's decompressor is waiting for FLUSHED */

/* returns the IP length, -1 for a packet out of step, -2 for one discarded */
static int peer_recv_mppc(const frame_t *f)
{
    unsigned hdr;
    const uint8_t *d = cbuf;
    int r;

    if (f->proto == PPP_PROTO_IP) {
        memcpy(dbuf, f->d, f->n);
        return (int)f->n;
    }
    if (f->proto != P_COMP || f->n < 3) return -1;
    hdr = ((unsigned)f->d[0] << 8) | f->d[1];
    if (hdr & PPP_MPPC_ENCRYPTED) return -1;
    if (hdr & PPP_MPPC_FLUSHED) {
        ppp_mppc_dec_flush(&pmdec);
        prx_seq = hdr & 0xfff;
        mppc_wait = 0;
    } else if (mppc_wait) {
        return -2;
    }
    if ((hdr & 0xfff) != prx_seq) { mppc_wait = 1; return -1; }
    prx_seq = (prx_seq + 1) & 0xfff;
    if (hdr & PPP_MPPC_COMPRESSED) {
        r = ppp_mppc_decompress(&pmdec, (hdr & PPP_MPPC_AT_FRONT) != 0, f->d + 2, f->n - 2, cbuf, sizeof cbuf);
        if (r < 3) { mppc_wait = 1; return -1; }
    } else {
        d = f->d + 2;
        r = (int)f->n - 2;
    }
    /* our side sends the Protocol field in two octets */
    if (d[0] != 0x00 || d[1] != 0x21) return -1;
    memcpy(dbuf, d + 2, (size_t)r - 2);
    return r - 2;
}

/* ---- resets do not wait behind the transmit queue ---- */
static void part(size_t n)
{
    /* the first n octets of what is waiting go out on the line */
    size_t k = ppp_output_bytes(&S, wire, n);
    for (size_t i = 0; i < k; i++)
        CHECK(!ppp_hdlc_rx_byte(&dec, wire[i]));
}

static void test_reset_queue(void)
{
    static uint8_t pkt[6][700], rnd[300];
    static const uint8_t magic[4] = { 0x11, 0x22, 0x33, 0x44 };
    gen_t g;
    frame_t *f;
    int alg, i;

    for (alg = PPP_COMP_DEFLATE; alg <= (int)PPP_COMP_MPPC; alg++) {
        /* Five compressed packets, an LCP Echo-Reply and a packet that
         * went native are waiting, the first of them already going out,
         * when the peer asks for a reset. */
        ccp_open((unsigned)alg, 15, 0);
        mppc_wait = 0;
        gen_init(&g, 4711);
        mk(&g, GEN_RANDOM, rnd, 300);
        for (i = 0; i < 6; i++) mk(&g, GEN_HTML, pkt[i], 700);
        tick(200);
        CHECK_EQ_I(ppp_send_ip(&S, pkt[0], 700), 0);
        tick(200);
        CHECK_EQ_I(ppp_send_ip(&S, pkt[1], 700), 0);
        push_cp(PPP_PROTO_LCP, 9, 40, magic, 4);
        tick(200);
        CHECK_EQ_I(ppp_send_ip(&S, pkt[2], 700), 0);
        if (alg == (int)PPP_COMP_DEFLATE) {
            tick(200);
            CHECK_EQ_I(ppp_send_ip(&S, rnd, 300), 0);
        }
        tick(200);
        CHECK_EQ_I(ppp_send_ip(&S, pkt[3], 700), 0);
        tick(200);
        CHECK_EQ_I(ppp_send_ip(&S, pkt[4], 700), 0);
        part(20);
        push_cp(P_CCP, RESET_REQ, 0x44, NULL, 0);
        pull();
        /* the frame in transmission is finished; the other compressed
         * ones are gone; the rest is there in its order; then the Ack */
        CHECK_EQ_I(n_out, alg == (int)PPP_COMP_DEFLATE ? 4 : 3);
        CHECK(n_out >= 3 && out[0].proto == P_COMP);
        CHECK(out[1].proto == PPP_PROTO_LCP && out[1].d[0] == 10);
        if (alg == (int)PPP_COMP_DEFLATE)
            CHECK(out[2].proto == PPP_PROTO_IP && out[2].n == 300 && memcmp(out[2].d, rnd, 300) == 0);
        f = &out[n_out - 1];
        CHECK(f->proto == P_CCP && f->d[0] == RESET_ACK && f->d[1] == 0x44);
        CHECK_EQ_I(status()->counters.comp_tx_purged, 4);
        CHECK_EQ_I(status()->counters.tx_dropped, 0);
        /* and what follows starts afresh */
        ppp_deflate_dec_reset(&pdec);
        prx_seq = 0;
        mppc_wait = 1;
        f = server_send(pkt[5], 700);
        if (f && alg == (int)PPP_COMP_DEFLATE) CHECK(f->d[0] == 0 && f->d[1] == 0 && peer_recv_deflate(f) == 700);
        if (f && alg == (int)PPP_COMP_MPPC) CHECK((f->d[0] & 0x80) && (f->d[0] & 0x0f) == 0 && f->d[1] == 5 && peer_recv_mppc(f) == 700);
        CHECK(memcmp(dbuf, pkt[5], 700) == 0);

        /* Nothing going out yet (the line is busy elsewhere): all of the
         * compressed ones go */
        for (i = 0; i < 3; i++) {
            tick(200);
            CHECK_EQ_I(ppp_send_ip(&S, pkt[i], 700), 0);
        }
        push_cp(P_CCP, RESET_REQ, 0x45, NULL, 0);
        pull();
        CHECK_EQ_I(n_out, 1);
        CHECK(out[0].proto == P_CCP && out[0].d[0] == RESET_ACK && out[0].d[1] == 0x45);
        CHECK_EQ_I(status()->counters.comp_tx_purged, 7);

        /* Our own Reset-Request passes what is waiting: it goes out right
         * behind the frame in transmission */
        ccp_open((unsigned)alg, 15, 0);
        for (i = 0; i < 4; i++) {
            tick(200);
            CHECK_EQ_I(ppp_send_ip(&S, pkt[i], 700), 0);
        }
        part(20);
        {
            uint8_t junk[8] = { 0x0f, 0xff, 7, 7, 7, 7, 7, 7 };     /* a count far from the one due */
            push(P_COMP, junk, 8);
        }
        pull();
        CHECK_EQ_I(n_out, 5);
        CHECK(out[0].proto == P_COMP);
        CHECK(out[1].proto == P_CCP && out[1].d[0] == RESET_REQ && out[1].n == 4);
        CHECK(out[2].proto == P_COMP && out[3].proto == P_COMP && out[4].proto == P_COMP);
        /* the data frames are whole and in order */
        for (i = 0; i < 5; i++) {
            if (i == 1) continue;
            CHECK_EQ_I(alg == (int)PPP_COMP_DEFLATE ? peer_recv_deflate(&out[i]) : peer_recv_mppc(&out[i]), 700);
            CHECK(memcmp(dbuf, pkt[i ? i - 1 : 0], 700) == 0);
        }
        /* the repeat on an idle line simply goes out (Deflate; with MPPC
         * there is none without cause, see test_mppc_reset_idle) */
        tick(3100);
        pull();
        CHECK_EQ_I(n_out, alg == (int)PPP_COMP_DEFLATE);
        if (n_out) CHECK(out[0].proto == P_CCP && out[0].d[0] == RESET_REQ);
    }

    /* every octet of the frames escaped (the default map), Address and
     * Control and a two-octet Protocol field present: found all the same */
    {
        ppp_config_t cfg;
        const uint8_t d[] = { O26(15) };
        base_cfg(&cfg);
        cfg.no_pfc = cfg.no_acfc = 1;
        up(&cfg);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        push_cp(P_CCP, PPP_CONF_REQ, 7, d, 4);
        pull();
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_DEFLATE);
        CHECK_EQ_I(status()->tx_accm, 0xffffffffu);
        for (i = 0; i < 4; i++) {
            tick(200);
            CHECK_EQ_I(ppp_send_ip(&S, pkt[i], 700), 0);
        }
        part(20);
        push_cp(P_CCP, RESET_REQ, 0x46, NULL, 0);
        pull();
        CHECK_EQ_I(n_out, 2);
        CHECK(out[0].proto == P_COMP && out[1].proto == P_CCP && out[1].d[0] == RESET_ACK);
        CHECK_EQ_I(status()->counters.comp_tx_purged, 3);
    }
}

static void test_mppc_data(void)
{
    static uint8_t pkt[1500], rnd[1500];
    gen_t g;
    frame_t *f;
    unsigned want = 0, hdr;
    int r, i, wraps = 0, fronts = 0, plain = 0;

    /* 4500 packets each way: the coherency count passes 4095 and goes on
     * at 0 (RFC 2118 3.1), the history wraps hundreds of times */
    ccp_open(PPP_COMP_MPPC, 15, 0);
    mppc_wait = 0;
    gen_init(&g, 404);
    for (i = 0; i < 4500; i++) {
        int kind = i % 16 == 15 ? GEN_RANDOM : i % 3 ? GEN_HTML : GEN_BINARY;
        size_t n = i % 9 == 0 ? 1496 : 30 + (size_t)(gen_next(&g) % 600);
        mk(&g, kind, pkt, n);
        f = server_send(pkt, n);
        if (!f) break;
        CHECK_EQ_I(f->proto, P_COMP);
        hdr = ((unsigned)f->d[0] << 8) | f->d[1];
        CHECK_EQ_I(hdr & 0xfff, want);
        if (want == 0 && i > 0) wraps++;
        want = (want + 1) & 0xfff;
        CHECK_EQ_I(hdr & PPP_MPPC_ENCRYPTED, 0);
        /* FLUSHED on the first packet and after each one sent as it was */
        CHECK_EQ_I((hdr & PPP_MPPC_FLUSHED) != 0, i == 0 || plain);
        plain = !(hdr & PPP_MPPC_COMPRESSED);
        if (plain) {
            /* RFC 2118 section 3: sent uncompressed because it grew */
            CHECK_EQ_I(f->n, n + 4);
            CHECK(memcmp(f->d + 4, pkt, n) == 0);
        } else {
            CHECK(f->n <= n + 3);
        }
        if ((hdr & PPP_MPPC_AT_FRONT) && !(hdr & PPP_MPPC_FLUSHED)) fronts++;
        r = peer_recv_mppc(f);
        CHECK(r == (int)n && memcmp(dbuf, pkt, n) == 0);
        /* and the peer's packets to us, with either form of the inner
         * Protocol field */
        mk(&g, kind, pkt, n);
        ip_len = 0;
        peer_send_mppc(pkt, n, 0, i & 1);
        CHECK(ip_len == n && memcmp(ip_got, pkt, n) == 0);
    }
    CHECK_EQ_I(wraps, 1);
    if (fronts <= 10) printf("  fronts %d\n", fronts);
    CHECK(fronts > 10);
    CHECK_EQ_I(ip_count, 4500);
    CHECK_EQ_I(status()->counters.comp_rx_errors, 0);
    CHECK(status()->counters.comp_tx_native > 200);
    CHECK(status()->counters.comp_tx_out < status()->counters.comp_tx_in);
    pull();
    CHECK_EQ_I(n_out, 0);

    /* a full-size packet that does not compress: four octets more than the
     * peer's MRU as an MPPC packet, so it goes in its standard form (RFC
     * 1962 2.1) and the count does not move */
    mk(&g, GEN_RANDOM, rnd, 1500);
    f = server_send(rnd, 1500);
    CHECK(f && f->proto == PPP_PROTO_IP && f->n == 1500);
    f = server_send(pkt, 400);
    hdr = f ? ((unsigned)f->d[0] << 8) | f->d[1] : 0;
    CHECK_EQ_I(hdr & 0xfff, want);
    want = (want + 1) & 0xfff;
    /* the history was flushed by the attempt */
    CHECK(hdr & PPP_MPPC_FLUSHED);
    if (f) CHECK(peer_recv_mppc(f) == 400);

    /* a packet of ours lost on the way: the peer sees the count jump and
     * sends Reset-Request; we answer and flush (RFC 2118 4.3) */
    f = server_send(pkt, 400);
    want = (want + 1) & 0xfff;
    f = server_send(pkt, 400);
    want = (want + 1) & 0xfff;
    CHECK_EQ_I(f ? peer_recv_mppc(f) : 0, -1);
    f = server_send(pkt, 400);
    want = (want + 1) & 0xfff;
    CHECK_EQ_I(f ? peer_recv_mppc(f) : 0, -2);
    push_cp(P_CCP, RESET_REQ, 0x33, NULL, 0);
    pull();
    f = find(P_CCP, RESET_ACK);
    CHECK(f && f->d[1] == 0x33);
    f = server_send(pkt, 400);
    hdr = f ? ((unsigned)f->d[0] << 8) | f->d[1] : 0;
    CHECK(hdr & PPP_MPPC_FLUSHED);
    CHECK_EQ_I(hdr & 0xfff, want);          /* the count goes on */
    want = (want + 1) & 0xfff;
    if (f) CHECK(peer_recv_mppc(f) == 400 && memcmp(dbuf, pkt, 400) == 0);

    /* a packet of the peer's lost: Reset-Request from us; what follows is
     * dropped until a packet with FLUSHED comes, whatever its count */
    mk(&g, GEN_HTML, pkt, 500);
    peer_send_mppc(pkt, 500, 1, 0);
    ip_count = 0;
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f != NULL);
    peer_send_mppc(pkt, 500, 0, 0);
    peer_send_mppc(pkt, 500, 0, 0);
    CHECK_EQ_I(ip_count, 0);
    pull();
    CHECK_EQ_I(n_out, 0);
    ppp_mppc_enc_flush(&pmenc);
    if (f) push_cp(P_CCP, RESET_ACK, f->d[1], NULL, 0);
    ip_len = 0;
    peer_send_mppc(pkt, 500, 0, 0);
    CHECK(ip_len == 500 && memcmp(ip_got, pkt, 500) == 0);
    peer_send_mppc(pkt, 500, 0, 1);
    CHECK_EQ_I(ip_count, 2);
    tick(7000);
    pull();
    CHECK_EQ_I(count(P_CCP), 0);            /* no more Reset-Requests: in step */

    /* garbage: a copy reaching back before the start of the history */
    {
        uint8_t bad[6] = { 0, 0, 0xff, 0xff, 0xff, 0xff };
        bad[0] = (uint8_t)(0x20 | (ptx_seq >> 8)); bad[1] = (uint8_t)ptx_seq;
        ppp_mppc_enc_flush(&pmenc);
        ip_count = 0;
        push(P_COMP, bad, 6);
        pull();
        CHECK(find(P_CCP, RESET_REQ) != NULL);
        /* the encryption bit, which we never agreed to */
        ptx_seq = (ptx_seq + 1) & 0xfff;
        peer_send_mppc(pkt, 500, 0, 0);     /* FLUSHED: in step again */
        CHECK_EQ_I(ip_count, 1);
        bad[0] = (uint8_t)(0x10 | (ptx_seq >> 8)); bad[1] = (uint8_t)ptx_seq;
        push(P_COMP, bad, 6);
        pull();
        CHECK(find(P_CCP, RESET_REQ) != NULL);
        CHECK_EQ_I(ip_count, 1);
    }
}

/* With MPPC the answer to a Reset-Request is a packet with FLUSHED and
 * nothing else (RFC 2118 4.3). A peer that has gone quiet is not asked
 * again and again; one that goes on with its old history is. */
static void test_mppc_reset_idle(void)
{
    static uint8_t pkt[500];
    gen_t g;
    frame_t *f;
    uint8_t id;
    unsigned long opens;

    ccp_open(PPP_COMP_MPPC, 15, 0);
    gen_init(&g, 606);
    mk(&g, GEN_HTML, pkt, 500);
    peer_send_mppc(pkt, 500, 0, 0);
    peer_send_mppc(pkt, 500, 1, 0);
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f != NULL);
    id = f ? f->d[1] : 0;
    opens = status()->counters.ccp_opens;
    /* silence from the peer: nothing more from us either */
    tick(30000);
    pull();
    CHECK_EQ_I(count(P_CCP), 0);
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPC);
    /* a packet without FLUSHED: the request did not get through */
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    f = find(P_CCP, RESET_REQ);
    CHECK(f != NULL && f->d[1] == id);
    /* more of them within the Restart period: one request is enough */
    peer_send_mppc(pkt, 500, 0, 0);
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    CHECK_EQ_I(n_out, 0);
    tick(3100);
    pull();
    CHECK_EQ_I(n_out, 0);
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    CHECK(find(P_CCP, RESET_REQ) != NULL);
    /* three requests and the peer still goes on: CCP anew */
    tick(3100);
    scr_new = 0;
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    CHECK(find(P_CCP, RESET_REQ) == NULL);
    CHECK(scr_new);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_NONE);
    CHECK_EQ_I(status()->counters.ccp_opens, opens);
    CHECK_EQ_I(ip_count, 1);

    /* the usual case: the peer flushes and its next packet says so,
     * whenever that comes */
    ccp_open(PPP_COMP_MPPC, 15, 0);
    peer_send_mppc(pkt, 500, 1, 0);
    peer_send_mppc(pkt, 500, 0, 0);
    pull();
    CHECK(find(P_CCP, RESET_REQ) != NULL);
    tick(60000);
    ppp_mppc_enc_flush(&pmenc);
    ip_len = 0;
    peer_send_mppc(pkt, 500, 0, 0);
    CHECK(ip_len == 500 && memcmp(ip_got, pkt, 500) == 0);
    pull();
    CHECK_EQ_I(n_out, 0);
}

/* ---- the bound on the queue of compressed packets (lossy links) ---- */
static void test_comp_queue(void)
{
    static uint8_t pkt[1000];
    gen_t g;
    int i, sent = 0;

    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    ppp_set_comp_queue(&S, 1500);
    gen_init(&g, 707);
    for (i = 0; i < 40; i++) {
        int r;
        mk(&g, GEN_HTML, pkt, 1000);
        tick(100);
        r = ppp_send_ip(&S, pkt, 1000);
        CHECK(r == 0 || r == PPP_ERR_FULL);
        if (r == 0) sent++;
    }
    /* the first is some 600 octets compressed, the others half of that:
     * accepted while 1500 or fewer wait */
    if (!(sent >= 3 && sent <= 6)) printf("  sent %d\n", sent);
    CHECK(sent >= 3 && sent <= 6);
    CHECK(S.tx_tail - S.tx_head > 1500 && S.tx_tail - S.tx_head < 1500 + 700);
    pull();
    CHECK_EQ_I(n_out, sent);
    for (i = 0; i < n_out; i++) CHECK_EQ_I(peer_recv_deflate(&out[i]), 1000);
    /* the bound is on compressed traffic only */
    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    push_cp(P_CCP, 5, 20, NULL, 0);
    pull();
    ppp_set_comp_queue(&S, 600);
    sent = 0;
    for (i = 0; i < 5; i++)
        if (ppp_send_ip(&S, pkt, 1000) == 0) sent++;
    CHECK_EQ_I(sent, 5);
}

/* CCP packets of the server with this code in ms, looked at every second */
static int ccp_sent(uint8_t code, uint32_t ms)
{
    int k = 0;
    for (uint32_t t = 0; t < ms; t += 1000) {
        tick(1000);
        pull();
        for (int i = 0; i < n_out; i++) k += out[i].proto == P_CCP && out[i].d[0] == code;
    }
    return k;
}

/* Windows without MPPC on our side: it rejects Deflate and ends CCP before it
 * was Opened. Our side ends as well, and a later request starts CCP anew. */
static void test_ended_early(void)
{
    static const uint8_t m[] = { OMPPC }, d[] = { O26(15) }, cut[] = { 5, 9, 0, 9 };
    static uint8_t pkt[600];
    ppp_config_t cfg;
    frame_t *f;
    int acked;

    for (acked = 0; acked < 2; acked++) {
        base_cfg(&cfg);
        cfg.comp = PPP_COMP_DEFLATE;
        up(&cfg);
        CHECK(scr_new);
        push_cp(P_CCP, PPP_CONF_REQ, 1, m, sizeof m); pull();
        CHECK(find(P_CCP, PPP_CONF_REJ) != NULL);
        push_cp(P_CCP, PPP_CONF_REJ, scr.d[1], scr.d + 4, scr.n - 4); pull();
        CHECK(find(P_CCP, PPP_CONF_REQ) != NULL);
        push(P_CCP, cut, sizeof cut); pull();               /* its Length is more than there is */
        CHECK_EQ_I(count(P_CCP), 0);
        push_cp(P_CCP, PPP_TERM_REQ, 9, NULL, 0); pull();
        CHECK((f = find(P_CCP, PPP_TERM_ACK)) != NULL && f->d[1] == 9);
        CHECK((f = find(P_CCP, PPP_TERM_REQ)) != NULL);
        CHECK(!find(P_CCP, PPP_CONF_REQ));
        if (acked) {
            if (f) push_cp(P_CCP, PPP_TERM_ACK, f->d[1], NULL, 0);
            scr_new = 0;
            tick(40000); pull();
            CHECK_EQ_I(count(P_CCP), 0);
        } else {
            scr_new = 0;
            CHECK_EQ_I(ccp_sent(PPP_TERM_REQ, 40000), 1);   /* Max-Terminate is 2 */
        }
        CHECK(!scr_new);
        CHECK_EQ_I(status()->ip_up, 1);
        CHECK((f = server_send(pkt, 600)) != NULL && f->proto == PPP_PROTO_IP);
        push_cp(P_CCP, PPP_CONF_REQ, 10, d, sizeof d); pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
        CHECK(scr_new);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4); pull();
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_DEFLATE);
    }

    /* encryption required: the request goes on, and the link ends without it */
    up_login(2, 0);
    push_cp(P_CCP, PPP_TERM_REQ, 9, NULL, 0); pull();
    CHECK(!find(P_CCP, PPP_TERM_REQ));
    CHECK(ccp_sent(PPP_CONF_REQ, 7000) > 0);
    tick(40000);
    CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
}

/* ---- the peer's MRU (RFC 1661 6.1) holds for compressed packets too ---- */
static void test_mru(void)
{
    static uint8_t pkt[1500];
    gen_t g;
    frame_t *f;
    static const uint8_t pad[] = { 0, 1, 8, 255 };
    int alg, i, r, native = 0;
    unsigned k;

    for (k = 0; k < 2 * sizeof pad; k++) {
        size_t most = k < 2 ? 296 : 295;    /* room for the pad octet */
        alg = k & 1 ? PPP_COMP_MPPC : PPP_COMP_DEFLATE;
        peer_pad = pad[k / 2];
        pads = plain_ends = 0;
        ccp_open((unsigned)alg, 15, 296);
        mppc_wait = 0;
        gen_init(&g, 600 + k);
        CHECK_EQ_I(ppp_send_ip(&S, pkt, most + 1), PPP_ERR_SIZE);
        for (i = 0; i < 400; i++) {
            size_t n = i % 3 ? most : most - (size_t)(gen_next(&g) % 17);
            mk(&g, i % 4 == 3 ? GEN_RANDOM : i % 4 == 2 ? GEN_BINARY : GEN_HTML, pkt, n);
            f = server_send(pkt, n);
            if (!f) break;
            /* the information field of whatever went out */
            CHECK(f->n <= 296);
            if (f->proto == PPP_PROTO_IP) native++;
            r = alg == PPP_COMP_DEFLATE ? peer_recv_deflate(f) : peer_recv_mppc(f);
            CHECK(r == (int)n && memcmp(dbuf, pkt, n) == 0);
        }
        CHECK(native > 50);
        if (peer_pad > 1) CHECK(pads > 0 && plain_ends > 0);
    }
    peer_pad = 0;
}

/* ---- the bound on the work per unit of time ---- */
static void test_credit(void)
{
    static uint8_t pkt[1500];
    ppp_config_t cfg;
    gen_t g;
    frame_t *f;
    int i, sent = 0, full = 0, r;
    const uint8_t d[] = { O26(15) };

    /* 40 octets per millisecond by default: one full packet per 10 ms
     * tick goes through at once, the second has to wait */
    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    gen_init(&g, 808);
    mk(&g, GEN_HTML, pkt, 1500);
    CHECK_EQ_I(ppp_send_ip(&S, pkt, 1500), 0);
    CHECK_EQ_I(ppp_send_ip(&S, pkt, 1500), PPP_ERR_FULL);
    CHECK_EQ_I(ppp_send_ip(&S, pkt, 1500), PPP_ERR_FULL);
    pull();
    CHECK_EQ_I(count(P_COMP), 1);
    CHECK_EQ_I(peer_recv_deflate(&out[0]), 1500);
    /* a refused packet did not touch the history or the number */
    for (i = 0; i < 1000; i++) {
        ppp_tick(&S, 10);
        r = ppp_send_ip(&S, pkt, 1500);
        if (r == 0) sent++;
        else full++;
        CHECK(r == 0 || r == PPP_ERR_FULL);
        pull();
        CHECK_EQ_I(count(P_COMP) + count(PPP_PROTO_IP), r == 0);
        if (r == 0) CHECK_EQ_I(peer_recv_deflate(&out[0]), 1500);
    }
    /* 10 s at 40 octets/ms is 400000 octets, 266 packets of 1500 */
    CHECK(sent >= 260 && sent <= 270);
    CHECK(full > 700);
    /* small packets: several per tick, to the same total */
    sent = 0;
    for (i = 0; i < 1000; i++) {
        ppp_tick(&S, 10);
        while (ppp_send_ip(&S, pkt, 100) == 0) sent++;
        pull();
    }
    CHECK(sent >= 3900 && sent <= 4100);

    /* the rate is a configuration value */
    base_cfg(&cfg);
    cfg.comp_rate = 150;
    up(&cfg);
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    push_cp(P_CCP, PPP_CONF_REQ, 7, d, 4);
    pull();
    sent = 0;
    for (i = 0; i < 100; i++) {
        ppp_tick(&S, 10);
        if (ppp_send_ip(&S, pkt, 1500) == 0) sent++;
        pull();
    }
    CHECK_EQ_I(sent, 100);

    /* the transmit buffer nearly full: refused before the compressor
     * sees the packet, so nothing is lost from the sequence */
    ccp_open(PPP_COMP_DEFLATE, 15, 0);
    gen_init(&g, 809);
    sent = 0;
    for (i = 0; i < 60; i++) {
        mk(&g, GEN_RANDOM, pkt, 1500);
        tick(40);
        r = ppp_send_ip(&S, pkt, 1500);
        CHECK(r == 0 || r == PPP_ERR_FULL);
        if (r == 0) sent++;
    }
    CHECK(sent >= 2 && sent < 60);
    pull();
    CHECK_EQ_I(n_out, sent);
    for (i = 0; i < n_out; i++)
        CHECK_EQ_I(peer_recv_deflate(&out[i]), 1500);
    mk(&g, GEN_HTML, pkt, 900);
    f = server_send(pkt, 900);
    CHECK(f && f->proto == P_COMP);
    if (f) CHECK(peer_recv_deflate(f) == 900 && memcmp(dbuf, pkt, 900) == 0);
    CHECK_EQ_I(status()->counters.tx_dropped, 0);
}

/* ---- a refused packet leaves Van Jacobson's slots as they were ----
 * The same stream of TCP packets on two connections, ACKs of 40 octets
 * among data, goes out twice: once plainly, once with ppp_send_ip
 * refusing a VJ-compressible packet halfway (the compressor's allowance
 * used up, its queue bound passed, the transmit buffer full with and
 * without CCP). The refusal must change nothing: the slots are as before,
 * and every octet on the line after it is as in the plain run. */
static uint8_t vjr_log[2][65536];
static size_t vjr_n[2];

static void vjr_drain(int run)
{
    vjr_n[run] += ppp_output_bytes(&S, vjr_log[run] + vjr_n[run], sizeof vjr_log[run] - vjr_n[run]);
}

/* packet i of the stream: TCP on connection i % 2, an ACK alone (40
 * octets) three times in four, else 40 + 60 octets of data */
static size_t vjr_packet(unsigned i, uint8_t *ip)
{
    unsigned c = i % 2, k, len = i % 4 == 3 ? 100 : 40;
    uint32_t seq = 5000 + 60 * (i / 4), ack = 9000 + 100 * i, sum = 0;

    memset(ip, 0, len);
    ip[0] = 0x45; ip[2] = 0; ip[3] = (uint8_t)len;
    ip[4] = (uint8_t)(i >> 8); ip[5] = (uint8_t)i;
    ip[6] = 0x40; ip[8] = 64; ip[9] = 6;
    ip[12] = 10; ip[15] = 1; ip[16] = 192; ip[17] = 168; ip[19] = (uint8_t)(2 + c);
    ip[20] = 0x1f; ip[21] = 0x90; ip[22] = 0x40; ip[23] = (uint8_t)(1 + c);
    ip[24] = (uint8_t)(seq >> 24); ip[25] = (uint8_t)(seq >> 16); ip[26] = (uint8_t)(seq >> 8); ip[27] = (uint8_t)seq;
    ip[28] = (uint8_t)(ack >> 24); ip[29] = (uint8_t)(ack >> 16); ip[30] = (uint8_t)(ack >> 8); ip[31] = (uint8_t)ack;
    ip[32] = 0x50; ip[33] = 0x10; ip[34] = 0x20; ip[35] = 0x00;
    ip[36] = (uint8_t)(0x55 + i); ip[37] = (uint8_t)(0xaa ^ i);       /* a TCP checksum, carried as it is */
    for (k = 40; k < len; k++) ip[k] = (uint8_t)(k * 7 + i);
    for (k = 0; k < 20; k += 2) sum += (uint32_t)ip[k] << 8 | ip[k + 1];
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    ip[10] = (uint8_t)(~sum >> 8); ip[11] = (uint8_t)~sum;
    return len;
}

/* a UDP datagram of n octets that does not compress: plain IP, no VJ
 * slot touched */
static void vjr_udp(uint8_t *ip, size_t n)
{
    uint32_t x = 12345;
    size_t k;

    for (k = 0; k < n; k++) {
        x = x * 1103515245u + 12345u;
        ip[k] = (uint8_t)(x >> 16);
    }
    if (n < 20) return;
    memset(ip, 0, 20);
    ip[0] = 0x45; ip[2] = (uint8_t)(n >> 8); ip[3] = (uint8_t)n; ip[8] = 64; ip[9] = 17;
    ip[12] = 10; ip[15] = 1; ip[16] = 10; ip[19] = 2;
}

enum { VJR_CREDIT, VJR_QUEUE, VJR_ROOM_CCP, VJR_ROOM, VJR_N };

static void vjr_run(int how, int refuse)
{
    static uint8_t ip[1500];
    static ppp_vj_t before;
    ppp_config_t cfg;
    unsigned i;
    size_t len;
    int r;

    peer_vj = 1;
    if (how == VJR_ROOM) {
        base_cfg(&cfg);
        cfg.comp = 0;
        up(&cfg);
    } else {
        ccp_open(PPP_COMP_DEFLATE, 15, 0);
    }
    peer_vj = 0;
    CHECK_EQ_I(S.b->vj.tx_slots, 16);
    vjr_n[refuse] = 0;
    if (how == VJR_QUEUE) ppp_set_comp_queue(&S, 200);
    for (i = 0; i < 40; i++) {
        tick(40);
        len = vjr_packet(i, ip);
        CHECK_EQ_I(ppp_send_ip(&S, ip, len), 0);
        vjr_drain(refuse);
    }
    /* the moment: packet 40, an ACK, compressible against its slot */
    switch (how) {
    case VJR_CREDIT:
        /* plain IP that uses up the allowance (no tick in between) */
        vjr_udp(ip, 1500);
        tick(40);
        CHECK_EQ_I(ppp_send_ip(&S, ip, 1500), 0);
        break;
    case VJR_QUEUE:
        /* more waiting than the bound */
        vjr_udp(ip, 1000);
        tick(40);
        CHECK_EQ_I(ppp_send_ip(&S, ip, 1000), 0);
        break;
    default:
        /* plain IP until the transmit buffer takes no more */
        vjr_udp(ip, 300);
        do {
            tick(40);
            r = ppp_send_ip(&S, ip, 300);
        } while (r == 0);
        CHECK_EQ_I(r, PPP_ERR_FULL);
        /* and then one octet at a time, to the last octet it takes */
        vjr_udp(ip, 1);
        while (ppp_send_ip(&S, ip, 1) == 0)
            ;
        if (how == VJR_ROOM_CCP) CHECK(S.b->comp_credit > 0 && S.comp_queue == 0);
        break;
    }
    len = vjr_packet(40, ip);
    if (refuse) {
        memcpy(&before, &S.b->vj, sizeof before);
        CHECK_EQ_I(ppp_send_ip(&S, ip, len), PPP_ERR_FULL);
        CHECK(memcmp(&before, &S.b->vj, sizeof before) == 0);
    }
    /* what lets it through: time, or the line taking what waits */
    if (how == VJR_CREDIT) tick(40);
    else vjr_drain(refuse);
    CHECK_EQ_I(ppp_send_ip(&S, ip, len), 0);
    for (i = 41; i < 80; i++) {
        vjr_drain(refuse);
        tick(40);
        len = vjr_packet(i, ip);
        CHECK_EQ_I(ppp_send_ip(&S, ip, len), 0);
    }
    vjr_drain(refuse);
}

static void test_vj_refused(void)
{
    int how;

    for (how = 0; how < VJR_N; how++) {
        unsigned vjc;
        vjr_run(how, 0);
        vjc = status()->counters.vj_tx_comp;
        vjr_run(how, 1);
        CHECK(vjc > 40);                    /* most of the ACKs went compressed */
        CHECK_EQ_I(status()->counters.vj_tx_comp, vjc);
        CHECK(vjr_n[0] > 1000 && vjr_n[0] == vjr_n[1]);
        CHECK(memcmp(vjr_log[0], vjr_log[1], vjr_n[0]) == 0);
        if (vjr_n[0] != vjr_n[1] || memcmp(vjr_log[0], vjr_log[1], vjr_n[0]) != 0)
            printf("  refusal %d changed what went out\n", how);
    }
}

/* ---- anything at all on the CCP and compressed-data protocols ---- */
static void test_fuzz(void)
{
    static uint8_t pkt[1500];
    gen_t g;
    int alg, i;

    for (alg = PPP_COMP_DEFLATE; alg <= (int)PPP_COMP_MPPC; alg++) {
        ccp_open((unsigned)alg, 15, 0);
        gen_init(&g, 9000 + (uint32_t)alg);
        for (i = 0; i < 30000; i++) {
            size_t n = (size_t)(gen_next(&g) % (i % 50 ? 60 : 1500));
            uint32_t r = gen_next(&g);
            mk(&g, GEN_RANDOM, pkt, n);
            if (i % 16 == 0 && S.b->ccp.state != PPP_FSM_OPENED) {
                /* the peer brings CCP back up, so that most of the run
                 * meets a decompressor that is on */
                const uint8_t d[] = { O26(15) }, m[] = { OMPPC };
                tick(3100);
                scr_new = 0;
                push_cp(P_CCP, PPP_CONF_REQ, (uint8_t)i, alg == (int)PPP_COMP_MPPC ? m : d, alg == (int)PPP_COMP_MPPC ? 6 : 4);
                pull();
                if (scr_new) push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
                pull();
            }
            switch (r % 5) {
            case 0:
                /* a well-formed header in front of the noise half the time,
                 * and of those mostly the two reset codes */
                if (n >= 4 && (r & 0x1000)) {
                    pkt[0] = (uint8_t)((r & 0x6000) ? 14 + (r >> 16 & 1) : 1 + r / 5 % 16);
                    pkt[2] = (uint8_t)(n >> 8); pkt[3] = (uint8_t)n;
                }
                push(P_CCP, pkt, n);
                break;
            case 1:
                if (n >= 2) { pkt[0] = (uint8_t)(S.b->rx_seq >> 8) | (uint8_t)(alg == PPP_COMP_MPPC ? (r >> 8 & 0xe0) : 0); pkt[1] = (uint8_t)S.b->rx_seq; }
                push(P_COMP, pkt, n);
                break;
            case 2:
                push(P_COMP, pkt, n);
                break;
            case 3:
                push(PPP_PROTO_IP, pkt, n);
                break;
            default:
                tick(r / 5 % 4000);
                if (S.b->ccp.state == PPP_FSM_OPENED) (void)ppp_send_ip(&S, pkt, n);
                break;
            }
            pull();
            for (int k = 0; k < n_out; k++) {
                /* whatever we say on CCP is well-formed */
                if (out[k].proto == P_CCP)
                    CHECK(out[k].n >= 4 && ((size_t)out[k].d[2] << 8 | out[k].d[3]) == out[k].n);
                CHECK(out[k].n <= 1500);
                if (out[k].proto == P_CCP && out[k].d[0] == PPP_CONF_REQ && (r & 0x300))
                    push_cp(P_CCP, PPP_CONF_ACK, out[k].d[1], out[k].d + 4, out[k].n - 4);
            }
        }
        /* the link itself came to no harm */
        CHECK_EQ_I(status()->phase, PPP_PHASE_NETWORK);
        CHECK_EQ_I(status()->ip_up, 1);
        if (status()->counters.comp_rx_errors <= 100) printf("  errors %u opens %u\n", (unsigned)status()->counters.comp_rx_errors, (unsigned)status()->counters.ccp_opens);
        CHECK(status()->counters.comp_rx_errors > 100);
    }
}

/* MPPE (issue #6): the server offers and accepts 128-bit stateless MPPE in
 * CCP, encrypts what it sends and decrypts what it receives. The far end is
 * modelled with ppp_mppe directly (its keys are the server's, swapped). */
static void test_mppe(void)
{
    ppp_config_t cfg;
    ppp_mppe_t peer;
    frame_t *f;
    static const uint8_t ompe[6] = { 18, 6, 0x01, 0x00, 0x00, 0x40 };  /* 128-bit stateless */
    static const uint8_t ip[60] = { 0x45, 0x00, 0x00, 0x3c, 0x12, 0x34 };
    uint8_t enc[128], pt[128], plain[2 + 60];
    unsigned i;
    size_t n;
    int d;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(&cfg);
    cfg.comp = 0;              /* encryption only */
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;

    /* the server's own CCP request is 128-bit stateless MPPE on option 18 */
    CHECK(scr_new && same(&scr, ompe, 6));
    /* the peer requests the same: Ack (our transmit direction) */
    push_cp(P_CCP, PPP_CONF_REQ, 20, ompe, 6);
    pull();
    f = find(P_CCP, PPP_CONF_ACK);
    CHECK(f && same(f, ompe, 6));
    /* the peer Acks the server's request (our receive); CCP opens */
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    CHECK(status()->ccp_state == PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);

    /* far end: its receive key is the server's send key, and vice versa */
    ppp_mppe_begin(&peer, inj_r, inj_s, 16, PPP_MPPE_FORCE_NONE);

    /* server -> peer: the datagram goes out MPPE-encrypted (0x00FD) */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    pull();
    f = find(P_COMP, 0);
    CHECK(f != NULL);
    if (f) {
        d = ppp_mppe_decrypt(&peer, f->d, f->n, pt, sizeof pt);
        CHECK_EQ_I(d, (int)sizeof ip + 2);
        CHECK(d == (int)sizeof ip + 2 && pt[0] == 0x00 && pt[1] == 0x21 &&
              memcmp(pt + 2, ip, sizeof ip) == 0);
    }

    /* peer -> server: an MPPE frame is decrypted and delivered as IP */
    plain[0] = 0x00; plain[1] = 0x21;
    memcpy(plain + 2, ip, sizeof ip);
    n = ppp_mppe_encrypt(&peer, plain, sizeof plain, enc, sizeof enc);
    ip_count = 0;
    push(P_COMP, enc, n);
    CHECK_EQ_I(ip_count, 1);
    CHECK_EQ_I((int)ip_len, (int)sizeof ip);
    CHECK(memcmp(ip_got, ip, sizeof ip) == 0);

    /* a CCP re-open does not key MPPE again (new data under a used RC4 key
     * stream): the count goes on */
    push_cp(P_CCP, PPP_CONF_REQ, 40, ompe, 6);
    pull();
    if (scr_new)
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    pull();
    f = find(P_COMP, 0x90);
    CHECK(f && ppp_mppe_decrypt(&peer, f->d, f->n, pt, sizeof pt) == (int)sizeof ip + 2);
}

/* bring MPPE up both ways on a fresh session (keys injected) */
static void mppe_open(ppp_config_t *cfg)
{
    static const uint8_t ompe[6] = { 18, 6, 0x01, 0x00, 0x00, 0x40 };
    unsigned i;
    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(cfg);
    cfg->encrypt = 1;
    inject_mppe = 1;
    up(cfg);
    inject_mppe = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 20, ompe, 6);
    pull();
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
}

/* the corners of MPPE found in review */
/* An outage longer than the window: the first packets after it are dropped,
 * then the peer's count is followed and the call goes on. A count that never
 * moves ends the link, which would stay up carrying nothing. */
static void test_mppe_lost(void)
{
    ppp_config_t cfg;
    static ppp_mppe_t peer;
    static const uint8_t ompe[6] = { 18, 6, 0x01, 0x00, 0x00, 0x40 };
    static const uint8_t ip[40] = { 0x45, 0x00, 0x00, 0x28 };
    uint8_t enc[128], plain[2 + 40];
    unsigned i;
    size_t n;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(&cfg);
    cfg.comp = 0;
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 20, ompe, 6);
    pull();
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
    ppp_mppe_begin(&peer, inj_r, inj_s, 16, PPP_MPPE_FORCE_NONE);
    plain[0] = 0x00; plain[1] = 0x21;
    memcpy(plain + 2, ip, sizeof ip);
    n = ppp_mppe_encrypt(&peer, plain, sizeof plain, enc, sizeof enc);
    ip_count = 0;
    push(P_COMP, enc, n);
    CHECK_EQ_I(ip_count, 1);
    for (i = 0; i < PPP_MPPE_WINDOW; i++)                  /* a long outage */
        (void)ppp_mppe_encrypt(&peer, plain, sizeof plain, enc, sizeof enc);
    for (i = 0; i < 700; i++) {
        n = ppp_mppe_encrypt(&peer, plain, sizeof plain, enc, sizeof enc);
        push(P_COMP, enc, n);
        if (i % 20 == 0) pull();
    }
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK(ip_count > 300);
    ip_count = 0;
    for (i = 0; i < PPP_MPPE_LATE_MAX - 1; i++)
        push(P_COMP, enc, n);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    push(P_COMP, enc, n);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_MPPE_LOST);
    CHECK_EQ_I(ip_count, 0);
}

/* What the peer asked for on option 18 is kept for the log whether or not
 * we encrypt: a client that wants MPPE from a server that does not
 * encrypt (Windows error 742) shows its request. */
static void test_mppe_logged(void)
{
    ppp_config_t cfg;
    static const uint8_t req[6] = { 18, 6, 0, 0, 0, 0x21 };    /* MPPC and 40-bit */

    base_cfg(&cfg);
    cfg.comp = PPP_COMP_MPPC;
    cfg.encrypt = 0;
    up(&cfg);
    push_cp(P_CCP, PPP_CONF_REQ, 5, req, 6);
    pull();
    CHECK(find(P_CCP, PPP_CONF_NAK) != NULL);               /* toward MPPC alone */
    CHECK(status()->counters.mppe_seen & PPP_MPPE_SEEN_REQ);
    CHECK_EQ_I((int)status()->counters.mppe_peer_req, 0x21);
}

/* Encryption on request (cfg.encrypt 0, the default): a caller that asks
 * for MPPE gets it, given MS-CHAPv2's keys; one that does not gets the
 * compression it asks for, in the clear. Once a caller has asked, nothing
 * goes in the clear either way. */
static void test_mppe_on_request(void)
{
    ppp_config_t cfg;
    frame_t *f;
    static const uint8_t w60[6] = { 18, 6, 0, 0, 0, 0x60 }, s128[6] = { 18, 6, 0, 0, 0, 0x40 };
    static const uint8_t d15[4] = { O26(15) };
    static const uint8_t ip[40] = { 0x45, 0x00, 0x00, 0x28 };
    unsigned i;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }

    /* (a) Windows: asks for stateful MPPE. With the keys in hand CCP waits
     * for the caller's request first (pppd with require-mppe gives up on a
     * server whose first request is not MPPE): ours then matches it */
    base_cfg(&cfg);
    cfg.comp = BOTH;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    CHECK(!scr_new);                                               /* nothing of ours yet */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);                /* the clear, until it asks */
    pull();
    push_cp(P_CCP, PPP_CONF_REQ, 5, w60, 6);
    pull();
    CHECK(scr_new && same(&scr, s128, 6));                         /* ours: MPPE, stateful, 128 */
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && same(f, s128, 6));                                  /* its: toward one key length */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), PPP_ERR_DOWN);     /* asked: no cleartext now */
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    push_cp(P_CCP, PPP_CONF_REQ, 6, s128, 6);
    pull();
    CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->counters.mppe_keybits, 128);
    CHECK_EQ_I(status()->counters.mppe_v1, 0);                    /* not keyed from MS-CHAP v1 */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    pull();
    CHECK(find(P_COMP, 0) != NULL && find(PPP_PROTO_IP, 0) == NULL);
    /* a cleartext datagram from a caller that asked: dropped */
    ip_count = 0;
    push(PPP_PROTO_IP, ip, sizeof ip);
    CHECK_EQ_I(ip_count, 0);

    /* pppd's require-mppe-128: stateless 128 asked, ours the same at once */
    {
        static const uint8_t h128[6] = { 18, 6, 0x01, 0, 0, 0x40 };
        base_cfg(&cfg);
        cfg.comp = BOTH;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, h128, 6);
        pull();
        CHECK(scr_new && same(&scr, h128, 6));
        f = find(P_CCP, PPP_CONF_ACK);
        CHECK(f && same(f, h128, 6));
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        ppp_tick(&S, 10);
        pull();
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
        CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
    }

    /* (b) a caller that asks for no encryption (pppd, Deflate): Deflate, and
     * IP in the clear before and after */
    base_cfg(&cfg);
    cfg.comp = BOTH;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    push_cp(P_CCP, PPP_CONF_REQ, 5, d15, 4);
    pull();
    CHECK(scr_new && scr.n > 4 && scr.d[4] == 26);                 /* ours: Deflate */
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    ppp_tick(&S, 10);
    pull();
    CHECK(status()->ccp_state == PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_DEFLATE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_DEFLATE);
    CHECK_EQ_I(status()->counters.mppe_keybits, 0);
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);

    /* a caller that sends no CCP request: ours goes out a Restart period on */
    base_cfg(&cfg);
    cfg.comp = BOTH;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    CHECK(!scr_new);
    for (i = 0; i < 40 && !scr_new; i++) { ppp_tick(&S, 100); pull(); }
    CHECK(scr_new && scr.n > 4 && scr.d[4] == 26);
    CHECK(i >= 25 && i <= 31);                                     /* the default 3 s */

    /* (c) a caller that asks for Deflate first, Acks ours, then asks for
     * MPPE: no Deflate one way and MPPE the other, CCP again with MPPE */
    base_cfg(&cfg);
    cfg.comp = BOTH;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 4, d15, 4);
    pull();
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4); /* our Deflate */
    pull();
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 5, s128, 6);                      /* its MPPE */
    pull();
    CHECK(status()->comp_rx != PPP_COMP_DEFLATE || status()->comp_tx != PPP_COMP_MPPE);
    CHECK(scr_new && scr.n > 4 && scr.d[4] == 18);
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    if (status()->ccp_state != PPP_FSM_OPENED) {
        push_cp(P_CCP, PPP_CONF_REQ, 7, s128, 6);
        pull();
    }
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);

    /* (e) MPPE and MPPC asked in one request, by a client that hangs up on
     * a Nak toward MPPC alone: it gets both, at one key length */
    {
        static const uint8_t xp_e1[6] = { 18, 6, 0, 0, 0, 0xe1 }, both[6] = { 18, 6, 0, 0, 0, 0x41 };
        base_cfg(&cfg);
        cfg.comp = BOTH;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, xp_e1, 6);
        pull();
        f = find(P_CCP, PPP_CONF_NAK);
        CHECK(f && same(f, both, 6));                              /* toward 128-bit, its mode */
        CHECK(scr_new && same(&scr, both, 6));                     /* ours the same from the first */
        CHECK(ppp_send_ip(&S, ip, sizeof ip) != 0);                /* nothing in the clear */
    }
    {
        static const uint8_t opt61[6] = { 18, 6, 0, 0, 0, 0x61 };
        /* and with no MPPC to give (compression off) the same */
        base_cfg(&cfg);
        cfg.comp = 0;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, opt61, 6);
        pull();
        f = find(P_CCP, PPP_CONF_NAK);
        CHECK(f && same(f, s128, 6));
        CHECK(scr_new && same(&scr, s128, 6));
    }

    /* (d) no keys (the login was not MS-CHAPv2): its MPPE request is Nak'd
     * down to MPPC, the call goes on in the clear */
    base_cfg(&cfg);
    cfg.comp = BOTH;
    up(&cfg);
    push_cp(P_CCP, PPP_CONF_REQ, 5, w60, 6);
    pull();
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && f->n == 10 && f->d[9] == 0x01);
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
}

/* Van Jacobson with MPPE: the datagram is compressed first, the result
 * (0x002d / 0x002f) encrypted; and from a caller that asked for
 * encryption, a cleartext VJ packet is dropped */
static void test_vj_mppe(void)
{
    ppp_config_t cfg;
    static ppp_mppe_t peer;
    static ppp_vj_t pvj;
    static const uint8_t ompe[6] = { 18, 6, 0x01, 0x00, 0x00, 0x40 };
    static uint8_t ip[200], pt[300], back[300], plain[300], enc[300], w[300];
    frame_t *f;
    unsigned i, ok = 0, vj = 0;
    size_t n;
    int d;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(&cfg);
    cfg.comp = 0;
    cfg.encrypt = 1;
    inject_mppe = 1; peer_vj = 1;
    up(&cfg);
    inject_mppe = 0; peer_vj = 0;
    CHECK_EQ_I(status()->counters.vj_tx_slots, 16);
    push_cp(P_CCP, PPP_CONF_REQ, 20, ompe, 6);
    pull();
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    ppp_mppe_begin(&peer, inj_r, inj_s, 16, PPP_MPPE_FORCE_NONE);
    ppp_vj_rx_init(&pvj, 16);
    /* a TCP stream to the caller */
    memset(ip, 0, 40);
    ip[0] = 0x45; ip[3] = 140; ip[6] = 0x40; ip[8] = 64; ip[9] = 6;
    ip[12] = 10; ip[15] = 1; ip[16] = 10; ip[19] = 2;
    ip[20] = 0; ip[21] = 80; ip[22] = 4; ip[23] = 1; ip[32] = 0x50; ip[33] = 0x10; ip[34] = 0x10;
    for (i = 0; i < 10; i++) {
        uint32_t seq = 1000 + 100 * i, sum = 0; unsigned k;
        ip[4] = 0; ip[5] = (uint8_t)(i + 1);
        ip[24] = (uint8_t)(seq >> 24); ip[25] = (uint8_t)(seq >> 16); ip[26] = (uint8_t)(seq >> 8); ip[27] = (uint8_t)seq;
        ip[10] = ip[11] = 0;
        for (k = 0; k < 20; k += 2) sum += (uint32_t)ip[k] << 8 | ip[k + 1];
        while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
        ip[10] = (uint8_t)(~sum >> 8); ip[11] = (uint8_t)~sum;
        for (k = 40; k < 140; k++) ip[k] = (uint8_t)(k + i);
        CHECK_EQ_I(ppp_send_ip(&S, ip, 140), 0);
        pull();
        f = find(P_COMP, 0);
        if (!f) continue;
        d = ppp_mppe_decrypt(&peer, f->d, f->n, pt, sizeof pt);
        if (d < 2) continue;
        if (pt[0] == 0 && (pt[1] == 0x2d || pt[1] == 0x2f)) {
            int r;
            vj++;
            r = ppp_vj_uncompress(&pvj, pt[1], pt + 2, (size_t)d - 2, back, sizeof back);
            if (r == 140 && memcmp(back, ip, 140) == 0) ok++;
        }
    }
    CHECK_EQ_I(vj, 10);
    CHECK_EQ_I(ok, 10);
    CHECK(find(PPP_PROTO_VJC, 0) == NULL && find(PPP_PROTO_VJUC, 0) == NULL);  /* never in the clear */
    /* from the caller: VJ under MPPE is delivered; VJ in the clear is not */
    {
        static ppp_vj_t ptx;
        uint16_t pr;
        ppp_vj_tx_init(&ptx, 16, 1);
        ip_count = 0;
        pr = ppp_vj_compress(&ptx, ip, 140, w, sizeof w, &n);
        plain[0] = (uint8_t)(pr >> 8); plain[1] = (uint8_t)pr;
        memcpy(plain + 2, w, n);
        n = ppp_mppe_encrypt(&peer, plain, n + 2, enc, sizeof enc);
        push(P_COMP, enc, n);
        CHECK_EQ_I(ip_count, 1);
        CHECK(ip_len == 140 && memcmp(ip_got, ip, 140) == 0);
        pr = ppp_vj_compress(&ptx, ip, 140, w, sizeof w, &n);
        push(pr, w, n);                         /* cleartext */
        CHECK_EQ_I(ip_count, 1);
    }
}

static void test_mppe_edges(void)
{
    static const uint8_t ompe[6] = { 18, 6, 0x01, 0x00, 0x00, 0x40 };
    static uint8_t big[1500];
    ppp_config_t cfg;
    uint32_t errs;
    unsigned ms;

    /* with encryption the compressors are off whatever comp says: the
     * server's request is MPPE, not Deflate (base_cfg leaves comp at its
     * default, Deflate and MPPC) */
    mppe_open(&cfg);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);

    /* MRU: MPPE adds 4 octets and has no native form to fall back on */
    CHECK_EQ_I(ppp_send_ip(&S, big, 1500 - PPP_MPPE_OVERHEAD + 1), PPP_ERR_SIZE);
    CHECK_EQ_I(ppp_send_ip(&S, big, 1500 - PPP_MPPE_OVERHEAD), 0);
    pull();

    /* a frame too short for MPPE is dropped and counted, with no CCP
     * Reset-Request (which could only lead to a renegotiation) */
    errs = status()->counters.comp_rx_errors;
    push(P_COMP, ompe, 2);
    pull();
    CHECK(find(P_CCP, 14) == NULL);
    CHECK(status()->counters.comp_rx_errors > errs);
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);

    /* the peer refuses our MPPE request but asks for MPPE itself: our
     * receive direction is not MPPE, so CCP opening must end the link, not
     * encrypt toward a peer that agreed to nothing of the kind */
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    push_cp(P_CCP, PPP_CONF_REJ, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    if (scr_new)                                   /* the server's empty request */
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    push_cp(P_CCP, PPP_CONF_REQ, 21, ompe, 6);
    pull();
    ppp_tick(&S, 10);
    pull();
    CHECK(status()->comp_tx != PPP_COMP_MPPE);
    CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);

    /* a request with a second, short option 18 is not Acked (each copy is
     * judged with its own length) */
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    {
        static const uint8_t two[10] = { 18, 6, 0x01, 0x00, 0x00, 0x40, 18, 4, 0x00, 0x40 };
        push_cp(P_CCP, PPP_CONF_REQ, 22, two, sizeof two);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) == NULL);
        CHECK(find(P_CCP, PPP_CONF_NAK) != NULL);
    }

    /* the peer has no CCP at all: with encryption required the link ends */
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    {
        uint8_t rej[2 + 8] = { 0x80, 0xfd };
        memcpy(rej + 2, scr.d, 8);
        push_cp(PPP_PROTO_LCP, 8, 9, rej, sizeof rej);      /* LCP Protocol-Reject of CCP */
        pull();
        ppp_tick(&S, 10);
        pull();
        CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
    }

    /* CCP never answered: after its whole retry span the link ends rather
     * than stay up carrying nothing */
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    for (ms = 0; ms < 3000u * 10u && status()->end_reason == PPP_END_NONE; ms += 100) {
        ppp_tick(&S, 100);
        pull();
    }
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);            /* not before the span */
    for (; ms < 3000u * 12u && status()->end_reason == PPP_END_NONE; ms += 100) {
        ppp_tick(&S, 100);
        pull();
    }
    CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
}

/* ---- a Windows dial-up client's MPPE, modelled from RFC 3078 (issue #6) ----
 *
 * Windows does stateless ("historyless", H bit) MPPE only on its VPN links;
 * on a modem or PPPoE link it asks for stateful MPPE, Naks a request for
 * stateless down to stateful, and cannot be talked into stateless (pppd's
 * require-mppe-128 without mppe-stateful loses Windows PPPoE clients the
 * same way: linux-kernel 2011-03, "MPPE stateful mode problem").
 *
 * Its stateful data path, as RFC 3078 has it and as that report saw it:
 * one RC4 stream per key; the key changes on "flag" packets (count low
 * octet 0xFF), which Windows sends WITHOUT the FLUSHED bit; FLUSHED means
 * only "RC4 started again from the current key" (set on its first packet
 * and after a CCP Reset-Request, which it answers with no Reset-Ack and
 * Code-Rejects one sent to it). Written here apart from ppp_mppe.c; only
 * the key derivation (proven against the kernel) and RC4 are shared. */
typedef struct {
    uint8_t start[16], session[16];
    uint16_t count;
    ppp_rc4_t rc4;
    int flush_next;     /* tx: RC4 again from the current key, FLUSHED set */
    int discard;        /* rx: lost step, waiting for FLUSHED (RFC 3078 8.2) */
} win_dir_t;

static void win_begin(win_dir_t *d, const uint8_t start[16])
{
    memcpy(d->start, start, 16);
    ppp_mppe_initial_key(d->start, d->session, 16, PPP_MPPE_FORCE_NONE);
    ppp_rc4_init(&d->rc4, d->session, 16);
    d->count = 0xfff;
    d->flush_next = 1;  /* Windows sets FLUSHED on its first packet */
    d->discard = 0;
}

static size_t win_encrypt(win_dir_t *d, const uint8_t *in, size_t n, uint8_t *out)
{
    unsigned hdr = PPP_MPPE_ENCRYPT;
    d->count = (uint16_t)((d->count + 1) & 0xfff);
    if ((d->count & 0xff) == 0xff) {         /* flag packet: new key, no FLUSHED */
        ppp_mppe_change_key(d->start, d->session, 16, PPP_MPPE_FORCE_NONE);
        ppp_rc4_init(&d->rc4, d->session, 16);
    }
    if (d->flush_next) {
        ppp_rc4_init(&d->rc4, d->session, 16);
        hdr |= PPP_MPPE_FLUSHED;
        d->flush_next = 0;
    }
    hdr |= d->count;
    out[0] = (uint8_t)(hdr >> 8); out[1] = (uint8_t)hdr;
    ppp_rc4(&d->rc4, in, out + 2, n);
    return n + 2;
}

/* 0 decrypted, -1 dropped (lost step: the caller would send a Reset-Request) */
static int win_decrypt(win_dir_t *d, const uint8_t *in, size_t n, uint8_t *out)
{
    unsigned hdr = (unsigned)in[0] << 8 | in[1], c = hdr & 0xfff;
    int flushed = (hdr & PPP_MPPE_FLUSHED) != 0;
    if (!d->discard && c == ((d->count + 1u) & 0xfff)) {
        d->count = (uint16_t)c;
        if ((c & 0xff) == 0xff) {
            ppp_mppe_change_key(d->start, d->session, 16, PPP_MPPE_FORCE_NONE);
            ppp_rc4_init(&d->rc4, d->session, 16);
        }
        if (flushed)
            ppp_rc4_init(&d->rc4, d->session, 16);
    } else if (!flushed) {
        d->discard = 1;
        return -1;
    } else {
        /* the flag packets in between changed the key, and this one if it is one */
        while (d->count != c) {
            d->count = (uint16_t)((d->count + 1) & 0xfff);
            if ((d->count & 0xff) == 0xff)
                ppp_mppe_change_key(d->start, d->session, 16, PPP_MPPE_FORCE_NONE);
        }
        ppp_rc4_init(&d->rc4, d->session, 16);
        d->discard = 0;
    }
    ppp_rc4(&d->rc4, in + 2, out, n - 2);
    return 0;
}

/* CCP as a Windows dial-up client negotiates it; `ask` is what its
 * Configure-Request carries on option 18 (0x60: 40 or 128 bit, "require
 * encryption"; 0x40: "maximum strength"; 0x61 or, on XP, 0xe1 the same
 * with software compression on), `nak` what it answers a request for
 * stateless with */
static void win_ccp(uint32_t ask, uint32_t nak)
{
    static const uint8_t s128[6] = { 18, 6, 0, 0, 0, 0x40 };   /* stateful 128 */
    uint8_t req[6] = { 18, 6, 0, 0, 0, 0 }, nk[6] = { 18, 6, 0, 0, 0, 0 };
    frame_t *f;
    req[2] = (uint8_t)(ask >> 24); req[3] = (uint8_t)(ask >> 16); req[4] = (uint8_t)(ask >> 8); req[5] = (uint8_t)ask;
    nk[2] = (uint8_t)(nak >> 24); nk[3] = (uint8_t)(nak >> 16); nk[4] = (uint8_t)(nak >> 8); nk[5] = (uint8_t)nak;

    /* its request: the server Naks it down to one key length, in the mode
     * it asked for (RFC 3078 section 2: the strongest; stateless only if
     * the peer asked for it) */
    push_cp(P_CCP, PPP_CONF_REQ, 5, req, sizeof req);
    pull();
    f = find(P_CCP, ask == 0x40 ? PPP_CONF_ACK : PPP_CONF_NAK);   /* stateful 128 as it is */
    CHECK(f && same(f, s128, 6));
    if (f && !same(f, s128, 6))
        printf("    Nak of the Windows request: %02x %02x %02x %02x\n", f->d[6], f->d[7], f->d[8], f->d[9]);
    /* the server's request for stateless: Windows Naks it toward stateful */
    CHECK(scr_new);
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], nk, sizeof nk);
    pull();
    CHECK(scr_new && same(&scr, s128, 6));
    if (scr_new && !same(&scr, s128, 6))
        printf("    the server's request after the Nak: %u octets\n", (unsigned)scr.n);
    /* both sides now agree stateful 128-bit */
    push_cp(P_CCP, PPP_CONF_REQ, 6, s128, 6);
    pull();
    f = find(P_CCP, PPP_CONF_ACK);
    CHECK(f && same(f, s128, 6));
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    ppp_tick(&S, 10);
    pull();
}

static void test_mppe_windows(void)
{
    static const uint32_t asks[3][2] = {
        { 0x00000060, 0x00000040 },     /* XP / 11 "require encryption" */
        { 0x00000040, 0x00000040 },     /* "require maximum strength" */
        { 0x00000061, 0x00000041 },     /* MPPC asked too (software compression on) */
    };
    ppp_config_t cfg;
    win_dir_t wtx, wrx;     /* the client's send and receive directions */
    static uint8_t ip[200], plain[202], enc[210], pt[210];
    unsigned i, k, good, flags;
    size_t n;
    frame_t *f;

    for (k = 0; k < 3; k++) {
        for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
        base_cfg(&cfg);
        cfg.comp = 0;
        cfg.encrypt = 1;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        win_ccp(asks[k][0], asks[k][1]);
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
        CHECK(status()->ccp_state == PPP_FSM_OPENED);
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
        CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
    }
    if (status()->comp_tx != PPP_COMP_MPPE)
        return;

    win_begin(&wtx, inj_r);     /* the client sends with the server's receive key */
    win_begin(&wrx, inj_s);
    for (i = 0; i < sizeof ip; i++) ip[i] = (uint8_t)(i * 7 + 3);
    ip[0] = 0x45;

    /* 700 packets each way: across the flag packets 0x0FF, 0x1FF, 0x2FF */
    good = 0; flags = 0;
    for (k = 0; k < 700; k++) {
        ip[1] = (uint8_t)k; ip[2] = (uint8_t)(k >> 8);
        CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
        ppp_tick(&S, 50);
        pull();
        f = find(P_COMP, 0);
        if (f && f->n == sizeof ip + 4) {
            unsigned c = ((unsigned)f->d[0] << 8 | f->d[1]) & 0xfff;
            if ((c & 0xff) == 0xff) flags++;
            if (win_decrypt(&wrx, f->d, f->n, pt) == 0 && pt[0] == 0 && pt[1] == 0x21 &&
                memcmp(pt + 2, ip, sizeof ip) == 0)
                good++;
        }
    }
    CHECK_EQ_I(good, 700);
    CHECK_EQ_I(flags, 2);
    good = 0;
    for (k = 0; k < 700; k++) {
        ip[1] = (uint8_t)k; ip[2] = (uint8_t)(k >> 8);
        plain[0] = 0; plain[1] = 0x21;
        memcpy(plain + 2, ip, sizeof ip);
        n = win_encrypt(&wtx, plain, sizeof plain, enc);
        ip_count = 0;
        push(P_COMP, enc, n);
        if (ip_count == 1 && ip_len == sizeof ip && memcmp(ip_got, ip, sizeof ip) == 0) good++;
    }
    CHECK_EQ_I(good, 700);
    pull();
    CHECK(find(P_CCP, RESET_REQ) == NULL);

    /* a packet from the client is lost (RFC 3078 8.2): the next is dropped,
     * one Reset-Request goes out, and the client's next packet (FLUSHED)
     * brings the server back in step. Lost across a flag packet as well. */
    for (k = 0; k < 2; k++) {
        unsigned lose = k == 0 ? 1 : 300;
        for (i = 0; i < lose; i++)
            (void)win_encrypt(&wtx, plain, sizeof plain, enc);
        ip_count = 0;
        n = win_encrypt(&wtx, plain, sizeof plain, enc);
        push(P_COMP, enc, n);
        n = win_encrypt(&wtx, plain, sizeof plain, enc);
        push(P_COMP, enc, n);
        CHECK_EQ_I(ip_count, 0);
        pull();
        CHECK_EQ_I(count(P_CCP), 1);
        f = find(P_CCP, RESET_REQ);
        CHECK(f != NULL);
        /* the client answers by flushing (and with no Reset-Ack) */
        wtx.flush_next = 1;
        n = win_encrypt(&wtx, plain, sizeof plain, enc);
        push(P_COMP, enc, n);
        CHECK_EQ_I(ip_count, 1);
        CHECK(ip_count == 1 && memcmp(ip_got, ip, sizeof ip) == 0);
        n = win_encrypt(&wtx, plain, sizeof plain, enc);
        push(P_COMP, enc, n);
        CHECK_EQ_I(ip_count, 2);
    }

    /* the client lost one of ours and asks for a reset: no Reset-Ack (it
     * would Code-Reject one), and the server's next packet resynchronises
     * it: the next count, RC4 started again from the current key. */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    pull();                                     /* this one is lost */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    pull();
    f = find(P_COMP, 0);
    CHECK(f && win_decrypt(&wrx, f->d, f->n, pt) == -1);
    push_cp(P_CCP, RESET_REQ, 77, NULL, 0);
    pull();
    /* a Reset-Ack goes out (the Linux kernel waits for one) until the
     * client Code-Rejects it, as Windows does; then no more of them */
    f = find(P_CCP, RESET_ACK);
    CHECK(f && f->d[1] == 77);
    if (f) {
        uint8_t rej[4];
        memcpy(rej, f->d, 4);
        push_cp(P_CCP, PPP_CODE_REJ, 3, rej, 4);
    }
    push_cp(P_CCP, RESET_REQ, 78, NULL, 0);     /* the same request again */
    pull();
    CHECK(find(P_CCP, RESET_ACK) == NULL);
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    ppp_tick(&S, 50);
    pull();
    f = find(P_COMP, 0);
    CHECK(f != NULL);
    if (f) {
        unsigned hdr = (unsigned)f->d[0] << 8 | f->d[1];
        CHECK(hdr & PPP_MPPE_FLUSHED);
        CHECK_EQ_I(hdr & 0xfff, (wrx.count + 3) & 0xfff);
        CHECK_EQ_I(win_decrypt(&wrx, f->d, f->n, pt), 0);
        CHECK(pt[0] == 0 && pt[1] == 0x21 && memcmp(pt + 2, ip, sizeof ip) == 0);
    }
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
    ppp_tick(&S, 50);
    pull();
    f = find(P_COMP, 0);
    CHECK(f && win_decrypt(&wrx, f->d, f->n, pt) == 0 && memcmp(pt + 2, ip, sizeof ip) == 0);
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->ip_up, 1);

}

/* A client with short keys only (Windows 9x/ME without the 128-bit
 * upgrade: 40-bit; some NT clients: 56-bit), stateful as on a modem: its
 * request is taken as it is, our request for 128-bit is Nak'd down to its
 * key length and asked for again at that length, and data runs both ways
 * under 8-octet keys. A client that offers 128-bit too still gets 128. */
static void short_key(uint32_t bit, int force)
{
    ppp_config_t cfg;
    static ppp_mppe_t peer;
    static const uint8_t ip[60] = { 0x45, 0x00, 0x00, 0x3c, 0x77 };
    uint8_t req[6] = { 18, 6, 0, 0, 0, (uint8_t)bit }, enc[128], pt[128], plain[2 + 60];
    frame_t *f;
    unsigned i;
    size_t n;
    int d;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    /* its request (stateful, the one key length): Acked as it is */
    push_cp(P_CCP, PPP_CONF_REQ, 5, req, 6);
    pull();
    f = find(P_CCP, PPP_CONF_ACK);
    CHECK(f && same(f, req, 6));
    /* ours, for 128-bit: Nak'd to its key length; asked again at that */
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], req, 6);
    pull();
    CHECK(scr_new && same(&scr, req, 6));
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK(status()->ccp_state == PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->counters.mppe_keybits, bit == 0x20 ? 40 : 56);

    ppp_mppe_begin(&peer, inj_r, inj_s, 8, force);
    ppp_mppe_stateful(&peer, 1, 1);
    for (i = 0; i < 300; i++) {                     /* across a flag packet */
        CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
        ppp_tick(&S, 50);
        pull();
        f = find(P_COMP, 0);
        CHECK(f != NULL);
        if (!f) break;
        d = ppp_mppe_decrypt(&peer, f->d, f->n, pt, sizeof pt);
        CHECK(d == (int)sizeof ip + 2 && pt[1] == 0x21 && memcmp(pt + 2, ip, sizeof ip) == 0);
    }
    plain[0] = 0x00; plain[1] = 0x21;
    memcpy(plain + 2, ip, sizeof ip);
    ip_count = 0;
    for (i = 0; i < 300; i++) {
        n = ppp_mppe_encrypt(&peer, plain, sizeof plain, enc, sizeof enc);
        push(P_COMP, enc, n);
    }
    CHECK_EQ_I(ip_count, 300);
    CHECK(memcmp(ip_got, ip, sizeof ip) == 0);
}

static void test_mppe_short_keys(void)
{
    ppp_config_t cfg;
    frame_t *f;
    static const uint8_t l40[6] = { 18, 6, 0, 0, 0, 0x20 }, both[6] = { 18, 6, 0, 0, 0, 0xe0 },
                         s128[6] = { 18, 6, 0, 0, 0, 0x40 };

    /* as pppd with require-mppe-40 does: stateless 40-bit requested, and
     * our 128-bit request Rejected rather than Nak'd. Its own request has
     * shown its key length: ask again at that, not give up MPPE */
    {
        static const uint8_t h40[6] = { 18, 6, 0x01, 0, 0, 0x20 };
        base_cfg(&cfg);
        cfg.encrypt = 1;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, h40, 6);
        pull();
        f = find(P_CCP, PPP_CONF_ACK);
        CHECK(f && same(f, h40, 6));
        scr_new = 0;
        push_cp(P_CCP, PPP_CONF_REJ, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        CHECK(scr_new && same(&scr, h40, 6));
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        ppp_tick(&S, 10);
        pull();
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
        CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
        CHECK_EQ_I(status()->counters.mppe_keybits, 40);
    }

    /* a Nak (one frame anyone on the line could inject) never takes the
     * key length below what the peer's own request offered: a peer that
     * asked for 128 is not talked down to 40 */
    {
        static const uint8_t s128s[6] = { 18, 6, 0, 0, 0, 0x40 }, l40s[6] = { 18, 6, 0, 0, 0, 0x20 };
        int ok40 = 0;
        unsigned k;
        base_cfg(&cfg);
        cfg.encrypt = 1;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, both, 6);           /* the peer offers 40, 56 and 128 */
        pull();
        for (k = 0; k < 6; k++) {                           /* the injected Naks */
            scr_new = 0;
            push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], l40s, 6);
            pull();
            if (scr_new && same(&scr, l40s, 6)) ok40 = 1;
        }
        CHECK(!ok40);                                       /* never asked for 40 */
        push_cp(P_CCP, PPP_CONF_REQ, 6, both, 6);
        pull();
        f = find(P_CCP, PPP_CONF_NAK);
        CHECK(f && same(f, s128, 6));                       /* still 128 for the peer */
        for (k = 0; k < 400 && status()->end_reason == PPP_END_NONE; k++) { ppp_tick(&S, 100); pull(); }
        CHECK(status()->counters.mppe_keybits != 40);
        (void)s128s;
    }
    /* nor a later request (one injected, say) that claims only 40 after
     * the peer asked for 128: the floor only ever rises */
    {
        static const uint8_t l40s[6] = { 18, 6, 0, 0, 0, 0x20 };
        base_cfg(&cfg);
        cfg.encrypt = 1;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, s128, 6);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
        push_cp(P_CCP, PPP_CONF_REQ, 6, l40s, 6);
        pull();
        f = find(P_CCP, PPP_CONF_NAK);
        CHECK(f && same(f, s128, 6));                       /* 128 still, not 40 */
        CHECK(find(P_CCP, PPP_CONF_ACK) == NULL);
    }
    /* the order the other way: the Nak first, then the request for 128 */
    {
        static const uint8_t l40s[6] = { 18, 6, 0, 0, 0, 0x20 };
        base_cfg(&cfg);
        cfg.encrypt = 1;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], l40s, 6);
        pull();
        push_cp(P_CCP, PPP_CONF_REQ, 5, s128, 6);
        pull();
        f = find(P_CCP, PPP_CONF_ACK);
        CHECK(f && same(f, s128, 6));                       /* 128 Acked, not Nak'd to 40 */
        scr_new = 0;
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        ppp_tick(&S, 10);
        pull();
        CHECK(status()->counters.mppe_keybits != 40);
        if (status()->comp_tx == PPP_COMP_MPPE) CHECK_EQ_I(status()->counters.mppe_keybits, 128);
    }

    short_key(0x20, PPP_MPPE_FORCE_40);             /* 40-bit */
    short_key(0x80, PPP_MPPE_FORCE_56);             /* 56-bit */

    /* offered 40, 56 and 128 at once: 128 */
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 5, both, 6);
    pull();
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && same(f, s128, 6));

    /* MPPE is one key length both ways: a client that Acked our 128-bit
     * request and then asks for 40-bit itself gets our request again, at
     * 40-bit, before anything is keyed; never two lengths */
    base_cfg(&cfg);
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_REQ, 5, l40, 6);
    pull();
    CHECK(status()->comp_tx != PPP_COMP_MPPE);      /* not keyed at two lengths */
    CHECK(scr_new && same(&scr, l40, 6));
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    if (status()->ccp_state != PPP_FSM_OPENED) {    /* our renegotiation re-sent nothing to Ack yet */
        push_cp(P_CCP, PPP_CONF_REQ, 6, l40, 6);
        pull();
    }
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->counters.mppe_keybits, 40);
}

/* MPPE fails closed: with encryption required, no cleartext datagram is sent
 * or accepted, and if the peer will not do MPPE the link is ended. */
static void test_mppe_required(void)
{
    ppp_config_t cfg;
    unsigned i;
    uint32_t disc;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(&cfg);
    cfg.comp = 0;
    cfg.encrypt = 1;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;

    /* IPCP is up but MPPE is not yet: no cleartext datagram out... */
    CHECK_EQ_I(ppp_send_ip(&S, (const uint8_t *)"abcd", 4), PPP_ERR_DOWN);
    /* ...nor in */
    disc = status()->counters.rx_discards;
    ip_count = 0;
    push(PPP_PROTO_IP, (const uint8_t *)"abcd", 4);
    CHECK_EQ_I(ip_count, 0);
    CHECK(status()->counters.rx_discards > disc);

    /* the peer refuses MPPE and offers nothing of its own: the link ends
     * rather than carry traffic in the clear */
    CHECK(scr_new);
    push_cp(P_CCP, PPP_CONF_REJ, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    if (scr_new)                                   /* the server's follow-up (empty) request */
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    push_cp(P_CCP, PPP_CONF_REQ, 30, NULL, 0);     /* peer requests no compression/encryption */
    pull();
    ppp_tick(&S, 10);
    pull();
    /* the link is ending/ended because encryption could not be established */
    CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
    CHECK(status()->phase == PPP_PHASE_TERMINATE || status()->phase == PPP_PHASE_DEAD);
    /* and still no cleartext datagram may be sent */
    CHECK_EQ_I(ppp_send_ip(&S, (const uint8_t *)"abcd", 4), PPP_ERR_DOWN);
}

static uint32_t opt18(const uint8_t *o)
{
    return (uint32_t)o[2] << 24 | (uint32_t)o[3] << 16 | (uint32_t)o[4] << 8 | o[5];
}

/* a session whose login brought keys and the key lengths allowed. Encryption
 * is on request (must 0), required by the login (1) or by the settings (2) */
static void up_login(int must, unsigned lens)
{
    ppp_config_t cfg;
    unsigned i;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
    base_cfg(&cfg);
    cfg.comp = BOTH;
    cfg.encrypt = must == 2;
    inject_mppe = 1;
    inj_must = must == 1; inj_lens = (uint8_t)lens;
    up(&cfg);
    inject_mppe = 0;
    inj_must = inj_lens = 0;
}

/* Encryption required, by the login (1) or by the settings with compression on
 * as well (2) */
static void mppe_must(int must)
{
    static const uint8_t h128[6] = { 18, 6, 0x01, 0, 0, 0x40 }, s128[6] = { 18, 6, 0, 0, 0, 0x40 };
    static const uint8_t d15[4] = { O26(15) }, mppc[6] = { OMPPC };
    static const uint8_t ip[40] = { 0x45, 0x00, 0x00, 0x28 };
    frame_t *f;
    unsigned k, sent;

    /* required: our request is MPPE from the first, nothing goes in the
     * clear, compression alone is refused, and MPPE comes up */
    up_login(must, 0);
    CHECK(scr_new && same(&scr, h128, 6));
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), PPP_ERR_DOWN);
    ip_count = 0;
    push(PPP_PROTO_IP, ip, sizeof ip);
    CHECK_EQ_I(ip_count, 0);
    push_cp(P_CCP, PPP_CONF_REQ, 5, d15, 4);
    pull();
    CHECK(find(P_CCP, PPP_CONF_REJ) != NULL);
    push_cp(P_CCP, PPP_CONF_REQ, 6, mppc, 6);
    pull();
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && same(f, s128, 6));
    push_cp(P_CCP, PPP_CONF_REQ, 7, h128, 6);
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);

    /* required, and the caller will not: it has no CCP, it rejects the
     * option, or it never answers. The link ends each time, with nothing
     * sent in the clear */
    for (k = 0; k < 3; k++) {
        up_login(must, 0);
        sent = status()->counters.tx_ip;
        CHECK(scr_new);
        if (k == 0) {
            uint8_t rej[2 + 10] = { 0x80, 0xfd };
            memcpy(rej + 2, scr.d, 10);
            push_cp(PPP_PROTO_LCP, 8, 9, rej, sizeof rej);
        } else if (k == 1) {
            push_cp(P_CCP, PPP_CONF_REJ, scr.d[1], scr.d + 4, scr.n - 4);
            pull();
            push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
            push_cp(P_CCP, PPP_CONF_REQ, 30, NULL, 0);
        } else {
            unsigned ms;
            for (ms = 0; ms < 3000u * 12u && status()->end_reason == PPP_END_NONE; ms += 100) {
                (void)ppp_send_ip(&S, ip, sizeof ip);
                ppp_tick(&S, 100);
                pull();
                CHECK(find(PPP_PROTO_IP, 0) == NULL);
            }
        }
        pull();
        ppp_tick(&S, 10);
        pull();
        CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
        CHECK_EQ_I(status()->counters.tx_ip, sent);
    }
}

/* The login itself requires encryption, or allows only some key lengths */
static void test_mppe_by_login(void)
{
    static const uint8_t h40[6] = { 18, 6, 0x01, 0, 0, 0x20 };
    static const uint8_t l40[6] = { 18, 6, 0, 0, 0, 0x20 }, all[6] = { 18, 6, 0x01, 0, 0, 0xe0 };
    static const uint8_t s128[6] = { 18, 6, 0, 0, 0, 0x40 }, h56[6] = { 18, 6, 0x01, 0, 0, 0x80 }, w98[6] = { 18, 6, 0, 0, 0, 0x71 };
    static const uint8_t d15[4] = { O26(15) };
    static const uint8_t ip[40] = { 0x45, 0x00, 0x00, 0x28 };
    frame_t *f;
    unsigned k;

    mppe_must(1);
    mppe_must(2);

    /* 40-bit keys only: ours asks for them, and a caller that offers all
     * three lengths gets them */
    up_login(1, PPP_MPPE_LEN_40);
    CHECK(scr_new && same(&scr, h40, 6));
    push_cp(P_CCP, PPP_CONF_REQ, 5, all, 6);
    pull();
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && same(f, h40, 6));
    push_cp(P_CCP, PPP_CONF_REQ, 6, h40, 6);
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    ppp_tick(&S, 10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->counters.mppe_keybits, 40);

    /* 56-bit keys are named only to a caller that has asked for them. 40 and
     * 56 allowed: ours asks for 40 */
    up_login(1, PPP_MPPE_LEN_40 | PPP_MPPE_LEN_56);
    CHECK(scr_new && same(&scr, h40, 6));
    push_cp(P_CCP, PPP_CONF_REQ, 5, all, 6);
    pull();
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && same(f, h56, 6));
    /* only 56 allowed, and a caller that has none: the option is rejected and
     * the link ends; k 1: a caller that never sends a request */
    for (k = 0; k < 2; k++) {
        unsigned ms;
        up_login(1, PPP_MPPE_LEN_56);
        CHECK(!scr_new);
        if (k == 0) {
            push_cp(P_CCP, PPP_CONF_REQ, 5, w98, 6);
            pull();
            CHECK(find(P_CCP, PPP_CONF_REJ) != NULL && find(P_CCP, PPP_CONF_NAK) == NULL);
        }
        for (ms = 0; ms < 3000u * 12u && status()->end_reason == PPP_END_NONE; ms += 100) {
            if (scr_new) CHECK_EQ_I((long)scr.n, 4);
            CHECK(ppp_send_ip(&S, ip, sizeof ip) != 0);
            ppp_tick(&S, 100);
            pull();
        }
        CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
    }
    /* and one that has them, at once or in its second request */
    for (k = 0; k < 2; k++) {
        up_login(1, PPP_MPPE_LEN_56);
        if (k) { push_cp(P_CCP, PPP_CONF_REQ, 4, w98, 6); pull(); }
        push_cp(P_CCP, PPP_CONF_REQ, 5, all, 6);
        pull();
        f = find(P_CCP, PPP_CONF_NAK);
        CHECK(f && same(f, h56, 6));
        CHECK(scr_new && scr.n == 10 && (opt18(scr.d + 4) & 0xe0) == 0x80);
        push_cp(P_CCP, PPP_CONF_REQ, 6, h56, 6);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        ppp_tick(&S, 10);
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
        CHECK_EQ_I(status()->counters.mppe_keybits, 56);
    }

    /* encryption on request, 128-bit keys only: a caller that asks for
     * 40-bit gets a Nak to 128, and if it has no more than 40 the link ends
     * and is never in the clear */
    up_login(0, PPP_MPPE_LEN_128);
    push_cp(P_CCP, PPP_CONF_REQ, 5, l40, 6);
    pull();
    f = find(P_CCP, PPP_CONF_NAK);
    CHECK(f && same(f, s128, 6));
    CHECK(scr_new && same(&scr, s128, 6));
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), PPP_ERR_DOWN);
    for (k = 0; k < 400 && status()->end_reason == PPP_END_NONE; k++) {
        if (scr_new) {
            scr_new = 0;
            if (scr.n > 4) push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], l40, 6);
            else push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], NULL, 0);
        }
        push_cp(P_CCP, PPP_CONF_REQ, (uint8_t)(k + 6), l40, 6);
        ppp_tick(&S, 100);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) == NULL);
        CHECK(ppp_send_ip(&S, ip, sizeof ip) != 0);
    }
    CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);

    /* a caller that asks for no encryption is served as before */
    up_login(0, PPP_MPPE_LEN_128);
    push_cp(P_CCP, PPP_CONF_REQ, 5, d15, 4);
    pull();
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_DEFLATE);
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), 0);
}

/* ================================================================== */
/* MPPC and MPPE in one packet (RFC 2118, RFC 3078): the caller asks for
 * both on option 18, a packet is compressed first and then encrypted, under
 * one coherency count. The far end is far_mppx.h's. */

static far_t far_tx, far_rx;

/* CCP with a caller whose request is `ask`, which it repeats as our Nak says,
 * and that Acks our request, or first Naks it toward the mode of its own,
 * naming no MPPC there. The bits agreed are left in both_to and both_from. */
static uint32_t both_to, both_from;
static void both_ccp(uint32_t ask)
{
    uint8_t req[6] = { 18, 6 };
    int i;

    both_to = both_from = 0;
    for (i = 0; i < 4 && !both_to; i++) {
        frame_t *f;
        req[2] = (uint8_t)(ask >> 24); req[3] = (uint8_t)(ask >> 16); req[4] = (uint8_t)(ask >> 8); req[5] = (uint8_t)ask;
        push_cp(P_CCP, PPP_CONF_REQ, (uint8_t)(5 + i), req, 6);
        pull();
        if (find(P_CCP, PPP_CONF_ACK)) both_to = ask;
        else if ((f = find(P_CCP, PPP_CONF_NAK)) != NULL) ask = opt18(f->d + 4);
    }
    CHECK(scr_new && scr.n == 10 && scr.d[4] == 18);
    if ((opt18(scr.d + 4) ^ both_to) & 0x01000000u) {
        scr_new = 0;
        req[5] &= 0xfe;
        push_cp(P_CCP, PPP_CONF_NAK, scr.d[1], req, 6);
        pull();
        CHECK(scr_new && scr.n == 10 && scr.d[4] == 18);
    }
    both_from = opt18(scr.d + 4);
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
    tick(10);
    pull();
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
    CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
    CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
}

/* must: the caller's login requires encryption (1), or the settings do (2) */
static void both_up(uint32_t ask, unsigned comp, int must)
{
    ppp_config_t cfg;
    unsigned i, bits;
    size_t kl;
    int force;

    for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i * 5 + 1); inj_r[i] = (uint8_t)(i * 3 + 101); }
    base_cfg(&cfg);
    cfg.comp = comp;
    cfg.encrypt = must == 2;
    inject_mppe = 1; inj_must = must == 1;
    up(&cfg);
    inject_mppe = 0; inj_must = 0;
    both_ccp(ask);
    bits = both_to & 0xe0;
    kl = bits == 0x40 ? 16 : 8;
    force = bits == 0x40 ? PPP_MPPE_FORCE_NONE : bits == 0x80 ? PPP_MPPE_FORCE_56 : PPP_MPPE_FORCE_40;
    far_begin(&far_tx, inj_r, kl, force, (both_from & 0x01000000u) != 0);
    far_begin(&far_rx, inj_s, kl, force, (both_to & 0x01000000u) != 0);
    far_rx.mppc = both_to & 1;
}

static void test_both_negotiation(void)
{
    static const struct { uint32_t ask; unsigned comp; int must; uint32_t to, from; } t[] = {
        /* both asked and compression on: one key length with MPPC */
        { 0x00000021, BOTH, 0, 0x00000021, 0x00000021 },
        { 0x00000031, BOTH, 0, 0x00000021, 0x00000021 },
        { 0x00000061, BOTH, 0, 0x00000041, 0x00000041 },
        { 0x00000071, BOTH, 0, 0x00000041, 0x00000041 },
        { 0x000000e1, BOTH, 0, 0x00000041, 0x00000041 },
        { 0x01000061, BOTH, 0, 0x01000041, 0x01000041 },
        { 0x01000081, BOTH, 0, 0x01000081, 0x01000081 },
        { 0x000000e1, PPP_COMP_MPPC, 0, 0x00000041, 0x00000041 },
        /* the login requires encryption: compression inside it is still good */
        { 0x000000e1, BOTH, 1, 0x00000041, 0x00000041 },
        { 0x00000040, BOTH, 1, 0x00000040, 0x00000040 },
        /* the settings require it: the same */
        { 0x000000e1, BOTH, 2, 0x00000041, 0x00000041 },
        { 0x00000041, BOTH, 2, 0x00000041, 0x00000041 },
        { 0x00000071, PPP_COMP_MPPC, 2, 0x00000041, 0x00000041 },
        { 0x00000031, BOTH, 2, 0x00000021, 0x00000021 },
        { 0x01000061, BOTH, 2, 0x01000041, 0x01000041 },
        { 0x00000060, BOTH, 2, 0x00000040, 0x00000040 },
        { 0x01000040, BOTH, 2, 0x01000040, 0x01000040 },
        { 0x000000e1, 0, 2, 0x00000040, 0x00000040 },
        { 0x000000e1, PPP_COMP_DEFLATE, 2, 0x00000040, 0x00000040 },
        /* no MPPC here: encryption alone */
        { 0x000000e1, 0, 0, 0x00000040, 0x00000040 },
        { 0x000000e1, PPP_COMP_DEFLATE, 0, 0x00000040, 0x00000040 },
        /* not asked for: encryption alone */
        { 0x00000060, BOTH, 0, 0x00000040, 0x00000040 },
        { 0x01000040, BOTH, 0, 0x01000040, 0x01000040 },
        { 0x00000020, BOTH, 0, 0x00000020, 0x00000020 },
    };
    unsigned i;

    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        both_up(t[i].ask, t[i].comp, t[i].must);
        CHECK_EQ_I(both_to, t[i].to);
        CHECK_EQ_I(both_from, t[i].from);
        CHECK_EQ_I(status()->counters.mppe_mppc, (both_to & 1u) | (both_from & 1u) << 1);
    }

    /* a caller that takes no MPPC from us, or has none for us: a Nak or a
     * Reject of both together leaves encryption, in one more request; on
     * request, and with encryption required by the settings */
    for (i = 0; i < 4; i++) {
        static const uint8_t both[6] = { 18, 6, 0, 0, 0, 0x41 }, enc[6] = { 18, 6, 0, 0, 0, 0x40 };
        static const uint8_t first[6] = { 18, 6, 0, 0, 0, 0x61 };
        ppp_config_t cfg;
        base_cfg(&cfg);
        cfg.comp = BOTH;
        cfg.encrypt = i >= 2;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        if (i >= 2) push_cp(P_CCP, PPP_CONF_REQ, 4, first, 6);
        push_cp(P_CCP, PPP_CONF_REQ, 5, both, 6);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
        CHECK(scr_new && same(&scr, both, 6));
        scr_new = 0;
        push_cp(P_CCP, i & 1 ? PPP_CONF_REJ : PPP_CONF_NAK, scr.d[1], i & 1 ? both : enc, 6);
        pull();
        CHECK(scr_new && same(&scr, enc, 6));
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        tick(10);
        CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
        CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
        CHECK_EQ_I(status()->counters.mppe_mppc, 1);
    }

    /* encryption required, and a caller that asks for both and Acks our first
     * request, which was sent before and names encryption alone: ours is sent
     * again with both */
    {
        static const uint8_t h1[6] = { 18, 6, 0x01, 0, 0, 0x40 }, hboth[6] = { 18, 6, 0x01, 0, 0, 0x41 };
        ppp_config_t cfg;
        base_cfg(&cfg);
        cfg.comp = BOTH;
        cfg.encrypt = 1;
        inject_mppe = 1;
        up(&cfg);
        inject_mppe = 0;
        CHECK(scr_new && same(&scr, h1, 6));
        scr_new = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 5, hboth, 6);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], h1, 6);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) != NULL);
        for (i = 0; i < 40 && !scr_new; i++) { ppp_tick(&S, 100); pull(); }
        CHECK(scr_new && same(&scr, hboth, 6));
        push_cp(P_CCP, PPP_CONF_REQ, 6, hboth, 6);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        tick(10);
        CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
        CHECK_EQ_I(status()->counters.mppe_mppc, 3);
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    }
}

/* the kinds of traffic: most of it compresses, some does not */
static size_t both_packet(gen_t *g, unsigned i, uint8_t *p)
{
    static const int kind[8] = { GEN_HTML, GEN_TEXT, GEN_RANDOM, GEN_HTML, GEN_BINARY, GEN_ZERO, GEN_TEXT, GEN_RANDOM };
    size_t n = i % 11 == 0 ? 1496 : i % 7 == 0 ? 40 : 60 + gen_next(g) % 900;
    mk(g, kind[(i / 3 + i) % 8], p, n);
    p[0] = 0x45;
    return n;
}

/* one packet to the caller; what its receiver makes of it */
static int both_to_caller(const uint8_t *p, size_t n, int lose)
{
    static uint8_t got[1600];
    frame_t *f = server_send(p, n);
    int r;

    if (!f || lose) return 0;
    CHECK_EQ_I(f->proto, P_COMP);
    CHECK(f->n <= n + PPP_MPPE_OVERHEAD);
    r = far_recv(&far_rx, f->d, f->n, got);
    if (r >= 0)
        CHECK(r == (int)n + 2 && got[0] == 0 && got[1] == 0x21 && memcmp(got + 2, p, n) == 0);
    return r;
}

static int both_from_caller(const uint8_t *p, size_t n, int pack, int lose)
{
    static uint8_t t[1600], f[1700];
    size_t k;

    t[0] = 0; t[1] = 0x21;
    memcpy(t + 2, p, n);
    k = far_send(&far_tx, t, n + 2, f, pack);
    if (lose) return 0;
    ip_count = 0;
    push(P_COMP, f, k);
    if (ip_count) CHECK(ip_count == 1 && ip_len == n && memcmp(ip_got, p, n) == 0);
    return ip_count;
}

static void test_both_data(void)
{
    static const uint32_t asks[] = { 0x41, 0x21, 0x81, 0x01000041, 0x01000021, 0x01000081 };
    static uint8_t p[1500];
    unsigned m, i, c;
    gen_t g;

    /* c: the caller empties its history on an uncompressed packet, or leaves
     * it alone */
    for (c = 0; c < 2; c++) for (m = 0; m < sizeof asks / sizeof asks[0]; m++) {
        int hless = (asks[m] >> 24) != 0, resets = 0;
        ppp_counters_t *k = &status()->counters;

        /* no loss: across flag packets and the ends of the history */
        both_up(asks[m], BOTH, 0);
        CHECK_EQ_I(both_to, asks[m]);
        far_rx.clears = (int)c;
        gen_init(&g, 100 + m);
        for (i = 0; i < 700; i++) {
            size_t n = both_packet(&g, i, p);
            int r = both_to_caller(p, n, 0);
            CHECK(r > 0);
            if (r <= 0) { printf("    ask %08lx, packet %u: %d\n", (unsigned long)asks[m], i, r); break; }
        }
        CHECK(far_rx.n_plain > 100);
        status();
        if (hless) {
            CHECK_EQ_I(far_rx.n_a, 700); CHECK(far_rx.n_c > 400);
            CHECK(k->comp_tx_out < k->comp_tx_in * 9 / 10);
        } else {
            /* the count goes on by one a packet: a flag packet every 256 */
            CHECK_EQ_I(far_rx.count, 699); CHECK_EQ_I(far_rx.n_flag, 2);
            /* and after one that grew the next has the A bit */
            CHECK(far_rx.n_a > 100);
            CHECK(far_rx.n_c > 400); CHECK(far_rx.n_b > 100);
            CHECK(k->comp_tx_out < k->comp_tx_in * 6 / 10);
        }
        if (!c) printf("  MPPC and MPPE %08lx: %lu octets to the caller as %lu\n", (unsigned long)asks[m],
               (unsigned long)k->comp_tx_in, (unsigned long)k->comp_tx_out);
        for (i = 0; i < 700; i++) {
            size_t n = both_packet(&g, i, p);
            CHECK_EQ_I(both_from_caller(p, n, i % 13 != 5, 0), 1);
        }
        pull();
        CHECK(find(P_CCP, RESET_REQ) == NULL);
        CHECK_EQ_I(status()->counters.comp_rx_errors, 0);

        /* one lost towards the caller: stateless goes on with the next;
         * stateful asks for a reset, and the answer, with the next count,
         * starts the history and RC4 afresh */
        for (i = 0; i < 40; i++) {
            size_t n = both_packet(&g, i, p);
            unsigned sent;
            int r, fresh;
            (void)both_to_caller(p, n, 1);
            n = both_packet(&g, i + 1, p);
            fresh = ppp_mppe_tx_fresh(&S.b->mppe);
            r = both_to_caller(p, n, 0);
            if (hless) { CHECK(r > 0); continue; }
            CHECK_EQ_I(r > 0, fresh);       /* it had the A bit without being asked */
            if (r > 0) continue;
            CHECK_EQ_I(r, -1);
            resets++;
            sent = S.b->mppe.tx.coherency;
            push_cp(P_CCP, RESET_REQ, (uint8_t)(100 + i), NULL, 0);
            pull();
            far_rx.asked = 1;
            r = both_to_caller(p, n, 0);
            CHECK(r > 0);
            CHECK_EQ_I(far_rx.count, (sent + 1) & 0xfff);
            r = both_to_caller(p, both_packet(&g, i + 2, p), 0);
            CHECK(r > 0);
        }

        CHECK(hless || resets > 10);
        /* a long run of packets that do not compress is lost towards the
         * caller, and ones that do; the count must not have gone so far
         * round that the caller misses changes of the key */
        for (i = 0; i < 150; i++) {
            size_t n = 1400;
            mk(&g, i < 120 ? GEN_RANDOM : GEN_TEXT, p, n);
            p[0] = 0x45;
            (void)both_to_caller(p, n, 1);
        }
        push_cp(P_CCP, RESET_REQ, 200, NULL, 0);
        pull();
        far_rx.asked = 1;
        for (i = 0; i < 3; i++)
            CHECK(both_to_caller(p, both_packet(&g, i, p), 0) > 0);

        /* one lost from the caller */
        for (i = 0; i < 40; i++) {
            size_t n = both_packet(&g, i, p);
            (void)both_from_caller(p, n, 1, 1);
            n = both_packet(&g, i + 1, p);
            if (hless) { CHECK_EQ_I(both_from_caller(p, n, 1, 0), 1); continue; }
            if (far_tx.flush) {
                /* the packet after one sent as it was starts afresh anyway */
                CHECK_EQ_I(both_from_caller(p, n, 1, 0), 1);
                continue;
            }
            CHECK_EQ_I(both_from_caller(p, n, 1, 0), 0);
            pull();
            CHECK(find(P_CCP, RESET_REQ) != NULL);
            far_tx.flush = 1;
            CHECK_EQ_I(both_from_caller(p, n, 1, 0), 1);
            CHECK_EQ_I(both_from_caller(p, n, 1, 0), 1);
        }
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
        CHECK_EQ_I(status()->ip_up, 1);
    }

    /* A packet that goes to the front of the history and does not get
     * shorter: the caller never sees it in its history, so nothing after it
     * may be copied from there, nor from what it has written over */
    both_up(0x41, BOTH, 0);
    gen_init(&g, 5);
    for (i = 0; i < 20; i++) {
        static uint8_t r[1400], q[300];
        unsigned end = 7000 + 40 * i;
        while (far_rx.hp < end || far_rx.hp > 7850) {
            memset(p, (int)i, sizeof p);
            CHECK(both_to_caller(p, far_rx.hp + 1100 < end ? 1000 : 60, 0) > 0);
        }
        gen_fill(&g, GEN_RANDOM, r, sizeof r);
        m = far_rx.n_plain;
        CHECK(both_to_caller(r, sizeof r, 0) > 0);
        CHECK_EQ_I(far_rx.n_plain, m + 1);
        memset(q, 'x', sizeof q);
        memcpy(q, r + 50 * i, 100);
        CHECK(both_to_caller(q, sizeof q, 0) > 0);
        CHECK(both_to_caller(q, sizeof q, 0) > 0);
    }

    /* Stateful and out of step, a flag packet without the A bit has a new
     * key but goes on with the history that was lost: it is no way back */
    both_up(0x41, BOTH, 0);
    gen_init(&g, 7);
    memset(p, 'a', sizeof p);
    for (i = 0; i < 0xfe; i++)
        CHECK_EQ_I(both_from_caller(p, 200, 1, i == 0xfd), i != 0xfd);
    CHECK_EQ_I(far_tx.count, 0xfd);
    CHECK_EQ_I(both_from_caller(p, 200, 1, 0), 0);
    CHECK_EQ_I(both_from_caller(p, 200, 1, 0), 0);
    CHECK_EQ_I(far_tx.count, 0xff);
    CHECK_EQ_I(both_from_caller(p, 200, 1, 0), 0);
    far_tx.flush = 1;
    CHECK_EQ_I(both_from_caller(p, 200, 1, 0), 1);
}

/* Stateful, packets that grow: one, two in a row, just before a flag packet,
 * and the flag packet itself; then 1 packet in 100 lost. The packet after
 * each has the A bit, compressed or not (RFC 2118 section 3), and one that
 * compresses starts at the front. */
static void test_both_growth(void)
{
    static uint8_t p[1500];
    static const struct { unsigned at, n; } w[] = { { 0x20, 1 }, { 0x40, 2 }, { 0xfe, 1 }, { 0xfd, 2 }, { 0xff, 1 }, { 0xfe, 2 }, { 0xff, 3 } };
    unsigned c, i, j, k;
    gen_t g;

    for (c = 0; c < 2; c++) {
        both_up(0x41, BOTH, 0);
        far_rx.clears = (int)c;
        gen_init(&g, 60 + c);
        for (i = 0; i < sizeof w / sizeof w[0]; i++) {
            for (k = 0; k < 600 && (k == 0 || ((far_rx.count + 1) & 0xff) != w[i].at); k++) {
                mk(&g, GEN_TEXT, p, 300); p[0] = 0x45;
                CHECK(both_to_caller(p, 300, 0) > 0);
            }
            for (j = 0; j < w[i].n; j++) {
                unsigned a = far_rx.n_a;
                k = far_rx.n_plain;
                mk(&g, GEN_RANDOM, p, 300); p[0] = 0x45;
                CHECK(both_to_caller(p, 300, 0) > 0);
                CHECK_EQ_I(far_rx.n_plain, k + 1);
                CHECK_EQ_I(far_rx.n_a, a + (j > 0 || (far_rx.count & 0xff) == 0xff));
            }
            for (j = 0; j < 2; j++) {
                unsigned a = far_rx.n_a, b = far_rx.n_b;
                k = far_rx.n_c;
                mk(&g, GEN_TEXT, p, 300); p[0] = 0x45;
                CHECK(both_to_caller(p, 300, 0) > 0);
                CHECK_EQ_I(far_rx.n_c, k + 1);
                CHECK_EQ_I(far_rx.n_a, a + (j == 0 || (far_rx.count & 0xff) == 0xff));
                CHECK_EQ_I(far_rx.n_b, b + (j == 0 || (far_rx.count & 0xff) == 0xff));
            }
        }
        k = 0;
        for (i = 0; i < 5000; i++) {
            size_t n = both_packet(&g, i, p);
            int r = both_to_caller(p, n, gen_next(&g) % 100 == 0);
            CHECK(r != -2);
            if (r == -2) break;
            if (r > 0) k++;
            if (r != -1) continue;
            push_cp(P_CCP, RESET_REQ, (uint8_t)i, NULL, 0);
            pull();
            far_rx.asked = 1;
        }
        CHECK(k > 4850);
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    }
}

/* Every way a client may go on after a packet that would grow, with the A
 * bit and the B bit or the A bit alone, and a packet that ends on the last
 * octet of the history: each packet arrives and no reset is asked for.
 * alone: MPPC without MPPE. */
static void test_client_growth(void)
{
    static const uint32_t asks[] = { 0x41, 0x21, 0x01000041, 0 };
    static uint8_t p[1500];
    unsigned m, w, nob, i, ends, lost;
    gen_t g;

    for (m = 0; m < 4; m++) for (w = FAR_NEXT; w <= FAR_KEEP; w++) for (nob = 0; nob < 2; nob++) {
        if (asks[m]) {
            both_up(asks[m], BOTH, 0);
        } else {
            static const uint8_t none[16];
            ccp_open(PPP_COMP_MPPC, 0, 0);
            far_begin(&far_tx, none, 16, PPP_MPPE_FORCE_NONE, 0);
            far_tx.bare = 1;
        }
        far_tx.grow = (int)w; far_tx.no_b = (int)nob;
        gen_init(&g, 400 + m);
        ends = lost = 0;
        for (i = 0; i < 1500; i++) {
            size_t n = both_packet(&g, i % 4 ? i : i / 4, p);
            unsigned room = 8192 - far_tx.hp;
            if (i > 700) { mk(&g, i % 50 == 9 ? GEN_RANDOM : GEN_TEXT, p, sizeof p); p[0] = 0x45; n = 300; }
            if (i > 700 && !far_tx.flush && room >= 62 && room < 362) n = room - 2;
            lost += both_from_caller(p, n, 1, 0) != 1;
            if (far_tx.hp == 8192) ends++;
        }
        CHECK_EQ_I(lost, 0);
        CHECK(ends > 5 || asks[m] >> 24);
        pull();
        CHECK(find(P_CCP, RESET_REQ) == NULL);
        CHECK_EQ_I(status()->counters.comp_rx_errors, 0);
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    }
}

/* A full-size IP packet that does not shrink, as a client sends it with
 * MPPE, MPPC or both on: its frame is longer than the MRU by the 2-octet header
 * and by a Protocol field of one or two octets inside. With and without
 * Address, Control and the long Protocol field outside. */
static void test_full_packets(void)
{
    static uint8_t p[1501], in[1503], f[1520], w[3100];
    unsigned alg, inner, outer, n, i;
    gen_t g;

    gen_init(&g, 1500);
    gen_fill(&g, GEN_RANDOM, p, sizeof p);
    p[0] = 0x45;
    for (alg = 0; alg < 4; alg++) for (inner = 1; inner <= 2; inner++) for (outer = 1; outer <= 4; outer++) {
        static const uint8_t head[4] = { 0xff, 0x03, 0x00, 0xfd };
        static ppp_mppe_t peer;
        ppp_config_t cfg;

        if (alg == 2) {
            ccp_open(PPP_COMP_MPPC, 0, 0);
        } else if (alg == 3) {
            both_up(0x41, BOTH, 0);
        } else {
            uint8_t ompe[6] = { 18, 6, (uint8_t)!alg, 0, 0, 0x40 };
            for (i = 0; i < 16; i++) { inj_s[i] = (uint8_t)(i + 1); inj_r[i] = (uint8_t)(i + 101); }
            base_cfg(&cfg);
            inject_mppe = 1;
            up(&cfg);
            inject_mppe = 0;
            push_cp(P_CCP, PPP_CONF_REQ, 20, ompe, 6);
            pull();
            push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
            pull();
            tick(10);
            CHECK_EQ_I(status()->comp_rx, PPP_COMP_MPPE);
            ppp_mppe_begin(&peer, inj_r, inj_s, 16, PPP_MPPE_FORCE_NONE);
            ppp_mppe_stateful(&peer, (int)alg, (int)alg);
        }
        CHECK_EQ_I(ppp_link_mss(&S), 1456);
        for (n = 1500, i = 0; n <= 1501; n++, i++) {
            size_t k;
            in[0] = 0; in[inner - 1] = 0x21;
            memcpy(in + inner, p, n);
            if (alg == 2) { f[0] = 0x80; f[1] = (uint8_t)i; memcpy(f + 2, in, inner + n); k = inner + n + 2; }
            else if (alg == 3) k = far_send(&far_tx, in, inner + n, f, 1);
            else k = ppp_mppe_encrypt(&peer, in, inner + n, f, sizeof f);
            k = ppp_hdlc_encode(w, sizeof w, head + 4 - (outer == 3 ? 4 : outer), outer == 3 ? 4 : outer, f, k, 0, 1);
            CHECK(k > 0);
            ip_count = 0;
            ppp_input_bytes(&S, w, k);
            CHECK_EQ_I(ip_count, n == 1500);        /* and no packet above the MRU */
            if (ip_count) CHECK(ip_len == 1500 && memcmp(ip_got, p, 1500) == 0);
        }
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    }
}

/* What a client may send on CCP while packets are encrypted, without the
 * call or the packets suffering: its Configure-Request again (a copy that
 * waited in its modem, which gets the same Ack), Reset-Acks nobody waits
 * for, Reset-Requests in a row and with data, codes we do not have. */
static void test_ccp_while_open(void)
{
    static const uint32_t asks[] = { 0x41, 0x20, 0x01000041, 0x01000080 };
    static uint8_t p[1500];
    static const uint8_t junk[5] = { 1, 2, 3, 4, 5 };
    unsigned m, i, k;
    uint8_t req[6] = { 18, 6 };
    frame_t *f;
    gen_t g;

    for (m = 0; m < 4; m++) {
        int pack = asks[m] & 1;
        both_up(asks[m], BOTH, 0);
        gen_init(&g, 77 + m);
        req[2] = (uint8_t)(asks[m] >> 24); req[5] = (uint8_t)asks[m];
        for (i = 0; i < 60; i++) {
            mk(&g, i % 3 ? GEN_TEXT : GEN_RANDOM, p, 300); p[0] = 0x45;
            CHECK(both_to_caller(p, 300, 0) > 0);
            CHECK_EQ_I(both_from_caller(p, 300, pack, 0), 1);
            pull();
            switch (i % 6) {
            case 0:
                push_cp(P_CCP, PPP_CONF_REQ, 5, req, 6);
                pull();
                CHECK_EQ_I(n_out, 1);
                f = find(P_CCP, PPP_CONF_ACK);
                CHECK(f && f->d[1] == 5 && same(f, req, 6));
                break;
            case 1:
                push_cp(P_CCP, RESET_ACK, (uint8_t)i, i & 8 ? junk : NULL, i & 8 ? 5 : 0);
                pull();
                CHECK_EQ_I(n_out, 0);
                break;
            case 2:
                for (k = 0; k < 5; k++) push_cp(P_CCP, RESET_REQ, (uint8_t)(i + k / 2), junk, k);
                pull();
                CHECK_EQ_I(n_out, 5);
                for (k = 0; k < 5; k++) CHECK(out[k].d[0] == RESET_ACK && out[k].d[1] == (uint8_t)(i + k / 2) && out[k].n == 4);
                far_rx.asked = 1;
                break;
            case 3:
                push_cp(P_CCP, 99, 3, junk, 5);
                pull();
                CHECK(find(P_CCP, PPP_CODE_REJ) != NULL);
                break;
            case 4:             /* our Reset-Ack is not known there */
                push_cp(P_CCP, PPP_CODE_REJ, 9, (const uint8_t *)"\17\1\0\4", 4);
                push_cp(P_CCP, RESET_REQ, 200, NULL, 0);
                far_rx.asked = 1;
                pull();
                CHECK_EQ_I(n_out, 0);
                S.b->ccp.rejected_codes = 0;
                break;
            default:            /* a Length beyond the packet */
                push(P_CCP, (const uint8_t *)"\1\11\1\0\22\6\0\0\0\100", 10);
                pull();
                CHECK_EQ_I(n_out, 0);
                break;
            }
            CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
            CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
        }
    }
}

/* ---- the receiver that keeps in step in a simpler way (far_step.h) ---- */

static far_step_t stp;
static int step_asks;                /* Reset-Requests it has not sent yet */
static unsigned step_ok, step_wrong, step_bad_run;    /* the last: packets in a row that did not get through */

/* the frames the server has sent since the last pull(), lost when lose has
 * their bit set; each is one of the packets p, told apart by octets 4 and 5 */
static void step_take(uint8_t (*p)[1500], const size_t *n, unsigned np, unsigned lose)
{
    static uint8_t got[1700];
    int i;

    for (i = 0; i < n_out; i++) {
        int r;
        unsigned k;
        if (out[i].proto != P_COMP || (lose >> i & 1)) continue;
        r = step_recv(&stp, out[i].d, out[i].n, got);
        if (r == STEP_ASKS) step_asks++;
        if (r < 0) { step_bad_run++; continue; }
        for (k = 0; k < np && !(r == (int)n[k] + 2 && got[1] == 0x21 && memcmp(got + 2, p[k], n[k]) == 0); k++) ;
        if (k < np) { step_ok++; step_bad_run = 0; }
        else { step_wrong++; step_bad_run++; }
    }
}

static void step_ask(void)
{
    static uint8_t id;
    for (; step_asks; step_asks--) push_cp(P_CCP, RESET_REQ, ++id, NULL, 0);
}

static void step_up(int strict)
{
    both_up(0x41, BOTH, 0);
    step_begin(&stp, inj_s, strict);
    step_asks = 0;
    step_ok = step_wrong = step_bad_run = 0;
}

/* one packet of a kind through the server */
static void step_one(gen_t *g, int kind, size_t n, int lose)
{
    static uint8_t p[1][1500];
    mk(g, kind, p[0], n);
    CHECK(server_send(p[0], n) != NULL);
    step_take(p, &n, 1, lose ? ~0u : 0);
}

static unsigned step_count(void) { return S.b->mppe.tx.coherency; }

static void test_step_receiver(void)
{
    static uint8_t p[4][1500];
    unsigned c, i, k, strict;
    gen_t g;

    for (strict = 0; strict < 2; strict++) {
        /* no loss, every kind of packet, twice round the key changes */
        step_up((int)strict);
        gen_init(&g, 31 + strict);
        for (i = 0; i < 700; i++) step_one(&g, i % 5 == 4 ? GEN_RANDOM : i % 5, 60 + i, 0);
        CHECK_EQ_I(step_ok, 700); CHECK_EQ_I(stp.keys, 2);

        /* c 0: a flag packet is lost; 1: and the answer to the reset; 2: and
         * two resets come at once; 3: a packet that grows just before the
         * flag packet, which is lost; 4: the flag packet itself grows; 5: and
         * is lost; 6: two packets that grow in the middle, and then a lost
         * flag packet */
        for (c = 0; c < 7; c++) {
            step_up((int)strict);
            for (k = 1; k < 4; k++) {               /* at three key changes in a row */
                while ((step_count() & 0xff) != 0xfd) step_one(&g, c == 6 && (step_count() & 0x7e) == 0x40 ? GEN_RANDOM : GEN_TEXT, 100, 0);
                step_one(&g, c == 3 ? GEN_RANDOM : GEN_TEXT, 100, 0);
                step_one(&g, c >= 4 ? GEN_RANDOM : GEN_TEXT, 100, c != 4);
                CHECK_EQ_I(step_count() & 0xff, 0xff);
                step_one(&g, GEN_TEXT, 100, 0);
                if (c == 2) { step_one(&g, GEN_TEXT, 100, 0); CHECK_EQ_I(step_asks, 2); }
                step_ask();
                if (c == 1) {
                    step_one(&g, GEN_TEXT, 100, 1);
                    step_one(&g, GEN_TEXT, 100, 0);
                    step_ask();
                }
                step_one(&g, GEN_TEXT, 100, 0);
                CHECK_EQ_I(step_bad_run, 0);
                CHECK_EQ_I(stp.keys, k);
            }
            CHECK_EQ_I(step_wrong, 0);
        }

        /* 1 packet in 100 lost, and 1 Reset-Request in 100; up to four
         * packets wait in the server's buffer when a reset comes */
        step_up((int)strict);
        for (i = 0, k = 0; i < 20000; i += c) {
            size_t n[4];
            unsigned lose = 0, j;
            c = 1 + gen_next(&g) % 4;
            tick(40);
            for (j = 0; j < c; j++) {
                n[j] = 40 + gen_next(&g) % 200;
                mk(&g, gen_next(&g) % 8 == 0 ? GEN_RANDOM : GEN_TEXT, p[j], n[j]);
                CHECK_EQ_I(ppp_send_ip(&S, p[j], n[j]), 0);
            }
            if (gen_next(&g) % 100 == 0) step_asks = 0;
            step_ask();
            for (j = 0; j < 8; j++) if (gen_next(&g) % 100 == 0) lose |= 1u << j;
            pull();
            step_take(p, n, c, lose);
            if (step_bad_run > k) k = step_bad_run;
            if (step_bad_run > 100) break;
        }
        printf("  %s receiver, 1 %% lost: %u of %u packets through, %u wrong, at most %u in a row not\n",
               strict ? "strict" : "simple", step_ok, i, step_wrong, k);
        CHECK(i >= 20000); CHECK_EQ_I(step_wrong, 0); CHECK(step_ok > 18000); CHECK(k < 30);
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    }
}

static void again_ack(void)
{
    if (!scr_new) return;
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
    pull();
}

/* the client begins CCP again with `ask` under the number id, and Acks what
 * the server then asks for */
static void again(uint32_t ask, uint8_t id)
{
    uint8_t req[6] = { 18, 6 };
    static uint8_t ip[60] = { 0x45 };

    req[2] = (uint8_t)(ask >> 24); req[5] = (uint8_t)ask;
    scr_new = 0;
    push_cp(P_CCP, PPP_CONF_REQ, id, req, 6);
    /* nothing goes in the clear, or is taken in the clear, meanwhile */
    CHECK_EQ_I(ppp_send_ip(&S, ip, sizeof ip), PPP_ERR_DOWN);
    ip_count = 0;
    push(PPP_PROTO_IP, ip, sizeof ip);
    CHECK_EQ_I(ip_count, 0);
    pull();
    CHECK(find(PPP_PROTO_IP, 0x45) == NULL && find(P_COMP, 0x90) == NULL);
    again_ack();
    tick(10);
}

/* A client that begins CCP again while packets are encrypted, with the same
 * option: key, count and history go on where they were, at the client too,
 * so no part of a key stream is used twice. With another option the call
 * ends. */
static void test_ccp_again(void)
{
    static const uint32_t asks[] = { 0x41, 0x40, 0x21, 0x20, 0x01000041, 0x01000080 };
    static const uint32_t other[][2] = { { 0x41, 0x40 }, { 0x40, 0x41 }, { 0x41, 0x21 }, { 0x41, 0x01000041 }, { 0x01000040, 0x40 } };
    static uint8_t p[1500];
    unsigned m, i, k;
    gen_t g;

    for (m = 0; m <= sizeof asks / sizeof asks[0]; m++) {
        int must = m == sizeof asks / sizeof asks[0];     /* the login requires encryption */
        uint32_t ask = must ? 0x41 : asks[m];
        int pack = ask & 1;
        both_up(must ? 0xe1 : ask, BOTH, must);
        gen_init(&g, 7 + m);
        for (k = 0; k < 4; k++) {
            for (i = 0; i < 90; i++) {
                unsigned was = far_rx.count;
                mk(&g, i % 5 == 4 ? GEN_RANDOM : GEN_TEXT, p, 300); p[0] = 0x45;
                CHECK(both_to_caller(p, 300, 0) > 0);
                CHECK((k == 0 && i == 0) || far_rx.count == ((was + 1) & 0xfff));
                CHECK_EQ_I(both_from_caller(p, 300, pack, 0), 1);
            }
            again(ask, (uint8_t)(40 + k));
            CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
            CHECK_EQ_I(status()->comp_tx, PPP_COMP_MPPE);
            CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
            CHECK_EQ_I(status()->counters.ccp_opens, k + 2);
            CHECK_EQ_I(status()->counters.mppe_again, k + 1);
        }
        CHECK_EQ_I(status()->counters.comp_rx_errors, 0);
    }
    for (m = 0; m < sizeof other / sizeof other[0]; m++) {
        both_up(other[m][0], BOTH, 0);
        CHECK(both_to_caller(p, 300, 0) > 0);
        again(other[m][1], 40);
        /* at once, with the next request of ours, or, when the client's is
         * answered with a Nak and it does not follow, by the time limit */
        for (i = 0; i < 1200 && status()->end_reason == PPP_END_NONE; i++) { tick(100); pull(); again_ack(); }
        CHECK(i < 40 || other[m][1] == 0x21);
        CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
        CHECK(status()->comp_tx != PPP_COMP_MPPE);
    }
}

/* The Ack of the client's request comes late: the client has asked again,
 * under a new number, before it arrived. For the server CCP was open by
 * then and it may have sent packets, which the client, whose CCP was not
 * open, has dropped. */
static void test_ccp_asked_twice(void)
{
    static uint8_t p[1500];
    unsigned sent, i, strict;
    uint8_t req[6] = { 18, 6, 0, 0, 0, 0x41 };
    gen_t g;

    for (strict = 0; strict < 2; strict++) for (sent = 0; sent < 4; sent += 3) {
        both_up(0x41, BOTH, 0);
        step_begin(&stp, inj_s, (int)strict);
        step_asks = 0; step_ok = step_wrong = step_bad_run = 0;
        gen_init(&g, 3);
        for (i = 0; i < sent; i++) step_one(&g, GEN_TEXT, 200, 1);
        scr_new = 0;
        push_cp(P_CCP, PPP_CONF_REQ, 6, req, 6);
        pull();
        CHECK(find(P_CCP, PPP_CONF_ACK) != NULL && scr_new);
        push_cp(P_CCP, PPP_CONF_ACK, scr.d[1], scr.d + 4, scr.n - 4);
        pull();
        tick(10);
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
        CHECK_EQ_I(status()->ccp_state, PPP_FSM_OPENED);
        for (i = 0; i < 300; i++) { step_one(&g, GEN_TEXT, 200, 0); step_ask(); }
        CHECK(step_ok >= 299); CHECK_EQ_I(step_wrong, 0);
        mk(&g, GEN_TEXT, p, 300); p[0] = 0x45;
        CHECK_EQ_I(both_from_caller(p, 300, 1, 0), 1);
    }
}

/* A packet worked out apart from this code: RFC 3079 3.5.3's 128-bit start
 * key, whose session key and RC4 output for "test message" are printed
 * there, and the example sentence of RFC 2118 section 4 in an IP packet */
static void test_both_vector(void)
{
    static const uint8_t start[16] = { 0x8b, 0x7c, 0xdc, 0x14, 0x9b, 0x99, 0x3a, 0x1b,
                                       0xa1, 0x18, 0xcb, 0x15, 0x3f, 0x56, 0xdc, 0xcb };
    static const uint8_t wirev[55] = {
        0xf0, 0x00, 0xf5, 0xc0, 0xb5, 0x63, 0xff, 0x40, 0xe1, 0x10, 0x01, 0x9a, 0x7d, 0x65, 0x1f, 0xc2,
        0xe7, 0xb8, 0xdf, 0x6a, 0x48, 0x3a, 0x1b, 0x40, 0xb8, 0x40, 0xb2, 0xf5, 0x6f, 0x3a, 0xaf, 0xab,
        0xc1, 0xd0, 0x47, 0x9b, 0x67, 0xd8, 0x52, 0x51, 0xde, 0xcf, 0x5d, 0x3f, 0x1b, 0x0b, 0x3c, 0x81,
        0x75, 0x9e, 0xad, 0x0a, 0x9a, 0x2a, 0x05 };
    static const uint8_t head[20] = { 0x45, 0x00, 0x00, 0x45, 0x00, 0x01, 0x00, 0x00, 0x40, 0xfd,
                                      0x00, 0x00, 0x0a, 0x00, 0x00, 0x02, 0x0a, 0x00, 0x00, 0x01 };
    static const char text[] = "for whom the bell tolls, the bell tolls for thee.";
    ppp_config_t cfg;
    uint8_t got[1600];
    int r;

    memcpy(inj_s, start, 16); memcpy(inj_r, start, 16);
    base_cfg(&cfg);
    cfg.comp = BOTH;
    inject_mppe = 1;
    up(&cfg);
    inject_mppe = 0;
    both_ccp(0x41);
    ip_count = 0;
    push(P_COMP, wirev, sizeof wirev);
    CHECK_EQ_I(ip_count, 1);
    CHECK_EQ_I(ip_len, 69);
    CHECK(ip_count == 1 && ip_len == 69 && memcmp(ip_got, head, 20) == 0 && memcmp(ip_got + 20, text, 49) == 0);
    /* and the test's own receiver takes it */
    far_begin(&far_rx, start, 16, PPP_MPPE_FORCE_NONE, 0);
    r = far_recv(&far_rx, wirev, sizeof wirev, got);
    CHECK(r == 71 && memcmp(got + 2, head, 20) == 0 && memcmp(got + 22, text, 49) == 0);
}

/* noise under the encryption becomes noise for the decompressor */
static void test_both_garbage(void)
{
    static uint8_t p[1500], f[1700];
    unsigned m, i, k;
    gen_t g;

    for (m = 0; m < 2; m++) {
        both_up(m ? 0x01000041 : 0x41, BOTH, 0);
        gen_init(&g, 77 + m);
        for (i = 0; i < 6000; i++) {
            size_t n = 3 + gen_next(&g) % (i % 20 ? 80 : 1490);
            mk(&g, GEN_RANDOM, p, n);
            if (i % 3) {
                n = far_send(&far_tx, p, n, f, 0);
                f[0] |= (uint8_t)(gen_next(&g) & 0xe0);
                push(P_COMP, f, n);
            } else {
                k = gen_next(&g) & 7;
                far_tx.flush = 1;       /* the noise went into the history */
                (void)both_from_caller(p, n, k != 0, k == 1);
            }
            if (i % 50 == 0) { far_tx.flush = 1; tick(100); }
            pull();
        }
        CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
        CHECK_EQ_I(status()->ip_up, 1);
        far_tx.flush = 1;
        CHECK_EQ_I(both_from_caller(p, 100, 1, 0), 1);
    }
}

/* the settings of MPPE: off, the key lengths, required */
static void test_mppe_settings(void)
{
    static const uint8_t w61[6] = { 18, 6, 0, 0, 0, 0x61 }, w40[6] = { 18, 6, 0, 0, 0, 0x20 };
    static const uint8_t s56[6] = { 18, 6, 0, 0, 0, 0x80 }, all[6] = { 18, 6, 0, 0, 0, 0xe0 }, mppc[6] = { OMPPC };
    ppp_config_t cfg;

    base_cfg(&cfg); cfg.comp = BOTH;
    inject_mppe = 1;
    /* turned off: MPPC alone, though the keys are there */
    cfg.mppe_off = 1;
    up(&cfg); CHECK(scr_new); CHECK(scr.d[4] != 18);
    push_cp(P_CCP, PPP_CONF_REQ, 5, w61, 6); pull();
    CHECK(same(find(P_CCP, PPP_CONF_NAK), mppc, 6));
    cfg.comp = 0;
    up(&cfg); CHECK(!scr_new);
    push_cp(P_CCP, PPP_CONF_REQ, 5, w61, 6); pull();
    CHECK(find(PPP_PROTO_LCP, 8) != NULL);
    cfg.mppe_off = 0; cfg.comp = BOTH;

    /* only some key lengths: the longest allowed of those asked for */
    cfg.mppe_lens = PPP_MPPE_LEN_56 | PPP_MPPE_LEN_40;
    up(&cfg);
    push_cp(P_CCP, PPP_CONF_REQ, 5, all, 6); pull();
    CHECK(same(find(P_CCP, PPP_CONF_NAK), s56, 6)); CHECK(scr_new && same(&scr, s56, 6));
    /* none of them: as if it had asked for compression alone */
    cfg.mppe_lens = PPP_MPPE_LEN_128;
    up(&cfg);
    push_cp(P_CCP, PPP_CONF_REQ, 5, w40, 6); pull();
    CHECK(same(find(P_CCP, PPP_CONF_NAK), mppc, 6));
    CHECK_EQ_I(status()->end_reason, PPP_END_NONE);
    /* required, and the first request is the longest allowed */
    cfg.mppe_lens = PPP_MPPE_LEN_40; cfg.encrypt = 1;
    up(&cfg); CHECK(scr_new); CHECK_EQ_I(scr.d[9], 0x20);
    /* no length that the settings and the login both allow: as without keys */
    inj_lens = PPP_MPPE_LEN_128; ends_at_login = 1;
    up(&cfg);
    cfg.encrypt = 0; inj_must = 1;
    up(&cfg);
    inj_must = ends_at_login = 0;
    up(&cfg); CHECK_EQ_I(status()->end_reason, PPP_END_NONE); CHECK(scr_new); CHECK(scr.d[4] != 18);
    /* off, and the login requires it: the link ends, nothing goes in the clear */
    inj_lens = 0; inj_must = 1; cfg.mppe_lens = 0; cfg.mppe_off = ends_at_login = 1;
    up(&cfg);
    inj_must = ends_at_login = 0; cfg.mppe_off = 0; cfg.encrypt = 1;
    inject_mppe = 0;

    /* required: a peer that turns MS-CHAP v2 down is asked for v1, which
     * makes keys too, and never for another login */
    {
        static const uint8_t md5[] = { 3, 5, 0xc2, 0x23, 5 };
        static const struct { unsigned auth, next; } t[2] = {
            { PPP_AUTH_MSCHAPV2 | PPP_AUTH_MSCHAPV1 | PPP_AUTH_CHAP, PPP_AUTH_MSCHAPV1 }, { PPP_AUTH_MSCHAPV2 | PPP_AUTH_CHAP, 0 } };
        frame_t *f; int i;
        for (i = 0; i < 2; i++) {
            cfg.auth = t[i].auth;
            ppp_init(&S, &cfg); ppp_hdlc_rx_init(&dec, PPP_HDLC_BUF); dec.rx_accm = 0;
            ppp_lower_up(&S); ppp_tick(&S, 3100); pull();
            f = find(PPP_PROTO_LCP, PPP_CONF_REQ); CHECK(f != NULL); if (!f) return;
            push_cp(PPP_PROTO_LCP, PPP_CONF_NAK, f->d[1], md5, sizeof md5); pull();
            if (t[i].next) { CHECK_EQ_I(S.w_auth, (int)t[i].next); CHECK_EQ_I(status()->end_reason, PPP_END_NONE); }
            else CHECK_EQ_I(status()->end_reason, PPP_END_ENCRYPT_REQUIRED);
        }
    }
}

int main(void)
{
    test_mppe_settings();
    test_full_packets();
    test_negotiation();
    test_mppe_by_login();
    test_mppe();
    test_mppe_required();
    test_mppe_edges();
    test_mppe_lost();
    test_mppe_short_keys();
    test_mppe_logged();
    test_mppe_on_request();
    test_vj_mppe();
    test_mppe_windows();
    test_both_negotiation();
    test_both_vector();
    test_both_data();
    test_both_growth();
    test_client_growth();
    test_ccp_while_open();
    test_ccp_again();
    test_ccp_asked_twice();
    test_both_garbage();
    test_step_receiver();
    test_deflate_data();
    test_bsd();
    test_only_ip_is_compressed();
    test_deflate_reset();
    test_deflate_window();
    test_reset_queue();
    test_down_up();
    test_ended_early();
    test_mppc_data();
    test_mppc_reset_idle();
    test_comp_queue();
    test_mru();
    test_credit();
    test_vj_refused();
    test_fuzz();
    T_REPORT("test_ccp");
}
