/* See diagsvc.h. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include "daemon.h"
#include "diagsvc.h"
#include "config.h"

static char url[CFG_DIAG_URL_MAX + 1];
static char token[CFG_SECRET_MAX + 1];
static const char *prog;                /* NULL: "wget" */
static uint32_t waits[DIAGSVC_TRIES] = { DIAGSVC_FIRST_MS, DIAGSVC_RETRY_MS, 2 * DIAGSVC_RETRY_MS };

static struct {
    int         have;                   /* a recording waits or is being sent */
    const uint8_t *cap; size_t cap_len;
    const char *json; size_t json_len;
    uint32_t    seq;
    int         tries;                  /* finished and failed */
    uint32_t    next_ms;                /* the next try, not before */
    pid_t       pid;                    /* the try under way, 0 none */
    uint32_t    started_ms;
    int         err_fd;                 /* its standard error, -1 none */
    char        err[120];               /* the last line it wrote there */
    size_t      err_n;
} q = { 0, NULL, 0, NULL, 0, 0, 0, 0, 0, 0, -1, "", 0 };
static char result[200];
static int  have_result;

void diagsvc_set_prog(const char *p) { prog = p; }
void diagsvc_set_waits(const uint32_t *ms)
{
    static const uint32_t def[DIAGSVC_TRIES] = { DIAGSVC_FIRST_MS, DIAGSVC_RETRY_MS, 2 * DIAGSVC_RETRY_MS };
    memcpy(waits, ms ? ms : def, sizeof waits);
}

void diagsvc_config(const char *u, const char *t)
{
    snprintf(url, sizeof url, "%s", u ? u : "");
    snprintf(token, sizeof token, "%s", t ? t : "");
}

const char *diagsvc_result(void) { return have_result ? result : NULL; }
int diagsvc_pending(void) { return q.have; }

static void say(const char *text)
{
    snprintf(result, sizeof result, "%s", text);
    have_result = 1;
}

/* the time of day for the status page, "" without a clock */
static const char *now_text(char t[24])
{
    time_t s = time(NULL);
    struct tm tm;
    t[0] = '\0';
    if (s > 1600000000 && gmtime_r(&s, &tm)) snprintf(t, 24, " at %02d:%02d UTC", tm.tm_hour, tm.tm_min);
    return t;
}

/* what the try wrote on its standard error so far: the last line kept */
static void drain_err(void)
{
    char buf[256];
    ssize_t n;
    if (q.err_fd < 0) return;
    while ((n = read(q.err_fd, buf, sizeof buf)) > 0) {
        ssize_t i;
        for (i = 0; i < n; i++) {
            char ch = buf[i];
            if (ch == '\n' || ch == '\r') { if (q.err_n) { q.err[q.err_n] = '\0'; q.err_n = 0; } continue; }
            if (q.err_n == 0) q.err[0] = '\0';
            if (q.err_n < sizeof q.err - 1) {
                q.err[q.err_n++] = (ch >= 0x20 && ch < 0x7f) ? ch : '?';
                q.err[q.err_n] = '\0';
            }
        }
    }
    /* "note: TLS certificate validation not implemented" is no failure */
    if (!strncmp(q.err, "wget: note: ", 12)) q.err[0] = '\0';
}

/* the try under way ended: its child, and the wget and TLS helper it
 * started (one process group, the child's: a wget left running would go
 * on sending what it read, during a call), stopped and reaped */
static void end_try(void)
{
    if (q.pid > 0) {
        (void)kill(-q.pid, SIGKILL);
        (void)kill(q.pid, SIGKILL);
        (void)waitpid(q.pid, NULL, 0);
    }
    q.pid = 0;
    if (q.err_fd >= 0) { close(q.err_fd); q.err_fd = -1; }
}

void diagsvc_drop(void)
{
    end_try();
    q.have = 0; q.cap = NULL; q.json = NULL; q.tries = 0;
}

void diagsvc_stop(void) { end_try(); }

void diagsvc_offer(const uint8_t *cap, size_t cap_len, const char *json, size_t json_len, uint32_t seq, uint32_t now_ms)
{
    diagsvc_drop();
    q.have = 1; q.cap = cap; q.cap_len = cap_len; q.json = json; q.json_len = json_len; q.seq = seq;
    q.tries = 0; q.next_ms = now_ms + waits[0]; q.err[0] = '\0'; q.err_n = 0;
    say("a recording waits to be sent (the lines must be free)");
}

/* ---- the child ------------------------------------------------------------- */

static int put(int fd, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n) {
        ssize_t w = write(fd, b, n);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        b += w; n -= (size_t)w;
    }
    return 0;
}

static int put_base64(int fd, const uint8_t *p, size_t n)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char out[4096];
    size_t o = 0, i = 0;
    while (i < n) {
        uint32_t v = (uint32_t)p[i] << 16;
        size_t k = n - i >= 3 ? 3 : n - i;
        if (k > 1) v |= (uint32_t)p[i + 1] << 8;
        if (k > 2) v |= p[i + 2];
        out[o++] = t[(v >> 18) & 63]; out[o++] = t[(v >> 12) & 63];
        out[o++] = k > 1 ? t[(v >> 6) & 63] : '=';
        out[o++] = k > 2 ? t[v & 63] : '=';
        i += k;
        if (o + 4 > sizeof out) { if (put(fd, out, o)) return -1; o = 0; }
    }
    return o ? put(fd, out, o) : 0;
}

static size_t body_len(void)
{
    char n[24];
    snprintf(n, sizeof n, "%lu", (unsigned long)q.cap_len);
    return 8 + q.json_len + 14 + strlen(n) + 15 + (q.cap_len + 2) / 3 * 4 + 2;
}

/* in the child: wget with the body on its standard input; the exit status
 * is wget's (126 and up: it could not be run) */
static void child(int err_w)
{
    static const char *const def = "wget";
    char hdr[sizeof DIAGSVC_TOKEN_HEADER + 2 + CFG_SECRET_MAX + 1], n[24];
    const char *argv[20];
    int a = 0, body[2], st;
    pid_t g;

    (void)setpgid(0, 0);                /* a group of its own: end_try stops all of it */
    if (dup2(err_w, 2) < 0) _exit(126);
    child_plain(-1, -1, 1);
    (void)signal(SIGPIPE, SIG_IGN);
    argv[a++] = prog ? prog : def;
    argv[a++] = "-q"; argv[a++] = "-T"; argv[a++] = "30"; argv[a++] = "-O"; argv[a++] = "/dev/null";
    argv[a++] = "-U"; argv[a++] = "v90d";
    argv[a++] = "--header"; argv[a++] = "Content-Type: application/json";
    if (token[0]) {
        snprintf(hdr, sizeof hdr, "%s: %s", DIAGSVC_TOKEN_HEADER, token);
        argv[a++] = "--header"; argv[a++] = hdr;
    }
    argv[a++] = "--post-file"; argv[a++] = "-";
    argv[a++] = url;
    argv[a] = NULL;
    if (pipe(body) < 0) _exit(126);
    g = fork();
    if (g < 0) _exit(126);
    if (g == 0) {
        if (dup2(body[0], 0) < 0) _exit(126);
        close(body[0]); close(body[1]);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(body[0]);
    snprintf(n, sizeof n, "%lu", (unsigned long)q.cap_len);
    /* a write that fails means wget stopped reading: its status says why */
    (void)(put(body[1], "{\"diag\":", 8) || put(body[1], q.json, q.json_len)
           || put(body[1], ",\"cap_octets\":", 14) || put(body[1], n, strlen(n))
           || put(body[1], ",\"cap_base64\":\"", 15) || put_base64(body[1], q.cap, q.cap_len)
           || put(body[1], "\"}", 2));
    close(body[1]);
    while (waitpid(g, &st, 0) < 0) if (errno != EINTR) _exit(126);
    _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 125);
}

static void start_try(uint32_t now_ms)
{
    int e[2];
    if (pipe(e) < 0) { q.next_ms = now_ms + waits[1]; return; }
    (void)fcntl(e[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(e[1], F_SETFD, FD_CLOEXEC);
    (void)fcntl(e[0], F_SETFL, O_NONBLOCK);
    q.err[0] = '\0'; q.err_n = 0;
    q.pid = fork();
    if (q.pid == 0) child(e[1]);
    if (q.pid > 0) (void)setpgid(q.pid, q.pid);     /* (the child does the same: whichever runs first) */
    close(e[1]);
    if (q.pid < 0) { q.pid = 0; close(e[0]); q.next_ms = now_ms + waits[1]; return; }
    q.err_fd = e[0];
    q.started_ms = now_ms;
    logf_(CFG_LOG_INFO, "start-up recording: sending it (try %d of %d)", q.tries + 1, DIAGSVC_TRIES);
}

/* a try ended: ok, or failed with why */
static void finished(int ok, const char *why, uint32_t now_ms)
{
    char t[24];
    end_try();
    if (ok) {
        snprintf(result, sizeof result, "sent%s, try %d of %d", now_text(t), q.tries + 1, DIAGSVC_TRIES);
        have_result = 1;
        logf_(CFG_LOG_INFO, "start-up recording: sent (try %d)", q.tries + 1);
        q.have = 0; q.cap = NULL; q.json = NULL; q.tries = 0;
        return;
    }
    q.tries++;
    if (q.tries >= DIAGSVC_TRIES) {
        snprintf(result, sizeof result, "dropped%s after %d tries: %s", now_text(t), DIAGSVC_TRIES, why);
        have_result = 1;
        logf_(CFG_LOG_WARN, "start-up recording: dropped after %d tries: %s", DIAGSVC_TRIES, why);
        q.have = 0; q.cap = NULL; q.json = NULL; q.tries = 0;
        return;
    }
    q.next_ms = now_ms + waits[q.tries];
    snprintf(result, sizeof result, "try %d of %d failed%s, again in %lu s: %s", q.tries, DIAGSVC_TRIES, now_text(t),
             (unsigned long)(waits[q.tries] / 1000u), why);
    have_result = 1;
    logf_(CFG_LOG_INFO, "start-up recording: try %d failed: %s", q.tries, why);
}

void diagsvc_poll(uint32_t now_ms, int lines_free, uint32_t current_seq)
{
    if (!q.have) return;
    if (current_seq != q.seq) { diagsvc_drop(); return; }      /* a newer one took its place */
    if (q.pid > 0) {
        int st;
        pid_t r;
        drain_err();
        if (!lines_free) {
            /* never during a call: stopped, tried again after it, not counted */
            end_try();
            q.next_ms = now_ms + waits[0];
            say("a recording waits to be sent (the lines must be free)");
            logf_(CFG_LOG_INFO, "start-up recording: sending stopped, a line is in use");
            return;
        }
        r = waitpid(q.pid, &st, WNOHANG);
        if (r == q.pid) {
            char why[160];
            q.pid = 0;
            drain_err();
            if (WIFEXITED(st) && WEXITSTATUS(st) == 0) { finished(1, "", now_ms); return; }
            if (WIFEXITED(st) && WEXITSTATUS(st) == 127) snprintf(why, sizeof why, "wget could not be run");
            else if (q.err[0]) snprintf(why, sizeof why, "%s", q.err);
            else if (WIFEXITED(st)) snprintf(why, sizeof why, "wget ended with status %d", WEXITSTATUS(st));
            else snprintf(why, sizeof why, "wget was stopped");
            finished(0, why, now_ms);
            return;
        }
        if ((uint32_t)(now_ms - q.started_ms) >= DIAGSVC_RUN_MAX_MS) finished(0, "no answer in time", now_ms);
        return;
    }
    if (!lines_free || (int32_t)(now_ms - q.next_ms) < 0) return;
    if (!url[0]) {
        say("a recording waits: no upload address is set (System page)");
        return;
    }
    if (body_len() > DIAGSVC_BODY_MAX) {
        char t[24];
        snprintf(result, sizeof result, "dropped%s: %lu octets, more than the %lu the server takes", now_text(t),
                 (unsigned long)body_len(), (unsigned long)DIAGSVC_BODY_MAX);
        have_result = 1;
        q.have = 0;
        return;
    }
    start_try(now_ms);
}
