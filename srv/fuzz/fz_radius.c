/* Fuzz target: a RADIUS server's reply to an Access-Request (radius.c,
 * radius_reply), and the two ways keys come hidden in one. The first octet
 * says how: bits 0-1 the login's method (PAP, CHAP, MS-CHAP v1, MS-CHAPv2),
 * bit 2 a reply without a Message-Authenticator may count, bit 3 the
 * harness puts the right identifier, length, Message-Authenticator (where
 * the reply has one) and Response Authenticator in, as the server with the
 * shared secret would, so that the attributes behind them are reached; bit 4
 * makes the method EAP whatever bits 0-1 say.
 * The rest is the reply. Test side only. */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "radius.h"
#include "ppp_md5.h"

static volatile unsigned sink;

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    static const unsigned methods[4] = { PPP_AUTH_PAP, PPP_AUTH_CHAP, PPP_AUTH_MSCHAPV1, PPP_AUTH_MSCHAPV2 };
    static const uint8_t secret[] = "testing123";
    static uint8_t pkt[RADIUS_MAX], req[20], key[64];
    const size_t sl = sizeof secret - 1;
    radius_result_t r;
    unsigned opt, method;
    size_t at, ma = 0, i;
    int k;

    if (n < 1) return 0;
    opt = d[0];
    method = opt & 16 ? PPP_AUTH_EAP : methods[opt & 3];
    d++; n--;
    if (n > RADIUS_MAX) n = RADIUS_MAX;
    memcpy(pkt, d, n);
    memset(req, 0, sizeof req);
    req[0] = RADIUS_ACCESS_REQUEST; req[1] = 0x42;
    for (i = 0; i < 16; i++) req[4 + i] = (uint8_t)(i * 17 + 3);

    if ((opt & 8) && n >= 20) {
        uint8_t md[16];
        ppp_md5_t m;
        pkt[1] = req[1];
        pkt[2] = (uint8_t)(n >> 8); pkt[3] = (uint8_t)n;
        for (at = 20; at + 2 <= n && pkt[at + 1] >= 2 && pkt[at + 1] <= n - at; at += pkt[at + 1])
            if (pkt[at] == 80 && pkt[at + 1] == 18 && !ma) ma = at + 2;
        if (ma) {
            memcpy(pkt + 4, req + 4, 16);
            memset(pkt + ma, 0, 16);
            radius_hmac_md5(secret, sl, pkt, n, md);
            memcpy(pkt + ma, md, 16);
        }
        ppp_md5_init(&m);
        ppp_md5_update(&m, pkt, 4);
        ppp_md5_update(&m, req + 4, 16);
        ppp_md5_update(&m, pkt + 20, n - 20);
        ppp_md5_update(&m, secret, sl);
        ppp_md5_final(&m, md);
        memcpy(pkt + 4, md, 16);
    }
    if (radius_reply(pkt, n, req, secret, sl, method, 7, !(opt & 4), &r) == 0) {
        sink += (unsigned)r.verdict + (unsigned)r.code + r.lns + (unsigned)r.no_success;
        for (i = 0; i < sizeof r.password && r.password[i]; i++) sink += (unsigned char)r.password[i];
        for (i = 0; i < r.clen; i++) sink += r.cls[i];
        for (i = 0; i < r.ulen; i++) sink += r.user[i];
        for (i = 0; i < r.eap_n; i++) sink += r.eap[i];
        for (i = 0; i < r.state_n; i++) sink += r.state[i];
        if (r.verdict == RADIUS_CHALLENGE && (method != PPP_AUTH_EAP || r.code != RADIUS_ACCESS_CHALLENGE)) abort();
    }
    sink += (unsigned)radius_acct_reply(pkt, n, req, secret, sl);
    /* the hidden strings on their own: RFC 2865 5.2 and RFC 2548 2.4.2 */
    k = radius_unhide(d, n > 256 ? 256 : n, secret, sl, req + 4, pkt);
    sink += (unsigned)k;
    k = radius_salt_unhide(d, n > 256 ? 256 : n, secret, sl, req + 4, key, sizeof key);
    for (i = 0; k > 0 && i < (size_t)k; i++) sink += key[i];
    return 0;
}
