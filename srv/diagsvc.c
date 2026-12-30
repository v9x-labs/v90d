/* See diagsvc.h. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include "daemon.h"
#include "job.h"
#include "diagsvc.h"
#include "capup.h"
#include "config.h"
#include "status.h"

static char url[CFG_DIAG_URL_MAX + 1];
static char header[CFG_DIAG_HEADER_MAX + 1] = CFG_DIAG_HEADER_DEFAULT;
static char token[CFG_SECRET_MAX + 1];
static char box_serial[DIAGSVC_FIELD_MAX + 1];
static char box_fw[DIAGSVC_FIELD_MAX + 1];
static const char *prog;                /* NULL: the daemon's own file */
static uint32_t waits[DIAGSVC_TRIES] = { DIAGSVC_FIRST_MS, DIAGSVC_RETRY_MS, 2 * DIAGSVC_RETRY_MS };
static time_t (*clock_fn)(void);
static uint32_t clock_wait = DIAGSVC_CLOCK_WAIT_MS;
static int      clock_unset;            /* a recording found the clock not set, and it is still not */
static uint32_t clock_unset_ms;         /* since then */
#define NO_DATES_NOTE "certificate dates not checked: clock not set"

/* the child's exit status beyond the TLS client's own (CAPUP_*) */
#define X_REPLY   6     /* the client ran, the answer is not HTTP */
#define X_LOST    125   /* the client was stopped by a signal */
#define X_SETUP   126   /* the child could not set itself up */
#define X_EXEC    127   /* the client could not be run */
#define CLOCK_RECHECK_MS 5000u

static struct {
    int         full;
    int         have;                   /* a recording waits or is being sent */
    const uint8_t *cap; size_t cap_len;
    const char *json; size_t json_len;
    uint32_t    seq;
    char        call[DIAGSVC_FIELD_MAX + 1];
    uint32_t    end_ms;
    char        ended[DIAGSVC_FIELD_MAX + 1];   /* the try's "ended", made when it starts */
    int         no_dates;               /* the try runs the client with -D */
    int         no_settings;            /* no address or token to send it with */
    int         tries;                  /* finished and failed */
    uint32_t    next_ms;                /* the next try, not before */
    pid_t       pid;                    /* the try under way, 0 none */
    uint32_t    started_ms;
    int         err_fd;                 /* its standard error, -1 none */
    char        err[200];               /* the last line it wrote there */
    size_t      err_n;
} q = { .err_fd = -1 };
static char result[STATUS_DIAG_UPLOAD_MAX + 1];
static int  have_result, delivered;
int diagsvc_delivered(void) { return delivered; }

void diagsvc_set_prog(const char *p) { prog = p; }
void diagsvc_set_waits(const uint32_t *ms)
{
    static const uint32_t def[DIAGSVC_TRIES] = { DIAGSVC_FIRST_MS, DIAGSVC_RETRY_MS, 2 * DIAGSVC_RETRY_MS };
    memcpy(waits, ms ? ms : def, sizeof waits);
}
void diagsvc_set_clock(time_t (*now)(void)) { clock_fn = now; }
void diagsvc_set_clock_wait(uint32_t ms) { clock_wait = ms ? ms : DIAGSVC_CLOCK_WAIT_MS; clock_unset = 0; }
static time_t wall(void) { return clock_fn ? clock_fn() : time(NULL); }

size_t diagsvc_field(char dst[DIAGSVC_FIELD_MAX + 1], const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i < DIAGSVC_FIELD_MAX; i++)
        dst[i] = (src[i] >= 0x20 && src[i] <= 0x7e) ? src[i] : '?';
    dst[i] = '\0';
    return i;
}

void diagsvc_config(const char *u, const char *h, const char *t)
{
    snprintf(url, sizeof url, "%s", u ? u : "");
    q.no_settings = 0;
    snprintf(header, sizeof header, "%s", h && h[0] ? h : CFG_DIAG_HEADER_DEFAULT);
    snprintf(token, sizeof token, "%s", t ? t : "");
}

void diagsvc_set_box(const char *serial, const char *fw)
{
    (void)diagsvc_field(box_serial, serial);
    (void)diagsvc_field(box_fw, fw);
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
    time_t s = wall();
    struct tm tm;
    t[0] = '\0';
    if (s >= CAPUP_CLOCK_FLOOR && gmtime_r(&s, &tm)) snprintf(t, 24, " at %02d:%02d UTC", tm.tm_hour, tm.tm_min);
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
}

/* the try under way ended: its child, and the TLS client it started (one
 * process group, the child's: a client left running would go on sending
 * what it read, during a call), stopped (job_bury reaps it) */
static void end_try(void)
{
    if (q.pid > 0) {
        (void)kill(-q.pid, SIGKILL);
        (void)kill(q.pid, SIGKILL);
        job_bury(q.pid);
    }
    q.pid = 0;
    if (q.err_fd >= 0) { close(q.err_fd); q.err_fd = -1; }
}

static void forget(void)
{
    q.have = 0; q.cap = NULL; q.json = NULL; q.tries = 0;
}

void diagsvc_drop(void)
{
    end_try();
    forget();
}

void diagsvc_cancel(void)
{
    diagsvc_drop();
    say("automatic report cancelled");
}

void diagsvc_cancel_for_update(void)
{
    diagsvc_drop();
    say("recording upload cancelled for firmware update");
}

void diagsvc_stop(void) { end_try(); }

void diagsvc_offer(const uint8_t *cap, size_t cap_len, const char *json, size_t json_len,
                   uint32_t seq, const char *call, uint32_t end_ms, uint32_t now_ms)
{
    diagsvc_drop();
    delivered = 0;
    q.full = 0; q.no_dates = 0; q.no_settings = 0;
    q.have = 1; q.cap = cap; q.cap_len = cap_len; q.json = json; q.json_len = json_len; q.seq = seq;
    (void)diagsvc_field(q.call, call);
    q.end_ms = end_ms;
    q.tries = 0; q.next_ms = now_ms + waits[0]; q.err[0] = '\0'; q.err_n = 0;
    say("a recording waits to be sent (the lines must be free)");
}

void diagsvc_offer_full(const uint8_t *cap, size_t cap_len, const char *json, size_t json_len,
                   uint32_t seq, const char *call, uint32_t end_ms, uint32_t now_ms)
{
    diagsvc_offer(cap, cap_len, json, json_len, seq, call, end_ms, now_ms);
    q.full = 1;
}

/* ---- the server's answer ---------------------------------------------------- */

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

/* the header line l (n octets) is "name:" (any case); its value, or NULL */
static const char *hdr_value(const char *l, size_t n, const char *name, size_t *vn)
{
    size_t k = strlen(name), i;
    if (n <= k || l[k] != ':') return NULL;
    for (i = 0; i < k; i++) if (lower((unsigned char)l[i]) != name[i]) return NULL;
    i = k + 1;
    while (i < n && (l[i] == ' ' || l[i] == '\t')) i++;
    while (n > i && (l[n - 1] == ' ' || l[n - 1] == '\t')) n--;
    *vn = n - i;
    return l + i;
}

/* the body of a chunked answer, its chunks joined into out (cap octets);
 * the length taken (what the octets held: an answer cut short keeps what
 * came) */
static size_t unchunk(const char *b, size_t n, char *out, size_t cap)
{
    size_t i = 0, o = 0;
    while (i < n) {
        unsigned long len = 0;
        int digits = 0;
        while (i < n) {
            int c = lower((unsigned char)b[i]), v;
            if (c >= '0' && c <= '9') v = c - '0';
            else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
            else break;
            if (len > 0xFFFFFul) return o;
            len = len * 16u + (unsigned long)v;
            digits++; i++;
        }
        if (!digits) return o;
        while (i < n && b[i] != '\n') i++;          /* chunk extensions, CR */
        if (i >= n || len == 0) return o;
        i++;
        while (len && i < n) {
            if (o < cap) out[o++] = b[i];
            i++; len--;
        }
        if (i < n && b[i] == '\r') i++;
        if (i < n && b[i] == '\n') i++;
    }
    return o;
}

/* "stored" in the JSON text b (n octets): its string value cleaned into
 * name; "" when there is none */
static void stored_name(const char *b, size_t n, char name[DIAGSVC_NAME_MAX + 1])
{
    static const char key[] = "\"stored\"";
    size_t i, o = 0;
    name[0] = '\0';
    for (i = 0; i + sizeof key - 1 <= n; i++) {
        size_t j;
        if (memcmp(b + i, key, sizeof key - 1) != 0) continue;
        j = i + sizeof key - 1;
        while (j < n && (b[j] == ' ' || b[j] == '\t' || b[j] == '\r' || b[j] == '\n')) j++;
        if (j >= n || b[j] != ':') continue;
        j++;
        while (j < n && (b[j] == ' ' || b[j] == '\t' || b[j] == '\r' || b[j] == '\n')) j++;
        if (j >= n || b[j] != '"') continue;
        for (j++; j < n && b[j] != '"' && o < DIAGSVC_NAME_MAX; j++) {
            char c = b[j];
            if (c == '\\') {                        /* an escape: the octet it stands for, if plain */
                if (++j >= n) break;
                c = b[j];
            }
            name[o++] = ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
                         || c == '.' || c == '_' || c == ':' || c == '+' || c == '/' || c == '-') ? c : '_';
        }
        name[o] = '\0';
        return;
    }
}

int diagsvc_parse_reply(const char *buf, size_t n, diagsvc_reply_t *out)
{
    static char body[CAPUP_REPLY_MAX];
    size_t i = 0, ls, bl;
    int chunked = 0;

    memset(out, 0, sizeof *out);
    out->retry_after = -1;
    /* HTTP/1.x SSS */
    if (n < 12 || memcmp(buf, "HTTP/1.", 7) != 0 || buf[7] < '0' || buf[7] > '9' || buf[8] != ' '
        || buf[9] < '1' || buf[9] > '5' || buf[10] < '0' || buf[10] > '9' || buf[11] < '0' || buf[11] > '9'
        || (n > 12 && buf[12] != ' ' && buf[12] != '\r' && buf[12] != '\n'))
        return -1;
    out->status = (buf[9] - '0') * 100 + (buf[10] - '0') * 10 + (buf[11] - '0');
    while (i < n && buf[i] != '\n') i++;
    i++;
    /* the headers, to the empty line */
    for (;;) {
        const char *v;
        size_t vn, le;
        if (i >= n) return 0;                       /* cut short in the headers: the status is enough */
        ls = i;
        while (i < n && buf[i] != '\n') i++;
        le = i;
        if (le > ls && buf[le - 1] == '\r') le--;
        i++;
        if (le == ls) break;
        if ((v = hdr_value(buf + ls, le - ls, "retry-after", &vn)) != NULL && vn > 0 && vn <= 9) {
            long s = 0;
            size_t k;
            for (k = 0; k < vn && v[k] >= '0' && v[k] <= '9'; k++) s = s * 10 + (v[k] - '0');
            if (k == vn) out->retry_after = s;      /* an HTTP-date: not used */
        } else if ((v = hdr_value(buf + ls, le - ls, "transfer-encoding", &vn)) != NULL) {
            static const char ch[] = "chunked";
            if (vn >= sizeof ch - 1) {
                size_t k;
                for (k = 0; k < sizeof ch - 1 && lower((unsigned char)v[vn - (sizeof ch - 1) + k]) == ch[k]; k++) {}
                chunked = k == sizeof ch - 1;
            }
        }
    }
    if (i >= n) return 0;
    if (chunked) {
        bl = unchunk(buf + i, n - i, body, sizeof body);
        stored_name(body, bl, out->stored);
    } else {
        stored_name(buf + i, n - i, out->stored);
    }
    return 0;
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

/* a part's head: the boundary line, its Content-Disposition (with a file
 * name and type for a file), the empty line */
static size_t part_head(char *out, size_t cap, const char *bnd, const char *name, const char *file, const char *type)
{
    int k;
    if (file)
        k = snprintf(out, cap, "--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
                               "Content-Type: %s\r\n\r\n", bnd, name, file, type);
    else
        k = snprintf(out, cap, "--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n", bnd, name);
    return k > 0 && (size_t)k < cap ? (size_t)k : 0;
}

/* a boundary no part holds: "v90d-" and 24 hex digits from the kernel's
 * random numbers; 0, or -1 */
static int make_boundary(char b[32])
{
    static const char hex[] = "0123456789abcdef";
    uint8_t r[12];
    int fd, tries;
    for (tries = 0; tries < 4; tries++) {
        size_t i;
        ssize_t got;
        fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
        if (fd < 0) return -1;
        got = read(fd, r, sizeof r);
        close(fd);
        if (got != (ssize_t)sizeof r) return -1;
        memcpy(b, "v90d-", 5);
        for (i = 0; i < sizeof r; i++) { b[5 + 2 * i] = hex[r[i] >> 4]; b[6 + 2 * i] = hex[r[i] & 15]; }
        b[5 + 2 * sizeof r] = '\0';
        if (!memmem(q.cap, q.cap_len, b, strlen(b)) && !memmem(q.json, q.json_len, b, strlen(b))) return 0;
    }
    return -1;
}

/* in the child: the request to the TLS client and its answer read; one
 * line on standard error ("@CODE RETRY NAME" for an answer, the client's
 * own line for its failure) and the exit status (0, or as X_*, CAPUP_*) */
static void child(int err_w, const char *host, unsigned port, const char *path)
{
    static char reply[CAPUP_REPLY_MAX];
    char bnd[32], hd[1024], p_serial[256], p_fw[256], p_call[256], p_ended[256], p_diag[256], p_cap[256], tail[64];
    char port_s[8], host_h[CFG_DIAG_URL_MAX + 8];
    const char *argv[5];
    size_t lh, ls, lf, lc, le, ld, lp, lt, fs, ff, fc, fe, body, got = 0;
    int in[2], out[2], st;
    ssize_t r;
    pid_t g;
    diagsvc_reply_t rep;

    (void)setpgid(0, 0);                /* a group of its own: end_try stops all of it */
    if (dup2(err_w, 2) < 0) _exit(X_SETUP);
    child_plain(-1, -1, 1);
    (void)signal(SIGPIPE, SIG_IGN);
    if (make_boundary(bnd)) { fprintf(stderr, "no boundary for the request\n"); _exit(X_SETUP); }

    fs = strlen(box_serial); ff = strlen(box_fw); fc = strlen(q.call); fe = strlen(q.ended);
    ls = part_head(p_serial, sizeof p_serial, bnd, "serial", NULL, NULL);
    lf = part_head(p_fw, sizeof p_fw, bnd, "fw", NULL, NULL);
    lc = part_head(p_call, sizeof p_call, bnd, "call", NULL, NULL);
    le = part_head(p_ended, sizeof p_ended, bnd, "ended", NULL, NULL);
    ld = part_head(p_diag, sizeof p_diag, bnd, "diag", "diag.json", "application/json");
    lp = part_head(p_cap, sizeof p_cap, bnd, "cap", q.full ? "full-call.cap" : "startup.cap", "application/octet-stream");
    lt = (size_t)snprintf(tail, sizeof tail, "--%s--\r\n", bnd);
    /* every part's value is followed by CRLF before the next boundary */
    body = ls + fs + 2 + lf + ff + 2 + lc + fc + 2 + le + fe + 2 + ld + q.json_len + 2 + lp + q.cap_len + 2 + lt;
    if (port == 443) snprintf(host_h, sizeof host_h, "%s", host);
    else snprintf(host_h, sizeof host_h, "%s:%u", host, port);
    {
        int k = snprintf(hd, sizeof hd,
                         "POST %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: v90d/%s\r\n%s: %s\r\n"
                         "%sContent-Type: multipart/form-data; boundary=%s\r\nContent-Length: %lu\r\n"
                         "Connection: close\r\n\r\n",
                         path, host_h, box_fw, header, token, q.full ? "X-Full-Call-Consent: 1\r\n" : "", bnd, (unsigned long)body);
        if (k <= 0 || (size_t)k >= sizeof hd) { fprintf(stderr, "the request's head is too long\n"); _exit(X_SETUP); }
        lh = (size_t)k;
    }

    if (pipe2(in, O_CLOEXEC) < 0 || pipe2(out, O_CLOEXEC) < 0) _exit(X_SETUP);
    snprintf(port_s, sizeof port_s, "%u", port);
    {
        int a = 0;
        argv[a++] = DIAGSVC_CAPUP_NAME;
        if (q.no_dates) argv[a++] = "-D";
        argv[a++] = host; argv[a++] = port_s; argv[a] = NULL;
    }
    g = fork();
    if (g < 0) _exit(X_SETUP);
    if (g == 0) {
        if (dup2(in[0], 0) < 0 || dup2(out[1], 1) < 0) _exit(X_SETUP);
        execv(prog ? prog : "/proc/self/exe", (char *const *)argv);
        _exit(X_EXEC);
    }
    close(in[0]); close(out[1]);
    /* a write that fails means the client stopped reading (the server
     * answered early, or the connection failed): what it says decides */
    (void)(put(in[1], hd, lh)
           || put(in[1], p_serial, ls) || put(in[1], box_serial, fs) || put(in[1], "\r\n", 2)
           || put(in[1], p_fw, lf) || put(in[1], box_fw, ff) || put(in[1], "\r\n", 2)
           || put(in[1], p_call, lc) || put(in[1], q.call, fc) || put(in[1], "\r\n", 2)
           || put(in[1], p_ended, le) || put(in[1], q.ended, fe) || put(in[1], "\r\n", 2)
           || put(in[1], p_diag, ld) || put(in[1], q.json, q.json_len) || put(in[1], "\r\n", 2)
           || put(in[1], p_cap, lp) || put(in[1], q.cap, q.cap_len) || put(in[1], "\r\n", 2)
           || put(in[1], tail, lt));
    close(in[1]);
    for (;;) {
        char drop[512];
        if (got < sizeof reply) r = read(out[0], reply + got, sizeof reply - got);
        else r = read(out[0], drop, sizeof drop);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        if (got < sizeof reply) got += (size_t)r;
    }
    close(out[0]);
    while (waitpid(g, &st, 0) < 0) if (errno != EINTR) _exit(X_SETUP);
    if (!WIFEXITED(st)) _exit(X_LOST);
    if (WEXITSTATUS(st) != 0) _exit(WEXITSTATUS(st));      /* it said why */
    if (diagsvc_parse_reply(reply, got, &rep) != 0) {
        fprintf(stderr, "%s's answer is not HTTP\n", host);
        _exit(X_REPLY);
    }
    fprintf(stderr, "@%d %ld %s\n", rep.status, rep.retry_after, rep.stored[0] ? rep.stored : "-");
    _exit(0);
}

/* "ended": the wall clock now, less the time since the call ended (with no
 * clock a time in 1970, sent as it is: the server keeps its own time of
 * receipt beside it) */
static void make_ended(uint32_t now_ms)
{
    time_t t = wall() - (time_t)((uint32_t)(now_ms - q.end_ms) / 1000u);
    struct tm tm;
    if (!gmtime_r(&t, &tm) || !strftime(q.ended, sizeof q.ended, "%Y-%m-%dT%H:%M:%SZ", &tm)) q.ended[0] = '\0';
}

static void final(const char *text);
static void start_try(uint32_t now_ms, const char *host, unsigned port, const char *path, int no_dates)
{
    q.no_dates = no_dates;
    int e[2];
    if (pipe(e) < 0) { if (q.full) final("Sender unavailable."); else q.next_ms = now_ms + waits[1]; return; }
    (void)fcntl(e[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(e[1], F_SETFD, FD_CLOEXEC);
    (void)fcntl(e[0], F_SETFL, O_NONBLOCK);
    q.err[0] = '\0'; q.err_n = 0;
    make_ended(now_ms);
    q.pid = fork();
    if (q.pid == 0) child(e[1], host, port, path);
    if (q.pid > 0) (void)setpgid(q.pid, q.pid);     /* (the child does the same: whichever runs first) */
    close(e[1]);
    if (q.pid < 0) { q.pid = 0; close(e[0]); if (q.full) final("Sender unavailable."); else q.next_ms = now_ms + waits[1]; return; }
    q.err_fd = e[0];
    q.started_ms = now_ms;
    logf_(CFG_LOG_INFO, "start-up recording: sending it to %s (try %d of %d%s)", host, q.tries + 1, DIAGSVC_TRIES,
          no_dates ? "; " NO_DATES_NOTE : "");
}

/* the result of a try run with -D says so */
static void note_dates(void)
{
    size_t n = strlen(result);
    if (q.no_dates && n < sizeof result - 1) snprintf(result + n, sizeof result - n, "; %s", NO_DATES_NOTE);
}

/* the recording is done with: sent, or given up for good */
static void final(const char *text)
{
    say(text);
    note_dates();
    forget();
}

/* a try failed: tried again after the wait (at least min_ms), or dropped
 * after the last */
static void failed(const char *why, uint32_t now_ms, uint32_t min_ms)
{
    char t[24];
    uint32_t w;
    if (q.full) { final(why); return; }
    q.tries++;
    if (q.tries >= DIAGSVC_TRIES) {
        snprintf(result, sizeof result, "dropped%s after %d tries: %s", now_text(t), DIAGSVC_TRIES, why);
        have_result = 1;
        note_dates();
        logf_(CFG_LOG_WARN, "start-up recording: dropped after %d tries: %s", DIAGSVC_TRIES, why);
        forget();
        return;
    }
    w = waits[q.tries] > min_ms ? waits[q.tries] : min_ms;
    q.next_ms = now_ms + w;
    snprintf(result, sizeof result, "try %d of %d failed%s, again in %lu s: %s", q.tries, DIAGSVC_TRIES, now_text(t),
             (unsigned long)((w + 999u) / 1000u), why);
    have_result = 1;
    note_dates();
    logf_(CFG_LOG_INFO, "start-up recording: try %d failed: %s", q.tries, why);
}

/* the server answered code: what comes of it */
static void answered(int code, long retry_after, const char *name, uint32_t now_ms)
{
    char t[24], line[STATUS_DIAG_UPLOAD_MAX + 1], why[64];
    if (q.full) {
        if (code == 201) { delivered = 1; final("Full call sent."); return; }
        if (code == 429 && retry_after > 0)
            snprintf(line, sizeof line, "Rate limited. Wait %ld seconds before sending again.", retry_after);
        else snprintf(line, sizeof line, "Full call upload failed (HTTP %d).", code);
        final(line);
        return;
    }
    if (code >= 200 && code <= 299) {
        if (strcmp(name, "-") != 0)
            snprintf(line, sizeof line, "sent%s, try %d of %d: stored as %s", now_text(t), q.tries + 1, DIAGSVC_TRIES, name);
        else
            snprintf(line, sizeof line, "sent%s, try %d of %d (%d)", now_text(t), q.tries + 1, DIAGSVC_TRIES, code);
        logf_(CFG_LOG_INFO, "start-up recording: sent (try %d, %d, stored as %s%s)", q.tries + 1, code, name,
              q.no_dates ? "; " NO_DATES_NOTE : "");
        delivered = 1;
        final(line);
        return;
    }
    if (code == 401) {
        snprintf(line, sizeof line, "not sent%s: bad token (the server answered 401); the recording is dropped", now_text(t));
        logf_(CFG_LOG_WARN, "start-up recording: the server refused the token (401): dropped");
        final(line);
        return;
    }
    if (code == 429 || code == 408 || (code >= 500 && code <= 599)) {
        uint32_t min_ms = 0;
        if (code == 429 && retry_after >= 0)
            min_ms = (uint32_t)(retry_after > (long)DIAGSVC_RETRY_AFTER_MAX_S ? DIAGSVC_RETRY_AFTER_MAX_S : (unsigned long)retry_after) * 1000u;
        snprintf(why, sizeof why, code == 429 ? "the server is busy (429)" : "the server answered %d", code);
        failed(why, now_ms, min_ms);
        return;
    }
    if (code == 413)
        snprintf(line, sizeof line, "dropped%s: the server will not take it (413: too large)", now_text(t));
    else if (code == 400)
        snprintf(line, sizeof line, "dropped%s: the server will not take it (400: a bad request)", now_text(t));
    else
        snprintf(line, sizeof line, "dropped%s: the server answered %d", now_text(t), code);
    logf_(CFG_LOG_WARN, "start-up recording: the server answered %d: dropped", code);
    final(line);
}

/* the try's child ended with status st */
static void ended(int st, uint32_t now_ms)
{
    int code = WIFEXITED(st) ? WEXITSTATUS(st) : X_LOST;
    char why[sizeof q.err + 40];
    if (code == 0) {
        int http = 0;
        long ra = -1;
        char name[DIAGSVC_NAME_MAX + 1] = "-";
        if (sscanf(q.err, "@%d %ld %80s", &http, &ra, name) >= 2) { answered(http, ra, name, now_ms); return; }
        failed("no answer from the sender", now_ms, 0);
        return;
    }
    if (code == CAPUP_CLOCK) {
        if (q.full) { final("Set the clock before sending."); return; }
        /* the clock went back under the client: waiting, not a try (the
         * next poll's clock_waits starts or goes on with the wait) */
        q.next_ms = now_ms;
        say("a recording waits: the clock is not set yet (NTP)");
        return;
    }
    if (code == X_EXEC) snprintf(why, sizeof why, "the TLS client could not be run");
    else if (q.err[0] && q.err[0] != '@') snprintf(why, sizeof why, "%s", q.err);
    else if (code == X_LOST) snprintf(why, sizeof why, "the sender was stopped");
    else snprintf(why, sizeof why, "the sender ended with status %d", code);
    failed(why, now_ms, 0);
}

/* 1 while the clock is not set and has not been for clock_wait yet: the
 * recording waits (said, rechecked in CLOCK_RECHECK_MS). 0: go, *no_dates
 * 1 when the clock is still not set after the wait */
static int clock_waits(uint32_t now_ms, int *no_dates)
{
    uint32_t gone;
    *no_dates = 0;
    if (wall() >= CAPUP_CLOCK_FLOOR) { clock_unset = 0; return 0; }
    if (!clock_unset) { clock_unset = 1; clock_unset_ms = now_ms; }
    gone = now_ms - clock_unset_ms;
    if (gone >= clock_wait) { *no_dates = 1; return 0; }
    q.next_ms = now_ms + CLOCK_RECHECK_MS;
    snprintf(result, sizeof result, "a recording waits: the clock is not set yet (NTP); without it, sent in %lu s"
             " with the certificate dates not checked", (unsigned long)((clock_wait - gone + 999u) / 1000u));
    have_result = 1;
    return 1;
}

void diagsvc_wait(int lines_free, uint32_t current_seq, wake_t *w)
{
    if (!q.have) return;
    if (current_seq != q.seq) wake_in(w, 0);
    else if (q.pid > 0) {
        wake_fd(w, q.err_fd, POLLIN);
        wake_in(w, lines_free ? WAKE_CHILD_MS : 0);     /* its end; a call stops it */
    } else if (lines_free && !q.no_settings) wake_at(w, q.next_ms);
}

void diagsvc_poll(uint32_t now_ms, int lines_free, uint32_t current_seq)
{
    int no_dates;
    char host[CFG_DIAG_URL_MAX + 1];
    const char *path = NULL;
    unsigned port = 0;
    size_t est;

    if (!q.have) return;
    if (current_seq != q.seq) { diagsvc_drop(); return; }      /* a newer one took its place */
    if (q.pid > 0) {
        int st;
        pid_t r;
        drain_err();
        if (!lines_free) {
            /* never during a call: stopped, tried again after it, not counted */
            end_try();
            if (q.full) { final("Upload interrupted by a call."); return; }
            q.next_ms = now_ms + waits[0];
            say("a recording waits to be sent (the lines must be free)");
            logf_(CFG_LOG_INFO, "start-up recording: sending stopped, a line is in use");
            return;
        }
        r = waitpid(q.pid, &st, WNOHANG);
        if (r == q.pid) {
            q.pid = 0;
            drain_err();
            if (q.err_n) { q.err[q.err_n] = '\0'; q.err_n = 0; }     /* a last line without its newline */
            end_try();
            ended(st, now_ms);
            return;
        }
        if ((uint32_t)(now_ms - q.started_ms) >= DIAGSVC_RUN_MAX_MS) { end_try(); failed("no answer in time", now_ms, 0); }
        return;
    }
    if (!lines_free || q.no_settings || (int32_t)(now_ms - q.next_ms) < 0) return;
    if (q.full && (strcmp(url, DIAGSVC_FULL_URL) || strcmp(header, CFG_DIAG_HEADER_DEFAULT) ||
                   !token[0] || !q.cap_len || q.cap_len > 33554432u || q.json_len > 65536u - 2048u)) {
        final("Invalid full call upload.");
        return;
    }
    q.no_settings = 1;                          /* it waits for diagsvc_config() */
    if (!url[0]) { say("a recording waits: no upload address is set (System page)"); return; }
    if (!token[0]) { say("a recording waits: no upload token is set (System page)"); return; }
    if (cfg_diag_url_parts(url, host, sizeof host, &port, &path) != 0) {
        say("a recording waits: the upload address is not https://HOST[:PORT][/PATH]");
        return;
    }
    q.no_settings = 0;
    if (q.full) {
        if (wall() < CAPUP_CLOCK_FLOOR) { final("Set the clock before sending."); return; }
        no_dates = 0;
    } else if (clock_waits(now_ms, &no_dates)) return;
    /* the body's size, its part heads at their longest */
    est = q.cap_len + q.json_len + 6 * 200 + 4 * DIAGSVC_FIELD_MAX + 64;
    if (!q.full && est > DIAGSVC_BODY_MAX) {
        char t[24];
        snprintf(result, sizeof result, "dropped%s: some %lu octets, more than the %lu the server takes", now_text(t),
                 (unsigned long)est, (unsigned long)DIAGSVC_BODY_MAX);
        have_result = 1;
        forget();
        return;
    }
    start_try(now_ms, host, port, path, no_dates);
}
