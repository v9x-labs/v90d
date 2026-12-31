/* Fuzz target: the PPP server's receive path from the modem (ppp_input_bytes),
 * and what it sends back, from six states of a session saved once at start:
 *
 *   0  just after carrier: LCP to be negotiated
 *   1  authenticating with MS-CHAPv2 (the challenge is out)
 *   2  up, PAP, VJ both ways, Deflate both ways
 *   3  up, VJ, MPPC both ways
 *   4  up, VJ, MPPE (128-bit stateless keys put in by hand, as test_ccp does)
 *   5  up, VJ, MPPC inside MPPE (128-bit, stateful)
 *   6  up, VJ, multilink with one link, BACP open; every request of BAP is granted
 *
 * The input: a state number (first octet, modulo 7), then records of
 * [kind][length, 2 octets big-endian][that many octets]:
 *   kind % 5 == 0  a frame: FF 03 and the octets (protocol first), framed
 *                  with a good FCS
 *              1   the same without FF 03 (address/control compressed)
 *              2   octets fed as they are (the HDLC decoder too)
 *              3   an IP packet from the network for the caller (ppp_send_ip)
 *              4   time passes: the length is the milliseconds
 * After each record the server's output is drained. Test side only. */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppp.h"
#include "ppp_hdlc.h"

#define OUR_IP  PPP_IP4(10, 0, 0, 1)
#define PEER_IP PPP_IP4(10, 0, 0, 2)
#define STATES  7

static ppp_t S;
static ppp_t snap[STATES];
static int ready;
static volatile unsigned sink;
static ppp_hdlc_rx_t dec;

static void touch(const uint8_t *p, size_t n)
{
    unsigned s = 0;
    size_t i;
    for (i = 0; i < n; i++) s += p[i];
    sink += s;
}
static void on_ip(void *ctx, const uint8_t *pkt, size_t len) { (void)ctx; touch(pkt, len); }
static void on_trace(void *ctx, int out, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t n, size_t len)
{
    (void)ctx; (void)out; (void)ms; (void)proto; (void)len;
    touch(pkt, n);
}
static ppp_t *no_link(void *ctx, unsigned *max) { (void)ctx; *max = 2; return NULL; }
static void on_bap(void *ctx, const ppp_bap_request_t *q, ppp_bap_answer_t *a)
{
    size_t pos = 0;
    unsigned u;
    (void)ctx;
    while (ppp_bap_number(q, &pos, a->number, &u)) touch((const uint8_t *)a->number, strlen(a->number));
    if (q->settled) return;
    a->code = PPP_BAP_ACK;
    a->unique = (uint8_t)u;
}

static const ppp_user_t users[] = { { "alice", "wonderland" } };

/* ---- the scripted peer that brings the saved states about ---- */
typedef struct { uint16_t proto; size_t n; uint8_t d[1600]; } frame_t;
static frame_t got[32];
static int n_got;
static frame_t req[3];      /* the server's latest LCP, IPCP and CCP Configure-Request */
static int req_slot(uint16_t proto)
{
    return proto == PPP_PROTO_LCP ? 0 : proto == PPP_PROTO_IPCP ? 1 : proto == PPP_PROTO_CCP ? 2 : -1;
}

static void pull(void)
{
    static uint8_t wire[PPP_TX_BUF];
    size_t i, n = ppp_output_bytes(&S, wire, sizeof wire);
    n_got = 0;
    for (i = 0; i < n; i++) {
        if (ppp_hdlc_rx_byte(&dec, wire[i]) && n_got < 32) {
            frame_t *f = &got[n_got];
            size_t off;
            if (ppp_hdlc_parse(dec.buf, dec.len, 1, 1, &f->proto, &off) == 0) {
                f->n = dec.len - off;
                memcpy(f->d, dec.buf + off, f->n);
                if (req_slot(f->proto) >= 0 && f->n >= 4 && f->d[0] == PPP_CONF_REQ) req[req_slot(f->proto)] = *f;
                n_got++;
            }
        }
    }
}

static const frame_t *find(uint16_t proto, uint8_t code)
{
    int i;
    for (i = 0; i < n_got; i++)
        if (got[i].proto == proto && got[i].d[0] == code) return &got[i];
    return NULL;
}

static void push(uint16_t proto, const uint8_t *d, size_t n)
{
    static uint8_t w[3400];
    uint8_t h[4];
    size_t k;
    h[0] = 0xff; h[1] = 0x03; h[2] = (uint8_t)(proto >> 8); h[3] = (uint8_t)proto;
    k = ppp_hdlc_encode(w, sizeof w, h, 4, d, n, 0xffffffffu, 1);
    ppp_input_bytes(&S, w, k);
}

static void push_cp(uint16_t proto, uint8_t code, uint8_t id, const uint8_t *d, size_t n)
{
    uint8_t p[300];
    p[0] = code; p[1] = id; p[2] = (uint8_t)((n + 4) >> 8); p[3] = (uint8_t)(n + 4);
    if (n) memcpy(p + 4, d, n);
    push(proto, p, n + 4);
}

/* the peer acks the server's latest request of proto, if there is one */
static void ack_theirs(uint16_t proto)
{
    frame_t *f = &req[req_slot(proto)];
    if (f->n) push_cp(proto, PPP_CONF_ACK, f->d[1], f->d + 4, f->n - 4);
    f->n = 0;
}

static void base(ppp_config_t *c, unsigned auth)
{
    ppp_config_default(c);
    c->auth = auth;
    c->users = users;
    c->n_users = 1;
    c->our_ip = OUR_IP;
    c->peer_ip = PEER_IP;
    c->dns1 = PPP_IP4(10, 0, 0, 53);
    c->seed = 0x1234abcd;
    c->ip_rx = on_ip;
    c->trace = on_trace;
    c->echo_interval_ms = 20000;
}

static void start(const ppp_config_t *c, int mppe)
{
    int i;
    ppp_init(&S, c);
    if (mppe) {
        S.mppe_have = 1;
        for (i = 0; i < 16; i++) { S.mppe_send[i] = (uint8_t)(i + 1); S.mppe_recv[i] = (uint8_t)(i + 101); }
        memcpy(S.mppe_short_send, S.mppe_send, 8);
        memcpy(S.mppe_short_recv, S.mppe_recv, 8);
    }
    memset(req, 0, sizeof req);
    ppp_hdlc_rx_init(&dec, PPP_HDLC_BUF);
    dec.rx_accm = 0;
    ppp_lower_up(&S);
    pull();
}

/* LCP both ways, PAP, IPCP with VJ both ways; then CCP with opts */
static void up(const ppp_config_t *c, int mppe, const uint8_t *ccp, size_t ccp_n)
{
    static const uint8_t lcp[] = { 5, 6, 0x11, 0x22, 0x33, 0x44 };
    static const uint8_t pap[] = { 5, 'a','l','i','c','e', 10, 'w','o','n','d','e','r','l','a','n','d' };
    static const uint8_t ip[] = { 3, 6, 10, 0, 0, 2, 2, 6, 0x00, 0x2d, 0x0f, 0x01 };
    start(c, mppe);
    ack_theirs(PPP_PROTO_LCP);
    push_cp(PPP_PROTO_LCP, PPP_CONF_REQ, 1, lcp, sizeof lcp);
    push_cp(PPP_PROTO_PAP, 1, 1, pap, sizeof pap);
    pull();
    ack_theirs(PPP_PROTO_IPCP);
    push_cp(PPP_PROTO_IPCP, PPP_CONF_REQ, 1, ip, sizeof ip);
    pull();
    push_cp(PPP_PROTO_CCP, PPP_CONF_REQ, 1, ccp, ccp_n);
    ack_theirs(PPP_PROTO_CCP);
    pull();
    ack_theirs(PPP_PROTO_CCP);     /* after a Nak, the request as it is now */
    pull();
}

/* a saved state that is not what it should be: the harness is out of date */
static void expect(int state, unsigned comp, int ip_up)
{
    ppp_status_t st;
    ppp_get_status(&S, &st);
    if (st.ip_up != ip_up || (ip_up && (st.comp_rx != comp || st.comp_tx != comp || !st.counters.vj_rx_slots))) {
        fprintf(stderr, "fz_session: state %d not reached (ip_up %d, comp %u/%u)\n", state, st.ip_up,
                (unsigned)st.comp_rx, (unsigned)st.comp_tx);
        abort();
    }
}

static void setup(void)
{
    static const uint8_t deflate[] = { 26, 4, (15 - 8) << 4 | 8, 0 };
    static const uint8_t mppc[] = { 18, 6, 0, 0, 0, 1 };
    static const uint8_t mppe[] = { 18, 6, 0x01, 0, 0, 0x40 };
    static const uint8_t both[] = { 18, 6, 0, 0, 0, 0x41 };
    static const uint8_t lcp[] = { 5, 6, 0x11, 0x22, 0x33, 0x44 };
    static const uint8_t mp[] = { 5, 6, 0x11, 0x22, 0x33, 0x44, 17, 4, 0x05, 0xdc, 23, 4, 0, 1 };
    static const uint8_t pap[] = { 5, 'a','l','i','c','e', 10, 'w','o','n','d','e','r','l','a','n','d' };
    static const uint8_t ip[] = { 3, 6, 10, 0, 0, 2, 2, 6, 0x00, 0x2d, 0x0f, 0x01 };
    static const uint8_t bacp[] = { 1, 6, 0, 0, 0, 5 };
    ppp_config_t c;

    base(&c, PPP_AUTH_PAP | PPP_AUTH_CHAP);
    start(&c, 0);
    snap[0] = S;

    base(&c, PPP_AUTH_MSCHAPV2);
    start(&c, 0);
    ack_theirs(PPP_PROTO_LCP);
    push_cp(PPP_PROTO_LCP, PPP_CONF_REQ, 1, lcp, sizeof lcp);
    pull();
    if (!find(PPP_PROTO_CHAP, 1)) { fprintf(stderr, "fz_session: state 1 not reached\n"); abort(); }
    snap[1] = S;

    base(&c, PPP_AUTH_PAP);
    up(&c, 0, deflate, sizeof deflate);
    expect(2, PPP_COMP_DEFLATE, 1);
    snap[2] = S;

    base(&c, PPP_AUTH_PAP);
    c.comp = PPP_COMP_MPPC;
    up(&c, 0, mppc, sizeof mppc);
    expect(3, PPP_COMP_MPPC, 1);
    snap[3] = S;

    base(&c, PPP_AUTH_PAP);
    c.comp = 0;
    c.encrypt = 1;
    up(&c, 1, mppe, sizeof mppe);
    expect(4, PPP_COMP_MPPE, 1);
    snap[4] = S;

    base(&c, PPP_AUTH_PAP);
    c.comp = PPP_COMP_MPPC;
    up(&c, 1, both, sizeof both);
    expect(5, PPP_COMP_MPPE, 1);
    snap[5] = S;

    base(&c, PPP_AUTH_PAP);
    c.comp = 0;
    c.multilink = 1;
    c.link_disc = 1;
    c.other_link = no_link;
    c.bap_cb = on_bap;
    start(&c, 0);
    push_cp(PPP_PROTO_LCP, PPP_CONF_REQ, 1, mp, sizeof mp);
    pull();
    ack_theirs(PPP_PROTO_LCP);
    push_cp(PPP_PROTO_PAP, 1, 1, pap, sizeof pap);
    pull();
    ack_theirs(PPP_PROTO_IPCP);
    push_cp(PPP_PROTO_IPCP, PPP_CONF_REQ, 1, ip, sizeof ip);
    push_cp(PPP_PROTO_BACP, PPP_CONF_REQ, 1, bacp, sizeof bacp);
    pull();
    if (!find(PPP_PROTO_BACP, PPP_CONF_REQ)) { fprintf(stderr, "fz_session: state 6 not reached\n"); abort(); }
    push_cp(PPP_PROTO_BACP, PPP_CONF_ACK, find(PPP_PROTO_BACP, PPP_CONF_REQ)->d[1], find(PPP_PROTO_BACP, PPP_CONF_REQ)->d + 4, 6);
    expect(6, PPP_COMP_NONE, 1);
    if (!ppp_bacp_open(&S)) { fprintf(stderr, "fz_session: state 6 not reached\n"); abort(); }
    snap[6] = S;
    ready = 1;
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    static uint8_t w[2 * 4100 + 16], buf[4100], out[PPP_TX_BUF];
    if (!ready) setup();
    if (n < 1) return 0;
    S = snap[d[0] % STATES];
    d++; n--;
    while (n >= 3) {
        unsigned kind = d[0] % 5;
        size_t len = (size_t)d[1] << 8 | d[2], k;
        d += 3; n -= 3;
        if (kind == 4) {
            ppp_tick(&S, (uint32_t)len * 10);
        } else {
            if (len > n) len = n;
            if (len > sizeof buf - 2) len = sizeof buf - 2;
            switch (kind) {
            case 0:
                buf[0] = 0xff; buf[1] = 0x03;
                memcpy(buf + 2, d, len);
                k = ppp_hdlc_encode(w, sizeof w, buf, len + 2, NULL, 0, 0xffffffffu, 1);
                ppp_input_bytes(&S, w, k);
                break;
            case 1:
                k = ppp_hdlc_encode(w, sizeof w, d, len, NULL, 0, 0xffffffffu, 1);
                ppp_input_bytes(&S, w, k);
                break;
            case 2:
                ppp_input_bytes(&S, d, len);
                break;
            default:
                memcpy(buf, d, len);     /* ppp_send_ip may change the packet (the MSS) */
                ppp_send_ip(&S, buf, len);
                break;
            }
            d += len; n -= len;
        }
        while (ppp_output_bytes(&S, out, sizeof out) > 0)
            ;
    }
    return 0;
}
