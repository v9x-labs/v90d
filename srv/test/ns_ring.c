/* A line on hook that sleeps (line_sleep) is rung like one that does not, in a
 * private network namespace (run through `unshare -Urn`, see the Makefile):
 * v90d with two telephone lines over packet sockets, and this program as the
 * line driver, with the driver's own pump (fw/drv/pump.c), its hook check
 * every 10 ms and its commands. Line 1 is rung from the web page with each
 * way to send a caller ID; the commands for ringing and polarity, their times
 * and the samples sent are compared. The voltages of the settings are read back
 * from a stand-in for the driver's attributes, mounted over /sys.
 *
 *   ns_ring PATH-TO-v90d SCRATCH-DIR [volts: these only] */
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
#include <sched.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "test.h"
#include "config.h"
#include "pump.h"
#include "line.h"
#include "cid.h"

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
    int      ring;              /* bits R V T */
    int      deaf;              /* a driver that takes the command and goes on */
} L[LINES];
static long now;                /* ms since the start */
static struct timespec t0;
static pid_t dpid;
static int dead, cid;

static uint8_t idle_of(int alaw) { return alaw ? 0xD5 : 0xFF; }
static void restart(struct port *l, int hook) { l->hook = hook; pump_start(&l->p, idle_of(l->alaw), LATENCY); l->fresh = 1; }

/* what a port did on hook, and when */
#define EVENTS 60
#define AUDIO  160000
static struct call { long at[EVENTS]; char what[EVENTS]; int n; long first; uint8_t tx[AUDIO]; long n_tx; } C[2][8], *rec;     /* one for each of format[] */
static void note(struct port *l, uint8_t c)
{
    if (l != &L[0] || !rec) return;
    if (rec->first < 0) rec->first = now;
    if (rec->n < EVENTS) { rec->at[rec->n] = now; rec->what[rec->n++] = (char)c; }
}

static void command(struct port *l, uint8_t c)
{
    if (c == 'u' || c == 'a') l->want_alaw = c == 'a';
    else if (c == 'w' || c == 'n') l->wide = c == 'w';
    else if (c == 'z') {
        /* asked for before the daemon has read the last block: that block tells it that the line is awake */
        if (l->blocks == l->answers && !l->hook && !l->fresh && l->want_alaw == l->alaw && !l->deaf) { pump_sleep(&l->p); l->sleeps++; }
    } else if (strchr("RrVvTt", c)) note(l, c);
    else if (c == 's') pump_wake(&l->p, idle_of(l->alaw), LATENCY);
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
    if (l == &L[0] && rec && rec->first >= 0) for (i = 0; i < CHUNK && rec->n_tx < AUDIO; i++) rec->tx[rec->n_tx++] = tx[i];
    if (pump_read(&l->p, b)) {
        l->fresh = 0; l->blocks++;
        n = (ssize_t)pump_block_out(l->hook, 0, b, out);
        out[0] |= LINE_CAN_RING;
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
static void start(const char *prog, const char *dir, int sleeps)
{
    const char *argv[60]; char conf[300], log[300], spec[LINES][320], err[CFG_ERR_MAX]; static cfg_t c; int n = 0, i; struct rlimit lim;
    cfg_default(&c);
    c.status_port = 8080; c.dns_relay = 0; c.ipv6 = 0; c.nat = 0; c.svc_netstalgia = 0; strcpy(c.call_number[0], "201"); strcpy(c.call_number[1], "202");
    c.opts &= ~(CFG_OPT(CFG_OPT_STARTUP_REC) | CFG_OPT(CFG_OPT_WIDE_BAND)); c.port2.opts = c.opts;
    snprintf(conf, sizeof conf, "%s/ns_ring.conf", dir); snprintf(log, sizeof log, "%s/ns_ring.log", dir);
    c.call_on = 1; c.call_rings = 8; c.cid_format = c.port2.cid_format = cid; c.cid_date = c.port2.cid_date = 0;
    strcpy(c.call_from, "5550123"); strcpy(c.call_name, "TEST");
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

static const int format[] = { CID_SDMF, CID_MDMF, CID_ETSI, CID_ETSI_PULSE, CID_ETSI_TONE, CID_ETSI_REVERSAL, CID_BT, CID_DTMF };
#define FORMATS ((int)(sizeof format / sizeof *format))

static void run(const char *prog, const char *dir, int sleeps, int k, int busy)
{
    static const char q[] = "POST /calling/dial HTTP/1.0\r\nHost: 127.0.0.1:8080\r\nOrigin: http://127.0.0.1:8080\r\n"
        "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: 17\r\n\r\nnumber=201&from=0";
    static char resp[100000]; long ms, t; int i, st;
    cid = format[k];
    start(prog, dir, sleeps);
    run_ms(2500);
    if (busy) { L[1].raw = 1; run_ms(2000); CHECK_EQ_I(L[1].p.asleep, 0); }
    CHECK_EQ_I(L[0].p.asleep, sleeps);
    while (now % 10 != 3 && !dead) run_ms(1);
    rec = &C[sleeps][k]; memset(rec, 0, sizeof *rec); rec->first = -1; t = now;
    http(q, resp, sizeof resp, &ms);
    CHECK(strstr(resp, " 303 ") != NULL);
    run_ms(8000);
    CHECK(rec->n >= 2);
    for (i = 0; i < rec->n; i++) rec->at[i] -= rec->first;
    rec->first -= t;
    rec = NULL;
    /* answered: the ringing ends, and the line sleeps again after the call */
    L[0].raw = 1; run_ms(500); hang_up(0); run_ms(2500);
    CHECK_EQ_I(L[0].p.asleep, sleeps);
    CHECK_EQ_I((int)L[0].p.underruns, 0);
    CHECK(!dead);
    for (i = 0; i < LINES; i++) { close(L[i].fd); close(L[i].lis); }
    CHECK(waitpid(dpid, &st, 0) == dpid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
}

#define DRIVERS "/sys/bus/platform/drivers"
#define DEVICE  DRIVERS "/v90line/5f00000.line/"
static const char *const attr[] = { "ring", "ring2", "standby", "standby2" };
static void volts_clear(void) { char p[120]; int i; for (i = 0; i < 4; i++) { FILE *f; snprintf(p, sizeof p, DEVICE "%s", attr[i]); f = fopen(p, "w"); CHECK(f != NULL); if (f) fclose(f); } }
/* what the daemon has written, "" = nothing */
static void volts_are(const char *a, const char *b, const char *c, const char *d)
{
    const char *want[4]; char p[120], t[20]; int i;
    want[0] = a; want[1] = b; want[2] = c; want[3] = d;
    for (i = 0; i < 4; i++) {
        FILE *f; snprintf(p, sizeof p, DEVICE "%s", attr[i]); f = fopen(p, "r"); t[0] = 0;
        if (f) { if (!fgets(t, sizeof t, f)) t[0] = 0; fclose(f); }
        t[strcspn(t, "\n")] = 0;
        if (strcmp(t, want[i])) printf("  %s is \"%s\", not \"%s\"\n", attr[i], t, want[i]);
        CHECK(!strcmp(t, want[i]));
    }
}
static void save(const char *page, const char *body)
{
    static char resp[100000]; char post[500]; long ms;
    snprintf(post, sizeof post, "POST %s HTTP/1.0\r\nHost: 127.0.0.1:8080\r\nOrigin: http://127.0.0.1:8080\r\n"
             "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s", page, (int)strlen(body), body);
    http(post, resp, sizeof resp, &ms); CHECK(strstr(resp, " 303 ") != NULL);
}
static int logged(const char *dir, const char *text)
{
    static char t[100000]; char p[300]; size_t n; FILE *f; snprintf(p, sizeof p, "%s/ns_ring.log", dir);
    f = fopen(p, "r"); if (!f) return 0;
    n = fread(t, 1, sizeof t - 1, f); t[n] = 0; fclose(f);
    return strstr(t, text) != NULL;
}
static void test_volts(const char *prog, const char *dir, int sleeps)
{
    int i, st;
    volts_clear(); cid = CID_MDMF;
    start(prog, dir, sleeps); run_ms(2500);
    volts_are("20", "20", "48", "48");
    CHECK(logged(dir, "port 1: can ring at 20 Hz, standby voltage 48 V")); CHECK(logged(dir, "port 2: can ring at 20 Hz, standby voltage 48 V"));
    volts_clear(); save("/line2", "port=2&standby_voltage=30"); run_ms(1000);
    volts_are("20", "20", "48", "30");
    CHECK(logged(dir, "port 2: can ring at 20 Hz, standby voltage 30 V"));
    /* the frequency of one line, the other keeps its own */
    volts_clear(); save("/line2", "port=2&ring_frequency=25"); run_ms(1000);
    volts_are("20", "25", "48", "30");
    CHECK(logged(dir, "port 2: can ring at 25 Hz, standby voltage 30 V")); CHECK(!logged(dir, "port 1: can ring at 25 Hz"));
    /* a line off hook gets them when it is on hook again */
    L[0].raw = 1; run_ms(1000); volts_clear();
    save("/line", "standby_voltage=38&ring_frequency=25"); run_ms(1000);
    volts_are("", "25", "", "30");
    hang_up(0); run_ms(3000);
    volts_are("25", "25", "38", "30");
    volts_clear(); save("/line", "ring_frequency=20"); run_ms(1000);
    volts_are("20", "25", "38", "30");
    for (i = 0; i < LINES; i++) { close(L[i].fd); close(L[i].lis); }
    CHECK(waitpid(dpid, &st, 0) == dpid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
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
    if (unshare(CLONE_NEWNS) || mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL) || mount("none", DRIVERS, "tmpfs", 0, NULL)
        || mkdir(DRIVERS "/v90line", 0700) || mkdir(DEVICE, 0700)) { perror("the attributes of the driver"); return 2; }
    test_volts(argv[1], argv[2], 0); test_volts(argv[1], argv[2], 1);
    if (argc > 3) T_REPORT("ns_ring, the voltages");
    for (i = 0; i < FORMATS; i++) {
        const struct call *a = &C[0][i], *b = &C[1][i]; long sound = 0, off; int j, same = 0;
        run(argv[1], argv[2], 0, i, i == 1); run(argv[1], argv[2], 1, i, i == 1);
        CHECK_EQ_I(a->n, b->n);
        CHECK(!memcmp(a->what, b->what, sizeof a->what));
        for (j = 0; j < a->n && j < b->n; j++) CHECK(labs(a->at[j] - b->at[j]) <= 1);
        for (j = 0; j < a->n_tx; j++) sound += a->tx[j] != 0xFF;
        /* the same sound, at the same time after the first command, to the step of the measurement */
        for (off = -16; off <= 16 && !same; off += 8)
            same = !memcmp(a->tx + 16, b->tx + 16 + off, AUDIO - 64 < a->n_tx - 64 ? AUDIO - 64 : (size_t)a->n_tx - 64);
        printf("  format %d%s: first command after %ld ms awake, %ld asleep; %.*s; %ld samples of sound, %s\n", format[i], i == 1 ? ", line 2 in use" : "",
               a->first, b->first, a->n, a->what, sound, same ? "the same" : "DIFFERENT");
        CHECK(same); CHECK(sound > 1000);
        CHECK(b->first <= a->first);
    }
    T_REPORT("ns_ring");
}
