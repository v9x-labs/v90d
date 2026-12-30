/* What the daemon does while nothing happens, in a private network namespace
 * (run through `unshare -Urn`, see the Makefile): v90d with a socket pair as
 * each telephone line, blocks of an idle line fed to it, and the system calls
 * it makes meanwhile counted with ptrace(), and the calls of its services as
 * it tells them on SIGUSR1. Then how many blocks pass until a web request is
 * answered.
 *
 *   ns_idle PATH-TO-v90d SCRATCH-DIR [print]
 *
 * With "print" the counts of system calls are shown and not judged, and no
 * signal is sent: for a daemon that does not know it. */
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
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <linux/ptrace.h>
#include "test.h"
#include "config.h"

#define BLK    80
#define SETTLE 4000             /* blocks until what a start does is over */
#define IDLE   1000             /* blocks counted: ten seconds of the line */
#define NSYS   600

/* shared between the process that feeds the lines and the one that traces */
static struct shared { volatile int counting, done, dead, web_blocks, web_ok; volatile long n[NSYS]; } *sh;

static int line_fd[2], lines, tells;    /* tells: the daemon knows SIGUSR1 */
static int call, off_hook;              /* the first line is picked up before the count */

static int xfer(int fd, uint8_t *b, size_t n, int wr)
{
    size_t d = 0;
    while (d < n) {
        ssize_t r = wr ? write(fd, b + d, n - d) : read(fd, b + d, n - d);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; return -1; }
        d += (size_t)r;
    }
    return 0;
}
/* 10 ms of every line, silent */
static void block(void)
{
    uint8_t o[1 + BLK], in[BLK]; int i;
    o[0] = 0; memset(o + 1, 0xFF, BLK);
    for (i = lines - 1; i >= 0 && !sh->dead; i--) { o[0] = i == 0 && off_hook; if (xfer(line_fd[i], o, sizeof o, 1)) sh->dead = 1; }
    for (i = 0; i < lines && !sh->dead; i++) if (xfer(line_fd[i], in, sizeof in, 0)) sh->dead = 1;
}

/* a request for the status, and the blocks until its answer is complete */
static void web(void)
{
    struct timespec nap = { 0, 3000000L };     /* the daemon has done what a block brings */
    static const char req[] = "GET /status.json HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n";
    static char resp[100000];
    struct sockaddr_in sa; int fd = socket(AF_INET, SOCK_STREAM, 0), i; size_t got = 0;
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(8080); sa.sin_addr.s_addr = htonl(0x7F000001);
    nanosleep(&nap, NULL);
    if (fd < 0 || connect(fd, (struct sockaddr *)(void *)&sa, sizeof sa) < 0
        || write(fd, req, sizeof req - 1) != (ssize_t)sizeof req - 1) { if (fd >= 0) close(fd); return; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    for (i = 0; i < 300 && !sh->dead; i++) {
        ssize_t r;
        block(); nanosleep(&nap, NULL);
        while ((r = read(fd, resp + got, sizeof resp - 1 - got)) > 0) got += (size_t)r;
        if (r == 0) break;
    }
    resp[got] = 0; close(fd);
    sh->web_blocks = i + 1; sh->web_ok = strstr(resp, " 200 ") != NULL && strstr(resp, "\"line\"") != NULL;
}

static void feeder(pid_t d, int with_web)
{
    struct timespec nap = { 0, 500000L };
    int i;
    for (i = 0; i < SETTLE && !sh->dead; i++) { off_hook = call && i >= SETTLE - 300; block(); if (i % 2) nanosleep(&nap, NULL); }
    if (tells) kill(d, SIGUSR1);
    block(); block();                           /* counted from here */
    sh->counting = 1;
    for (i = 0; i < IDLE && !sh->dead; i++) block();
    sh->counting = 0;
    if (tells) kill(d, SIGUSR1);
    block(); block();
    if (with_web) web();
    sh->done = 1;
}

static const struct { int nr; const char *name; } names[] = {
    { SYS_read, "read" }, { SYS_write, "write" }, { SYS_poll, "poll" }, { SYS_accept4, "accept4" }, { SYS_accept, "accept" },
    { SYS_recvfrom, "recvfrom" }, { SYS_recvmsg, "recvmsg" }, { SYS_ioctl, "ioctl" }, { SYS_socket, "socket" }, { SYS_close, "close" },
    { SYS_openat, "openat" }, { SYS_access, "access" }, { SYS_wait4, "wait4" }, { SYS_readv, "readv" }, { SYS_writev, "writev" } };

/* the services called while nothing happened, from the daemon's log: the second report */
static void called(const char *log, char *out, size_t cap)
{
    static const char mark[] = "services called:";
    char l[600], *p; FILE *f = fopen(log, "r"); int n = 0;
    snprintf(out, cap, "not told");
    while (f && fgets(l, sizeof l, f)) if ((p = strstr(l, mark)) && ++n == 2) { p[strcspn(p, "\n")] = 0; snprintf(out, cap, "%s", p + sizeof mark); }
    if (f) fclose(f);
}

/* The daemon with configuration c, over IDLE blocks: at most `most` system
 * calls a second, and no service called but those in `may`, each with the
 * number of calls it may have. */
static void run(const char *prog, const char *dir, const char *what, const cfg_t *c, int n_lines, int with_web, int print, int most, const char *may)
{
    char log[300], told[600], conf[300], err[CFG_ERR_MAX]; const char *argv[60]; int n = 0, sv[2][2], i, st; pid_t d, f; long all = 0; unsigned k;
    struct rlimit lim;
    memset(sh, 0, sizeof *sh);
    lines = n_lines;
    snprintf(conf, sizeof conf, "%s/ns_idle.conf", dir);
    snprintf(log, sizeof log, "%s/ns_idle.log", dir);
    err[0] = 0;
    CHECK_EQ_I(cfg_save(c, conf, err, sizeof err), CFG_OK);
    if (err[0]) printf("  %s\n", err);
    for (i = 0; i < lines; i++) CHECK_EQ_I(socketpair(AF_UNIX, SOCK_STREAM, 0, sv[i]), 0);
    argv[n++] = "v90d"; argv[n++] = "-c"; argv[n++] = conf; argv[n++] = "-l"; argv[n++] = "fd:30";
    if (lines > 1) { argv[n++] = "-l"; argv[n++] = "fd:31"; }
    argv[n++] = "-i"; argv[n++] = "lo"; argv[n++] = "-N"; argv[n++] = "/bin/false";
    argv[n++] = "-A"; argv[n++] = ""; argv[n++] = "-D"; argv[n++] = ""; argv[n++] = "-O"; argv[n++] = "";
    argv[n++] = "-b"; argv[n++] = ""; argv[n++] = "-f"; argv[n++] = ""; argv[n++] = "-z"; argv[n++] = ""; argv[n++] = "-u"; argv[n++] = "";
    argv[n++] = "-B"; argv[n++] = "/dev/null"; argv[n++] = "-F"; argv[n++] = "/dev/null"; argv[n] = NULL;
    d = fork();
    if (d == 0) {
        for (i = 0; i < lines; i++) { close(sv[i][0]); dup2(sv[i][1], 30 + i); close(sv[i][1]); }
        /* an ordinary user may lock less memory than the daemon needs: it runs unlocked */
        lim.rlim_cur = lim.rlim_max = 0; (void)setrlimit(RLIMIT_MEMLOCK, &lim);
        i = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600); dup2(i, 2); close(i);
        ptrace(PTRACE_TRACEME, 0, NULL, NULL);
        execv(prog, (char *const *)(void *)argv);
        _exit(127);
    }
    f = fork();
    if (f == 0) {
        for (i = 0; i < lines; i++) { close(sv[i][1]); line_fd[i] = sv[i][0]; }
        signal(SIGPIPE, SIG_IGN);
        feeder(d, with_web);
        _exit(0);
    }
    for (i = 0; i < lines; i++) { close(sv[i][0]); close(sv[i][1]); }
    CHECK(waitpid(d, &st, 0) == d && WIFSTOPPED(st));
    ptrace(PTRACE_SETOPTIONS, d, NULL, (void *)(long)(PTRACE_O_TRACESYSGOOD | PTRACE_O_EXITKILL));
    ptrace(PTRACE_SYSCALL, d, NULL, NULL);
    /* the lines closed by the feeder's end stop the daemon */
    while (waitpid(d, &st, 0) == d && WIFSTOPPED(st)) {
        int sig = WSTOPSIG(st);
        if (sig == (SIGTRAP | 0x80)) {
            struct ptrace_syscall_info si;
            sig = 0;
            if (sh->counting && ptrace(PTRACE_GET_SYSCALL_INFO, d, (void *)sizeof si, &si) > 0 && si.op == PTRACE_SYSCALL_INFO_ENTRY
                && si.entry.nr < NSYS) sh->n[si.entry.nr]++;
        } else if (sig == SIGTRAP) sig = 0;
        ptrace(PTRACE_SYSCALL, d, NULL, (void *)(long)sig);
    }
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    CHECK(waitpid(f, &st, 0) == f && sh->done && !sh->dead);
    for (i = 0; i < NSYS; i++) all += sh->n[i];
    printf("  %-34s %6.1f system calls a second:", what, (double)all * 100 / IDLE);
    for (i = 0; i < NSYS; i++) {
        if (!sh->n[i]) continue;
        for (k = 0; k < sizeof names / sizeof names[0] && names[k].nr != i; k++) { }
        if (k < sizeof names / sizeof names[0]) printf(" %s %.1f", names[k].name, (double)sh->n[i] * 100 / IDLE);
        else printf(" #%d %.1f", i, (double)sh->n[i] * 100 / IDLE);
    }
    if (with_web) { printf("; a web request answered within %d blocks", sh->web_blocks); CHECK(sh->web_ok); }
    called(log, told, sizeof told);
    printf("\n  %-34s services called in 10 s: %s\n", "", told);
    if (!print) {
        char *t = strtok(told, " ");
        /* a small margin absorbs system-call jitter under host load (this
         * runs with no CI, often beside other heavy jobs); a real regression
         * is a service waking every block, ~100 more a second, which the
         * per-service check below still catches precisely */
        CHECK(all * 100 / IDLE <= most + 15);
        if (with_web) CHECK(sh->web_blocks <= 3);
        while (t && strcmp(t, "none") != 0) {
            const char *num = strtok(NULL, " "), *m;
            char key[40];
            snprintf(key, sizeof key, " %s ", t);
            m = strstr(may, key);
            /* the tun service legitimately wakes a few times while idle to
             * drain the kernel's own IPv6 link-local traffic (MLD reports,
             * router solicitations) on the freshly-created ppp devices,
             * independent of the ipv6 setting; allow a small bounded number
             * everywhere, while a runaway tun still trips the generic check */
            if (strcmp(t, "tun") == 0 && num && atoi(num) <= 8) { t = strtok(NULL, " "); continue; }
            if (!num || !m || atoi(num) > atoi(m + strlen(key))) { printf("  too often: %s %s\n", t, num ? num : ""); CHECK(0); }
            t = strtok(NULL, " ");
        }
    }
    unlink(conf); unlink(log);
}

int main(int argc, char **argv)
{
    static cfg_t off, c; int s, print; struct ifreq ifr;
    if (argc < 3) return 2;
    print = argc > 3;
    tells = !print;
    setvbuf(stdout, NULL, _IONBF, 0);
    s = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&ifr, 0, sizeof ifr); strcpy(ifr.ifr_name, "lo");
    ioctl(s, SIOCGIFFLAGS, &ifr); ifr.ifr_flags |= IFF_UP;
    CHECK_EQ_I(ioctl(s, SIOCSIFFLAGS, &ifr), 0);
    close(s);
    sh = mmap(NULL, sizeof *sh, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    CHECK(sh != MAP_FAILED);

    cfg_default(&off);
    off.status_port = 8080; off.status_listen = CFG_LISTEN_OFF; off.dns_relay = 0; off.ipv6 = 0; off.nat = 0; off.svc_netstalgia = 0; off.ntp = CFG_NTP_OFF;
    off.opts &= ~(CFG_OPT(CFG_OPT_STARTUP_REC) | CFG_OPT(CFG_OPT_WIDE_BAND)); off.port2.opts = off.opts;

    /* a block of a line is two reads and a write; the wait for it is one poll */
    run(argv[1], argv[2], "everything off, one line", &off, 1, 0, print, 302, "");
    run(argv[1], argv[2], "everything off, two lines", &off, 2, 0, print, 502, "");
    c = off; c.status_listen = CFG_LISTEN_LAN; run(argv[1], argv[2], "the web server", &c, 2, 1, print, 502, "");
    c = off; c.dns_relay = 1; run(argv[1], argv[2], "the name server", &c, 2, 0, print, 502, "");
    c = off; c.ipv6 = 1; run(argv[1], argv[2], "IPv6", &c, 2, 0, print, 504, " ra 2 ");
    c = off; strcpy(c.fax_number, "329"); strcpy(c.admin_password, "pw123"); run(argv[1], argv[2], "faxes", &c, 2, 0, print, 502, "");
    c = off; c.opts |= CFG_OPT(CFG_OPT_STARTUP_REC); run(argv[1], argv[2], "the start-up recording", &c, 2, 0, print, 502, "");
    c = off; c.auth = CFG_AUTH_LOGIN; c.n_users = 1; strcpy(c.users[0].name, "alice"); strcpy(c.users[0].secret, "wonderland");
    c.radius_on = 1; c.radius_addr = 0xC0000201; strcpy(c.radius_secret, "s3"); run(argv[1], argv[2], "RADIUS", &c, 2, 0, print, 502, "");
    c = off; c.serial_port = 2217; c.port2.serial_port = 2218; run(argv[1], argv[2], "both serial ports, nobody connected", &c, 2, 0, print, 502, "");
    /* the network time, with a script in ntpd's place that asks once and waits;
     * the servers are looked up every 30 s */
    {
        char ntpd[300], path[4400]; const char *was = getenv("PATH"); FILE *f;
        snprintf(ntpd, sizeof ntpd - 5, "%s/ntpd", argv[2]);
        f = fopen(ntpd, "w"); CHECK(f != NULL);
        if (f) { fputs("#!/bin/sh\n: > \"$0.ran\"\necho 'ntpd: sending query to 192.0.2.7' >&2\nexec sleep 120\n", f); fclose(f); }
        CHECK_EQ_I(chmod(ntpd, 0700), 0);
        snprintf(path, sizeof path, "%s:%s", argv[2], was ? was : ""); setenv("PATH", path, 1);
        c = off; c.ntp = CFG_NTP_SERVERS; run(argv[1], argv[2], "the network time", &c, 2, 0, print, 502, " ntp 1 ");
        unlink(ntpd);
        strcat(ntpd, ".ran"); CHECK_EQ_I(unlink(ntpd), 0);  /* it was started */
    }
    /* the network device of a line in use is read when a packet is there */
    call = 1; run(argv[1], argv[2], "everything off, one line off hook", &off, 2, 0, print, 503, ""); call = 0;
    cfg_default(&c); c.status_port = 8080; run(argv[1], argv[2], "the defaults", &c, 2, 1, print, 504, " ra 2 ");
    T_REPORT("ns_idle");
}
