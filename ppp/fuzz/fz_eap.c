/* Fuzz target: an EAP login passed through (ppp_auth.c): the caller's EAP
 * packets on one side, the server's requests and verdicts on the other, in
 * any order, from a session whose Identity request has just gone out.
 *
 * The input is records of [kind][length, 2 octets big-endian][that many
 * octets]:
 *   kind % 7 == 0  the caller's Response: Type and data, with the Code, the
 *                  awaited Identifier and the Length put in front
 *              1   a frame of the EAP protocol as it is
 *              2   the server's Request: a first octet for its Session-Timeout,
 *                  then Type and data, headed as above with a new Identifier
 *              3   the same with nothing put in front
 *              4   the verdict: verdict, flags (keys, encryption required, a
 *                  serial that is not the login's), EAP code and identifier,
 *                  then the user's name
 *              5   time passes: the length is tens of milliseconds
 *              6   the caller negotiates LCP anew, and agrees to EAP
 * Test side only. */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ppp.h"
#include "ppp_hdlc.h"

static ppp_t S, snap;
static int ready;
static volatile unsigned sink;
static ppp_hdlc_rx_t dec;
static ppp_eap_t eap, eap_snap;     /* the login's memory, and as setup left it */
static uint32_t serial;             /* of the login handed over last */
static uint8_t req_id;              /* the Identifier of the Request seen last */
static uint8_t lcp_req[300];        /* our latest LCP Configure-Request */
static size_t lcp_n;

static int on_login(void *ctx, const ppp_login_t *l)
{
    size_t i;
    (void)ctx;
    if (l->method != PPP_AUTH_EAP || l->ulen < 1 || l->ulen > PPP_LOGIN_NAME_MAX || l->vlen < 5 || l->vlen > PPP_HDLC_BUF ||
        l->value[0] != 2 || ((size_t)l->value[2] << 8 | l->value[3]) != l->vlen) abort();
    for (i = 0; i < l->ulen; i++) sink += l->user[i];
    for (i = 0; i < l->vlen; i++) sink += l->value[i];
    serial = l->serial;
    return l->value[4] == 0xEE ? PPP_CHECK_LOCAL : PPP_CHECK_PENDING;
}

static void pull(void)
{
    static uint8_t wire[PPP_TX_BUF];
    size_t i, n, off;
    uint16_t proto;
    while ((n = ppp_output_bytes(&S, wire, sizeof wire)) > 0)
        for (i = 0; i < n; i++)
            if (ppp_hdlc_rx_byte(&dec, wire[i]) && ppp_hdlc_parse(dec.buf, dec.len, 1, 1, &proto, &off) == 0) {
                const uint8_t *p = dec.buf + off;
                const size_t k = dec.len - off;
                if (proto == PPP_PROTO_EAP) {
                    if (k < 4 || ((size_t)p[2] << 8 | p[3]) != k || k > PPP_MAX_MRU) abort();
                    if (p[0] == 1) req_id = p[1];
                }
                if (proto == PPP_PROTO_LCP && k >= 4 && k <= sizeof lcp_req && p[0] == PPP_CONF_REQ) { memcpy(lcp_req, p, k); lcp_n = k; }
            }
}

static void push(uint16_t proto, const uint8_t *d, size_t n)
{
    static uint8_t w[2 * 4100 + 16];
    uint8_t h[4];
    h[0] = 0xff; h[1] = 0x03; h[2] = (uint8_t)(proto >> 8); h[3] = (uint8_t)proto;
    ppp_input_bytes(&S, w, ppp_hdlc_encode(w, sizeof w, h, 4, d, n, 0xffffffffu, 1));
    pull();
}

static void negotiate(void)
{
    static const uint8_t mine[] = { PPP_CONF_REQ, 1, 0, 10, 5, 6, 0x11, 0x22, 0x33, 0x44 };
    push(PPP_PROTO_LCP, mine, sizeof mine);
    if (lcp_n) { lcp_req[0] = PPP_CONF_ACK; push(PPP_PROTO_LCP, lcp_req, lcp_n); }
    lcp_n = 0;
}

static void setup(void)
{
    ppp_config_t c;
    ppp_config_default(&c);
    c.auth = PPP_AUTH_MSCHAPV2 | PPP_AUTH_EAP;
    c.eap_first = 1;
    c.eap = &eap;
    c.check_cb = on_login;
    c.our_ip = PPP_IP4(10, 0, 0, 1);
    c.peer_ip = PPP_IP4(10, 0, 0, 2);
    c.seed = 0x1234abcd;
    ppp_init(&S, &c);
    ppp_hdlc_rx_init(&dec, PPP_HDLC_BUF);
    dec.rx_accm = 0;
    ppp_lower_up(&S);
    pull();
    negotiate();
    if (S.phase != PPP_PHASE_AUTHENTICATE || S.auth_proto != PPP_AUTH_EAP) { fprintf(stderr, "fz_eap: no EAP login\n"); abort(); }
    snap = S; eap_snap = eap;
    ready = 1;
}

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    static uint8_t p[4100];
    if (!ready) setup();
    S = snap; eap = eap_snap;
    req_id = S.auth_id; serial = 0; lcp_n = 0;
    while (n >= 3) {
        const unsigned kind = d[0] % 7;
        size_t len = (size_t)d[1] << 8 | d[2];
        d += 3; n -= 3;
        if (kind == 5) { ppp_tick(&S, (uint32_t)len * 10); pull(); continue; }
        if (len > n) len = n;
        if (len > sizeof p - 4) len = sizeof p - 4;
        if (kind == 0) {
            p[0] = 2; p[1] = req_id; p[2] = (uint8_t)((len + 4) >> 8); p[3] = (uint8_t)(len + 4);
            memcpy(p + 4, d, len);
            push(PPP_PROTO_EAP, p, len + 4);
        } else if (kind == 1) {
            push(PPP_PROTO_EAP, d, len);
        } else if ((kind == 2 || kind == 3) && len) {
            const size_t h = kind == 2 ? 4 : 0;
            p[0] = 1; p[1] = (uint8_t)(req_id + 1); p[2] = (uint8_t)((len + 3) >> 8); p[3] = (uint8_t)(len + 3);
            memcpy(p + h, d + 1, len - 1);
            sink += (unsigned)ppp_auth_challenge(&S, serial, p, len - 1 + h, d[0]);
            pull();
        } else if (kind == 4 && len >= 4) {
            ppp_login_keys_t k;
            memset(&k, 0, sizeof k);
            k.has_keys = d[1] & 1; k.mppe_required = d[1] >> 1 & 1;
            k.eap_code = d[2]; k.eap_id = d[3];
            k.user = d + 4; k.ulen = len - 4 > PPP_LOGIN_NAME_MAX ? PPP_LOGIN_NAME_MAX : len - 4;
            ppp_auth_done(&S, serial + (d[1] >> 2 & 1), 1 + d[0] % 3, &k);
            pull();
        } else if (kind == 6) {
            negotiate();
        }
        d += len; n -= len;
    }
    return 0;
}
