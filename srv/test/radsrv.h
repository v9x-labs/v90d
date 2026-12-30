/* A RADIUS server for the tests, on a UDP socket on 127.0.0.1: it checks
 * PAP, CHAP-MD5, MS-CHAP v1 and MS-CHAPv2 logins against its own users as
 * a real one would (FreeRADIUS's way: MS-CHAP2-Success, MS-MPPE-Send-Key and
 * -Recv-Key; for v1 MS-CHAP-MPPE-Keys with the NT hash's hash), and answers
 * with a Message-Authenticator. Its hashing is the PPP library's
 * (ppp_crypto.h), the hiding radius.c's own helpers: the tests of those are
 * in test_radius.c against the RFCs' vectors. Test only, never shipped. */
#ifndef V90D_RADSRV_H
#define V90D_RADSRV_H
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include "radius.h"
#include "ppp_md5.h"
#include "ppp_crypto.h"

typedef struct { const char *user, *pass; } radsrv_user_t;
enum { RADSRV_ANSWER = 0, RADSRV_SILENT = 1, RADSRV_REJECT = 2, RADSRV_CHALLENGE = 3 };
typedef struct {
    int      fd; uint16_t port;
    const char *secret;
    const radsrv_user_t *users; int n_users;
    int      mode;              /* RADSRV_* */
    int      tunnel;            /* 1 = all accepts, 2 = mismatched tags, 3 = logins only */
    int      no_ma;             /* answer without a Message-Authenticator */
    int      no_keys;           /* accept MS-CHAP without the MPPE keys */
    const char *back, *back_id; /* Callback-Number and Callback-Id of an accept, NULL or "" = none */
    int      no_success;        /* accept MS-CHAPv2 without MS-CHAP2-Success */
    int      service;           /* above 0: the Service-Type of an accept */
    int      login_service;     /* the same, for a login only (not a Call Check) */
    int      policy, types;     /* above 0: MS-MPPE-Encryption-Policy and -Types of an accept */
    uint8_t  extra[600]; size_t extra_n;     /* more attributes of an accept, whole */
    int      seen, answered, bad_ma;
    uint8_t  last[RADIUS_MAX]; size_t last_n;   /* the last request read */
} radsrv_t;

/* the attribute t (vendor 0) or Microsoft's vt (t = 26), the first one */
static const uint8_t *radsrv_attr(const uint8_t *p, size_t n, int t, int vt, size_t *vl)
{
    size_t at = 20;
    while (at + 2 <= n && p[at + 1] >= 2 && at + p[at + 1] <= n) {
        size_t al = p[at + 1];
        if (p[at] == t && t != 26) { *vl = al - 2; return p + at + 2; }
        if (p[at] == 26 && t == 26 && al >= 8 && p[at + 2] == 0 && p[at + 3] == 0 && p[at + 4] == 1 && p[at + 5] == 0x37
            && p[at + 6] == vt && p[at + 7] >= 2 && (size_t)p[at + 7] + 6 <= al) {
            *vl = (size_t)p[at + 7] - 2; return p + at + 8;
        }
        at += al;
    }
    return NULL;
}

static void radsrv_put(uint8_t *o, size_t *n, int t, const uint8_t *v, size_t vl)
{
    o[*n] = (uint8_t)t; o[*n + 1] = (uint8_t)(vl + 2); memcpy(o + *n + 2, v, vl); *n += vl + 2;
}
static void radsrv_put_ms(uint8_t *o, size_t *n, int vt, const uint8_t *v, size_t vl)
{
    uint8_t b[256];
    b[0] = 0; b[1] = 0; b[2] = 1; b[3] = 0x37; b[4] = (uint8_t)vt; b[5] = (uint8_t)(vl + 2);
    memcpy(b + 6, v, vl);
    radsrv_put(o, n, 26, b, vl + 6);
}

/* The Message-Authenticator (if the reply has one at ma) and the Response
 * Authenticator of reply o[0..n) to request req */
static void radsrv_seal(uint8_t *o, size_t n, size_t ma, const uint8_t *req, const char *secret)
{
    ppp_md5_t m;
    o[2] = (uint8_t)(n >> 8); o[3] = (uint8_t)n;
    memcpy(o + 4, req + 4, 16);
    if (ma) radius_hmac_md5((const uint8_t *)secret, strlen(secret), o, n, o + ma);
    ppp_md5_init(&m);
    ppp_md5_update(&m, o, n);
    ppp_md5_update(&m, (const uint8_t *)secret, strlen(secret));
    ppp_md5_final(&m, o + 4);
}

/* the answer to request req[0..n): its length, 0 for none */
static size_t radsrv_answer(radsrv_t *f, const uint8_t *req, size_t n, uint8_t *o)
{
    const uint8_t *sk = (const uint8_t *)f->secret, *un, *v, *ch, *ma;
    size_t sl = strlen(f->secret), ul, vl, cl, mal, on = 20, mapos = 0;
    const radsrv_user_t *u = NULL;
    uint8_t keys_send[16], keys_recv[16], v1keys[32], resp[43], h[16];
    int i, ok = 0, kind = 0;

    if (n < 20 || req[0] != 1) return 0;
    /* the request's Message-Authenticator, as FreeRADIUS checks it */
    ma = radsrv_attr(req, n, 80, 0, &mal);
    if (!ma || mal != 16) f->bad_ma++;
    else {
        uint8_t c[RADIUS_MAX], d[16];
        memcpy(c, req, n); memset(c + (ma - req), 0, 16);
        radius_hmac_md5(sk, sl, c, n, d);
        if (memcmp(d, ma, 16) != 0) f->bad_ma++;
    }
    un = radsrv_attr(req, n, 1, 0, &ul);
    for (i = 0; un && i < f->n_users; i++)
        if (strlen(f->users[i].user) == ul && memcmp(f->users[i].user, un, ul) == 0) u = &f->users[i];
    if (u) {
        const uint8_t *pw = (const uint8_t *)u->pass;
        size_t pl = strlen(u->pass);
        if ((v = radsrv_attr(req, n, 2, 0, &vl)) != NULL) {                  /* PAP */
            uint8_t p[128];
            if (vl % 16 == 0 && vl <= 128 && radius_unhide(v, vl, sk, sl, req + 4, p) == 0) {
                size_t k = vl;
                while (k && !p[k - 1]) k--;
                ok = k == pl && memcmp(p, pw, pl) == 0;
            }
        } else if ((v = radsrv_attr(req, n, 3, 0, &vl)) != NULL && vl == 17
                   && (ch = radsrv_attr(req, n, 60, 0, &cl)) != NULL) {        /* CHAP */
            ppp_md5_t m;
            ppp_md5_init(&m); ppp_md5_update(&m, v, 1); ppp_md5_update(&m, pw, pl);
            ppp_md5_update(&m, ch, cl); ppp_md5_final(&m, h);
            ok = memcmp(h, v + 1, 16) == 0;
        } else if ((v = radsrv_attr(req, n, 26, 25, &vl)) != NULL && vl == 50
                   && (ch = radsrv_attr(req, n, 26, 11, &cl)) != NULL && cl == 16) {   /* MS-CHAPv2 */
            uint8_t want[24];
            ppp_mschap2_nt_response(ch, v + 2, un, ul, pw, pl, want);
            ok = memcmp(want, v + 26, 24) == 0;
            if (ok) {
                resp[0] = v[0];
                ppp_mschap2_auth_response(pw, pl, v + 26, v + 2, ch, un, ul, resp + 1);
                ppp_mppe_master_keys(pw, pl, v + 26, 16, keys_send, keys_recv);
                kind = 2;
            }
        } else if ((v = radsrv_attr(req, n, 26, 1, &vl)) != NULL && vl == 50
                   && (ch = radsrv_attr(req, n, 26, 11, &cl)) != NULL && cl == 8) {    /* MS-CHAP v1 */
            uint8_t want[24];
            ppp_nt_password_hash(pw, pl, h);
            ppp_mschap1_response(ch, h, want);
            ok = (v[1] & 1) && memcmp(want, v + 26, 24) == 0;
            if (ok) {
                memset(v1keys, 0, sizeof v1keys);
                ppp_md4(h, 16, v1keys + 8);
                ppp_lm_password_hash(pw, pl, h);
                memcpy(v1keys, h, 8);
                kind = 1;
            }
        }
    }
    if (f->mode == RADSRV_REJECT) ok = 0;
    o[0] = (uint8_t)(f->mode == RADSRV_CHALLENGE ? 11 : ok ? 2 : 3);
    o[1] = req[1];
    if (!f->no_ma) { static const uint8_t z[16]; mapos = on + 2; radsrv_put(o, &on, 80, z, 16); }
    if (o[0] == 2 && kind == 2) {
        uint8_t s[64];
        if (!f->no_success) radsrv_put_ms(o, &on, 26, resp, 43);
        if (!f->no_keys) {
            radsrv_put_ms(o, &on, 17, s, radius_salt_hide(keys_recv, 16, sk, sl, req + 4, 0x8123, s));
            radsrv_put_ms(o, &on, 16, s, radius_salt_hide(keys_send, 16, sk, sl, req + 4, 0x8456, s));
        }
    }
    if (o[0] == 2 && f->policy > 0) { uint8_t t[4] = { 0, 0, 0, (uint8_t)f->policy }; radsrv_put_ms(o, &on, 7, t, 4); }
    if (o[0] == 2 && f->types > 0) { uint8_t t[4] = { 0, 0, 0, (uint8_t)f->types }; radsrv_put_ms(o, &on, 8, t, 4); }
    if (o[0] == 2 && kind == 1 && !f->no_keys) {
        uint8_t s[32];
        radius_hide(v1keys, 24, sk, sl, req + 4, s);
        radsrv_put_ms(o, &on, 12, s, 32);
    }
    if (ok && f->back && f->back[0]) radsrv_put(o, &on, 19, (const uint8_t *)f->back, strlen(f->back));
    if (ok && f->back_id && f->back_id[0]) radsrv_put(o, &on, 20, (const uint8_t *)f->back_id, strlen(f->back_id));
    v = radsrv_attr(req, n, 6, 0, &vl);
    i = f->login_service && v && vl == 4 && v[3] == 2 ? f->login_service : f->service;
    if (ok && i > 0) {
        uint8_t t[4] = { 0, 0, (uint8_t)(i >> 8), (uint8_t)i };
        radsrv_put(o, &on, 6, t, 4);
    }
    v = radsrv_attr(req, n, 6, 0, &vl);
    if (ok && f->tunnel && (f->tunnel != 3 || (v && vl == 4 && v[3] == 2))) {
        uint8_t salt[48] = {1}, type[4] = {1,0,0,3}, medium[4] = {1,0,0,1};
        uint8_t endpoint[] = {1,'1','9','2','.','0','.','2','.','4','4'};
        size_t k = radius_salt_hide((const uint8_t *)"sample", 6, sk, sl, req+4, 123, salt+1);
        radsrv_put(o, &on, 64, type, 4);
        radsrv_put(o, &on, 65, medium, 4);
        if (f->tunnel == 2) endpoint[0] = 2; /* mismatched group */
        radsrv_put(o, &on, 67, endpoint, sizeof endpoint);
        radsrv_put(o, &on, 69, salt, k+1);
    }
    if (o[0] == 2 && f->extra_n) { memcpy(o + on, f->extra, f->extra_n); on += f->extra_n; }
    radsrv_seal(o, on, mapos, req, f->secret);
    return on;
}

/* Accounting (RFC 2866) on a socket of its own: every record is kept, and
 * answered while mode is RADSRV_ANSWER. */
#define RADACCT_KEEP 64
typedef struct {
    int      fd; uint16_t port;
    const char *secret;
    int      mode;              /* RADSRV_ANSWER or RADSRV_SILENT */
    int      seen, bad;         /* records read, those with a wrong Request Authenticator */
    struct { uint8_t p[RADIUS_MAX]; size_t n; } rec[RADACCT_KEEP];
} radacct_t;

static inline void radacct_poll(radacct_t *f)
{
    static const uint8_t zero[16];
    struct sockaddr_in from;
    uint8_t q[RADIUS_MAX], md[16], o[20];
    ppp_md5_t m;
    for (;;) {
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(f->fd, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) return;
        ppp_md5_init(&m);
        ppp_md5_update(&m, q, 4); ppp_md5_update(&m, zero, 16);
        if (n > 20) ppp_md5_update(&m, q + 20, (size_t)n - 20);
        ppp_md5_update(&m, (const uint8_t *)f->secret, strlen(f->secret));
        ppp_md5_final(&m, md);
        if (n < 20 || q[0] != 4 || (size_t)(q[2] << 8 | q[3]) != (size_t)n || memcmp(md, q + 4, 16)) { f->bad++; continue; }
        if (f->seen < RADACCT_KEEP) { memcpy(f->rec[f->seen].p, q, (size_t)n); f->rec[f->seen].n = (size_t)n; }
        f->seen++;
        if (f->mode != RADSRV_ANSWER) continue;
        o[0] = 5; o[1] = q[1];
        radsrv_seal(o, 20, 0, q, f->secret);
        (void)!sendto(f->fd, o, 20, 0, (struct sockaddr *)&from, fl);
    }
}

/* the 32-bit attribute t of record i, -1 when it is not there */
static inline long long radacct_num(const radacct_t *f, int i, int t)
{
    size_t vl;
    const uint8_t *v = i >= 0 && i < RADACCT_KEEP ? radsrv_attr(f->rec[i].p, f->rec[i].n, t, 0, &vl) : NULL;
    return v && vl == 4 ? (long long)((uint32_t)v[0] << 24 | (uint32_t)v[1] << 16 | (uint32_t)v[2] << 8 | v[3]) : -1;
}

static int radsrv_socket(uint16_t *port)
{
    struct sockaddr_in a;
    socklen_t al = sizeof a;
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(0x7f000001u);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || getsockname(fd, (struct sockaddr *)&a, &al) < 0) {
        close(fd); return -1;
    }
    *port = ntohs(a.sin_port);
    return fd;
}

static int radsrv_open(radsrv_t *f)
{
    f->fd = radsrv_socket(&f->port);
    return f->fd < 0 ? -1 : 0;
}

/* read every request waiting, and answer it as the mode says */
static void radsrv_poll(radsrv_t *f)
{
    uint8_t q[RADIUS_MAX], o[RADIUS_MAX];
    struct sockaddr_in from;
    for (;;) {
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(f->fd, q, sizeof q, 0, (struct sockaddr *)&from, &fl);
        size_t on;
        if (n <= 0) break;
        f->seen++;
        memcpy(f->last, q, (size_t)n); f->last_n = (size_t)n;
        if (f->mode == RADSRV_SILENT) continue;
        on = radsrv_answer(f, q, (size_t)n, o);
        if (on && sendto(f->fd, o, on, 0, (struct sockaddr *)&from, fl) == (ssize_t)on) f->answered++;
    }
}

#endif
