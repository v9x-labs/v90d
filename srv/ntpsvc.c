/* See ntpsvc.h. Ours; written for this project. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/timex.h>
#include "job.h"
#include "ntpsvc.h"

#define LINE_MAX_ 160                   /* of ntpd's, kept with the NUL; its longest is some 140 */

typedef struct { int n, serve; char name[NTPSVC_SERVERS][CFG_SVC_HOST_MAX + 1]; } list_t;
/* a server's last answer as ntpd printed it, from its address on, and why
 * there has been none since ("" when there has); at: when it came (up_s), 0 = none */
typedef struct { char line[LINE_MAX_], note[LINE_MAX_]; uint32_t at; } server_t;

static int      mode = CFG_NTP_OFF, serve;
static char     typed[2][CFG_SVC_HOST_MAX + 1];
static list_t   runs;                   /* what ntpd was started with */
static job_t    job;
static int      out = -1;               /* what it prints */
static uint32_t start_ms, look_ms;      /* its last start; when the servers are looked up again */
static uint32_t lan, seen;              /* the local network's address now, and when the servers were last chosen */
static const char *lan_if = "";
static int      asked, heard, updated;  /* since then: a question sent; an answer; an update after the last step */
static char     line[LINE_MAX_];        /* the line being read */
static size_t   line_n;
static server_t server[NTPSVC_SERVERS];
static char     update[LINE_MAX_], set[LINE_MAX_], said[LINE_MAX_];

/* ---- what ntpd prints ---- */

static void keep(char *to, const char *z) { snprintf(to, LINE_MAX_, "%s", z); }
/* the rest of z after what it begins with, NULL when it begins otherwise */
static __attribute__((noinline)) const char *after(const char *z, const char *begins)
{
    size_t n = strlen(begins);
    return strncmp(z, begins, n) ? NULL : z + n;
}

/* seconds since the box started, from 1: a clock that setting the time does not move */
static uint32_t up_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)t.tv_sec + 1;
}

/* the server whose address z begins with, or a free place for it; the last
 * one when there is none */
static server_t *server_of(const char *z, size_t n)
{
    int i;
    for (i = 0; i < NTPSVC_SERVERS - 1 && server[i].line[0]; i++)
        if (!strncmp(server[i].line, z, n) && server[i].line[n] == ' ') break;
    if (!server[i].line[0]) snprintf(server[i].line, LINE_MAX_, "%.*s ", (int)n, z);
    return &server[i];
}

static void take_line(const char *z)
{
    const char *p;
    if (after(z, "ntp.script: unsync")) heard = updated = 0;
    if ((z = after(z, "ntpd: ")) == NULL) return;
    if (after(z, "sending query")) asked = 1;
    else if ((p = after(z, "update from:")) != NULL) { updated = 1; keep(update, p); }
    else if ((p = after(z, "setting time to ")) != NULL) { updated = 0; keep(set, p); }
    else if ((p = after(z, "reply from ")) != NULL || (p = after(z, "timed out waiting for ")) != NULL) {
        size_t n = strcspn(p, ":,");
        server_t *s = server_of(p, n);
        if (!p[n]) return;
        if (!strstr(p, " offset:")) { keep(s->note, p + n + 2 - !p[n + 1]); return; }
        heard = 1;
        s->note[0] = said[0] = 0;
        s->at = up_s();
        snprintf(s->line, LINE_MAX_, "%.*s%s", (int)n, p, p + n + 1);
    } else if (!after(z, "executing") && z[0] != '\'') keep(said, z);
}

static void take(const char *z, size_t n)
{
    for (; n; z++, n--) {
        if (*z == '\n') { line[line_n] = 0; line_n = 0; take_line(line); }
        else if (*z >= ' ' && *z <= '~' && line_n < sizeof line - 1) line[line_n++] = *z;
    }
}

/* ---- ntpd ---- */

static void drop(void)
{
    job_drop(&job);
    if (out >= 0) close(out);
    out = -1;
    line_n = 0;
    asked = heard = updated = 0;
    memset(server, 0, sizeof server);
    update[0] = 0;                      /* (said stays: it may be why ntpd ended) */
}

static void start(void)
{
    const char *argv[9 + 2 * NTPSVC_SERVERS] = { "ntpd", "-n", "-dd", "-S", NTPSVC_SCRIPT };
    int i, n = 5, pp[2], fds[3];
    if (runs.serve) { argv[n++] = "-l"; argv[n++] = "-I"; argv[n++] = lan_if; }
    for (i = 0; i < runs.n; i++) { argv[n++] = "-p"; argv[n++] = runs.name[i]; }
    if (pipe2(pp, O_CLOEXEC) < 0) return;
    (void)fcntl(pp[0], F_SETFL, O_NONBLOCK);        /* the end read here alone */
    fds[0] = -1; fds[1] = fds[2] = pp[1];
    if (job_spawn(&job, "ntpd", argv, NULL, fds, 3, JOB_CLOSE_REST | JOB_PATH | JOB_WITH_US) < 0) close(pp[0]);
    else out = pp[0];
    close(pp[1]);
}

/* name: an address, or a name of the settings (CFG_SVC_HOST_MAX characters at most) */
static void add(list_t *l, const char *name)
{
    if (name[0] && l->n < NTPSVC_SERVERS) strcpy(l->name[l->n++], name);
}
/* the servers to ask now */
static void choose(list_t *l)
{
    char b[256], *p, *end;
    int fd, i;
    ssize_t n;
    uint32_t a;
    memset(l, 0, sizeof *l);
    if (mode == CFG_NTP_DHCP && (fd = open(NTPSVC_DHCP, O_RDONLY | O_CLOEXEC)) >= 0) {
        n = read(fd, b, sizeof b - 1);
        close(fd);
        b[n > 0 ? n : 0] = 0;
        for (p = b; *p; p = end) {
            p += strspn(p, " \n");
            end = p + strcspn(p, " \n");
            if (*end) *end++ = 0;
            if (cfg_parse_ip(p, &a) == 0) add(l, p);
        }
    }
    if (!l->n) for (i = 0; i < 2; i++) add(l, typed[i]);
    l->serve = serve;
}

void ntpsvc_apply(const cfg_t *c)
{
    mode = c->ntp;
    serve = c->ntp_serve;
    memcpy(typed, c->ntp_server, sizeof typed);
    seen = 0;
    if (!ntpsvc_on()) ntpsvc_stop();
}

int ntpsvc_on(void) { return mode != CFG_NTP_OFF; }
int ntpsvc_fd(void) { return out; }

static void read_out(void)
{
    char b[1024];
    ssize_t n;
    while ((n = read(out, b, sizeof b)) > 0) take(b, (size_t)n);
    if (!n) drop();                     /* ntpd has ended */
}

void ntpsvc_address(uint32_t a, const char *name) { lan = a; lan_if = name; }

void ntpsvc_poll(uint32_t now_ms)
{
    list_t l;
    if (!ntpsvc_on()) return;
    if (out >= 0) read_out();
    if (!lan || (lan == seen && (int32_t)(now_ms - look_ms) < 0)) return;
    seen = lan;
    look_ms = now_ms + NTPSVC_AGAIN_S * 1000u;
    choose(&l);
    if (memcmp(&l, &runs, sizeof l)) runs = l;
    else if ((out >= 0 && asked) || now_ms - start_ms < NTPSVC_AGAIN_S * 1000u) return;
    drop();
    start_ms = now_ms;
    if (runs.n) start();
}

void ntpsvc_wait(wake_t *w)
{
    if (!ntpsvc_on()) return;
    if (out >= 0) wake_fd(w, out, POLLIN);
    if (lan && lan != seen) wake_in(w, 0);
    else if (lan) wake_at(w, look_ms);
}

void ntpsvc_stop(void)
{
    drop();
    memset(&runs, 0, sizeof runs);
    seen = 0;
}

/* ---- the pages ---- */

/* " offset:" and the like in what ntpd printed: the word after it, or a dash */
static void word(sbuf_t *b, const char *z, const char *key, const char *unit)
{
    const char *p = strstr(z, key);
    size_t n = 0;
    if (p) { p += strlen(key); n = strcspn(p, " "); }
    if (!n) { sb_putc(b, '-'); return; }
    while (n--) sb_putc(b, *p++);
    sb_puts(b, unit);
}

/* the state in words; *lamp: the lamp's class, "" none */
static const char *state(const char **lamp)
{
    *lamp = "";
    if (mode == CFG_NTP_OFF) return "NTP off";
    *lamp = " poor";
    if (!runs.n) return "Unsynchronized: no time server set";
    if (!heard && !updated) return "Unsynchronized";
    if (updated) { *lamp = " good"; return "Synchronized"; }
    *lamp = " fair";
    return "Synchronizing";
}

/* how long before now the time at was: "35 s ago", "12 min ago", "9 h ago" */
static void ago(sbuf_t *b, uint32_t at)
{
    uint32_t s = up_s() - at;
    sb_u64(b, s < 120 ? s : s < 7200 ? s / 60 : s / 3600);
    sb_puts(b, s < 120 ? " s ago" : s < 7200 ? " min ago" : " h ago");
}

/* when the server of the last update answered last, without an update any
 * server; 0 = none has */
static uint32_t last_answer(void)
{
    size_t n = strcspn(update, " ") + 1;
    uint32_t at = 0;
    int i;
    for (i = 0; i < NTPSVC_SERVERS; i++)
        if (server[i].at > at && (!updated || !strncmp(server[i].line, update, n))) at = server[i].at;
    return at;
}

void ntpsvc_item(sbuf_t *b)
{
    const char *lamp, *z = state(&lamp);
    uint32_t at = last_answer();
    time_t t = time(NULL);
    if (t > 1600000000) {
        int32_t ahead = zone_ahead((uint32_t)t, NULL);
        uint32_t m = (uint32_t)(ahead < 0 ? -ahead : ahead) / 60u;
        sb_local(b, (uint32_t)t, ' ', 1);
        if (zone_word()[0] == 'l') {
            sb_puts(b, ahead < 0 ? " (UTC-" : " (UTC+"); sb_pad(b, m / 60u, 2); sb_putc(b, ':'); sb_pad(b, m % 60u, 2); sb_putc(b, ')');
        }
    } else sb_puts(b, "Not set");
    sb_puts(b, "<br><i class=\"dot"); sb_puts(b, lamp); sb_puts(b, "\"></i> "); sb_puts(b, z);
    if (mode != CFG_NTP_OFF && updated) {
        sb_puts(b, " with "); word(b, update, "", "");
        sb_puts(b, ", offset "); word(b, update, " offset:", " s");
    }
    if (mode != CFG_NTP_OFF && at) { sb_puts(b, ", last answer "); ago(b, at); }
    sb_puts(b, " &middot; <a href=/ntp.txt data-pop>Details</a>");
}

/* a row of the details: the word after key in z, or without key all of z */
static void row(sbuf_t *b, const char *label, const char *z, const char *key, const char *unit)
{
    size_t n = strlen(label);
    sb_puts(b, "  "); sb_puts(b, label);
    while (n++ < 15) sb_putc(b, ' ');
    if (key) word(b, z, key, unit); else sb_puts(b, z[0] ? z : "-");
    sb_putc(b, '\n');
}
/* the figures of an update, or of a server's answer */
static void figures(sbuf_t *b, const char *z, int answer)
{
    static const struct { const char *label, *key, *unit; } f[] = {
        { "Offset", " offset:", " s" }, { "Delay", " delay:", " s" },
        { "Jitter", " jitter:", " s" }, { "Correction", " clock drift:", "" },
        { "Stratum", " strat:", "" }, { "Reference", " refid:", "" }, { "Root delay", " rootdelay:", " s" }, { "Reach", " reach:", "" },
    };
    int i;
    for (i = 0; i < (answer ? 8 : 4); i++)
        if (!answer || i / 2 != 1) row(b, f[i].label, z, f[i].key, f[i].unit);
}

int ntpsvc_text(void *ctx, char *buf, size_t cap)
{
    struct timex k;
    const char *lamp;
    sbuf_t b;
    int i;
    (void)ctx;
    sb_init(&b, buf, cap);
    memset(&k, 0, sizeof k);
    (void)adjtimex(&k);
    sb_puts(&b, "NTP: "); sb_puts(&b, state(&lamp));
    sb_puts(&b, "\n\nClock\n");
    row(&b, "Set", set, NULL, "");
    row(&b, "Message", said, NULL, "");
    sb_puts(&b, "\nLast update\n");
    row(&b, "Server", update, "", "");
    figures(&b, update, 0);
    for (i = 0; i < NTPSVC_SERVERS && server[i].line[0]; i++) {
        sb_puts(&b, "\nServer "); word(&b, server[i].line, "", "\n");
        figures(&b, server[i].line, 1);
        sb_puts(&b, "  Last answer    ");
        if (server[i].at) ago(&b, server[i].at); else sb_putc(&b, '-');
        sb_putc(&b, '\n');
        row(&b, "No answer", server[i].note, NULL, "");
    }
    sb_puts(&b, "\nKernel\n  Correction     "); sb_fix1(&b, (int32_t)((int64_t)k.freq * 10 / 65536));
    sb_puts(&b, " ppm\n  Status         "); sb_u64(&b, (unsigned)k.status);
    if (k.status & STA_PLL) sb_puts(&b, " PLL");
    if (k.status & STA_FREQHOLD) sb_puts(&b, " FREQHOLD");
    if (k.status & STA_UNSYNC) sb_puts(&b, " UNSYNC");
    sb_putc(&b, '\n');
    i = sb_end(&b);
    if (i < 0 && cap) buf[0] = 0;
    return i < 0 ? 0 : i;
}
