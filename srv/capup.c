/* v90capup: see capup.h. The TLS is mbed TLS 2.28 (capup_config.h), the
 * same release the image's OpenVPN is built from. Ours. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "capup.h"
#ifdef V90CAPUP_TEST_ROOTS
#include "capup_testroots.h"            /* the host tests' own roots (test/tls) */
#define capup_roots capup_testroots
#else
#include "capup_roots.h"                /* ISRG Root X1 and X2 (roots/) */
#endif

static int io_errno;                    /* the socket's errno behind the last failure, 0 none */
static int no_dates;                    /* -D: the certificates' dates by the build time (no clock) */

/* the one line the daemon shows, on standard error */
static void say(const char *fmt, ...)
{
    char line[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", line);
}

/* a host name as the URL may carry it (cfg_diag_url_ok): letters, digits,
 * dots and hyphens */
static int host_ok(const char *h)
{
    size_t n = strlen(h), i;
    if (n == 0 || n > 253 || h[0] == '.' || h[0] == '-' || h[n - 1] == '.' || h[n - 1] == '-') return 0;
    for (i = 0; i < n; i++)
        if (!((h[i] >= 'a' && h[i] <= 'z') || (h[i] >= 'A' && h[i] <= 'Z') || (h[i] >= '0' && h[i] <= '9')
              || h[i] == '.' || h[i] == '-')) return 0;
    return 1;
}

static int port_ok(const char *p)
{
    long v = 0;
    size_t i;
    if (!p[0] || strlen(p) > 5) return 0;
    for (i = 0; p[i]; i++) {
        if (p[i] < '0' || p[i] > '9') return 0;
        v = v * 10 + (p[i] - '0');
    }
    return v >= 1 && v <= 65535;
}

/* connected to one of host's addresses, -1 (said why) when none took */
static int dial(const char *host, const char *port)
{
    struct addrinfo hints, *res = NULL, *a;
    int r, fd = -1, last = 0;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    r = getaddrinfo(host, port, &hints, &res);
    if (r != 0) {
        say("%s: the name was not found (%s)", host, r == EAI_SYSTEM ? strerror(errno) : gai_strerror(r));
        return -1;
    }
    for (a = res; a; a = a->ai_next) {
        struct pollfd p;
        int err = 0;
        socklen_t el = sizeof err;
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (fd < 0) { last = errno; continue; }
        (void)fcntl(fd, F_SETFL, O_NONBLOCK);
        if (connect(fd, a->ai_addr, a->ai_addrlen) < 0 && errno != EINPROGRESS) { last = errno; close(fd); fd = -1; continue; }
        p.fd = fd; p.events = POLLOUT; p.revents = 0;
        do r = poll(&p, 1, CAPUP_CONNECT_S * 1000); while (r < 0 && errno == EINTR);
        if (r == 0) { last = ETIMEDOUT; close(fd); fd = -1; continue; }
        if (r < 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err) {
            last = r < 0 ? errno : err ? err : EIO;
            close(fd); fd = -1;
            continue;
        }
        break;
    }
    freeaddrinfo(res);
    if (fd < 0) { say("%s: could not connect (%s)", host, strerror(last ? last : EHOSTUNREACH)); return -1; }
    /* from here blocking, each wait bounded */
    {
        struct timeval tv = { CAPUP_IO_S, 0 };
        (void)fcntl(fd, F_SETFL, 0);
        (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    }
    return fd;
}

/* the TLS layer's socket: a wait past CAPUP_IO_S is a timeout */
static int bio_send(void *ctx, const unsigned char *b, size_t n)
{
    ssize_t w;
    do w = send(*(int *)ctx, b, n, MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
    if (w >= 0) return (int)w;
    io_errno = errno;
    return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

static int bio_recv(void *ctx, unsigned char *b, size_t n)
{
    ssize_t r;
    do r = recv(*(int *)ctx, b, n, 0); while (r < 0 && errno == EINTR);
    if (r >= 0) return (int)r;
    io_errno = errno;
    return errno == EAGAIN || errno == EWOULDBLOCK ? MBEDTLS_ERR_SSL_TIMEOUT : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}

/* why a failed call failed, in words */
static const char *tls_why(int r, char *buf, size_t cap)
{
    if (r == MBEDTLS_ERR_SSL_TIMEOUT) return "the server stopped answering";
    if (io_errno) return strerror(io_errno);
    if (r == MBEDTLS_ERR_SSL_CONN_EOF || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return "the server closed the connection";
    if (r == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE) return "the server refused the TLS connection";
    if (r == MBEDTLS_ERR_SSL_NO_USABLE_CIPHERSUITE || r == MBEDTLS_ERR_SSL_BAD_HS_PROTOCOL_VERSION)
        return "the server offers no cipher or TLS version we speak";
    snprintf(buf, cap, "TLS error -0x%04x", (unsigned)-r);
    return buf;
}

/* the certificate's faults, the first that applies */
static const char *cert_why(uint32_t f)
{
    if (f & MBEDTLS_X509_BADCERT_EXPIRED) return no_dates ? "it expired before this firmware was built" : "it has expired";
    if (f & MBEDTLS_X509_BADCERT_FUTURE) return "it is not valid yet (or the clock is wrong)";
    if (f & MBEDTLS_X509_BADCERT_CN_MISMATCH) return "it is for another name";
    if (f & MBEDTLS_X509_BADCERT_NOT_TRUSTED) return "it does not come from ISRG Root X1 or X2";
    if (f & (MBEDTLS_X509_BADCERT_KEY_USAGE | MBEDTLS_X509_BADCERT_EXT_KEY_USAGE)) return "it is not for a TLS server";
    if (f & (MBEDTLS_X509_BADCERT_BAD_MD | MBEDTLS_X509_BADCERT_BAD_PK | MBEDTLS_X509_BADCERT_BAD_KEY))
        return "it is signed in a way we do not accept";
    return "it was not accepted";
}

/* t (a certificate's date, UTC) earlier than the build time */
static int before_build(const mbedtls_x509_time *t)
{
    time_t f = (time_t)CAPUP_CLOCK_FLOOR;
    struct tm b;
    int x[6], y[6], i;
    if (!gmtime_r(&f, &b)) return 1;
    x[0] = t->year; x[1] = t->mon; x[2] = t->day; x[3] = t->hour; x[4] = t->min; x[5] = t->sec;
    y[0] = b.tm_year + 1900; y[1] = b.tm_mon + 1; y[2] = b.tm_mday; y[3] = b.tm_hour; y[4] = b.tm_min; y[5] = b.tm_sec;
    for (i = 0; i < 6; i++) if (x[i] != y[i]) return x[i] < y[i];
    return 0;
}

/* -D: with no clock the build time stands for the time of day. For each
 * certificate of the chain the clock's two date faults are taken off; one
 * that expired before the build is refused as expired; one not valid yet
 * by the clock is taken (issued after the build is normal). Every other
 * fault (not from X1 or X2, another name, the key or the signature) stays
 * and fails it. */
static int dates_by_build(void *ctx, mbedtls_x509_crt *crt, int depth, uint32_t *flags)
{
    (void)ctx; (void)depth;
    *flags &= ~(uint32_t)(MBEDTLS_X509_BADCERT_EXPIRED | MBEDTLS_X509_BADCERT_FUTURE);
    if (before_build(&crt->valid_to)) *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
    return 0;
}

/* all of n octets through TLS; 0, or the failing return */
static int tls_put(mbedtls_ssl_context *ssl, const unsigned char *b, size_t n)
{
    while (n) {
        int w = mbedtls_ssl_write(ssl, b, n);
        if (w == MBEDTLS_ERR_SSL_WANT_READ || w == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (w <= 0) return w ? w : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        b += w; n -= (size_t)w;
    }
    return 0;
}

static int put_out(const unsigned char *b, size_t n)
{
    while (n) {
        ssize_t w = write(1, b, n);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        b += w; n -= (size_t)w;
    }
    return 0;
}

/* standard input to the server until it ends, or until the server says
 * something first (a refusal before the whole request: it is read, not
 * sent into); then the answer to standard output. The exit status. */
static int relay(mbedtls_ssl_context *ssl, int fd, const char *host)
{
    static unsigned char buf[4096];
    unsigned long long sent = 0;
    size_t got = 0;
    int r, send_err = 0;
    char why[40];

    for (;;) {
        struct pollfd p;
        ssize_t n;
        p.fd = fd; p.events = POLLIN; p.revents = 0;
        if (mbedtls_ssl_get_bytes_avail(ssl) || (poll(&p, 1, 0) > 0 && p.revents)) break;   /* it answers already */
        do n = read(0, buf, sizeof buf); while (n < 0 && errno == EINTR);
        if (n < 0) { say("reading the request: %s", strerror(errno)); return CAPUP_NET; }
        if (n == 0) break;
        r = tls_put(ssl, buf, (size_t)n);
        if (r) { send_err = r; break; }             /* the server may still have answered */
        sent += (unsigned long long)n;
    }
    if (sent == 0 && !send_err) {
        /* nothing to send: only the connection and its certificate checked */
        (void)mbedtls_ssl_close_notify(ssl);
        say("%s: connected with TLS 1.2 (%s), its certificate good%s; nothing sent", host,
            mbedtls_ssl_get_ciphersuite(ssl), no_dates ? " (its dates by the build time: no clock)" : "");
        return CAPUP_OK;
    }
    for (;;) {
        r = mbedtls_ssl_read(ssl, buf, sizeof buf);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r <= 0) break;
        if (got < CAPUP_REPLY_MAX) {
            size_t k = (size_t)r < CAPUP_REPLY_MAX - got ? (size_t)r : CAPUP_REPLY_MAX - got;
            if (put_out(buf, k)) { say("passing the answer on: %s", strerror(errno)); return CAPUP_NET; }
        }
        got += (size_t)r;
    }
    if (got) return CAPUP_OK;                       /* whatever ended it, the answer came */
    if (send_err) { say("sending to %s after %llu octets: %s", host, sent, tls_why(send_err, why, sizeof why)); return CAPUP_NET; }
    if (r == 0 || r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == MBEDTLS_ERR_SSL_CONN_EOF) {
        say("%s closed the connection without an answer", host);
        return CAPUP_NET;
    }
    say("waiting for %s's answer: %s", host, tls_why(r, why, sizeof why));
    return CAPUP_NET;
}

int capup_main(int argc, char **argv)
{
    static mbedtls_entropy_context ent;
    static mbedtls_ctr_drbg_context drbg;
    static mbedtls_ssl_config conf;
    static mbedtls_ssl_context ssl;
    static mbedtls_x509_crt roots;
    static const char pers[] = "v90capup";
    char why[40];
    const char *host, *port;
    int fd, r, rc;
    size_t i;

    (void)signal(SIGPIPE, SIG_IGN);
    no_dates = 0;
    if (argc == 4 && strcmp(argv[1], "-D") == 0) { no_dates = 1; argv++; argc--; }
    if (argc != 3 || !host_ok(argv[1]) || !port_ok(argv[2])) {
        say("usage: v90capup [-D] HOST PORT (the HTTP request on standard input)");
        return CAPUP_USAGE;
    }
    host = argv[1]; port = argv[2];
    if (!no_dates && time(NULL) < CAPUP_CLOCK_FLOOR) {
        say("the clock is not set yet (NTP): the server's certificate cannot be checked");
        return CAPUP_CLOCK;
    }

    mbedtls_x509_crt_init(&roots);
    for (i = 0; i < sizeof capup_roots / sizeof capup_roots[0]; i++)
        if (mbedtls_x509_crt_parse_der(&roots, capup_roots[i].der, capup_roots[i].len) != 0) {
            say("a compiled-in root certificate does not parse");
            return CAPUP_TLS;
        }
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char *)pers, sizeof pers - 1) != 0) {
        say("no random numbers for TLS");
        return CAPUP_TLS;
    }

    fd = dial(host, port);
    if (fd < 0) return CAPUP_NET;

    mbedtls_ssl_config_init(&conf);
    mbedtls_ssl_init(&ssl);
    if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0) {
        say("TLS could not be set up");
        close(fd);
        return CAPUP_TLS;
    }
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    if (no_dates) mbedtls_ssl_conf_verify(&conf, dates_by_build, NULL);
    mbedtls_ssl_conf_ca_chain(&conf, &roots, NULL);
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_conf_min_version(&conf, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);
    if (mbedtls_ssl_setup(&ssl, &conf) != 0 || mbedtls_ssl_set_hostname(&ssl, host) != 0) {
        say("TLS could not be set up");
        close(fd);
        return CAPUP_TLS;
    }
    mbedtls_ssl_set_bio(&ssl, &fd, bio_send, bio_recv, NULL);

    do r = mbedtls_ssl_handshake(&ssl); while (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE);
    if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
        uint32_t f = mbedtls_ssl_get_verify_result(&ssl);
        say("%s's certificate: %s; nothing sent", host, cert_why(f));
        rc = CAPUP_CERT;
    } else if (r != 0) {
        say("TLS with %s: %s; nothing sent", host, tls_why(r, why, sizeof why));
        rc = io_errno || r == MBEDTLS_ERR_SSL_TIMEOUT ? CAPUP_NET : CAPUP_TLS;
    } else {
        rc = relay(&ssl, fd, host);
    }
    mbedtls_ssl_free(&ssl);
    mbedtls_ssl_config_free(&conf);
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
    mbedtls_x509_crt_free(&roots);
    close(fd);
    return rc;
}

#ifndef CAPUP_IN_DAEMON
/* the client on its own (the host tests): the daemon's file is it on the box */
int main(int argc, char **argv) { return capup_main(argc, argv); }
#endif
