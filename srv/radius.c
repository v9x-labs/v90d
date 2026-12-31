/* A RADIUS client for the PPP logins. See radius.h. */
#define _GNU_SOURCE
#include <poll.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include "radius.h"
#include "ppp_md5.h"

/* attribute types (RFC 2865, 2869, 3579) */
#define A_USER_NAME        1
#define A_USER_PASSWORD    2
#define A_CHAP_PASSWORD    3
#define A_NAS_IP_ADDRESS   4
#define A_NAS_PORT         5
#define A_SERVICE_TYPE     6
#define A_FRAMED_PROTOCOL  7
#define A_FRAMED_IP        8
#define A_FRAMED_MTU       12
#define A_STATE            24
#define A_CLASS            25
#define A_VENDOR_SPECIFIC  26
#define A_SESSION_TIMEOUT  27
#define A_IDLE_TIMEOUT     28
#define A_CALLED_STATION   30
#define A_NAS_IDENTIFIER   32
#define A_ACCT_STATUS      40
#define A_ACCT_IN_OCTETS   42
#define A_ACCT_OUT_OCTETS  43
#define A_ACCT_SESSION_ID  44
#define A_ACCT_AUTHENTIC   45
#define A_ACCT_TIME        46
#define A_ACCT_IN_PACKETS  47
#define A_ACCT_OUT_PACKETS 48
#define A_ACCT_CAUSE       49
#define A_ACCT_MULTI_ID    50
#define A_ACCT_LINKS       51
#define A_ACCT_IN_GIGA     52
#define A_ACCT_OUT_GIGA    53
#define A_EVENT_TIME       55
#define A_CHAP_CHALLENGE   60
#define A_NAS_PORT_TYPE    61
#define A_PORT_LIMIT       62
#define A_EAP_MESSAGE      79
#define A_MESSAGE_AUTH     80
#define A_INTERIM          85
/* Microsoft's (RFC 2548), vendor 311 */
#define MS_VENDOR          311u
#define MS_CHAP_RESPONSE   1
#define MS_MPPE_POLICY     7
#define MS_MPPE_TYPES      8
#define MS_CHAP_MPPE_KEYS  12
#define MS_CHAP_CHALLENGE  11
#define MS_MPPE_SEND_KEY   16
#define MS_MPPE_RECV_KEY   17
#define MS_CHAP2_RESPONSE  25
#define MS_CHAP2_SUCCESS   26

#define NAS_ID "v90d"

/* compare without an early exit */
static int same(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    while (n--) d |= (uint8_t)(*a++ ^ *b++);
    return d == 0;
}

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) *v++ = 0;
}

void radius_hmac_md5(const uint8_t *key, size_t kl, const uint8_t *d, size_t n, uint8_t out[16])
{
    uint8_t k[64], pad[64], inner[16];
    ppp_md5_t m;
    size_t i;

    memset(k, 0, sizeof k);
    if (kl > 64) {                      /* RFC 2104: a long key is hashed first */
        ppp_md5_init(&m); ppp_md5_update(&m, key, kl); ppp_md5_final(&m, k);
    } else if (kl) {
        memcpy(k, key, kl);
    }
    for (i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x36);
    ppp_md5_init(&m); ppp_md5_update(&m, pad, 64); ppp_md5_update(&m, d, n); ppp_md5_final(&m, inner);
    for (i = 0; i < 64; i++) pad[i] = (uint8_t)(k[i] ^ 0x5c);
    ppp_md5_init(&m); ppp_md5_update(&m, pad, 64); ppp_md5_update(&m, inner, 16); ppp_md5_final(&m, out);
    wipe(k, sizeof k); wipe(pad, sizeof pad); wipe(inner, sizeof inner); wipe(&m, sizeof m);
}

/* MD5(secret, a[0..an), b[0..bn)) */
static void md5_sab(const uint8_t *s, size_t sl, const uint8_t *a, size_t an,
                    const uint8_t *b, size_t bn, uint8_t out[16])
{
    ppp_md5_t m;
    ppp_md5_init(&m);
    ppp_md5_update(&m, s, sl);
    ppp_md5_update(&m, a, an);
    if (bn) ppp_md5_update(&m, b, bn);
    ppp_md5_final(&m, out);
    wipe(&m, sizeof m);
}

size_t radius_hide(const uint8_t *in, size_t n, const uint8_t *secret, size_t sl,
                   const uint8_t ra[16], uint8_t *out)
{
    uint8_t b[16];
    size_t len = n ? (n + 15) / 16 * 16 : 16, i, k;

    if (n > RADIUS_PW_MAX) return 0;
    memset(out, 0, len);
    memcpy(out, in, n);
    /* c(1) = p(1) xor MD5(S + RA); c(i) = p(i) xor MD5(S + c(i-1)) */
    for (i = 0; i < len; i += 16) {
        if (i == 0) md5_sab(secret, sl, ra, 16, NULL, 0, b);
        else md5_sab(secret, sl, out + i - 16, 16, NULL, 0, b);
        for (k = 0; k < 16; k++) out[i + k] ^= b[k];
    }
    wipe(b, sizeof b);
    return len;
}

int radius_unhide(const uint8_t *in, size_t n, const uint8_t *secret, size_t sl,
                  const uint8_t ra[16], uint8_t *out)
{
    uint8_t b[16];
    size_t i, k;

    if (n == 0 || n % 16) return -1;
    for (i = 0; i < n; i += 16) {
        /* the key stream comes from the hidden text, so work from in */
        if (i == 0) md5_sab(secret, sl, ra, 16, NULL, 0, b);
        else md5_sab(secret, sl, in + i - 16, 16, NULL, 0, b);
        for (k = 0; k < 16; k++) out[i + k] = (uint8_t)(in[i + k] ^ b[k]);
    }
    wipe(b, sizeof b);
    return 0;
}

size_t radius_salt_hide(const uint8_t *key, size_t kl, const uint8_t *secret, size_t sl,
                        const uint8_t ra[16], uint16_t salt, uint8_t *out)
{
    uint8_t b[16], a[2];
    size_t len = (1 + kl + 15) / 16 * 16, i, k;

    if (kl > 239) return 0;             /* a Microsoft attribute holds 247 octets */
    a[0] = (uint8_t)((salt >> 8) | 0x80); a[1] = (uint8_t)salt;
    out[0] = a[0]; out[1] = a[1];
    memset(out + 2, 0, len);
    out[2] = (uint8_t)kl;
    memcpy(out + 3, key, kl);
    /* b(1) = MD5(S + R + A), c(1) = p(1) xor b(1); b(i) = MD5(S + c(i-1)) */
    for (i = 0; i < len; i += 16) {
        if (i == 0) md5_sab(secret, sl, ra, 16, a, 2, b);
        else md5_sab(secret, sl, out + 2 + i - 16, 16, NULL, 0, b);
        for (k = 0; k < 16; k++) out[2 + i + k] ^= b[k];
    }
    wipe(b, sizeof b);
    return 2 + len;
}

int radius_salt_unhide(const uint8_t *in, size_t n, const uint8_t *secret, size_t sl,
                       const uint8_t ra[16], uint8_t *key, size_t cap)
{
    uint8_t p[256], b[16];
    size_t i, k, len;
    int r = -1;

    if (n < 2 + 16 || (n - 2) % 16 || n - 2 > sizeof p) return -1;
    len = n - 2;
    for (i = 0; i < len; i += 16) {
        if (i == 0) md5_sab(secret, sl, ra, 16, in, 2, b);
        else md5_sab(secret, sl, in + 2 + i - 16, 16, NULL, 0, b);
        for (k = 0; k < 16; k++) p[i + k] = (uint8_t)(in[2 + i + k] ^ b[k]);
    }
    if (p[0] <= len - 1 && p[0] <= cap) {
        memcpy(key, p + 1, p[0]);
        r = p[0];
    }
    wipe(p, sizeof p); wipe(b, sizeof b);
    return r;
}

/* ---- building a request ---- */

typedef struct { uint8_t *p; size_t n, cap; int bad; } wr_t;

static void attr(wr_t *w, uint8_t t, const uint8_t *v, size_t n)
{
    if (n > 253 || w->n + 2 + n > w->cap) { w->bad = 1; return; }
    w->p[w->n] = t; w->p[w->n + 1] = (uint8_t)(n + 2);
    if (n) memcpy(w->p + w->n + 2, v, n);
    w->n += 2 + n;
}

static void attr32(wr_t *w, uint8_t t, uint32_t v)
{
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    attr(w, t, b, 4);
}

/* a Microsoft vendor-specific attribute holding one of its own */
static void ms_attr(wr_t *w, uint8_t vt, const uint8_t *v, size_t n)
{
    uint8_t b[253];
    if (n > sizeof b - 6) { w->bad = 1; return; }
    b[0] = (uint8_t)(MS_VENDOR >> 24); b[1] = (uint8_t)(MS_VENDOR >> 16);
    b[2] = (uint8_t)(MS_VENDOR >> 8);  b[3] = (uint8_t)MS_VENDOR;
    b[4] = vt; b[5] = (uint8_t)(n + 2);
    memcpy(b + 6, v, n);
    attr(w, A_VENDOR_SPECIFIC, b, n + 6);
}

/* which port of which server, and what the call is for */
static void port_attrs(wr_t *w, uint32_t nas_ip, unsigned nas_port, uint32_t service, const char *called)
{
    if (nas_ip) attr32(w, A_NAS_IP_ADDRESS, nas_ip);
    attr(w, A_NAS_IDENTIFIER, (const uint8_t *)NAS_ID, sizeof NAS_ID - 1);
    attr32(w, A_NAS_PORT, nas_port);
    attr32(w, A_NAS_PORT_TYPE, 0);          /* Async */
    attr32(w, A_SERVICE_TYPE, service);
    attr32(w, A_FRAMED_PROTOCOL, 1);        /* PPP */
    if (called && called[0] && strlen(called) <= 253)
        attr(w, A_CALLED_STATION, (const uint8_t *)called, strlen(called));
}

size_t radius_build(uint8_t *out, size_t cap, uint8_t ident, const uint8_t ra[16],
                    const uint8_t *secret, size_t sl, const radius_req_t *q)
{
    static const uint8_t zero[16];
    const ppp_login_t *l = q->login;
    uint8_t v[RADIUS_PW_MAX + 2];
    size_t ma, n;
    wr_t w;

    if (!l || cap < 20 || l->ulen == 0 || l->ulen > 253) return 0;
    w.p = out; w.cap = cap > RADIUS_MAX ? RADIUS_MAX : cap; w.n = 20; w.bad = 0;
    out[0] = RADIUS_ACCESS_REQUEST; out[1] = ident;
    memcpy(out + 4, ra, 16);
    /* the Message-Authenticator first (BlastRADIUS, CVE-2024-3596): its
     * value is filled in last, over the whole packet */
    ma = w.n + 2;
    attr(&w, A_MESSAGE_AUTH, zero, 16);
    attr(&w, A_USER_NAME, l->user, l->ulen);
    switch (l->method) {
    case RADIUS_CALL_CHECK:
    case PPP_AUTH_PAP:
        if (l->vlen > RADIUS_PW_MAX) return 0;
        n = radius_hide(l->value, l->vlen, secret, sl, ra, v);
        attr(&w, A_USER_PASSWORD, v, n);
        break;
    case PPP_AUTH_CHAP:
        /* RFC 2865 5.3: the CHAP Identifier, then the 16-octet answer */
        if (l->vlen != 16 || l->clen != 16) return 0;
        v[0] = l->id;
        memcpy(v + 1, l->value, 16);
        attr(&w, A_CHAP_PASSWORD, v, 17);
        attr(&w, A_CHAP_CHALLENGE, l->challenge, 16);
        break;
    case PPP_AUTH_MSCHAPV1:
        /* RFC 2548 2.1.3: Ident, Flags, LM-Response[24], NT-Response[24];
         * PPP's Value is LM[24], NT[24], Flags[1] (RFC 2433) */
        if (l->vlen != 49 || l->clen != 8) return 0;
        ms_attr(&w, MS_CHAP_CHALLENGE, l->challenge, 8);
        v[0] = l->id; v[1] = (uint8_t)(l->value[48] & 1);
        memcpy(v + 2, l->value, 48);
        ms_attr(&w, MS_CHAP_RESPONSE, v, 50);
        break;
    case PPP_AUTH_MSCHAPV2:
        /* RFC 2548 2.3.2: Ident, Flags (0), Peer-Challenge[16],
         * Reserved[8], Response[24]; PPP's Value is the same three, then
         * Flags (RFC 2759 4) */
        if (l->vlen != 49 || l->clen != 16) return 0;
        ms_attr(&w, MS_CHAP_CHALLENGE, l->challenge, 16);
        v[0] = l->id; v[1] = 0;
        memcpy(v + 2, l->value, 48);
        ms_attr(&w, MS_CHAP2_RESPONSE, v, 50);
        break;
    case PPP_AUTH_EAP:
        /* RFC 3579 3.1: the packet in pieces of 253 octets, one behind the
         * other and in order */
        if (l->vlen < 4) return 0;
        for (n = 0; n < l->vlen; n += 253)
            attr(&w, A_EAP_MESSAGE, l->value + n, l->vlen - n < 253 ? l->vlen - n : 253);
        if (q->state_n) attr(&w, A_STATE, q->state, q->state_n);
        /* the longest EAP packet (RFC 3579 2.4). Some servers count the
         * EAP-TLS data alone, so the 10 octets of its headers (RFC 5216
         * 3.1) are left out of what the link takes. 64 is the lowest value
         * there is (RFC 2865 5.12) */
        n = l->mtu > 64 + 10 ? l->mtu - 10 : 64;
        attr32(&w, A_FRAMED_MTU, n < RADIUS_EAP_MTU ? (uint32_t)n : RADIUS_EAP_MTU);
        break;
    default:
        return 0;
    }
    wipe(v, sizeof v);
    port_attrs(&w, q->nas_ip, q->nas_port, l->method == RADIUS_CALL_CHECK ? 10 : 2, q->called);
    if (w.bad) return 0;
    out[2] = (uint8_t)(w.n >> 8); out[3] = (uint8_t)w.n;
    radius_hmac_md5(secret, sl, out, w.n, out + ma);
    return w.n;
}

/* MD5(code, identifier, length, auth, the attributes, the secret): the
 * Response Authenticator with the request's in auth (RFC 2865 3), an
 * Accounting-Request's own with 16 zero octets (RFC 2866 3) */
static void sign(const uint8_t *pkt, size_t n, const uint8_t auth[16],
                 const uint8_t *secret, size_t sl, uint8_t out[16])
{
    ppp_md5_t m;
    ppp_md5_init(&m);
    ppp_md5_update(&m, pkt, 4);
    ppp_md5_update(&m, auth, 16);
    ppp_md5_update(&m, pkt + 20, n - 20);
    ppp_md5_update(&m, secret, sl);
    ppp_md5_final(&m, out);
    wipe(&m, sizeof m);
}

size_t radius_acct_build(uint8_t *out, size_t cap, uint8_t ident,
                         const uint8_t *secret, size_t sl, const radius_record_t *q)
{
    static const uint8_t zero[16];
    wr_t w;

    if (cap < 20 || !q->id || !q->id[0]) return 0;
    w.p = out; w.cap = cap > RADIUS_MAX ? RADIUS_MAX : cap; w.n = 20; w.bad = 0;
    out[0] = RADIUS_ACCOUNTING_REQUEST; out[1] = ident;
    attr32(&w, A_ACCT_STATUS, (uint32_t)q->status);
    attr(&w, A_ACCT_SESSION_ID, (const uint8_t *)q->id, strlen(q->id));
    if (q->ulen) attr(&w, A_USER_NAME, q->user, q->ulen);
    attr32(&w, A_ACCT_AUTHENTIC, q->remote ? 1 : 2);    /* RADIUS, Local */
    port_attrs(&w, q->nas_ip, q->nas_port, 2, q->called);
    if (q->client_ip) attr32(&w, A_FRAMED_IP, q->client_ip);
    if (q->multi) { attr(&w, A_ACCT_MULTI_ID, (const uint8_t *)q->multi, strlen(q->multi)); attr32(&w, A_ACCT_LINKS, q->links); }
    if (q->time) attr32(&w, A_EVENT_TIME, q->time);
    if (q->status != RADIUS_START) {
        attr32(&w, A_ACCT_TIME, q->seconds);
        attr32(&w, A_ACCT_IN_OCTETS, (uint32_t)q->in_octets);
        attr32(&w, A_ACCT_OUT_OCTETS, (uint32_t)q->out_octets);
        attr32(&w, A_ACCT_IN_GIGA, (uint32_t)(q->in_octets >> 32));
        attr32(&w, A_ACCT_OUT_GIGA, (uint32_t)(q->out_octets >> 32));
        attr32(&w, A_ACCT_IN_PACKETS, (uint32_t)q->in_packets);
        attr32(&w, A_ACCT_OUT_PACKETS, (uint32_t)q->out_packets);
    }
    if (q->status == RADIUS_STOP) attr32(&w, A_ACCT_CAUSE, (uint32_t)q->cause);
    if (w.bad || w.n + q->clen > w.cap) return 0;
    if (q->clen) memcpy(out + w.n, q->cls, q->clen);
    w.n += q->clen;
    out[2] = (uint8_t)(w.n >> 8); out[3] = (uint8_t)w.n;
    sign(out, w.n, zero, secret, sl, out + 4);
    return w.n;
}

/* ---- reading a reply ---- */

int radius_acct_reply(const uint8_t *pkt, size_t n, const uint8_t *req,
                      const uint8_t *secret, size_t sl)
{
    uint8_t md[16];
    size_t len;

    if (n < 20) return -1;
    len = ((size_t)pkt[2] << 8) | pkt[3];
    if (len < 20 || len > n || pkt[0] != RADIUS_ACCOUNTING_RESPONSE || pkt[1] != req[1]) return -1;
    sign(pkt, len, req + 4, secret, sl, md);
    return same(md, pkt + 4, 16) ? 0 : -1;
}

/* an accept's attribute a that says something of the call; *r takes it */
static void call_attribute(radius_result_t *r, const uint8_t *a)
{
    size_t al = a[1];
    uint32_t v = al == 6 ? (uint32_t)a[2] << 24 | (uint32_t)a[3] << 16 | (uint32_t)a[4] << 8 | a[5] : 0;

    switch (a[0]) {
    case A_SESSION_TIMEOUT: case A_IDLE_TIMEOUT: case A_PORT_LIMIT: case A_FRAMED_IP: case A_INTERIM:
        if (al != 6) { r->malformed = a[0]; return; }
        if (a[0] == A_SESSION_TIMEOUT) r->session_s = v;
        else if (a[0] == A_IDLE_TIMEOUT) r->idle_s = v;
        else if (a[0] == A_INTERIM) r->interim_s = v;
        else if (a[0] == A_PORT_LIMIT) { r->has_ports = 1; r->ports = v; }
        else { r->has_ip = 1; r->ip = v; }
        break;
    case A_USER_NAME:
        r->ulen = al - 2;
        memcpy(r->user, a + 2, r->ulen);
        break;
    case A_CLASS:
        if (al < 3) break;
        if (r->clen + al > sizeof r->cls) { r->class_lost = 1; break; }
        memcpy(r->cls + r->clen, a, al);
        r->clen += al;
        break;
    default:
        break;
    }
}

static int hex40(const uint8_t *s)
{
    int i;
    for (i = 0; i < 40; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'A' && s[i] <= 'F') || (s[i] >= 'a' && s[i] <= 'f')))
            return 0;
    return 1;
}

/* RFC 2868: accept a single, consistent set. Never fall back to a local
 * login for an ambiguous or unsupported tunnel instruction. */
static int tunnel_attributes(radius_result_t *r, const uint8_t *pkt, size_t len,
                             const uint8_t *secret, size_t sl, const uint8_t *ra)
{
    size_t at;
    int tag = -1, seen = 0;
    for (at = 20; at < len; at += pkt[at+1]) {
        const uint8_t *a = pkt+at;
        size_t n = a[1];
        int bit = a[0] == 64 ? 1 : a[0] == 65 ? 2 : a[0] == 67 ? 4 : a[0] == 69 ? 8 : 0;
        int t;
        if (!bit) continue;
        if (n < 3 || (seen & bit)) return -1;
        seen |= bit;
        t = a[2] > 31 && bit == 4 ? 0 : a[2];
        if (t > 31 || (tag != -1 && tag != t)) return -1;
        tag = t;
        if (bit <= 2) {
            if (n != 6 || a[3] || a[4] || a[5] != (bit == 1 ? 3 : 1)) return -1;
        } else if (bit == 4) {
            char ip[16]; struct in_addr addr;
            size_t off = a[2] > 31 ? 2 : 3;
            if (n-off >= sizeof ip || memchr(a+off, 0, n-off)) return -1;
            memcpy(ip, a+off, n-off); ip[n-off] = 0;
            if (inet_pton(AF_INET, ip, &addr) != 1) return -1;
            r->lns = ntohl(addr.s_addr);
            if (r->lns < 0x01000000u || r->lns >= 0xe0000000u || r->lns >> 24 == 127) return -1;
        } else {
            int k = radius_salt_unhide(a+3, n-3, secret, sl, ra, (uint8_t *)r->password, RADIUS_SECRET_MAX);
            if (k < 1 || memchr(r->password, 0, (size_t)k)) return -1;
        }
    }
    return !seen || (seen & 7) == 7 ? 0 : -1;
}

/* What a reply to an EAP login carries whatever its code: the EAP packet,
 * its pieces joined, and the State. The attributes are known to be in bounds. */
static void eap_attributes(radius_result_t *r, const uint8_t *pkt, size_t len)
{
    size_t at, n = 0;
    for (at = 20; at < len; at += pkt[at + 1]) {
        const uint8_t *a = pkt + at;
        size_t al = (size_t)a[1] - 2;
        if (a[0] == A_EAP_MESSAGE) {
            if (al <= sizeof r->eap - r->eap_n) { memcpy(r->eap + r->eap_n, a + 2, al); r->eap_n += al; }
            n += al;
        } else if (a[0] == A_STATE) {
            memcpy(r->state, a + 2, al); r->state_n = al;
        } else if (a[0] == A_SESSION_TIMEOUT && r->code == RADIUS_ACCESS_CHALLENGE) {
            call_attribute(r, a);
        }
    }
    if (n != r->eap_n) r->eap_n = 0;            /* longer than any PPP frame: of no use */
    if (r->code != RADIUS_ACCESS_CHALLENGE && r->eap_n >= 4) {
        r->keys.eap_code = r->eap[0]; r->keys.eap_id = r->eap[1];
    }
}

int radius_reply(const uint8_t *pkt, size_t n, const uint8_t *req,
                 const uint8_t *secret, size_t sl, unsigned method, uint8_t chap_id,
                 int require_ma, radius_result_t *r)
{
    uint8_t md[16];
    size_t len, at, ma = 0;
    int code, send_ok = 0, recv_ok = 0, v1_ok = 0, success = 0;

    memset(r, 0, sizeof *r);
    if (n < 20) return -1;
    len = ((size_t)pkt[2] << 8) | pkt[3];
    /* octets past the Length are padding (RFC 2865 3); fewer is no packet */
    if (len < 20 || len > n || len > RADIUS_MAX) return -1;
    if (pkt[1] != req[1]) return -1;
    /* where the Message-Authenticator is: the attributes are only walked
     * for their bounds here, nothing in them is read yet */
    for (at = 20; at < len; at += pkt[at + 1]) {
        if (len - at < 2 || pkt[at + 1] < 2 || pkt[at + 1] > len - at) return -1;
        if (pkt[at] == A_MESSAGE_AUTH) {
            if (pkt[at + 1] != 18 || ma) return -1;
            ma = at + 2;
        }
    }
    /* BlastRADIUS (CVE-2024-3596): the Response Authenticator is MD5 and can
     * be forged by a man in the middle with a chosen-prefix collision; the
     * HMAC-MD5 Message-Authenticator cannot. So it comes first, and a reply
     * without one counts only where the owner allowed it (an old server), and
     * never for EAP, which has no other protection (RFC 3579 3.2). */
    if (!ma && (require_ma || method == PPP_AUTH_EAP)) return -1;
    if (ma) {
        /* RFC 3579 3.2: HMAC-MD5 of the reply with the Request
         * Authenticator in place and the attribute's value zero */
        uint8_t c[RADIUS_MAX];
        memcpy(c, pkt, len);
        memcpy(c + 4, req + 4, 16);
        memset(c + ma, 0, 16);
        radius_hmac_md5(secret, sl, c, len, md);
        if (!same(md, pkt + ma, 16)) return -1;
    }
    /* Response Authenticator: MD5(Code, Identifier, Length, the Request
     * Authenticator, the attributes, the secret) */
    sign(pkt, len, req + 4, secret, sl, md);
    if (!same(md, pkt + 4, 16)) return -1;
    code = pkt[0];
    if (code != RADIUS_ACCESS_ACCEPT && code != RADIUS_ACCESS_REJECT && code != RADIUS_ACCESS_CHALLENGE)
        return -1;
    r->code = code;
    r->verdict = RADIUS_REJECT;
    if (method == PPP_AUTH_EAP) {
        eap_attributes(r, pkt, len);
        if (code == RADIUS_ACCESS_CHALLENGE) r->verdict = RADIUS_CHALLENGE;
    }
    if (code != RADIUS_ACCESS_ACCEPT) return 0;

    /* a refused set leaves no password behind, though it may have been
     * unhidden before the attribute that refused it */
    if (tunnel_attributes(r, pkt, len, secret, sl, req+4) || (r->lns && !ma)) {
        r->bad_tunnel = 1; r->lns = 0;
        wipe(r->password, sizeof r->password);
    }
    /* what MS-CHAP's logins need from an accept */
    for (at = 20; at < len; at += pkt[at + 1]) {
        const uint8_t *a = pkt + at;
        size_t al = a[1], k;
        call_attribute(r, a);
        if (a[0] == A_SERVICE_TYPE && (r->service == 0 || r->service == 2)) {
            /* of several the one that is not Framed (2) counts */
            r->service = al == 6 && !a[2] && !a[3] && !a[4] && a[5] ? a[5] : -1;
        }
        if (a[0] != A_VENDOR_SPECIFIC || al < 2 + 4 + 2) continue;
        if ((((uint32_t)a[2] << 24) | ((uint32_t)a[3] << 16) | ((uint32_t)a[4] << 8) | a[5]) != MS_VENDOR)
            continue;
        for (k = 6; k + 2 <= al; k += a[k + 1]) {
            const uint8_t *v = a + k + 2;
            size_t vl;
            if (a[k + 1] < 2 || a[k + 1] > al - k) break;      /* the rest of it is not to be read */
            vl = (size_t)a[k + 1] - 2;
            switch (a[k]) {
            case MS_CHAP2_SUCCESS:
                /* Ident, then "S=" and 40 hex digits (RFC 2548 2.3.3) */
                if (method == PPP_AUTH_MSCHAPV2 && vl >= 43 && v[0] == chap_id &&
                    v[1] == 'S' && v[2] == '=' && hex40(v + 3)) {
                    memcpy(r->keys.auth_resp, v + 1, 42);
                    success = 1;
                }
                break;
            case MS_MPPE_SEND_KEY: case MS_MPPE_RECV_KEY:
                /* an EAP method's keys are longer (RFC 5216 2.3: 32 octets):
                 * the first 16 are the 128-bit key (RFC 3079 4.3) */
                if (method == PPP_AUTH_MSCHAPV2 || method == PPP_AUTH_EAP) {
                    uint8_t key[240];
                    int kl = radius_salt_unhide(v, vl, secret, sl, req + 4, key, sizeof key);
                    if (kl >= 16) {
                        if (a[k] == MS_MPPE_SEND_KEY) { memcpy(r->keys.send, key, 16); send_ok = 1; }
                        else { memcpy(r->keys.recv, key, 16); recv_ok = 1; }
                    }
                    wipe(key, sizeof key);
                }
                break;
            case MS_CHAP_MPPE_KEYS:
                /* RFC 2548 2.4.1: LM-Key[8], NT-Key[16], padding, hidden
                 * as a User-Password */
                if (method == PPP_AUTH_MSCHAPV1 && vl >= 32 && vl % 16 == 0) {
                    uint8_t p[256];
                    if (radius_unhide(v, vl, secret, sl, req + 4, p) == 0) {
                        memcpy(r->keys.lm_key, p, 8);
                        memcpy(r->keys.nt_key, p + 8, 16);
                        v1_ok = 1;
                    }
                    wipe(p, sizeof p);
                }
                break;
            case MS_MPPE_POLICY:
                /* RFC 2548 2.4.4: 1 = allowed, 2 = required */
                if (vl == 4 && !v[0] && !v[1] && !v[2] && v[3] == 2) r->keys.mppe_required = 1;
                break;
            case MS_MPPE_TYPES:
                /* RFC 2548 2.4.5: 2 = 40-bit, 4 = 128-bit. The RFC has no
                 * bit for 56-bit keys; servers use 8, and where the weaker
                 * 40 is allowed so are they. No type named: any. */
                if (vl == 4)
                    r->keys.mppe_lens = (uint8_t)((v[3] & 2 ? PPP_MPPE_LEN_40 | PPP_MPPE_LEN_56 : 0)
                                                  | (v[3] & 4 ? PPP_MPPE_LEN_128 : 0)
                                                  | (v[3] & 8 ? PPP_MPPE_LEN_56 : 0));
                break;
            default:
                break;
            }
        }
    }
    r->verdict = RADIUS_ACCEPT;
    if (method == PPP_AUTH_MSCHAPV2) {
        if (!success) { r->verdict = RADIUS_REJECT; r->no_success = 1; }
        r->keys.has_resp = (uint8_t)success;
        r->keys.has_keys = (uint8_t)(send_ok && recv_ok);
    } else if (method == PPP_AUTH_EAP) {
        r->keys.has_keys = (uint8_t)(send_ok && recv_ok);
    } else if (method == PPP_AUTH_MSCHAPV1) {
        r->keys.has_keys = (uint8_t)v1_ok;
    }
    if (!r->keys.has_keys) {
        wipe(r->keys.send, sizeof r->keys.send); wipe(r->keys.recv, sizeof r->keys.recv);
        wipe(r->keys.lm_key, sizeof r->keys.lm_key); wipe(r->keys.nt_key, sizeof r->keys.nt_key);
    }
    return 0;
}

/* ---- the client ---- */

void radius_init(radius_t *r, radius_done_fn done, void *ctx)
{
    memset(r, 0, sizeof *r);
    r->fd = -1;
    r->done = done; r->ctx = ctx;
}

/* end every request in flight as unanswered */
static void give_up_all(radius_t *r)
{
    int i;
    for (i = 0; i < RADIUS_SLOTS; i++) {
        radius_slot_t *s = &r->slot[i];
        radius_result_t res;
        if (!s->used) continue;
        s->used = 0;
        memset(&res, 0, sizeof res);
        res.verdict = RADIUS_NO_ANSWER; res.tries = s->tries;
        wipe(s->pkt, s->cap);
        if (r->done) r->done(r->ctx, s->owner, &res);
    }
}

void radius_close(radius_t *r)
{
    give_up_all(r);
    if (r->fd >= 0) close(r->fd);
    r->fd = -1;
    r->addr = 0; r->port = 0;
    wipe(r->secret, sizeof r->secret); r->slen = 0;
}

/* A UDP socket connected to the server, so that the kernel hands us only the
 * server's own datagrams. -1 with errno. */
static int open_udp(uint32_t addr, uint16_t port)
{
    struct sockaddr_in sa;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(addr);
    sa.sin_port = htons(port);
    if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        int e = errno;
        close(fd);
        errno = e;
        return -1;
    }
    return fd;
}

int radius_set(radius_t *r, uint32_t addr, uint16_t port, const uint8_t *secret, size_t sl,
               uint32_t timeout_ms, int tries, int require_ma)
{
    int fd;

    if (sl > RADIUS_SECRET_MAX) sl = RADIUS_SECRET_MAX;
    if (tries < 1) tries = 1;
    if (timeout_ms < 100) timeout_ms = 100;
    /* the same as before: nothing to do, and the logins in flight go on */
    if (r->fd >= 0 && r->addr == addr && r->port == port && r->slen == sl &&
        same(r->secret, secret, sl) && r->timeout_ms == timeout_ms && r->tries == tries &&
        r->require_ma == (require_ma != 0))
        return 0;
    radius_close(r);
    fd = open_udp(addr, port);
    if (fd < 0) return -1;
    r->fd = fd;
    r->addr = addr; r->port = port;
    memcpy(r->secret, secret, sl); r->slen = sl;
    r->timeout_ms = timeout_ms; r->tries = tries;
    r->require_ma = require_ma != 0;
    return 0;
}

void radius_cancel(radius_t *r, int owner)
{
    int i;
    for (i = 0; i < RADIUS_SLOTS; i++)
        if (r->slot[i].used && r->slot[i].owner == owner) {
            r->slot[i].used = 0;
            wipe(r->slot[i].pkt, r->slot[i].cap);
        }
}

static void send_slot(radius_t *r, radius_slot_t *s, uint32_t now)
{
    /* a failure (no route yet, an ICMP error from the last one) is as a
     * datagram lost: the next try, or no answer */
    (void)!send(r->fd, s->pkt, s->n, 0);
    s->tries++;
    r->sent++;
    s->due = now + r->timeout_ms;
}

int radius_ask(radius_t *r, int owner, const radius_req_t *q, const uint8_t ra[16], uint32_t now_ms)
{
    radius_slot_t *s = NULL;
    int i, k;
    uint8_t id = 0;

    if (r->fd < 0 || !q->login) return -1;
    radius_cancel(r, owner);
    for (i = 0; i < RADIUS_SLOTS && !s; i++) if (!r->slot[i].used) s = &r->slot[i];
    if (!s) return -1;
    /* an identifier no request in flight has */
    for (k = 0; k < 256; k++) {
        id = r->next_id++;
        for (i = 0; i < RADIUS_SLOTS; i++) if (r->slot[i].used && r->slot[i].pkt[1] == id) break;
        if (i == RADIUS_SLOTS) break;
    }
    if (q->login->method == PPP_AUTH_EAP) { s->pkt = q->room; s->cap = RADIUS_EAP_REQ_MAX; }
    else { s->pkt = s->own; s->cap = sizeof s->own; }
    if (!s->pkt) return -1;
    s->n = radius_build(s->pkt, s->cap, id, ra, r->secret, r->slen, q);
    if (!s->n) return -1;
    s->used = 1; s->owner = owner; s->tries = 0;
    s->method = q->login->method; s->chap_id = q->login->id;
    send_slot(r, s, now_ms);
    return 0;
}

void radius_wait(const radius_t *r, wake_t *w)
{
    int i;
    if (r->fd < 0) return;
    wake_fd(w, r->fd, POLLIN);
    for (i = 0; i < RADIUS_SLOTS; i++) if (r->slot[i].used) wake_at(w, r->slot[i].due);
}

void radius_poll(radius_t *r, uint32_t now_ms)
{
    uint8_t buf[RADIUS_MAX];
    int i, k;

    if (r->fd < 0) return;
    for (k = 0; k < 16; k++) {
        ssize_t n = recv(r->fd, buf, sizeof buf, 0);
        radius_slot_t *s = NULL;
        radius_result_t res;
        if (n < 0) break;               /* nothing more (or an ICMP error: the retries see to it) */
        for (i = 0; i < RADIUS_SLOTS && !s; i++)
            if (r->slot[i].used && n >= 2 && r->slot[i].pkt[1] == buf[1]) s = &r->slot[i];
        if (!s || radius_reply(buf, (size_t)n, s->pkt, r->secret, r->slen, s->method, s->chap_id, r->require_ma, &res) < 0) {
            r->dropped++;
            continue;
        }
        r->taken++;
        res.tries = s->tries;
        s->used = 0;
        wipe(s->pkt, s->cap);
        if (r->done) r->done(r->ctx, s->owner, &res);
        wipe(&res, sizeof res);
    }
    for (i = 0; i < RADIUS_SLOTS; i++) {
        radius_slot_t *s = &r->slot[i];
        if (!s->used || (int32_t)(now_ms - s->due) < 0) continue;
        if (s->tries < r->tries) { send_slot(r, s, now_ms); continue; }
        {
            radius_result_t res;
            memset(&res, 0, sizeof res);
            res.verdict = RADIUS_NO_ANSWER; res.tries = s->tries;
            s->used = 0;
            wipe(s->pkt, s->cap);
            if (r->done) r->done(r->ctx, s->owner, &res);
        }
    }
}

/* ---- the accounting client ---- */

void radius_acct_init(radius_acct_t *a, radius_acct_fn done, void *ctx)
{
    memset(a, 0, sizeof *a);
    a->fd = -1;
    a->done = done; a->ctx = ctx;
}

void radius_acct_close(radius_acct_t *a)
{
    int i;
    for (i = 0; i < RADIUS_ACCT_SLOTS; i++) a->slot[i].used = 0;
    if (a->fd >= 0) close(a->fd);
    a->fd = -1;
    a->addr = 0; a->port = 0;
    wipe(a->secret, sizeof a->secret); a->slen = 0;
}

int radius_acct_set(radius_acct_t *a, uint32_t addr, uint16_t port, const uint8_t *secret, size_t sl,
                    uint32_t timeout_ms)
{
    int fd;

    if (sl > RADIUS_SECRET_MAX) sl = RADIUS_SECRET_MAX;
    a->timeout_ms = timeout_ms < 100 ? 100 : timeout_ms;
    if (a->fd >= 0 && a->addr == addr && a->port == port && a->slen == sl && same(a->secret, secret, sl))
        return 0;
    radius_acct_close(a);
    fd = open_udp(addr, port);
    if (fd < 0) return -1;
    a->fd = fd;
    a->addr = addr; a->port = port;
    memcpy(a->secret, secret, sl); a->slen = sl;
    return 0;
}

/* the slot of the oldest record of a session (of any session with all set), -1 = none */
static int oldest(const radius_acct_t *a, uint32_t session, int all)
{
    int i, o = -1;
    for (i = 0; i < RADIUS_ACCT_SLOTS; i++) {
        const radius_acct_slot_t *s = &a->slot[i];
        if (s->used && (all || s->session == session) && (o < 0 || (int32_t)(s->order - a->slot[o].order) < 0)) o = i;
    }
    return o;
}

static void acct_out(radius_acct_t *a, radius_acct_slot_t *s, uint32_t now)
{
    (void)!send(a->fd, s->pkt, s->n, 0);        /* a failure is as a datagram lost */
    s->wait = !s->tries ? a->timeout_ms : s->wait * 2 > RADIUS_ACCT_WAIT ? RADIUS_ACCT_WAIT : s->wait * 2;
    s->due = now + s->wait;
    s->tries++;
}

static void acct_done(radius_acct_t *a, radius_acct_slot_t *s, int answered)
{
    s->used = 0;
    if (a->done) a->done(a->ctx, s->session, s->status, answered, s->tries);
}

int radius_acct_waiting(const radius_acct_t *a, uint32_t session)
{
    int i;
    for (i = 0; i < RADIUS_ACCT_SLOTS; i++) if (a->slot[i].used && a->slot[i].session == session) return 1;
    return 0;
}

int radius_acct_send(radius_acct_t *a, uint32_t session, const radius_record_t *q, uint32_t now_ms)
{
    radius_acct_slot_t *s = NULL;
    uint8_t id;
    int i;

    if (a->fd < 0) return -1;
    for (i = 0; i < RADIUS_ACCT_SLOTS; i++)
        if (a->slot[i].used && a->slot[i].session == session && a->slot[i].status == RADIUS_INTERIM) a->slot[i].used = 0;
    for (i = 0; i < RADIUS_ACCT_SLOTS && !s; i++) if (!a->slot[i].used) s = &a->slot[i];
    if (!s) {
        s = &a->slot[oldest(a, 0, 1)];
        acct_done(a, s, 0);
    }
    do {                                        /* an identifier no waiting record has */
        id = a->next_id++;
        for (i = 0; i < RADIUS_ACCT_SLOTS; i++) if (a->slot[i].used && a->slot[i].pkt[1] == id) break;
    } while (i < RADIUS_ACCT_SLOTS);
    s->n = radius_acct_build(s->pkt, sizeof s->pkt, id, a->secret, a->slen, q);
    if (!s->n) return -1;
    s->used = 1; s->status = q->status; s->tries = 0;
    s->session = session; s->order = a->next_order++;
    if (&a->slot[oldest(a, session, 0)] == s) acct_out(a, s, now_ms);
    return 0;
}

void radius_acct_poll(radius_acct_t *a, uint32_t now_ms)
{
    uint8_t buf[RADIUS_MAX];
    int i, k;

    if (a->fd < 0 || oldest(a, 0, 1) < 0) return;
    for (k = 0; k < 16; k++) {
        ssize_t n = recv(a->fd, buf, sizeof buf, 0);
        if (n < 0) break;
        for (i = 0; i < RADIUS_ACCT_SLOTS; i++) {
            radius_acct_slot_t *s = &a->slot[i];
            if (!s->used || !s->tries || radius_acct_reply(buf, (size_t)n, s->pkt, a->secret, a->slen) < 0) continue;
            acct_done(a, s, 1);
            break;
        }
    }
    for (i = 0; i < RADIUS_ACCT_SLOTS; i++) {
        radius_acct_slot_t *s = &a->slot[i];
        if (!s->used) continue;
        if (!s->tries) { if (oldest(a, s->session, 0) == i) acct_out(a, s, now_ms); continue; }
        if ((int32_t)(now_ms - s->due) < 0) continue;
        if (s->tries < RADIUS_ACCT_TRIES) acct_out(a, s, now_ms);
        else acct_done(a, s, 0);
    }
}

void radius_acct_wait(const radius_acct_t *a, wake_t *w)
{
    int i, any = 0;
    if (a->fd < 0) return;
    for (i = 0; i < RADIUS_ACCT_SLOTS; i++) {
        const radius_acct_slot_t *s = &a->slot[i];
        if (!s->used) continue;
        any = 1;
        if (s->tries) wake_at(w, s->due);
        else if (oldest(a, s->session, 0) == i) wake_in(w, 0);
    }
    if (any) wake_fd(w, a->fd, POLLIN);
}

void radius_acct_flush(radius_acct_t *a, uint32_t now_ms)
{
    int i;
    if (a->fd < 0) return;
    while ((i = oldest(a, 0, 1)) >= 0) {
        if (!a->slot[i].tries) acct_out(a, &a->slot[i], now_ms);
        a->slot[i].used = 0;
    }
}
