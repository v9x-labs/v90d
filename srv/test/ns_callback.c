/* Callback through the real daemon, in a private network namespace (run
 * through `unshare -Urn`, see the Makefile): v90d with two packet sockets as
 * its telephone lines, which sleep on hook as the driver's do and can ring, and
 * a computer with a modem on line 2. The user has to be called back: the first
 * callback is cancelled on the page, the second one is answered.
 *
 *   ns_callback PATH-TO-v90d SCRATCH-DIR */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "mlclient.h"
#include "config.h"
#include "line.h"

#define BLK 80
#define PEER2 0x0a404003u           /* the client's address on port 2 */

static int line_fd[2], dead;
static int asleep[2], rung[2];      /* the line gives no blocks (srv/line.h, line_sleep); ringing begun */
static uint8_t heard[2][BLK];       /* the daemon's last block on each line */

static void arrived(const uint8_t *p, size_t n) { (void)p; (void)n; (void)client_send; }     /* no IP packets here */

/* what the daemon says on a line: with wait its answer to a block, else what
 * is there already */
static void hear(int p, int wait)
{
    uint8_t m[256]; ssize_t n;
    for (;;) {
        n = recv(line_fd[p], m, sizeof m, wait ? 0 : MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && !wait && errno == EAGAIN) return;
        if (n <= 0) { dead = 1; return; }
        if (n == 1 && m[0] == 'z' && !wait && !P[p].off) { asleep[p] = 1; memset(heard[p], 0xff, BLK); }
        else if (n == 1 && m[0] == 's') asleep[p] = 0;
        else if (n == 1 && m[0] == 'R') rung[p]++;
        else if (n == BLK) { memcpy(heard[p], m, BLK); if (wait) return; }
    }
}
/* 10 ms of both lines, by the clock while they are on hook */
static void go(void)
{
    static const struct timespec block = { 0, 10000000 };
    uint8_t o[1 + BLK]; int p, k;
    if (!P[0].off && !P[1].off) nanosleep(&block, NULL);
    for (p = 0; p < 2 && !dead; p++) {
        o[0] = (uint8_t)(P[p].off | LINE_CAN_RING);
        for (k = 0; k < BLK; k++) {
            P[p].hear = v90m_g711_decode(0, heard[p][k]);
            client_sample(p);
            o[1 + k] = P[p].off ? v90m_g711_encode(0, P[p].say) : 0xff;
        }
        client_block(p);
        hear(p, 0);
        if (P[p].off) asleep[p] = 0;
        if (!asleep[p] && send(line_fd[p], o, sizeof o, 0) != (ssize_t)sizeof o) dead = 1;
    }
    for (p = 0; p < 2 && !dead; p++) if (!asleep[p]) hear(p, 1);
}
static void go_ms(int ms) { for (; ms > 0 && !dead; ms -= 10) go(); }

static char page[100000];
/* 1 when the answer to req has text */
static int http(const char *req, const char *text)
{
    struct sockaddr_in sa; int fd = socket(AF_INET, SOCK_STREAM, 0), i; size_t got = 0;
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(8080); sa.sin_addr.s_addr = htonl(0x7F000001);
    if (fd < 0 || connect(fd, (struct sockaddr *)(void *)&sa, sizeof sa) < 0 || write(fd, req, strlen(req)) < 0) { if (fd >= 0) close(fd); return 0; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    for (i = 0; i < 300 && !dead; i++) {
        ssize_t r = read(fd, page + got, sizeof page - 1 - got);
        if (r == 0) break;
        if (r > 0) got += (size_t)r; else go();
    }
    page[got] = 0; close(fd);
    return strstr(page, text) != NULL;
}
static int lines_say(const char *text) { return http("GET / HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n", text); }
/* The page says text within ms: the time, -1 = it did not. The daemon reads the
 * state of a call's PPP once a second of line time, so the page can have it up
 * to a second later. The requests themselves take line time too. */
static int says_within(const char *text, int ms)
{
    int t;
    for (t = 0; t <= ms && !dead; t += 50) { if (lines_say(text)) return t; go_ms(50); }
    return -1;
}
static int cancel(int call)
{
    char body[40], req[400];
    snprintf(body, sizeof body, "port=2&call=%d", call);
    snprintf(req, sizeof req, "POST /hangup HTTP/1.0\r\nHost: 127.0.0.1:8080\r\nOrigin: http://127.0.0.1:8080\r\n"
             "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s", (int)strlen(body), body);
    return http(req, " 303 ");
}

/* line 2 calls, logs in, and the server ends the call to call back */
static void call_in(void)
{
    int i;
    client_dial(1, V90M_MOD_V34, "5550123");
    for (i = 0; i < 6000 && !L[1].ended && !dead; i++) go();
    CHECK_EQ_I(L[1].login, 2); CHECK_EQ_I(L[1].ended, 1); CHECK_EQ_I(L[1].network, 0);
    P[1].off = 0; rung[0] = rung[1] = 0;
    go_ms(700);
}
static int rings_on(int p, int ms) { int t; for (t = 0; t < ms && !dead; t += 10) { go(); if (rung[p]) return t; } return -1; }
static int rings(int ms) { return rings_on(1, ms); }
/* the client's modem on line p takes the call */
static void picks_up(int p)
{
    int i;
    if (P[p].m) { v90m_destroy(P[p].m); v90m_async_destroy(P[p].a); }
    memset(&P[p], 0, sizeof P[p]); memset(&L[p], 0, sizeof L[p]);
    ppp_hdlc_rx_init(&L[p].rx, PPP_HDLC_BUF); modem(&P[p], V90M_ROLE_ANSWER, V90M_MOD_V34); P[p].off = 1;
    for (i = 0; i < 6000 && !L[p].ip && !dead; i++) go();
}

static int logged(const char *file, const char *text)
{
    static char t[200000]; size_t n; FILE *f = fopen(file, "r");
    if (!f) return 0;
    n = fread(t, 1, sizeof t - 1, f); t[n] = 0; fclose(f);
    return strstr(t, text) != NULL;
}

int main(int argc, char **argv)
{
    char conf[300], log[300], err[CFG_ERR_MAX]; char spec[2][300]; struct sockaddr_un un; static cfg_t c; int lis[2], i, st, s; pid_t pid; struct ifreq ifr; struct rlimit lim = { 0, 0 };
    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    memset(&ifr, 0, sizeof ifr); strcpy(ifr.ifr_name, "lo"); ifr.ifr_flags = IFF_UP;
    CHECK(ioctl(s, SIOCSIFFLAGS, &ifr) == 0); close(s);

    cfg_default(&c);
    c.auth = CFG_AUTH_LOGIN; c.logins = CFG_LOGIN_PAP; c.v42 = c.v42bis = 0; c.status_port = 8080;
    strcpy(c.line_number, "5550123"); c.rings = 1; c.svc_menu = 0;
    c.callback = 1; c.call_on = 1; strcpy(c.call_number[0], "201"); strcpy(c.call_number[1], "202");
    c.callback_number = CFG_BACKNUM_LINE; strcpy(c.call_also[0][0], "5550191");
    c.n_users = 1; strcpy(c.users[0].name, "alice"); strcpy(c.users[0].secret, "pw"); c.users[0].back = CFG_BACK_REQUIRED;
    c.ppp_local = 0x0a404001u; c.ppp_peer = 0x0a404002u; c.port2.ppp_peer = PEER2;
    snprintf(conf, sizeof conf, "%s/ns_callback.conf", argv[2]);
    snprintf(log, sizeof log, "%s/ns_callback.log", argv[2]);
    i = cfg_save(&c, conf, err, sizeof err); if (i != CFG_OK) { printf("  %s\n", err); return 1; }
    for (i = 0; i < 2; i++) {
        snprintf(spec[i], sizeof spec[i], "seq:%s/cb-line%d", argv[2], i);
        memset(&un, 0, sizeof un); un.sun_family = AF_UNIX;
        if (strlen(spec[i] + 4) >= sizeof un.sun_path) { printf("  the path of SCRATCH-DIR is too long\n"); return 1; }
        strcpy(un.sun_path, spec[i] + 4); unlink(un.sun_path);
        lis[i] = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        CHECK(bind(lis[i], (struct sockaddr *)(void *)&un, sizeof un) == 0 && listen(lis[i], 1) == 0);
    }
    pid = fork();
    if (pid == 0) {
        int l = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (l >= 0) dup2(l, 2);
        for (i = 3; i < 64; i++) close(i);
        setenv("V90D_LINE_SLEEPS", "1", 1);
        /* an ordinary user may lock less memory than the daemon needs: it runs unlocked */
        (void)setrlimit(RLIMIT_MEMLOCK, &lim);
        execl(argv[1], "v90d", "-c", conf, "-l", spec[0], "-l", spec[1], "-i", "lo", "-t", "ppp0", "-A", "", "-N", "/bin/false", "-D", "", (char *)NULL);
        _exit(127);
    }
    for (i = 0; i < 2; i++) { line_fd[i] = accept4(lis[i], NULL, NULL, SOCK_CLOEXEC); CHECK(line_fd[i] >= 0); close(lis[i]); unlink(spec[i] + 4); }
    memset(heard, 0xff, sizeof heard);
    client_reset(); K.multilink = 0;
    go_ms(2500);

    /* cancelled while it waits: a number of another call does nothing, and the line stays quiet */
    call_in();
    CHECK(lines_say("Waiting to call back alice"));
    CHECK(strstr(page, "value=Cancel") != NULL);
    (void)cancel(7); CHECK(lines_say("value=Cancel"));
    CHECK(cancel(2)); go_ms(100); CHECK(!lines_say("value=Cancel"));
    CHECK_EQ_I(rings(8000), -1); CHECK(logged(log, "cancelled here"));

    /* answered: the same user logs in on the line that rang */
    call_in();
    i = rings(8000); printf("  line 2 rings %.1f s after it was hung up\n", (i + 700) / 1000.0);
    CHECK(i >= 2000 && i < 4000); CHECK_EQ_I(rung[0], 0);
    CHECK(lines_say("Calling back alice"));
    picks_up(1);
    CHECK_EQ_I(L[1].login, 2); CHECK_EQ_I(L[1].ip, PEER2); CHECK_EQ_I(L[1].ended, 0);
    CHECK(says_within("Connected, called back alice", 5000) >= 0);
    P[1].off = 0; go_ms(1500); rung[1] = 0;
    CHECK(!lines_say("Connected, called back alice")); CHECK_EQ_I(rings(6000), -1);

    /* the client on line 2 gives a number of line 1, which is called */
    K.back = "555-0191"; call_in(); K.back = NULL;
    CHECK(lines_say("Waiting to call back alice at 555-0191 on line 1"));
    CHECK(rings_on(0, 8000) >= 0); CHECK_EQ_I(rung[1], 0);
    picks_up(0);
    CHECK_EQ_I(L[0].login, 2); CHECK_EQ_I(L[0].ip, c.ppp_peer); CHECK_EQ_I(L[0].ended, 0);
    CHECK(says_within("Connected, called back alice at 555-0191 on line 1", 5000) >= 0);
    CHECK(http("GET /ppp/log?port=1&call=1 HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n", "callback agreed in <a href=\"/ppp/log?port=2&amp;call=4\">line 2, call 4</a>"));
    CHECK(http("GET /ppp/log?port=2&call=4 HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n", "calls 555-0191 on line 1, the client&#39;s number; called back in <a href=\"/ppp/log?port=1&amp;call=1\">line 1, call 1</a>"));
    P[0].off = 0; go_ms(1500); rung[0] = rung[1] = 0; CHECK_EQ_I(rings_on(0, 6000), -1); CHECK_EQ_I(rung[1], 0);

    CHECK(!dead);
    kill(pid, SIGTERM);
    for (i = 0; i < 400 && !dead; i++) go();
    for (i = 0; i < 2; i++) close(line_fd[i]);
    CHECK_EQ_I(waitpid(pid, &st, 0), pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    T_REPORT("ns_callback");
}
