/* Tests for the start-up recording's upload (srv/diagsvc.c) against a test
 * server on 127.0.0.1: what the request carries (the token header, the
 * recording whole in base64, the diagnostics), tries and their waits, the
 * drop after the last, a send stopped by a line in use and tried again, a
 * newer recording in its place, no address, and a body too large.
 *
 * The sender runs the image's busybox wget. Here: the host's busybox, when
 * there is one (the real wget, as on the box), and in any case this
 * program itself standing in for it (V90D_TEST_WGET set: a minimal wget
 * that takes the same arguments), so the suite runs where busybox is not
 * installed. No network beyond the loopback, no flash. */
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
#include <sys/wait.h>
#include "test.h"
#include "diagsvc.h"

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

/* ---- the stand-in wget ----------------------------------------------------- */

/* -q -T s -O /dev/null -U agent --header h ... --post-file - URL: POSTs its
 * standard input to the http URL as busybox wget does (Content-Length, the
 * headers given); 0 for 200 or 204, 1 with busybox's message otherwise */
static int fake_wget(int argc, char **argv)
{
    static char body[3u * 1024u * 1024u], hdrs[1024], resp[512];
    const char *url = NULL, *agent = "Wget";
    size_t n = 0, hl = 0;
    ssize_t r;
    int i, fd, code = 0;
    char host[64], path[256];
    unsigned port = 80;
    struct sockaddr_in sa;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--header") && i + 1 < argc) hl += (size_t)snprintf(hdrs + hl, sizeof hdrs - hl, "%s\r\n", argv[++i]);
        else if (!strcmp(argv[i], "-U") && i + 1 < argc) agent = argv[++i];
        else if ((!strcmp(argv[i], "-T") || !strcmp(argv[i], "-O") || !strcmp(argv[i], "--post-file")) && i + 1 < argc) i++;
        else if (argv[i][0] != '-') url = argv[i];
    }
    if (!url || sscanf(url, "http://%63[^:/]:%u%255s", host, &port, path) != 3) {
        fprintf(stderr, "wget: bad address '%s'\n", url ? url : "");
        return 1;
    }
    while ((r = read(0, body + n, sizeof body - n)) > 0) n += (size_t)r;
    /* busybox sends the body as a C string: up to its first zero octet */
    n = strnlen(body, n);
    fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port); sa.sin_addr.s_addr = inet_addr(host);
    if (fd < 0 || connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        fprintf(stderr, "wget: can't connect to remote host (%s): Connection refused\n", host);
        return 1;
    }
    dprintf(fd, "POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nConnection: close\r\n%sContent-Length: %u\r\n\r\n",
            path, host, agent, hdrs, (unsigned)n);
    for (i = 0; (size_t)i < n; ) { r = write(fd, body + i, n - (size_t)i); if (r <= 0) return 1; i += (int)r; }
    n = 0;
    while (n < sizeof resp - 1 && (r = read(fd, resp + n, sizeof resp - 1 - n)) > 0) n += (size_t)r;
    resp[n] = '\0';
    close(fd);
    if (sscanf(resp, "HTTP/1.%*d %d", &code) != 1) { fprintf(stderr, "wget: no response from server\n"); return 1; }
    if (code == 200 || code == 204) return 0;
    {
        char *e = strstr(resp, "\r\n");
        if (e) *e = '\0';
        fprintf(stderr, "wget: server returned error: %s\n", resp);
    }
    return 1;
}

/* ---- the test server ------------------------------------------------------- */

#define REQ_MAX (2u * 1024u * 1024u)
static int srv_fd = -1;
static unsigned srv_port;
static pid_t srv_pid;

/* answers each of n connections with code[i] after delay_ms[i] (negative:
 * reads the request only that long after the connection), keeping
 * each request in build/diagsvc_req<i> */
static void server_start(int n, const int *code, const int *delay_ms)
{
    struct sockaddr_in sa;
    socklen_t sl = sizeof sa;
    int one = 1;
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
    {
        int i;
        char f[64];
        for (i = 0; i < 8; i++) { snprintf(f, sizeof f, "build/diagsvc_req%d", i); unlink(f); }
    }
    srv_pid = fork();
    if (srv_pid == 0) {
        static char req[REQ_MAX];
        int i;
        for (i = 0; i < n; i++) {
            int c = accept(srv_fd, NULL, NULL), out;
            size_t got = 0, want = 0;
            ssize_t r;
            char f[64], *e;
            if (c < 0) _exit(1);
            if (delay_ms[i] < 0) nap_ms(-delay_ms[i]);      /* not read yet: the sender blocks */
            /* the headers, then Content-Length octets */
            while (got < REQ_MAX - 1 && (r = read(c, req + got, REQ_MAX - 1 - got)) > 0) {
                got += (size_t)r; req[got] = '\0';
                if (!want && (e = strstr(req, "\r\n\r\n")) != NULL) {
                    char *cl = strcasestr(req, "\r\nContent-Length:");
                    want = (size_t)(e + 4 - req) + (cl && cl < e ? strtoul(cl + 17, NULL, 10) : 0);
                }
                if (want && got >= want) break;
            }
            snprintf(f, sizeof f, "build/diagsvc_req%d", i);
            out = open(f, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (out >= 0) { if (write(out, req, got) < 0) _exit(1); close(out); }
            if (delay_ms[i] > 0) nap_ms(delay_ms[i]);
            dprintf(c, "HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n", code[i],
                    code[i] == 200 ? "OK" : code[i] == 204 ? "No Content" : "Internal Server Error");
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

/* how many requests the server took (the files it kept) */
static int server_requests(void)
{
    int i;
    char f[64];
    for (i = 0; i < 8; i++) { snprintf(f, sizeof f, "build/diagsvc_req%d", i); if (access(f, F_OK) != 0) break; }
    return i;
}

static char req[REQ_MAX + 1];
static size_t read_req(int i)
{
    char f[64];
    int fd;
    ssize_t r;
    size_t n = 0;
    snprintf(f, sizeof f, "build/diagsvc_req%d", i);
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

static int b64v(char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    return ch == '+' ? 62 : ch == '/' ? 63 : -1;
}
/* the base64 text at p up to the closing quote, decoded into out; its length, -1 bad */
static long unb64(const char *p, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (p[0] && p[0] != '"') {
        int a = b64v(p[0]), b = b64v(p[1]), c = p[2] == '=' ? 0 : b64v(p[2]), d = p[3] == '=' ? 0 : b64v(p[3]);
        if (a < 0 || b < 0 || c < 0 || d < 0 || n + 3 > cap) return -1;
        out[n++] = (uint8_t)(a << 2 | b >> 4);
        if (p[2] != '=') out[n++] = (uint8_t)(b << 4 | c >> 2);
        if (p[3] != '=') out[n++] = (uint8_t)(c << 6 | d);
        p += 4;
    }
    return *p == '"' ? (long)n : -1;
}

static uint8_t cap_big[960008], back[960008 + 3];
static const char diag[] = "{\"kind\":\"v90d start-up recording\",\"version\":1,\"x\":\"\\u00e9\"}";

/* the request i the server kept: a POST of the diagnostics and of cap
 * (n octets) whole, with token (NULL: no token header) */
static int request_ok(int i, const uint8_t *cap, size_t n, const char *token)
{
    char want[160], *body;
    long got;
    int ok = 1;
    read_req(i);
    if (strncmp(req, "POST /v90d/up?box=7 HTTP/1.1\r\n", 30)) { printf("    request line: %.40s\n", req); ok = 0; }
    if (!strstr(req, "\r\nContent-Type: application/json\r\n")) { printf("    no JSON content type\n"); ok = 0; }
    if (token) {
        snprintf(want, sizeof want, "\r\n%s: %s\r\n", DIAGSVC_TOKEN_HEADER, token);
        if (!strstr(req, want)) { printf("    no token header\n"); ok = 0; }
    } else if (strstr(req, DIAGSVC_TOKEN_HEADER)) { printf("    a token header without a token\n"); ok = 0; }
    body = strstr(req, "\r\n\r\n");
    if (!body) return 0;
    body += 4;
    snprintf(want, sizeof want, "{\"diag\":%s,\"cap_octets\":%lu,\"cap_base64\":\"", diag, (unsigned long)n);
    if (strncmp(body, want, strlen(want))) { printf("    body begins %.80s\n", body); return 0; }
    got = unb64(body + strlen(want), back, sizeof back);
    if (got != (long)n || memcmp(back, cap, n)) { printf("    the recording came back as %ld octets, not %lu\n", got, (unsigned long)n); ok = 0; }
    if (got >= 0) {
        const char *end = body + strlen(want) + (size_t)(n + 2) / 3 * 4;
        if (strcmp(end, "\"}")) { printf("    body ends %.20s\n", end); ok = 0; }
    }
    return ok;
}

static void scenarios(const char *prog, const char *label)
{
    static const uint32_t waits[DIAGSVC_TRIES] = { 20, 60, 120 };
    char url[80];
    const char *res;
    size_t i;

    printf("  with %s:\n", label);
    for (i = 0; i < sizeof cap_big; i++) cap_big[i] = (uint8_t)(i * 7 + (i >> 8));     /* zeros and every octet */
    memcpy(cap_big, "V90DLIN1", 8);
    diagsvc_set_prog(prog);
    diagsvc_set_waits(waits);

    /* the first try takes it: a whole 40 s recording, with the token */
    {
        static const int code[] = { 200 }, delay[] = { 0 };
        server_start(1, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok-9f8e7d6c");
        diagsvc_offer(cap_big, sizeof cap_big, diag, strlen(diag), 1, now);
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "waits to be sent"));
        run_ms(1, 1, 10);
        CHECK_EQ_I(server_requests(), 0);       /* not before the first wait */
        CHECK(run_until_idle(1, 1, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 1);
        CHECK(request_ok(0, cap_big, sizeof cap_big, "tok-9f8e7d6c"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
        printf("    a whole recording (%lu octets): %s\n", (unsigned long)sizeof cap_big, res ? res : "-");
    }
    /* two failures, then taken: three tries, the waits between them */
    {
        static const int code[] = { 500, 503, 204 }, delay[] = { 0, 0, 0 };
        uint32_t t0;
        server_start(3, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "");
        diagsvc_offer(cap_big, 1000, diag, strlen(diag), 2, now);
        t0 = now;
        CHECK(run_until_idle(1, 2, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 3);
        CHECK(request_ok(2, cap_big, 1000, NULL));
        CHECK(now - t0 >= 20 + 60 + 120);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 3 of 3"));
        printf("    500, 503, 204: %s\n", res ? res : "-");
    }
    /* three failures: dropped, the reason kept */
    {
        static const int code[] = { 500, 500, 500 }, delay[] = { 0, 0, 0 };
        server_start(3, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok");
        diagsvc_offer(cap_big, 333, diag, strlen(diag), 3, now);
        { long t; for (t = 0; t < 5000 && !((res = diagsvc_result()) && strstr(res, "failed")); t += 5) run_ms(1, 3, 5); }
        res = diagsvc_result();
        CHECK(res && strstr(res, "try 1 of 3 failed") && strstr(res, "500"));
        printf("    after a 500: %s\n", res ? res : "-");
        CHECK(run_until_idle(1, 3, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 3);
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "after 3 tries") && strstr(res, "500"));
        printf("    500 three times: %s\n", res ? res : "-");
    }
    /* nobody listening: each try fails, then dropped */
    {
        diagsvc_config("http://127.0.0.1:1/v90d/up?box=7", "tok");
        diagsvc_offer(cap_big, 10, diag, strlen(diag), 4, now);
        CHECK(run_until_idle(1, 4, 15000));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7));
        printf("    no server: %s\n", res ? res : "-");
    }
    /* never while a line is in use: not begun, and a send under way stopped
     * (not counted) and begun again once the lines are free */
    {
        static const int code[] = { 200, 200 }, delay[] = { 1500, 0 };
        server_start(2, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok");
        diagsvc_offer(cap_big, 5000, diag, strlen(diag), 5, now);
        run_ms(0, 5, 300);
        CHECK_EQ_I(server_requests(), 0);
        CHECK(diagsvc_pending());
        run_ms(1, 5, 400);                          /* begun: the server holds its answer */
        CHECK_EQ_I(server_requests(), 1);
        run_ms(0, 5, 20);                           /* a call: stopped */
        res = diagsvc_result();
        CHECK(res && strstr(res, "waits to be sent"));
        CHECK(diagsvc_pending());
        CHECK(run_until_idle(1, 5, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 2);
        CHECK(request_ok(1, cap_big, 5000, "tok"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
        printf("    stopped by a call, then: %s\n", res ? res : "-");
    }
    /* stopped in the middle of the body (the server not reading yet): the
     * whole try is stopped, wget too, so nothing goes on being sent while
     * the line is in use; the next try sends it whole */
    {
        static const int code[] = { 200, 200 }, delay[] = { -1500, 0 };
        server_start(2, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok");
        diagsvc_offer(cap_big, sizeof cap_big, diag, strlen(diag), 10, now);
        run_ms(1, 10, 500);                         /* begun: wget blocked in its send */
        run_ms(0, 10, 2000);                        /* a call: stopped; the server reads what came */
        CHECK_EQ_I(server_requests(), 1);
        CHECK(!request_complete(0));
        CHECK(run_until_idle(1, 10, 15000));
        server_stop();
        CHECK_EQ_I(server_requests(), 2);
        CHECK(request_complete(1));
        CHECK(request_ok(1, cap_big, sizeof cap_big, "tok"));
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "sent", 4) && strstr(res, "try 1 of 3"));
        printf("    stopped in mid-body (%lu of the request's octets had come), then: %s\n",
               (unsigned long)read_req(0), res ? res : "-");
    }
    /* a newer recording in its place: this one is dropped unsent */
    {
        static const int code[] = { 200 }, delay[] = { 0 };
        server_start(1, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok");
        diagsvc_offer(cap_big, 100, diag, strlen(diag), 6, now);
        run_ms(1, 7, 200);
        CHECK(!diagsvc_pending());
        server_stop();
        CHECK_EQ_I(server_requests(), 0);
    }
    /* no address: it waits, and says so; given one, it goes */
    {
        static const int code[] = { 200 }, delay[] = { 0 };
        diagsvc_config("", "tok");
        diagsvc_offer(cap_big, 100, diag, strlen(diag), 8, now);
        run_ms(1, 8, 200);
        CHECK(diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && strstr(res, "no upload address is set"));
        server_start(1, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok");
        CHECK(run_until_idle(1, 8, 15000));
        server_stop();
        CHECK(request_ok(0, cap_big, 100, "tok"));
    }
    /* the switch turned off: dropped, a send under way stopped */
    {
        static const int code[] = { 200 }, delay[] = { 3000 };
        server_start(1, code, delay);
        snprintf(url, sizeof url, "http://127.0.0.1:%u/v90d/up?box=7", srv_port);
        diagsvc_config(url, "tok");
        diagsvc_offer(cap_big, 100, diag, strlen(diag), 9, now);
        run_ms(1, 9, 300);
        CHECK_EQ_I(server_requests(), 1);
        diagsvc_drop();
        CHECK(!diagsvc_pending());
        server_stop();
    }
    diagsvc_stop();
}

int main(int argc, char **argv)
{
    static char self[512], bb[600];
    const char *res;
    ssize_t n;

    if (getenv("V90D_TEST_WGET")) return fake_wget(argc, argv);
    signal(SIGPIPE, SIG_IGN);
    mkdir("build", 0755);

    /* nothing before an offer; a body over the limit is dropped unsent */
    CHECK(diagsvc_result() == NULL && !diagsvc_pending());
    {
        static uint8_t huge[DIAGSVC_BODY_MAX];
        static const uint32_t quick[DIAGSVC_TRIES] = { 20, 20, 20 };
        diagsvc_set_waits(quick);
        diagsvc_config("http://127.0.0.1:1/", "");
        diagsvc_offer(huge, sizeof huge, "{}", 2, 1, 0);
        run_ms(1, 1, 100);
        CHECK(!diagsvc_pending());
        res = diagsvc_result();
        CHECK(res && !strncmp(res, "dropped", 7) && strstr(res, "more than"));
    }

    /* this program as the wget */
    n = readlink("/proc/self/exe", self, sizeof self - 1);
    CHECK(n > 0);
    self[n > 0 ? n : 0] = '\0';
    setenv("V90D_TEST_WGET", "1", 1);
    scenarios(self, "the stand-in wget");
    unsetenv("V90D_TEST_WGET");

    /* the real busybox wget, as on the box, when the host has busybox */
    if (system("busybox wget --help >/dev/null 2>&1") == 0) {
        FILE *f = fopen("build/diagsvc_busybox_wget", "w");
        CHECK(f != NULL);
        if (f) {
            fputs("#!/bin/sh\nexec busybox wget \"$@\"\n", f);
            fclose(f);
            chmod("build/diagsvc_busybox_wget", 0755);
            snprintf(bb, sizeof bb, "%s/build/diagsvc_busybox_wget", getcwd(self, sizeof self) ? self : ".");
            scenarios(bb, "busybox wget");
        }
    } else {
        printf("  (no busybox on this host: the real wget's run is skipped)\n");
    }
    T_REPORT("diagsvc");
}
