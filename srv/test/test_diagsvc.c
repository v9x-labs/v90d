/* Tests for the start-up recording's upload (srv/diagsvc.c and its TLS
 * client, srv/capup.c) against a TLS test server on 127.0.0.1 (mbed TLS,
 * the test certificates of test/tls/): what the request carries (the
 * token header, the multipart form: the text fields, the diagnostics, the
 * recording whole), what each answer leads to (201 with the stored name,
 * 401, 400, 413, 429 with Retry-After, 5xx), tries and their waits, the
 * drop after the last, a send stopped by a line in use (in mid-body too)
 * and tried again, a newer recording in its place, no address, no token,
 * no clock, the server's certificate refused (expired, another name, an
 * unknown root: nothing sent), and the roots compiled into the box's
 * client (ISRG Root X1 and X2, by their SHA-256 fingerprints).
 *
 * The client run is build/v90capup: capup.c trusting the test roots
 * (build/capup_testroots.h), as the daemon runs its own file. No network
 * beyond the loopback, no flash. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "test.h"
#include "diagsvc.h"
#include "capup.h"
#include "capup_roots.h"

/* diagsvc.c logs through the daemon's logger; kept for a look on failure */
static char last_log[300];
void logf_(int level, const char *fmt, ...)
{
    va_list ap;
    (void)level;
    va_start(ap, fmt);
    vsnprintf(last_log, sizeof last_log, fmt, ap);
    va_end(ap);
}

static void nap_ms(long ms) { struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static long mono_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L; }

/* NTP asked (diagsvc_set_ntp): a line in NTP_KICKS each time, a second
 * after, so that a poll that waited for it would show */
#define NTP_KICKS "build/ntp-kicks"
#define NTP_TEST_CMD "sleep 1; echo k >> " NTP_KICKS
static int ntp_kicks(void)
{
    char b[256];
    int fd = open(NTP_KICKS, O_RDONLY), n = 0;
    ssize_t r, i;
    if (fd < 0) return 0;
    while ((r = read(fd, b, sizeof b)) > 0) for (i = 0; i < r; i++) n += b[i] == '\n';
    close(fd);
    return n;
}

/* the time of day diagsvc.c sees: set; the client checks the certificates
 * with the real clock */
static time_t fake_now = 1796200000;        /* 2026-12-02 */
static time_t fake_clock(void) { return fake_now; }

/* ---- the test server -------------------------------------------------------- */

enum { C_EC = 0, C_RSA, C_OTHER, C_EXPIRED, C_UNTRUSTED, C_LAPSED, C_COUNT };
static const char *const cert_file[C_COUNT][2] = {
    { "test/tls/srv-ec-chain.pem", "test/tls/srv-ec-key.pem" },
    { "test/tls/srv-rsa.pem", "test/tls/srv-rsa-key.pem" },
    { "test/tls/srv-other-chain.pem", "test/tls/srv-other-key.pem" },
    { "test/tls/srv-expired-chain.pem", "test/tls/srv-expired-key.pem" },
    { "test/tls/srv-untrusted.pem", "test/tls/srv-untrusted-key.pem" },
    { "test/tls/srv-lapsed-chain.pem", "test/tls/srv-lapsed-key.pem" },  /* expired after the build time (2024), before today */
};

/* what the server does with one connection */
typedef struct {
    int code;                   /* the status it answers */
    const char *headers;        /* more header lines ("Retry-After: 1\r\n"), NULL none */
    const char *body;           /* the answer's body, NULL none */
    int delay_ms;               /* > 0: after the whole request; < 0: before reading any of it */
    int early;                  /* answers after the request's head, its body unread */
    int chunked;                /* the body in chunks */
    int cert;                   /* C_* */
} turn_t;

#define TURNS_MAX 8
#define REQ_MAX (2u * 1024u * 1024u)
static int srv_fd = -1;
static unsigned srv_port;
static pid_t srv_pid;

static int sock_send(void *ctx, const unsigned char *b, size_t n)
{
    ssize_t w;
    do w = send(*(int *)ctx, b, n, MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
    return w >= 0 ? (int)w : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
static int sock_recv(void *ctx, unsigned char *b, size_t n)
{
    ssize_t r;
    do r = recv(*(int *)ctx, b, n, 0); while (r < 0 && errno == EINTR);
    return r >= 0 ? (int)r : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static size_t file_into(const char *path, unsigned char *buf, size_t cap)
{
    int fd = open(path, O_RDONLY);
    ssize_t r;
    size_t n = 0;
    if (fd < 0) { perror(path); exit(2); }
    while (n < cap - 1 && (r = read(fd, buf + n, cap - 1 - n)) > 0) n += (size_t)r;
    close(fd);
    buf[n] = '\0';
    return n + 1;                               /* PEM: the length with its NUL */
}

static void tls_tls_put(mbedtls_ssl_context *ssl, const char *p, size_t n)
{
    while (n) {
        int w = mbedtls_ssl_write(ssl, (const unsigned char *)p, n);
        if (w == MBEDTLS_ERR_SSL_WANT_WRITE || w == MBEDTLS_ERR_SSL_WANT_READ) continue;
        if (w <= 0) return;
        p += w; n -= (size_t)w;
    }
}

static void path_of(char *f, size_t cap, const char *what, int i) { snprintf(f, cap, "build/diagsvc_%s%d", what, i); }

/* one connection the way t says; what came in kept in build/diagsvc_req<i>
 * (the request) or build/diagsvc_hs<i> (a failed handshake's error) */
static void serve(int c, int i, const turn_t *t, mbedtls_ssl_config *conf)
{
    static char req[REQ_MAX];
    static mbedtls_ssl_context ssl;
    size_t got = 0, want = 0;
    char f[64], *e, resp[1024];
    int r, out, k;

    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_setup(&ssl, conf);
    mbedtls_ssl_set_bio(&ssl, &c, sock_send, sock_recv, NULL);
    do r = mbedtls_ssl_handshake(&ssl); while (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (r != 0) {
        path_of(f, sizeof f, "hs", i);
        out = open(f, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out >= 0) { dprintf(out, "-0x%04x\n", (unsigned)-r); close(out); }
        mbedtls_ssl_free(&ssl);
        return;
    }
    if (t->delay_ms < 0) nap_ms(-t->delay_ms);  /* not read yet: the sender blocks */
    /* the head, then Content-Length octets (or the head only: early) */
    for (;;) {
        if (got >= REQ_MAX - 1) break;
        r = mbedtls_ssl_read(&ssl, (unsigned char *)req + got, REQ_MAX - 1 - got);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r <= 0) break;
        got += (size_t)r; req[got] = '\0';
        if (!want && (e = strstr(req, "\r\n\r\n")) != NULL) {
            char *cl = strcasestr(req, "\r\nContent-Length:");
            want = (size_t)(e + 4 - req) + (cl && cl < e ? strtoul(cl + 17, NULL, 10) : 0);
            if (t->early) break;
        }
        if (want && got >= want) break;
    }
    path_of(f, sizeof f, "req", i);
    out = open(f, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out >= 0) { if (write(out, req, got) < 0) _exit(1); close(out); }
    if (t->delay_ms > 0) nap_ms(t->delay_ms);
    k = snprintf(resp, sizeof resp, "HTTP/1.1 %d X\r\n%sContent-Type: application/json\r\nConnection: close\r\n",
                 t->code, t->headers ? t->headers : "");
    if (t->chunked && t->body) {
        size_t bl = strlen(t->body), h = bl / 2;
        k += snprintf(resp + k, sizeof resp - (size_t)k, "Transfer-Encoding: chunked\r\n\r\n%zx\r\n%.*s\r\n%zx;x=1\r\n%s\r\n0\r\n\r\n",
                      h, (int)h, t->body, bl - h, t->body + h);
    } else {
        k += snprintf(resp + k, sizeof resp - (size_t)k, "Content-Length: %zu\r\n\r\n%s",
                      t->body ? strlen(t->body) : (size_t)0, t->body ? t->body : "");
    }
    tls_tls_put(&ssl, resp, (size_t)k);
    (void)mbedtls_ssl_close_notify(&ssl);
    /* a lingering close, as a web server's: what the client still sends is
     * read and dropped, so the answer is not lost to a reset */
    (void)shutdown(c, SHUT_WR);
    {
        struct timeval tv = { 2, 0 };
        char sink[4096];
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        while (recv(c, sink, sizeof sink, 0) > 0) {}
    }
    mbedtls_ssl_free(&ssl);
}

/* takes n connections, each as turns[i] says */
static void server_start(int n, const turn_t *turns)
{
    struct sockaddr_in sa;
    socklen_t sl = sizeof sa;
    int one = 1, i;
    char f[64];

    srv_fd = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(srv_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    {
        /* an Ethernet's segments and a small window, as a server on the
         * LAN: a sender the server does not read blocks with little in
         * flight (on the loopback's 64 KB segments its socket would take
         * a whole recording at once) */
        int mss = 1400, rcv = 16384;
        setsockopt(srv_fd, IPPROTO_TCP, TCP_MAXSEG, &mss, sizeof mss);
        setsockopt(srv_fd, SOL_SOCKET, SO_RCVBUF, &rcv, sizeof rcv);
    }
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv_fd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(srv_fd, 8) < 0) { perror("server"); exit(2); }
    getsockname(srv_fd, (struct sockaddr *)&sa, &sl);
    srv_port = ntohs(sa.sin_port);
    for (i = 0; i < TURNS_MAX; i++) {
        path_of(f, sizeof f, "req", i); unlink(f);
        path_of(f, sizeof f, "hs", i); unlink(f);
    }
    srv_pid = fork();
    if (srv_pid == 0) {
        static unsigned char pem[16384];
        static mbedtls_x509_crt crt[C_COUNT];
        static mbedtls_pk_context key[C_COUNT];
        static mbedtls_ssl_config conf[C_COUNT];
        static mbedtls_entropy_context ent;
        static mbedtls_ctr_drbg_context drbg;
        int k;
        mbedtls_entropy_init(&ent);
        mbedtls_ctr_drbg_init(&drbg);
        if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char *)"srv", 3)) _exit(3);
        for (k = 0; k < C_COUNT; k++) {
            size_t len;
            mbedtls_x509_crt_init(&crt[k]);
            mbedtls_pk_init(&key[k]);
            len = file_into(cert_file[k][0], pem, sizeof pem);
            if (mbedtls_x509_crt_parse(&crt[k], pem, len)) { fprintf(stderr, "server: %s\n", cert_file[k][0]); _exit(3); }
            len = file_into(cert_file[k][1], pem, sizeof pem);
            if (mbedtls_pk_parse_key(&key[k], pem, len, NULL, 0)) { fprintf(stderr, "server: %s\n", cert_file[k][1]); _exit(3); }
            mbedtls_ssl_config_init(&conf[k]);
            if (mbedtls_ssl_config_defaults(&conf[k], MBEDTLS_SSL_IS_SERVER, MBEDTLS_SSL_TRANSPORT_STREAM,
                                            MBEDTLS_SSL_PRESET_DEFAULT)) _exit(3);
            mbedtls_ssl_conf_rng(&conf[k], mbedtls_ctr_drbg_random, &drbg);
            if (mbedtls_ssl_conf_own_cert(&conf[k], &crt[k], &key[k])) _exit(3);
        }
        for (i = 0; i < n; i++) {
            int c = accept(srv_fd, NULL, NULL);
            if (c < 0) _exit(1);
            serve(c, i, &turns[i], &conf[turns[i].cert]);
            close(c);
        }
        _exit(0);
    }
    close(srv_fd);
}

static void server_stop(void)
{
    if (srv_pid > 0) { kill(srv_pid, SIGKILL); waitpid(srv_pid, NULL, 0); }
    srv_pid = 0;
}

/* the server ran all its turns and ended (it waits for none more) */
static int server_done(long ms)
{
    long t;
    int st;
    for (t = 0; t < ms; t += 10) {
        if (waitpid(srv_pid, &st, WNOHANG) == srv_pid) { srv_pid = 0; return 1; }
        nap_ms(10);
    }
    return 0;
}

static int exists(const char *what, int i) { char f[64]; path_of(f, sizeof f, what, i); return access(f, F_OK) == 0; }

/* how many requests the server took (the files it kept) */
static int server_requests(void)
{
    int i, n = 0;
    for (i = 0; i < TURNS_MAX; i++) n += exists("req", i);
    return n;
}
static int server_refused(void)
{
    int i, n = 0;
    for (i = 0; i < TURNS_MAX; i++) n += exists("hs", i);
    return n;
}

static char req[REQ_MAX + 1];
static size_t read_req(int i)
{
    char f[64];
    int fd;
    ssize_t r;
    size_t n = 0;
    path_of(f, sizeof f, "req", i);
    fd = open(f, O_RDONLY);
    if (fd < 0) { req[0] = '\0'; return 0; }
    while ((r = read(fd, req + n, REQ_MAX - n)) > 0) n += (size_t)r;
    close(fd);
    req[n] = '\0';
    return n;
}

/* request i came whole: its body as long as its Content-Length */
static int request_complete(int i)
{
    size_t n = read_req(i);
    const char *e = strstr(req, "\r\n\r\n"), *cl = strcasestr(req, "\r\nContent-Length:");
    if (!e || !cl || cl > e) return 0;
    return n == (size_t)(e + 4 - req) + strtoul(cl + 17, NULL, 10);
}


/* what is left of a stopped try: this process is the tests' subreaper
 * (main), so a TLS client the try left running would be a child of ours.
 * Those that ended are reaped; the count of the rest, the server aside
 * (-1: the kernel does not list children) */
static int stray_children(void)
{
    char f[64], buf[512];
    siginfo_t si;
    int fd, n = 0;
    ssize_t r;
    char *p, *e;
    nap_ms(100);
    for (;;) {
        memset(&si, 0, sizeof si);
        if (waitid(P_ALL, 0, &si, WEXITED | WNOHANG | WNOWAIT) != 0 || si.si_pid == 0) break;
        if (si.si_pid == srv_pid) break;
        waitpid(si.si_pid, NULL, 0);
    }
    snprintf(f, sizeof f, "/proc/self/task/%d/children", (int)getpid());
    fd = open(f, O_RDONLY);
    if (fd < 0) return -1;
    r = read(fd, buf, sizeof buf - 1);
    close(fd);
    buf[r > 0 ? r : 0] = '\0';
    for (p = buf; *p; p = e) {
        long pid = strtol(p, &e, 10);
        if (e == p) break;
        if (pid != srv_pid) n++;
    }
    return n;
}
/* ---- helpers ---------------------------------------------------------------- */

static uint32_t now;
/* poll until nothing waits or ms run out; 1 if nothing waits */
static int run_until_idle(int lines_free, uint32_t seq, long ms)
{
    long t;
    for (t = 0; t < ms; t += 5) {
        diagsvc_poll(now, lines_free, seq);
        if (!diagsvc_pending()) return 1;
        nap_ms(5); now += 5;
    }
    return !diagsvc_pending();
}
static void run_ms(int lines_free, uint32_t seq, long ms)
{
    long t;
    for (t = 0; t < ms; t += 5) { diagsvc_poll(now, lines_free, seq); nap_ms(5); now += 5; }
}
/* poll until the result says what, or ms run out */
static const char *run_until_says(const char *what, uint32_t seq, long ms)
{
    long t;
    const char *res;
    for (t = 0; t < ms; t += 5) {
        diagsvc_poll(now, 1, seq);
        if ((res = diagsvc_result()) && strstr(res, what)) return res;
        nap_ms(5); now += 5;
    }
    return diagsvc_result();
}

static uint8_t cap_big[960008];
static const char diag[] = "{\"kind\":\"v90d start-up recording\",\"version\":1,\"x\":\"\\u00e9\"}";
#define SERIAL "00:0b:82:12:34:56"
#define FW     "0.18.3.1"

/* the part named name in the multipart body of req (boundary bnd): its
 * value and length, and its head (the lines before the value); NULL none */
static const char *part(const char *body, size_t blen, const char *bnd, const char *name, size_t *vlen, char *head, size_t hcap)
{
    char want[96], delim[64];
    const char *p = body, *end = body + blen;
    snprintf(want, sizeof want, "name=\"%s\"", name);
    snprintf(delim, sizeof delim, "\r\n--%s", bnd);
    while ((p = memmem(p, (size_t)(end - p), "--", 2)) != NULL) {
        const char *h = p, *he, *v, *ve;
        if ((size_t)(end - p) < 2 + strlen(bnd) || memcmp(p + 2, bnd, strlen(bnd))) { p += 2; continue; }
        h = p + 2 + strlen(bnd) + 2;
        he = memmem(h, (size_t)(end - h), "\r\n\r\n", 4);
        if (!he) return NULL;
        v = he + 4;
        ve = memmem(v, (size_t)(end - v), delim, strlen(delim));
        if (!ve) return NULL;
        if (memmem(h, (size_t)(he - h), want, strlen(want))) {
            snprintf(head, hcap, "%.*s", (int)(he - h), h);
            *vlen = (size_t)(ve - v);
            return v;
        }
        p = ve + 2;
    }
    return NULL;
}

/* a text field's value: printable ASCII, DIAGSVC_FIELD_MAX at most */
static int field_ok(const char *v, size_t n)
{
    size_t i;
    if (n > DIAGSVC_FIELD_MAX) return 0;
    for (i = 0; i < n; i++) if (v[i] < 0x20 || v[i] > 0x7e) return 0;
    return 1;
}

/* the request i the server kept: a POST to /debug/capture with the token
 * in its header, and the form: serial, fw, call (want_call), ended (within
 * the last minute of fake_now: 1970 with no clock, as it is),
 * diag as offered, cap (n octets) whole */
static int request_ok(int i, const uint8_t *cap, size_t n, const char *hdr, const char *token, const char *want_call)
{
    char want[200], bnd[80], head[400];
    const char *body, *b, *v;
    size_t blen, vl, total = read_req(i);
    int ok = 1;
    unsigned long cl;

    snprintf(want, sizeof want, "POST /debug/capture HTTP/1.1\r\nHost: localhost:%u\r\nUser-Agent: v90d/" FW "\r\n", srv_port);
    if (strncmp(req, want, strlen(want))) { printf("    request head: %.120s\n", req); ok = 0; }
    snprintf(want, sizeof want, "\r\n%s: %s\r\n", hdr, token);
    if (!strstr(req, want)) { printf("    no %s header with the token\n", hdr); ok = 0; }
    if (!strstr(req, "\r\nConnection: close\r\n")) { printf("    no Connection: close\n"); ok = 0; }
    b = strstr(req, "\r\nContent-Type: multipart/form-data; boundary=");
    body = strstr(req, "\r\n\r\n");
    if (!b || !body || b > body) { printf("    no multipart content type\n"); return 0; }
    if (sscanf(b, "\r\nContent-Type: multipart/form-data; boundary=%70[^\r]", bnd) != 1) return 0;
    if (strncmp(bnd, "v90d-", 5) || strlen(bnd) != 29) { printf("    boundary %s\n", bnd); ok = 0; }
    body += 4;
    blen = total - (size_t)(body - req);
    b = strcasestr(req, "\r\nContent-Length:");
    cl = b ? strtoul(b + 17, NULL, 10) : 0;
    if (cl != blen) { printf("    Content-Length %lu, body %lu\n", cl, (unsigned long)blen); ok = 0; }
    /* the text fields */
    v = part(body, blen, bnd, "serial", &vl, head, sizeof head);
    if (!v || !field_ok(v, vl) || vl != strlen(SERIAL) || memcmp(v, SERIAL, vl)) { printf("    serial\n"); ok = 0; }
    v = part(body, blen, bnd, "fw", &vl, head, sizeof head);
    if (!v || !field_ok(v, vl) || vl != strlen(FW) || memcmp(v, FW, vl)) { printf("    fw\n"); ok = 0; }
    v = part(body, blen, bnd, "call", &vl, head, sizeof head);
    if (!v || !field_ok(v, vl) || vl != strlen(want_call) || memcmp(v, want_call, vl)) { printf("    call %.*s\n", v ? (int)vl : 0, v ? v : ""); ok = 0; }
    v = part(body, blen, bnd, "ended", &vl, head, sizeof head);
    if (!v || !field_ok(v, vl) || vl != 20) { printf("    ended\n"); ok = 0; }
    else {
        struct tm tm;
        char s[24];
        time_t t;
        memset(&tm, 0, sizeof tm);
        snprintf(s, sizeof s, "%.*s", (int)vl, v);
        if (!strptime(s, "%Y-%m-%dT%H:%M:%SZ", &tm)) { printf("    ended %s\n", s); ok = 0; }
        else {
            t = timegm(&tm);
            if (t > fake_now || t < fake_now - 60) { printf("    ended %s, %ld s before the clock\n", s, (long)(fake_now - t)); ok = 0; }
        }
    }
    /* the files */
    v = part(body, blen, bnd, "diag", &vl, head, sizeof head);
    if (!v || vl != strlen(diag) || memcmp(v, diag, vl) || !strstr(head, "filename=\"diag.json\"")
        || !strstr(head, "Content-Type: application/json")) { printf("    diag\n"); ok = 0; }
    v = part(body, blen, bnd, "cap", &vl, head, sizeof head);
    if (!v || vl != n || memcmp(v, cap, n) || !strstr(head, "filename=\"startup.cap\"")
        || !strstr(head, "Content-Type: application/octet-stream")) {
        printf("    the recording came as %lu octets, not %lu\n", v ? (unsigned long)vl : 0ul, (unsigned long)n);
        ok = 0;
    }
    snprintf(want, sizeof want, "\r\n--%s--\r\n", bnd);
    if (blen < strlen(want) || memcmp(body + blen - strlen(want), want, strlen(want))) { printf("    the closing boundary\n"); ok = 0; }
    return ok;
}

static char url[96];
/* the server just started as the upload address, with the usual token */
static void url_set(void)
{
    snprintf(url, sizeof url, "https://localhost:%u/debug/capture", srv_port);
    diagsvc_config(url, "X-Capture-Token", "tok");
}

static void offer(size_t n, uint32_t seq)
{
    char call[16];
    snprintf(call, sizeof call, "2-%u", (unsigned)seq);
    diagsvc_offer(cap_big, n, diag, strlen(diag), seq, call, now - 3000, now);
}

/* ---- the answers ------------------------------------------------------------ */

static void test_answers(void)
{
    const char *res;

    /* 201 with the stored name: a whole 40 s recording, every field */
    {
        static const turn_t t[] = { { 201, NULL, "{\"ok\":true,\"stored\":\"2026-12-02/00-0b-82-12-34-56_2-1.cap\"}", 0, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "tok-9f8e7d6c");
        offer(sizeof cap_big, 1);
        CHECK(!diagsvc_delivered());
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "waits to be sent"));
        run_ms(1, 1, 10);
        CHECK_EQ_I(server_requests(), 0);       /* not before the first wait */
        CHECK(run_until_idle(1, 1, 30000));
        CHECK(server_done(3000));
        CHECK_EQ_I(server_requests(), 1);
        CHECK(request_complete(0));
        CHECK(request_ok(0, cap_big, sizeof cap_big, "X-Capture-Token", "tok-9f8e7d6c", "2-1"));
        CHECK(diagsvc_delivered());
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3")
              && strstr(res, "stored as 2026-12-02/00-0b-82-12-34-56_2-1.cap"));
        printf("  201, a whole recording (%lu octets, %lu in the request): %s\n", (unsigned long)sizeof cap_big,
               (unsigned long)read_req(0), res ? res : "-");
        server_stop();
    }
    /* another header name, an RSA server, the name in a chunked answer */
    {
        static const turn_t t[] = { { 201, NULL, "{\"stored\" : \"a\\/b c<d>.cap\"}", 0, 0, 1, C_RSA } };
        server_start(1, t);
        url_set();
        diagsvc_config(url, "X-Box-Token", "tok2");
        offer(5000, 2);
        CHECK(run_until_idle(1, 2, 15000));
        server_stop();
        CHECK(request_ok(0, cap_big, 5000, "X-Box-Token", "tok2", "2-2"));
        read_req(0);
        CHECK(!strstr(req, "X-Capture-Token"));
        res = diagsvc_result();
        CHECK(res && strstr(res, "stored as a/b_c_d_.cap"));
        printf("  201 chunked, RSA: %s\n", res ? res : "-");
    }
    /* 401: final, "bad token", nothing more tried */
    {
        static const turn_t t[] = { { 401, NULL, "{\"error\":\"bad token\"}", 0, 0, 0, C_EC },
                                    { 201, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(2, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "wrong");
        offer(20000, 3);
        CHECK(run_until_idle(1, 3, 15000));
        run_ms(1, 3, 300);
        server_stop();
        CHECK_EQ_I(server_requests(), 1);
        res = diagsvc_result();
        CHECK(res && strstr(res, "bad token") && strstr(res, "dropped"));
        printf("  401: %s\n", res ? res : "-");
    }
    /* 401 at once, the body not read: the client stops sending, reads it */
    {
        static const turn_t t[] = { { 401, NULL, NULL, 0, 1, 0, C_EC } };
        server_start(1, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "wrong");
        offer(sizeof cap_big, 4);
        CHECK(run_until_idle(1, 4, 15000));
        server_stop();
        res = diagsvc_result();
        CHECK(res && strstr(res, "bad token"));
        printf("  401 before the body: %s\n", res ? res : "-");
    }
    /* 413 and 400: final, dropped */
    {
        static const turn_t t[] = { { 413, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "tok");
        offer(1000, 5);
        CHECK(run_until_idle(1, 5, 15000));
        run_ms(1, 5, 300);
        server_stop();
        CHECK_EQ_I(server_requests(), 1);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "413"));
        printf("  413: %s\n", res ? res : "-");
    }
    {
        static const turn_t t[] = { { 400, NULL, "{\"error\":\"bad field\"}", 0, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        offer(1000, 6);
        CHECK(run_until_idle(1, 6, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 1);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "400"));
        printf("  400: %s\n", res ? res : "-");
    }
    /* 429 with Retry-After: the next try not before it, within the tries */
    {
        static const turn_t t[] = { { 429, "Retry-After: 2\r\n", NULL, 0, 0, 0, C_EC },
                                    { 201, NULL, "{\"stored\":\"x.cap\"}", 0, 0, 0, C_EC } };
        uint32_t t_fail, t_sent;
        server_start(2, t);
        url_set();
        offer(1000, 7);
        res = run_until_says("failed", 7, 15000);
        t_fail = now;
        CHECK(res && strstr(res, "try 1 of 3 failed") && strstr(res, "429") && strstr(res, "again in 2 s"));
        printf("  429: %s\n", res ? res : "-");
        CHECK(run_until_idle(1, 7, 15000));
        t_sent = now;
        server_stop();
        CHECK_EQ_I(server_requests(), 2);
        CHECK(t_sent - t_fail >= 2000);
        res = diagsvc_result();
        CHECK(res && strstr(res, "try 2 of 3") && strstr(res, "stored as x.cap"));
        printf("    then: %s (%lu ms later)\n", res ? res : "-", (unsigned long)(t_sent - t_fail));
    }
    /* 429 three times: the tries run out */
    {
        static const turn_t t[] = { { 429, "Retry-After: 0\r\n", NULL, 0, 0, 0, C_EC },
                                    { 429, NULL, NULL, 0, 0, 0, C_EC }, { 429, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(3, t);
        url_set();
        offer(1000, 8);
        CHECK(run_until_idle(1, 8, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 3);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "after 3 tries") && strstr(res, "429"));
    }
    /* 500, 503, then 201: three tries, the waits between them */
    {
        static const turn_t t[] = { { 500, NULL, NULL, 0, 0, 0, C_EC }, { 503, NULL, NULL, 0, 0, 0, C_EC },
                                    { 201, NULL, "{\"stored\":\"y.cap\"}", 0, 0, 0, C_EC } };
        uint32_t t0;
        server_start(3, t);
        url_set();
        offer(1000, 9);
        t0 = now;
        CHECK(run_until_idle(1, 9, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 3);
        CHECK(request_ok(2, cap_big, 1000, "X-Capture-Token", "tok", "2-9"));
        CHECK(now - t0 >= 20 + 60 + 120);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 3 of 3"));
        printf("  500, 503, 201: %s\n", res ? res : "-");
    }
    /* 500 three times: dropped, the reason kept */
    {
        static const turn_t t[] = { { 500, NULL, NULL, 0, 0, 0, C_EC }, { 500, NULL, NULL, 0, 0, 0, C_EC },
                                    { 502, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(3, t);
        url_set();
        offer(333, 10);
        res = run_until_says("failed", 10, 15000);
        CHECK(res && strstr(res, "try 1 of 3 failed") && strstr(res, "500"));
        CHECK(run_until_idle(1, 10, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 3);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "after 3 tries") && strstr(res, "502"));
        printf("  500, 500, 502: %s\n", res ? res : "-");
    }
    /* 404 (or any other): final */
    {
        static const turn_t t[] = { { 404, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        offer(100, 11);
        CHECK(run_until_idle(1, 11, 15000));
        server_stop();
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "404"));
    }
    /* nobody listening: each try fails, then dropped */
    {
        diagsvc_config("https://localhost:1/debug/capture", "X-Capture-Token", "tok");
        offer(10, 12);
        res = run_until_says("failed", 12, 15000);
        CHECK(res && strstr(res, "could not connect"));
        printf("  no server: %s\n", res ? res : "-");
        CHECK(run_until_idle(1, 12, 15000));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7));
    }
}

/* ---- the certificate -------------------------------------------------------- */

static void test_certs(void)
{
    static const struct { int cert; const char *says; } bad[] = {
        { C_EXPIRED, "it has expired" },
        { C_OTHER, "it is for another name" },
        { C_UNTRUSTED, "it does not come from ISRG Root X1 or X2" },
    };
    size_t i;
    const char *res;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        turn_t t[3];
        int k;
        for (k = 0; k < 3; k++) { memset(&t[k], 0, sizeof t[k]); t[k].code = 201; t[k].cert = bad[i].cert; }
        server_start(3, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "tok-secret");
        offer(1000, (uint32_t)(20 + i));
        res = run_until_says("failed", (uint32_t)(20 + i), 15000);
        CHECK(res && strstr(res, bad[i].says) && strstr(res, "nothing sent"));
        printf("  %s: %s\n", cert_file[bad[i].cert][0], res ? res : "-");
        CHECK(run_until_idle(1, (uint32_t)(20 + i), 15000));
        CHECK(server_done(3000));
        CHECK_EQ_I(server_refused(), 3);        /* three handshakes, each refused by the client */
        CHECK_EQ_I(server_requests(), 0);       /* not one octet of the request */
        server_stop();
    }
}

/* ---- waiting: lines in use, no address, no token, no clock ------------------ */

static void test_waits(void)
{
    const char *res;
    /* never while a line is in use: not begun, and a send under way stopped
     * (not counted) and begun again once the lines are free */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 1500, 0, 0, C_EC }, { 201, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(2, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "tok");
        offer(5000, 30);
        run_ms(0, 30, 300);
        CHECK_EQ_I(server_requests(), 0);
        CHECK(diagsvc_pending());
        run_ms(1, 30, 800);                         /* begun: the server holds its answer */
        CHECK_EQ_I(server_requests(), 1);
        run_ms(0, 30, 20);                          /* a call: stopped */
        res = diagsvc_result();
        CHECK(res && strstr(res, "waits to be sent"));
        CHECK(diagsvc_pending());
        CHECK(run_until_idle(1, 30, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 2);
        CHECK(request_ok(1, cap_big, 5000, "X-Capture-Token", "tok", "2-30"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
        printf("  stopped by a call, then: %s\n", res ? res : "-");
    }
    /* stopped in the middle of the body (the server not reading yet): the
     * whole try is stopped, the TLS client too, so nothing goes on being
     * sent while the line is in use; the next try sends it whole */
    {
        static const turn_t t[] = { { 201, NULL, NULL, -1500, 0, 0, C_EC }, { 201, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(2, t);
        url_set();
        offer(sizeof cap_big, 31);
        run_ms(1, 31, 700);                         /* begun: the client blocked in its send */
        run_ms(0, 31, 20);                          /* a call: stopped */
        {
            int s = stray_children();
            if (s < 0) printf("  (the kernel lists no children: the stopped client is not looked for)\n");
            else CHECK_EQ_I(s, 0);                  /* nothing of the try goes on sending */
        }
        run_ms(0, 31, 2500);                        /* the server reads what came */
        CHECK_EQ_I(server_requests(), 1);
        CHECK(!request_complete(0));
        CHECK(run_until_idle(1, 31, 30000));
        server_stop();
        CHECK_EQ_I(server_requests(), 2);
        CHECK(request_complete(1));
        CHECK(request_ok(1, cap_big, sizeof cap_big, "X-Capture-Token", "tok", "2-31"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
        printf("  stopped in mid-body (%lu of the request's octets had come), then: %s\n",
               (unsigned long)read_req(0), res ? res : "-");
    }
    /* a newer recording in its place: this one is dropped unsent */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        offer(100, 32);
        run_ms(1, 33, 200);
        CHECK(!diagsvc_pending());
        server_stop();
        CHECK_EQ_I(server_requests(), 0);
    }
    /* no address, then no token: it waits, and says so; given both, it goes */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 0, 0, 0, C_EC } };
        diagsvc_config("", "X-Capture-Token", "tok");
        offer(100, 34);
        run_ms(1, 34, 200);
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "no upload address is set"));
        diagsvc_config("https://localhost:1/x", "X-Capture-Token", "");
        run_ms(1, 34, 200);
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "no upload token is set"));
        /* http:// never: it waits as for no address */
        diagsvc_config("http://localhost:1/x", "X-Capture-Token", "tok");
        run_ms(1, 34, 200);
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "not https://"));
        server_start(1, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "tok");
        CHECK(run_until_idle(1, 34, 15000));
        server_stop();
        CHECK(request_ok(0, cap_big, 100, "X-Capture-Token", "tok", "2-34"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
    }
    /* the clock not set: it waits without trying (no try counted) and asks
     * NTP, without waiting for it, once in the two looks of these 6 s (once
     * a minute at most); set, it goes */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 0, 0, 0, C_EC } };
        long t0;
        CHECK_EQ_I(ntp_kicks(), 0);                 /* the clock was set until now: never asked */
        server_start(1, t);
        url_set();
        diagsvc_config(url, "X-Capture-Token", "tok");
        diagsvc_set_ntp(NTP_TEST_CMD, 0);
        fake_now = 1000000;                         /* 1970: no NTP yet */
        offer(100, 35);
        t0 = mono_ms();
        run_ms(1, 35, 100);
        CHECK(mono_ms() - t0 < 900);                /* NTP's second not waited for */
        run_ms(1, 35, 5900);
        CHECK(diagsvc_pending());
        CHECK_EQ_I(server_requests(), 0);
        res = diagsvc_result();
        CHECK(res && strstr(res, "the clock is not set yet"));
        printf("  no clock: %s\n", res ? res : "-");
        nap_ms(1500);
        CHECK_EQ_I(ntp_kicks(), 1);
        fake_now = 1796200000;
        CHECK(run_until_idle(1, 35, 15000));
        server_stop();
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
    }
    /* the client's own check of the clock (the daemon's clock set, the
     * client's not: build/v90capup-late's floor is in 2100): nothing sent,
     * no try counted */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 0, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        diagsvc_set_prog("build/v90capup-late");
        offer(100, 36);
        res = run_until_says("clock", 36, 15000);
        CHECK(res && strstr(res, "the clock is not set yet"));
        CHECK(diagsvc_pending());
        run_ms(1, 36, 6000);                        /* rechecked, never counted */
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "the clock is not set yet") && !strstr(res, "failed"));
        CHECK_EQ_I(server_requests(), 0);
        CHECK_EQ_I(server_refused(), 0);
        diagsvc_drop();
        server_stop();
        diagsvc_set_prog("build/v90capup");
    }
    /* the switch turned off: dropped, a send under way stopped */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 3000, 0, 0, C_EC } };
        server_start(1, t);
        url_set();
        offer(100, 37);
        run_ms(1, 37, 600);
        CHECK_EQ_I(server_requests(), 1);
        diagsvc_drop();
        CHECK(!diagsvc_pending());
        server_stop();
    }
    /* a body over the limit: dropped unsent */
    {
        static uint8_t huge[DIAGSVC_BODY_MAX];
        diagsvc_offer(huge, sizeof huge, "{}", 2, 38, "1-1", now, now);
        run_ms(1, 38, 100);
        CHECK(!diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "more than"));
    }
}

/* ---- a clock NTP never sets: after the wait, sent with the dates unchecked -- */

/* the tests' build time (CAPUP_CLOCK_FLOOR, srv/Makefile TEST_FLOOR) is
 * 2024-01-01: srv-expired lapsed before it (2020), srv-lapsed after it
 * (2025-06) and before today */
static void test_no_clock(void)
{
    const char *res;
    int st, k0;
    CHECK_EQ_I((long)CAPUP_CLOCK_FLOOR, 1704067200L);
    /* the client's -D on its own: only before HOST PORT */
    st = system("build/v90capup -D >/dev/null 2>&1");
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == CAPUP_USAGE);
    st = system("build/v90capup localhost 1 -D >/dev/null 2>&1");
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == CAPUP_USAGE);
    st = system("build/v90capup -X localhost 1 >/dev/null 2>&1");
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == CAPUP_USAGE);

    diagsvc_set_clock_wait(3000);
    diagsvc_set_ntp(NTP_TEST_CMD, 4000);
    /* the clock not set: it waits, asks NTP, says when it will go without
     * it, and after the wait goes with -D, the result saying so; "ended" is
     * the 1970 time, sent as it is (request_ok) */
    {
        static const turn_t t[] = { { 201, NULL, "{\"stored\":\"nc-1.cap\"}", 0, 0, 0, C_EC } };
        k0 = ntp_kicks();
        server_start(1, t);
        url_set();
        fake_now = 1000000;                         /* 1970: NTP never answered */
        offer(5000, 40);
        run_ms(1, 40, 1500);
        CHECK(diagsvc_pending());
        CHECK_EQ_I(server_requests(), 0);
        res = diagsvc_result();
        CHECK(res && strstr(res, "the clock is not set yet") && strstr(res, "with the certificate dates not checked"));
        printf("  no clock, waiting: %s\n", res ? res : "-");
        CHECK(run_until_idle(1, 40, 20000));
        server_stop();
        CHECK_EQ_I(server_requests(), 1);
        CHECK(request_ok(0, cap_big, 5000, "X-Capture-Token", "tok", "2-40"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent, try 1 of 3: stored as nc-1.cap; certificate dates not checked: clock not set", 81));
        printf("  no clock, after the wait: %s\n", res ? res : "-");
        nap_ms(1500);
        CHECK_EQ_I(ntp_kicks() - k0, 2);            /* at the first look and at the second, 5 s on */
    }
    /* still no clock, the next recording: the wait is over, it goes at once */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 0, 0, 0, C_EC } };
        uint32_t t0 = now;
        server_start(1, t);
        url_set();
        offer(100, 41);
        CHECK(run_until_idle(1, 41, 20000));
        server_stop();
        CHECK((uint32_t)(now - t0) < 2500u);
        res = diagsvc_result();
        CHECK(res && strstr(res, "certificate dates not checked: clock not set"));
    }
    /* -D: the build time for the time of day. A certificate that expired
     * after the build is taken; one that expired before it, another name
     * and a chain not from the roots are refused, nothing sent */
    {
        static const struct { int cert; int good; const char *says; } c[] = {
            { C_LAPSED, 1, "sent" },
            { C_EXPIRED, 0, "it expired before this firmware was built" },
            { C_OTHER, 0, "it is for another name" },
            { C_UNTRUSTED, 0, "it does not come from ISRG Root X1 or X2" },
        };
        size_t i;
        for (i = 0; i < sizeof c / sizeof c[0]; i++) {
            turn_t t[3];
            int k, n = c[i].good ? 1 : 3;
            uint32_t seq = (uint32_t)(42 + i);
            for (k = 0; k < 3; k++) { memset(&t[k], 0, sizeof t[k]); t[k].code = 201; t[k].cert = c[i].cert; }
            server_start(n, t);
            url_set();
            offer(1000, seq);
            if (c[i].good) {
                CHECK(run_until_idle(1, seq, 20000));
                CHECK_EQ_I(server_requests(), 1);
                res = diagsvc_result();
                CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "certificate dates not checked"));
            } else {
                res = run_until_says("failed", seq, 15000);
                CHECK(res && strstr(res, c[i].says) && strstr(res, "nothing sent")
                      && strstr(res, "certificate dates not checked: clock not set"));
                CHECK(run_until_idle(1, seq, 15000));
                CHECK(server_done(3000));
                CHECK_EQ_I(server_refused(), 3);
                CHECK_EQ_I(server_requests(), 0);
            }
            printf("  no clock, %s: %s\n", cert_file[c[i].cert][0], res ? res : "-");
            server_stop();
        }
    }
    /* the client's own clock check is the one -D leaves out, and its build
     * time is the floor -D judges by: the late client (both in 2100) does
     * not stop for the clock, and refuses srv-ec (to 2046) as expired
     * before the build */
    {
        turn_t t[3];
        int k;
        for (k = 0; k < 3; k++) { memset(&t[k], 0, sizeof t[k]); t[k].code = 201; t[k].cert = C_EC; }
        server_start(3, t);
        url_set();
        diagsvc_set_prog("build/v90capup-late");
        offer(100, 46);
        res = run_until_says("failed", 46, 15000);
        CHECK(res && strstr(res, "it expired before this firmware was built") && !strstr(res, "clock is not set yet"));
        CHECK(run_until_idle(1, 46, 15000));
        CHECK(server_done(3000));
        CHECK_EQ_I(server_refused(), 3);
        CHECK_EQ_I(server_requests(), 0);
        server_stop();
        diagsvc_set_prog("build/v90capup");
    }
    /* NTP answers during the wait: the wait ends, the dates are checked */
    {
        static const turn_t t[] = { { 201, NULL, NULL, 0, 0, 0, C_EC } };
        diagsvc_set_clock_wait(3000);               /* a fresh start: no wait remembered */
        fake_now = 1000000;
        server_start(1, t);
        url_set();
        offer(100, 47);
        run_ms(1, 47, 1000);
        CHECK(diagsvc_pending());
        CHECK_EQ_I(server_requests(), 0);
        fake_now = 1796200000;                      /* NTP set it */
        CHECK(run_until_idle(1, 47, 20000));
        server_stop();
        CHECK(request_ok(0, cap_big, 100, "X-Capture-Token", "tok", "2-47"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && !strstr(res, "not checked"));
        printf("  NTP during the wait: %s\n", res ? res : "-");
    }
    /* with the clock set, an expired certificate is refused as ever, the
     * one that lapsed after the build too: that one goes only with -D */
    {
        static const int cert[2] = { C_EXPIRED, C_LAPSED };
        size_t i;
        k0 = ntp_kicks();
        for (i = 0; i < 2; i++) {
            turn_t t[3];
            int k;
            uint32_t seq = (uint32_t)(48 + i);
            for (k = 0; k < 3; k++) { memset(&t[k], 0, sizeof t[k]); t[k].code = 201; t[k].cert = cert[i]; }
            server_start(3, t);
            url_set();
            offer(100, seq);
            res = run_until_says("failed", seq, 15000);
            CHECK(res && strstr(res, "it has expired") && !strstr(res, "not checked"));
            printf("  clock set, %s: %s\n", cert_file[cert[i]][0], res ? res : "-");
            CHECK(run_until_idle(1, seq, 15000));
            CHECK(server_done(3000));
            CHECK_EQ_I(server_requests(), 0);
            server_stop();
        }
        nap_ms(1200);
        CHECK_EQ_I(ntp_kicks(), k0);                /* the clock set: NTP not asked */
    }
    diagsvc_set_clock_wait(0);
    diagsvc_set_ntp(NULL, 0);
}

/* ---- the pieces ------------------------------------------------------------- */

static void test_fields(void)
{
    char f[DIAGSVC_FIELD_MAX + 1], s[200];
    size_t i;
    CHECK_EQ_I(diagsvc_field(f, "00:0b:82:12:34:56"), 17);
    CHECK(!strcmp(f, "00:0b:82:12:34:56"));
    CHECK_EQ_I(diagsvc_field(f, "a\r\nb\tc\x7f" "d\xc3\xa9"), 10);
    CHECK(!strcmp(f, "a??b?c?d??"));
    CHECK_EQ_I(diagsvc_field(f, NULL), 0);
    memset(s, 'x', sizeof s - 1); s[sizeof s - 1] = '\0';
    CHECK_EQ_I(diagsvc_field(f, s), DIAGSVC_FIELD_MAX);
    for (i = 0; i < 256; i++) {
        char one[2] = { (char)i, 0 };
        if (i == 0) continue;
        diagsvc_field(f, one);
        CHECK(f[0] >= 0x20 && f[0] <= 0x7e && strlen(f) == 1);
    }
}

static void test_replies(void)
{
    diagsvc_reply_t r;
    static const char a[] = "HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nContent-Length: 44\r\n\r\n"
                            "{\"ok\":true,\"stored\":\"2026-12-02/abc_1.cap\"}";
    static const char b[] = "HTTP/1.1 429 Too Many Requests\r\nretry-after:  120 \r\n\r\n";
    static const char c[] = "HTTP/1.1 503 Busy\r\nRetry-After: Wed, 21 Oct 2026 07:28:00 GMT\r\n\r\n";
    static const char d[] = "HTTP/1.1 201 Created\r\nTransfer-Encoding: Chunked\r\n\r\n8\r\n{\"stored\r\n8;ext=1\r\n\":\"q.cap\r\n2\r\n\"}\r\n0\r\n\r\n";
    static const char e[] = "HTTP/1.0 200\r\n\r\n{\"stored\":\"<script>\\\"x\"}";
    static const char f[] = "HTTP/1.1 201 Created\r\nContent-Le";       /* cut short in the head */
    char g[300];
    CHECK_EQ_I(diagsvc_parse_reply(a, strlen(a), &r), 0);
    CHECK_EQ_I(r.status, 201); CHECK_EQ_I(r.retry_after, -1); CHECK(!strcmp(r.stored, "2026-12-02/abc_1.cap"));
    CHECK_EQ_I(diagsvc_parse_reply(b, strlen(b), &r), 0);
    CHECK_EQ_I(r.status, 429); CHECK_EQ_I(r.retry_after, 120); CHECK(r.stored[0] == 0);
    CHECK_EQ_I(diagsvc_parse_reply(c, strlen(c), &r), 0);
    CHECK_EQ_I(r.status, 503); CHECK_EQ_I(r.retry_after, -1);
    CHECK_EQ_I(diagsvc_parse_reply(d, strlen(d), &r), 0);
    CHECK_EQ_I(r.status, 201); CHECK(!strcmp(r.stored, "q.cap"));
    CHECK_EQ_I(diagsvc_parse_reply(e, strlen(e), &r), 0);
    CHECK_EQ_I(r.status, 200); CHECK(!strcmp(r.stored, "_script__x"));
    CHECK_EQ_I(diagsvc_parse_reply(f, strlen(f), &r), 0);
    CHECK_EQ_I(r.status, 201);
    snprintf(g, sizeof g, "HTTP/1.1 201 C\r\n\r\n{\"stored\":\"%0200d\"}", 7);
    CHECK_EQ_I(diagsvc_parse_reply(g, strlen(g), &r), 0);
    CHECK_EQ_I((long)strlen(r.stored), DIAGSVC_NAME_MAX);
    CHECK_EQ_I(diagsvc_parse_reply("", 0, &r), -1);
    CHECK_EQ_I(diagsvc_parse_reply("HTTP/1.1 2010 x\r\n\r\n", 19, &r), -1);
    CHECK_EQ_I(diagsvc_parse_reply("SSH-2.0-OpenSSH\r\n", 17, &r), -1);
    CHECK_EQ_I(diagsvc_parse_reply("HTTP/1.1 999 x\r\n\r\n", 18, &r), -1);
}

/* the roots compiled into the box's client: ISRG Root X1 and X2, as their
 * SHA-256 fingerprints say (crt.sh, the Let's Encrypt site, the trust
 * stores) */
static void test_roots(void)
{
    static const char *const want[2] = {
        "96bcec06264976f37460779acf28c5a7cfe8a3c0aae11a8ffcee05c0bddf08c6",     /* ISRG Root X1 */
        "69729b8e15a86efc177a57afb7171dfc64add28c2fca8cf1507e34453ccb1470",     /* ISRG Root X2 */
    };
    size_t i, k;
    CHECK_EQ_I(sizeof capup_roots / sizeof capup_roots[0], 2);
    for (i = 0; i < 2 && i < sizeof capup_roots / sizeof capup_roots[0]; i++) {
        unsigned char h[32];
        char hex[65];
        mbedtls_x509_crt c;
        CHECK_EQ_I(mbedtls_sha256_ret(capup_roots[i].der, capup_roots[i].len, h, 0), 0);
        for (k = 0; k < 32; k++) snprintf(hex + 2 * k, 3, "%02x", h[k]);
        CHECK(!strcmp(hex, want[i]));
        mbedtls_x509_crt_init(&c);
        CHECK_EQ_I(mbedtls_x509_crt_parse_der(&c, capup_roots[i].der, capup_roots[i].len), 0);
        CHECK(c.ca_istrue);
        mbedtls_x509_crt_free(&c);
    }
}

int main(void)
{
    static const uint32_t waits[DIAGSVC_TRIES] = { 20, 60, 120 };
    size_t i;

    signal(SIGPIPE, SIG_IGN);
    (void)prctl(PR_SET_CHILD_SUBREAPER, 1);     /* a client a stopped try left would be ours (stray_children) */
    mkdir("build", 0755);
    test_fields();
    test_replies();
    test_roots();

    CHECK(diagsvc_result() == NULL && !diagsvc_pending());
    for (i = 0; i < sizeof cap_big; i++) cap_big[i] = (uint8_t)(i * 7 + (i >> 8));     /* zeros and every octet */
    memcpy(cap_big, "V90DLIN1", 8);
    diagsvc_set_prog("build/v90capup");
    diagsvc_set_waits(waits);
    diagsvc_set_ntp(NTP_TEST_CMD, 0);           /* never the real ntpd */
    unlink(NTP_KICKS);
    diagsvc_set_clock(fake_clock);
    diagsvc_set_box(SERIAL, FW);
    now = 100000;
    test_answers();
    test_certs();
    test_waits();
    test_no_clock();
    diagsvc_stop();
    T_REPORT("diagsvc");
}
