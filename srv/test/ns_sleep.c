/* A line on hook that sleeps (line_sleep) is served as fast as one that does
 * not, in a private network namespace (run through `unshare -Urn`, see the
 * Makefile): v90d with two telephone lines over packet sockets, and this
 * program as the line driver, with the driver's own pump (fw/drv/pump.c), its
 * hook check every 10 ms and its commands. The time is the PC's; what a
 * caller would hear is measured in samples on the wire, once with lines that
 * sleep and once with lines that never do.
 *
 *   ns_sleep PATH-TO-v90d SCRATCH-DIR */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "test.h"
#include "config.h"
#include "pump.h"
#include "line.h"

#define LINES   2
#define LATENCY 240             /* as the driver's */
#define CHUNK   8

static struct port {
    int      lis, fd;
    pump_t   p;
    int      raw, hook, seen, run, fresh, alaw, want_alaw;
    long     blocks, answers;   /* given to the daemon, had from it */
    long     raised, heard;     /* the time of the pick-up, of the first sound after it; ms, -1 */
    long     sleeps;
    int      wide;              /* the last command for the receive band, -1 none */
    int      deaf;              /* a driver that takes the command and goes on */
} L[LINES];
static long now;                /* ms since the start */
static struct timespec t0;
static pid_t dpid;
static int dead;

static uint8_t idle_of(int alaw) { return alaw ? 0xD5 : 0xFF; }
static void restart(struct port *l, int hook) { l->hook = hook; pump_start(&l->p, idle_of(l->alaw), LATENCY); l->fresh = 1; }

static void command(struct port *l, uint8_t c)
{
    if (c == 'u' || c == 'a') l->want_alaw = c == 'a';
    else if (c == 'w' || c == 'n') l->wide = c == 'w';
    else if (c == 'z') {
        /* asked for before the daemon has read the last block: that block tells it that the line is awake */
        if (l->blocks == l->answers && !l->hook && !l->fresh && l->want_alaw == l->alaw && !l->deaf) { pump_sleep(&l->p); l->sleeps++; }
    } else if (c == 's') pump_wake(&l->p, idle_of(l->alaw), LATENCY);
}

/* one millisecond of a line */
static void line_ms(struct port *l)
{
    uint8_t m[256], out[PUMP_READ_LINEAR], tx[CHUNK]; int16_t rx[CHUNK], b[PUMP_BLOCK]; ssize_t n; int i;
    while ((n = recv(l->fd, m, sizeof m, MSG_DONTWAIT)) > 0) {
        if (n == 1) command(l, m[0]);
        else if (n == PUMP_BLOCK) { l->answers++; if (!l->fresh) (void)pump_write(&l->p, m); }
    }
    if (n == 0) dead = 1;
    if (now % 10 == 0) {                        /* the port's thread */
        if (l->want_alaw != l->alaw) { l->alaw = l->want_alaw; restart(l, l->hook); }
        if (l->raw == l->seen) { if (l->run < 3 && ++l->run == 3 && l->raw != l->hook) restart(l, l->raw); }
        else { l->seen = l->raw; l->run = 1; }
    }
    for (i = 0; i < CHUNK; i++) rx[i] = idle_of(l->alaw);
    pump_tick(&l->p, rx, tx, CHUNK);
    for (i = 0; i < CHUNK; i++) if (l->raised >= 0 && l->heard < 0 && tx[i] != l->p.idle && tx[i] != 0xFF) l->heard = now;
    if (pump_read(&l->p, b)) {
        l->fresh = 0; l->blocks++;
        n = (ssize_t)pump_block_out(l->hook, 0, b, out);
        if (send(l->fd, out, (size_t)n, MSG_DONTWAIT | MSG_NOSIGNAL) != n) dead = 1;
    }
}
/* the lines go on for ms */
static void run_ms(long ms)
{
    long end = now + ms;
    while (now < end && !dead) {
        struct timespec t = t0; int i;
        now++;
        t.tv_sec += now / 1000; t.tv_nsec += now % 1000 * 1000000L;
        if (t.tv_nsec >= 1000000000L) { t.tv_nsec -= 1000000000L; t.tv_sec++; }
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL) == EINTR) { }
        for (i = 0; i < LINES; i++) line_ms(&L[i]);
    }
}
static int sleeping(void) { int i, n = 0; for (i = 0; i < LINES; i++) n += L[i].p.asleep; return n; }

/* line i picked up at a set place in the driver's 10 ms; ms until it hears the dial tone */
static long pick_up(int i, int place)
{
    while (now % 10 != place && !dead) run_ms(1);
    L[i].raised = now; L[i].heard = -1; L[i].raw = 1;
    run_ms(200);
    CHECK(L[i].heard >= 0);
    return L[i].heard - L[i].raised;
}
static void hang_up(int i) { L[i].raw = 0; L[i].raised = -1; }

static int http(const char *req, char *resp, size_t cap, long *ms)
{
    struct sockaddr_in sa; int fd = socket(AF_INET, SOCK_STREAM, 0); size_t got = 0; long from = now;
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(8080); sa.sin_addr.s_addr = htonl(0x7F000001);
    resp[0] = 0;
    if (fd < 0 || connect(fd, (struct sockaddr *)(void *)&sa, sizeof sa) < 0 || write(fd, req, strlen(req)) < 0) { if (fd >= 0) close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    while (now - from < 3000 && !dead) {
        ssize_t r = read(fd, resp + got, cap - 1 - got);
        if (r == 0) break;
        if (r > 0) got += (size_t)r; else run_ms(1);
    }
    resp[got] = 0; close(fd);
    *ms = now - from;
    return (int)got;
}
static long uptime(long *ms)
{
    static char resp[100000]; const char *p;
    http("GET /status.json HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n", resp, sizeof resp, ms);
    p = strstr(resp, "\"uptime_s\":");
    return p ? atol(p + 11) : -1;
}
/* how often the daemon has slept and been woken so far */
static long wakes(void)
{
    char p[64], l[200]; long v = -1; FILE *f;
    snprintf(p, sizeof p, "/proc/%d/status", (int)dpid);
    if (!(f = fopen(p, "r"))) return -1;
    while (fgets(l, sizeof l, f)) if (sscanf(l, "voluntary_ctxt_switches: %ld", &v) == 1) break;
    fclose(f);
    return v;
}

static void post(const char *page, const char *form)
{
    static char resp[100000]; char q[600]; long ms;
    snprintf(q, sizeof q, "POST /%s HTTP/1.0\r\nHost: 127.0.0.1:8080\r\nOrigin: http://127.0.0.1:8080\r\n"
             "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s", page, (int)strlen(form), form);
    http(q, resp, sizeof resp, &ms);
    CHECK(strstr(resp, " 303 ") != NULL);
}
static int page_has(const char *path, const char *text)
{
    static char resp[100000]; char q[200]; long ms;
    snprintf(q, sizeof q, "GET %s HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n", path);
    http(q, resp, sizeof resp, &ms);
    return strstr(resp, text) != NULL;
}
/* a computer asks the port for the fax class: 1 OK, 0 another answer, -1 the port is not open */
static int fax_class(int port)
{
    static const char at[] = "AT+FCLASS=2.0\r";
    char got[400]; struct sockaddr_in sa; size_t n = 0; long from; int fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port); sa.sin_addr.s_addr = htonl(0x7F000001);
    if (connect(fd, (struct sockaddr *)(void *)&sa, sizeof sa) < 0) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    CHECK(write(fd, at, sizeof at - 1) == (ssize_t)sizeof at - 1);
    for (from = now, got[0] = 0; now - from < 500 && !strstr(got, "OK\r\n") && !strstr(got, "ERROR"); run_ms(1)) {
        /* telnet's zero octets would end the string */
        while (n < sizeof got - 1 && read(fd, got + n, 1) == 1) if (got[n]) got[++n] = 0;
    }
    close(fd);
    return strstr(got, "OK\r\n") != NULL;
}

static struct result { long tone1, tone2, tone2_sleepy, again[10], web_ms; } R[2];

static void start(const char *prog, const char *dir, int sleeps)
{
    const char *argv[60]; char conf[300], log[300], spec[LINES][320], err[CFG_ERR_MAX]; static cfg_t c; int n = 0, i; struct rlimit lim;
    cfg_default(&c);
    c.status_port = 8080; c.dns_relay = 0; c.ipv6 = 0; c.nat = 0; c.svc_netstalgia = 0;
    c.opts &= ~(CFG_OPT(CFG_OPT_STARTUP_REC) | CFG_OPT(CFG_OPT_WIDE_BAND)); c.port2.opts = c.opts;
    snprintf(conf, sizeof conf, "%s/ns_sleep.conf", dir); snprintf(log, sizeof log, "%s/ns_sleep.log", dir);
    CHECK_EQ_I(cfg_save(&c, conf, err, sizeof err), CFG_OK);
    argv[n++] = "v90d"; argv[n++] = "-c"; argv[n++] = conf;
    memset(L, 0, sizeof L);
    for (i = 0; i < LINES; i++) {
        struct sockaddr_un sa;
        memset(&sa, 0, sizeof sa); sa.sun_family = AF_UNIX;
        snprintf(sa.sun_path, sizeof sa.sun_path, "%.90s/line%d", dir, i);
        snprintf(spec[i], sizeof spec[i], "seq:%s", sa.sun_path);
        unlink(sa.sun_path);
        L[i].lis = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        CHECK(bind(L[i].lis, (struct sockaddr *)(void *)&sa, sizeof sa) == 0 && listen(L[i].lis, 1) == 0);
        L[i].raised = L[i].heard = L[i].wide = -1;
        restart(&L[i], 0);
        argv[n++] = "-l"; argv[n++] = spec[i];
    }
    argv[n++] = "-i"; argv[n++] = "lo"; argv[n++] = "-N"; argv[n++] = "/bin/false";
    argv[n++] = "-A"; argv[n++] = ""; argv[n++] = "-D"; argv[n++] = ""; argv[n++] = "-O"; argv[n++] = "";
    argv[n++] = "-b"; argv[n++] = ""; argv[n++] = "-f"; argv[n++] = ""; argv[n++] = "-z"; argv[n++] = ""; argv[n++] = "-u"; argv[n++] = "";
    argv[n++] = "-B"; argv[n++] = "/dev/null"; argv[n++] = "-F"; argv[n++] = "/dev/null"; argv[n] = NULL;
    dpid = fork();
    if (dpid == 0) {
        /* an ordinary user may lock less memory than the daemon needs: it runs unlocked */
        lim.rlim_cur = lim.rlim_max = 0; (void)setrlimit(RLIMIT_MEMLOCK, &lim);
        i = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600); dup2(i, 2); close(i);
        setenv("V90D_CLOCK0", "4294961296", 1);     /* wraps after 6 s, on hook */
        if (sleeps) setenv("V90D_LINE_SLEEPS", "1", 1); else unsetenv("V90D_LINE_SLEEPS");
        execv(prog, (char *const *)(void *)argv);
        _exit(127);
    }
    for (i = 0; i < LINES; i++) { L[i].fd = accept(L[i].lis, NULL, NULL); CHECK(L[i].fd >= 0); }
    dead = 0; now = 0; clock_gettime(CLOCK_MONOTONIC, &t0);
}

static void run(const char *prog, const char *dir, int sleeps)
{
    struct result *r = &R[sleeps]; long b[2], w, u, ms, t; int i, st;
    start(prog, dir, sleeps);
    run_ms(4000);
    CHECK_EQ_I(sleeping(), sleeps ? 2 : 0);

    /* nothing happens for three seconds */
    b[0] = L[0].blocks; b[1] = L[1].blocks; w = wakes();
    run_ms(3000);
    printf("  %s, on hook 3 s: %ld blocks, the daemon woken %ld times\n", sleeps ? "asleep" : "awake ", L[0].blocks + L[1].blocks - b[0] - b[1], wakes() - w);
    if (sleeps) { CHECK_EQ_I(L[0].blocks + L[1].blocks - b[0] - b[1], 0); CHECK(wakes() - w <= 5); }
    else CHECK(L[0].blocks - b[0] >= 295);

    /* the clock went on, and a page is answered as fast */
    u = uptime(&r->web_ms); t = now;
    CHECK(u >= 5 && u <= 9);
    run_ms(4000);
    CHECK(labs(uptime(&ms) - u - (now - t + 500) / 1000) <= 1);

    /* a pick-up; then the other line's, while the first is in use */
    r->tone1 = pick_up(0, 3);
    r->tone2 = pick_up(1, 3);
    hang_up(1);
    run_ms(2000);
    CHECK_EQ_I(L[1].p.asleep, sleeps); CHECK_EQ_I(L[0].p.asleep, 0);
    /* the second line sleeps beside the first */
    b[0] = L[0].blocks; b[1] = L[1].blocks;
    run_ms(1000);
    CHECK(L[0].blocks - b[0] >= 98);
    if (sleeps) CHECK_EQ_I(L[1].blocks - b[1], 0);
    /* line 2's serial port, switched on while line 1 is off hook, waits */
    CHECK(L[0].hook && !L[1].hook);
    post("line2", "port=2&serial_port=2218");
    run_ms(100);
    CHECK_EQ_I(fax_class(2218), -1);
    CHECK(page_has("/port2", "TCP port 2218 starts when the lines are free"));
    CHECK(page_has("/status2.json", "\"serial\":{\"state\":\"waiting\",\"tcp_port\":2218"));
    run_ms(2000);
    if (sleeps) CHECK_EQ_I(L[1].p.asleep, 1);
    r->tone2_sleepy = pick_up(1, 3);
    /* the line that counted the time goes, the other stays */
    hang_up(0); run_ms(2000);
    CHECK_EQ_I(L[0].p.asleep, sleeps); CHECK_EQ_I(L[1].p.asleep, 0);
    CHECK_EQ_I(fax_class(2218), -1);
    hang_up(1);
    for (t = now; now - t < 2000 && (i = fax_class(2218)) < 0; ) run_ms(1);
    CHECK_EQ_I(i, 1);
    run_ms(2000);
    CHECK_EQ_I(sleeping(), sleeps ? 2 : 0);
    /* on already: another number at once, during a call too */
    (void)pick_up(0, 3);
    post("line2", "port=2&serial_port=2219");
    run_ms(20);
    CHECK_EQ_I(fax_class(2219), 1); CHECK_EQ_I(fax_class(2218), -1);
    hang_up(0); run_ms(2000);

    /* picked up around the moment the line falls asleep */
    for (i = 0; i < 10; i++) {
        long s = L[0].sleeps;
        hang_up(0);
        (void)pick_up(0, 0); hang_up(0);        /* a line that has just been in use */
        for (t = now; L[0].sleeps == s && sleeps && now - t < 3000 && !dead; ) run_ms(1);
        run_ms(sleeps ? i * 4 : 1300 + i * 4);
        r->again[i] = pick_up(0, 3);
    }
    hang_up(0); run_ms(2000);

    /* a setting saved while the line sleeps reaches the driver; the line sleeps on */
    {
        static const char f[] = "wide_band=on";
        static char resp[100000]; char q[600];
        snprintf(q, sizeof q, "POST /settings HTTP/1.0\r\nHost: 127.0.0.1:8080\r\nOrigin: http://127.0.0.1:8080\r\n"
                 "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s", (int)sizeof f - 1, f);
        CHECK_EQ_I(L[0].wide, 0);
        http(q, resp, sizeof resp, &ms);
        CHECK(strstr(resp, " 303 ") != NULL);
        run_ms(100);
        CHECK_EQ_I(L[0].wide, 1);
        run_ms(2000);
        CHECK_EQ_I(L[0].p.asleep, sleeps);
    }
    CHECK_EQ_I((int)(L[0].p.underruns + L[1].p.underruns), 0);
    CHECK_EQ_I((int)(L[0].p.overruns + L[1].p.overruns), 0);

    /* a line that goes on in spite of the command is served as before */
    if (sleeps) {
        L[0].deaf = L[1].deaf = 1;
        t = pick_up(0, 3); hang_up(0); run_ms(3000);
        CHECK_EQ_I(L[0].p.asleep, 0);
        CHECK_EQ_I(pick_up(0, 3), t);
        CHECK_EQ_I((int)L[0].p.underruns, 0);
    }
    CHECK(!dead);
    /* the lines closed stop the daemon */
    for (i = 0; i < LINES; i++) { close(L[i].fd); close(L[i].lis); }
    CHECK(waitpid(dpid, &st, 0) == dpid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

/* A driver that does not know the command is asked once; one that is not
 * ready for it is asked again. An eventfd refuses a write of one octet with
 * EINVAL, a full pipe with EAGAIN. */
static void refusals(void)
{
    line_t l; int fd[2]; char b[4096];
    memset(&l, 0, sizeof l); memset(b, 0, sizeof b);
    l.dev = l.sleeps = 1; l.fd = eventfd(0, EFD_NONBLOCK);
    CHECK_EQ_I(line_sleep(&l), -1); CHECK_EQ_I(l.sleeps, 0);
    CHECK_EQ_I(line_sleep(&l), -1);
    close(l.fd);
    CHECK(pipe2(fd, O_NONBLOCK) == 0);
    while (write(fd[1], b, sizeof b) > 0) { }
    l.fd = fd[1]; l.sleeps = 1;
    CHECK_EQ_I(line_sleep(&l), -1); CHECK_EQ_I(l.sleeps, 1);
    close(fd[0]); close(fd[1]);
}

int main(int argc, char **argv)
{
    int s, i; struct ifreq ifr;
    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);
    s = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&ifr, 0, sizeof ifr); strcpy(ifr.ifr_name, "lo");
    ioctl(s, SIOCGIFFLAGS, &ifr); ifr.ifr_flags |= IFF_UP;
    CHECK_EQ_I(ioctl(s, SIOCSIFFLAGS, &ifr), 0);
    close(s);
    refusals();
    run(argv[1], argv[2], 0);
    run(argv[1], argv[2], 1);
    for (s = 0; s < 2; s++) {
        printf("  %s: dial tone after %ld ms, on line 2 beside a call %ld and %ld ms; page %ld ms; after a call", s ? "asleep" : "awake ",
               R[s].tone1, R[s].tone2, R[s].tone2_sleepy, R[s].web_ms);
        for (i = 0; i < 10; i++) printf(" %ld", R[s].again[i]);
        printf(" ms\n");
    }
    CHECK(R[1].tone1 <= R[0].tone1);
    CHECK(R[1].tone2 <= R[0].tone2);
    CHECK(R[1].tone2_sleepy <= R[0].tone2_sleepy);
    for (i = 0; i < 10; i++) CHECK(R[1].again[i] <= R[0].again[i]);
    CHECK(R[1].web_ms <= R[0].web_ms + 10);
    T_REPORT("ns_sleep");
}
