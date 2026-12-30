/* Tests for the network time (ntpsvc.h): the servers chosen, ntpd started
 * and started again, its lines read, the states, the page's row and the
 * details. A shell script stands in for ntpd: it notes its arguments and
 * prints the lines of a file. The addresses are those kept for examples
 * (RFC 5737), the figures made up for the test. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/timex.h>
#include "test.h"
#include "waketest.h"

static struct timex kernel;
static int fake_adjtimex(struct timex *t) { *t = kernel; return 0; }
static time_t fake_now;
static time_t fake_time(time_t *t) { (void)t; return fake_now; }
static long fake_up;
static int fake_clock(clockid_t c, struct timespec *t) { (void)c; t->tv_sec = fake_up; t->tv_nsec = 0; return 0; }
#define adjtimex fake_adjtimex
#define time fake_time
#define clock_gettime fake_clock
#define NTPSVC_DHCP "build/ntp/servers"
#include "../ntpsvc.c"
#undef time
#undef clock_gettime

static char html[4096], text[4096];
static void take_text(const char *z) { take(z, strlen(z)); }
static void nap_ms(long ms) { struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&ts, NULL); }
static void put(const char *path, const char *z) { FILE *f = fopen(path, "w"); if (f) { fputs(z, f); fclose(f); } }
/* what the stand-in was started with, one start a line; the number of starts */
static char args[2048];
static int starts(void)
{
    FILE *f = fopen("build/ntp/args", "r");
    size_t n = f ? fread(args, 1, sizeof args - 1, f) : 0;
    int k = 0;
    if (f) fclose(f);
    args[n] = 0;
    for (n = 0; args[n]; n++) k += args[n] == '\n';
    return k;
}
static void fresh(void) { ntpsvc_stop(); unlink("build/ntp/args"); unlink(NTPSVC_DHCP); put("build/ntp/says", ""); memset(&kernel, 0, sizeof kernel); }
/* seconds as the main loop has them: called only when ntpsvc_wait() says so */
static uint32_t addr = 1, clock_ms;
static int calls;
static void seconds(int n)
{
    static wake_t w;
    while (n--) {
        clock_ms += 1000;
        ntpsvc_address(addr, "lan0");
        if (wake_step(&w, ntpsvc_wait, clock_ms)) { calls++; ntpsvc_poll(clock_ms); }
    }
}
static void until_started(void) { int i; for (i = 0; i < NTPSVC_AGAIN_S && job.pid == 0; i++) seconds(1); }
/* two seconds, in which the stand-in starts and what it printed is read */
static void settle(int n)
{
    int i;
    seconds(1);
    for (i = 0; i < 300 && starts() < n; i++) nap_ms(10);
    nap_ms(50);
    seconds(1);
}
static const char *item(void)
{
    sbuf_t b;
    sb_init(&b, html, sizeof html); ntpsvc_item(&b); CHECK(sb_end(&b) > 0);
    return html;
}
static const char *details(void) { CHECK(ntpsvc_text(NULL, text, sizeof text) > 0); return text; }
static int has(const char *z, const char *w) { int r = strstr(z, w) != NULL; if (!r) printf("    not there: %s\n    in: %s\n", w, z); return r; }

#define REPLY1 "ntpd: reply from 192.0.2.1: offset:+0.004000 delay:0.016000 status:0x24 strat:3 refid:0x0a0b0c0d rootdelay:0.002000 reach:0x01\n"
#define UPDATE "ntpd: update from:192.0.2.1 offset:+0.000300 delay:0.015000 jitter:0.002000 clock drift:-1.250ppm tc:4\n"

static void test_servers(void)
{
    cfg_t c;
    cfg_default(&c);
    fresh();
    /* none from DHCP: the preset one; DHCP names one: that alone */
    ntpsvc_apply(&c); settle(1); CHECK_EQ_I(starts(), 1);
    CHECK(!strcmp(args, "-n -dd -S /etc/ntp.script -p pool.ntp.org\n"));
    put(NTPSVC_DHCP, "192.0.2.1\n");
    seconds(NTPSVC_AGAIN_S); settle(2); CHECK_EQ_I(starts(), 2);
    CHECK(!strcmp(strchr(args, '\n'), "\n-n -dd -S /etc/ntp.script -p 192.0.2.1\n"));
    ntpsvc_stop(); fresh();
    /* emptied by the user: nothing runs, and the page says why */
    c.ntp_server[0][0] = 0;
    ntpsvc_apply(&c); seconds(40);
    CHECK_EQ_I(starts(), 0); CHECK(has(item(), "Unsynchronized: no time server set")); CHECK(has(html, "Not set"));
    /* typed ones, while DHCP names none */
    strcpy(c.ntp_server[1], "ntp.example.net");
    ntpsvc_apply(&c); addr = 0; seconds(40); nap_ms(50); CHECK_EQ_I(starts(), 0); addr = 1;     /* no address yet */
    settle(1); CHECK_EQ_I(starts(), 1);
    CHECK(!strcmp(args, "-n -dd -S /etc/ntp.script -p ntp.example.net\n"));
    CHECK(has(item(), "> Unsynchronized"));
    /* DHCP's before them, addresses only, four at most */
    put(NTPSVC_DHCP, "192.0.2.1 -w bad;name 192.0.2.300 192.0.2.2\n192.0.2.3 192.0.2.4 192.0.2.5\n");
    seconds(NTPSVC_AGAIN_S); settle(2); CHECK_EQ_I(starts(), 2);
    CHECK(has(args, "\n-n -dd -S /etc/ntp.script -p 192.0.2.1 -p 192.0.2.2 -p 192.0.2.3 -p 192.0.2.4\n"));
    seconds(5); CHECK_EQ_I(starts(), 2);
    /* others with a new address: at once */
    put(NTPSVC_DHCP, "192.0.2.7\n"); addr = 2; settle(3); CHECK_EQ_I(starts(), 3);
    CHECK(has(args, " -p 192.0.2.7\n"));
    /* DHCP's left aside, and the time for the local network */
    c.ntp = CFG_NTP_SERVERS; c.ntp_serve = 1; strcpy(c.ntp_server[0], "192.0.2.9");
    ntpsvc_apply(&c); settle(4); CHECK_EQ_I(starts(), 4);
    CHECK(has(args, "\n-n -dd -S /etc/ntp.script -l -I lan0 -p 192.0.2.9 -p ntp.example.net\n"));
    /* off */
    c.ntp = CFG_NTP_OFF; ntpsvc_apply(&c); CHECK(job.pid == 0 && ntpsvc_fd() < 0 && !ntpsvc_on()); calls = 0; seconds(40); CHECK_EQ_I(calls, 0); CHECK_EQ_I(starts(), 4);
    CHECK(has(item(), "NTP off")); CHECK(!strstr(html, "last answer"));
}

static void test_again(void)
{
    cfg_t c;
    pid_t pid;
    cfg_default(&c); c.ntp = CFG_NTP_SERVERS; strcpy(c.ntp_server[0], "ntp.example.net");
    /* no question sent: again after 30 s; one sent: left alone */
    fresh(); ntpsvc_apply(&c); settle(1);
    seconds(NTPSVC_AGAIN_S - 2); CHECK_EQ_I(starts(), 1);
    put("build/ntp/says", "ntpd: sending query to 192.0.2.1\n");
    seconds(1); settle(2); CHECK_EQ_I(starts(), 2);
    calls = 0; seconds(100); nap_ms(50); CHECK_EQ_I(starts(), 2);
    CHECK(calls <= 4);                  /* a look every 30 s and no more */
    /* ended: again, and nothing left of its state */
    take_text(REPLY1); CHECK(has(item(), "Synchronizing"));
    pid = job.pid; kill(pid, SIGKILL); nap_ms(100);
    seconds(1); CHECK(job.pid == 0 && ntpsvc_fd() < 0); CHECK(has(item(), "> Unsynchronized"));
    until_started(); settle(3); CHECK_EQ_I(starts(), 3); CHECK(job.pid > 0 && job.pid != pid);
    CHECK(has(item(), "Unsynchronized"));
    kill(job.pid, SIGKILL); nap_ms(100);
    seconds(NTPSVC_AGAIN_S - 3); nap_ms(50); CHECK_EQ_I(starts(), 3);       /* ended soon after its start: not at once */
    /* what it said before it ended is still there, until a server answers */
    put("build/ntp/says", "ntpd: cannot do it\n");
    seconds(3); settle(4); CHECK_EQ_I(starts(), 4);
    CHECK(has(details(), "Message        cannot do it\n"));
    kill(job.pid, SIGKILL); nap_ms(100); seconds(1); CHECK(job.pid == 0);
    CHECK(has(details(), "Message        cannot do it\n"));
    take_text(REPLY1); CHECK(has(details(), "Message        -\n"));
}

static void test_states(void)
{
    cfg_t c;
    cfg_default(&c); c.ntp = CFG_NTP_SERVERS; strcpy(c.ntp_server[0], "192.0.2.1"); strcpy(c.ntp_server[1], "192.0.2.2");
    fresh(); ntpsvc_apply(&c); settle(1);
    kernel.status = STA_UNSYNC;
    take_text("ntpd: sending query to 192.0.2.1\nntpd: timed out waiting for 192.0.2.2, reach 0x00, next query in 2s\n");
    CHECK(has(item(), "> Unsynchronized"));
    /* a line in pieces */
    take_text("ntpd: reply from 192.0.2.1: off"); CHECK(has(item(), "> Unsynchronized"));
    take_text("set:+0.004000 delay:0.016000 status:0x24 strat:3 refid:0x0a0b0c0d rootdelay:0.002000 reach:0x01\n");
    CHECK(has(item(), "dot fair\"></i> Synchronizing"));
    details();
    CHECK(!strncmp(text, "NTP: Synchronizing\n", 19));
    CHECK(has(text, "Server 192.0.2.1\n  Offset         +0.004000 s\n  Delay          0.016000 s\n  Stratum        3\n"));
    CHECK(has(text, "  Root delay     0.002000 s\n  Reach          0x01\n"));
    CHECK(has(text, "Server 192.0.2.2\n  Offset         -\n") && has(text, "reach 0x00, next query in 2s"));
    CHECK(has(text, "Last update\n  Server         -\n  Offset         -\n  Delay          -\n  Jitter         -\n  Correction     -\n"));
    CHECK(has(text, "Set            -\n"));
    /* the clock set in one step */
    take_text("ntpd: setting time to 2026-12-29 12:00:00.000000 (offset +1796000000.500000s)\nntp.script: step\n");
    CHECK(has(details(), "Set            2026-12-29 12:00:00.000000 (offset +1796000000.500000s)\n"));
    CHECK(has(item(), "Synchronizing, last answer 0 s ago"));
    /* the first update: Synchronized, while the kernel still holds the clock's speed */
    kernel.status = STA_UNSYNC | STA_PLL | STA_FREQHOLD;
    take_text(REPLY1); take_text(UPDATE);
    CHECK(has(item(), "dot good\"></i> Synchronized with 192.0.2.1, offset +0.000300 s, last answer 0 s ago"));
    CHECK(has(details(), "Status         193 PLL FREQHOLD UNSYNC\n") && has(text, "Last answer    0 s ago\n") && has(text, "Last answer    -\n"));
    fake_up += 119; CHECK(has(item(), ", last answer 119 s ago"));
    fake_up += 1; CHECK(has(item(), ", last answer 2 min ago"));
    /* the other server's answer is not the named one's */
    take_text("ntpd: reply from 192.0.2.2: offset:+0.005000 delay:0.016000 status:0x24 strat:3\n"); CHECK(has(item(), ", last answer 2 min ago"));
    fake_up += 7079; CHECK(has(item(), ", last answer 119 min ago"));
    fake_up += 1; CHECK(has(item(), ", last answer 2 h ago"));
    take_text(REPLY1); CHECK(has(item(), ", last answer 0 s ago"));
    kernel.status = STA_UNSYNC | STA_PLL; kernel.freq = -81920;     /* -1.25 ppm */
    fake_now = 1798545600; zone_set("IST-5:30");
    CHECK(has(item(), "2026-12-29 17:30:00 IST (UTC+05:30)<br><i class=\"dot good\"></i> Synchronized with 192.0.2.1, offset +0.000300 s"));
    CHECK(has(html, "href=/ntp.txt data-pop"));
    zone_set("NST3:30"); CHECK(has(item(), "NST (UTC-03:30)")); zone_set("");
    CHECK(has(item(), "12:00:00 UTC<br>"));
    CHECK(has(details(), "Last update\n  Server         192.0.2.1\n  Offset         +0.000300 s\n  Delay          0.015000 s\n  Jitter         0.002000 s\n  Correction     -1.250ppm\n"));
    CHECK(has(text, "Kernel\n  Correction     -1.2 ppm\n  Status         65 PLL UNSYNC\n"));
    /* a step, and no answers any more */
    take_text("ntpd: setting time to 2026-12-29 12:00:02.000000 (offset +2.000000s)\n"); CHECK(has(item(), "Synchronizing"));
    take_text(UPDATE); CHECK(has(item(), "> Synchronized"));
    fake_up += 32400; take_text("ntp.script: unsync\n"); CHECK(has(item(), "> Unsynchronized, last answer 9 h ago"));
    /* why there is no answer; gone with the next good one */
    take_text("ntpd: reply from 192.0.2.1: peer is unsynced\n"); CHECK(has(details(), "peer is unsynced"));
    take_text(REPLY1); CHECK(!strstr(details(), "peer is unsynced"));
    take_text("ntpd: bad address 'ntp.example.net'\n"); CHECK(has(details(), "Message        bad address 'ntp.example.net'\n"));
}

/* lines that are too long, of other programs, of more servers than there is
 * room for; control characters */
static void test_noise(void)
{
    static char big[3000];
    int i;
    char z[200];
    memset(big, 'x', sizeof big - 2); memcpy(big, "ntpd: reply from ", 17); big[sizeof big - 2] = '\n';
    take_text(big); take_text("\n\n"); take_text("ntpd: \n"); take_text("ntpd: reply from\nntpd: update from:\nntp.script:\nntp.script: \n");
    take_text("ntpd: bad \x01\x1b[2J address\n"); CHECK(!strchr(details(), 0x1b));
    for (i = 1; i < 30; i++) { snprintf(z, sizeof z, "ntpd: reply from 198.51.100.%d: offset:+0.1 delay:0.1\n", i); take_text(z); }
    CHECK(ntpsvc_text(NULL, text, sizeof text) > 0);
    CHECK(ntpsvc_text(NULL, text, 40) < 40);
    for (i = 0; i < 200000; i++) { char ch = "ntpd: reply from:,1.\n \x80""0ofset"[rand() % 28]; take(&ch, 1); }
    CHECK(ntpsvc_text(NULL, text, sizeof text) > 0); item();
}

int main(void)
{
    char path[1024], cwd[512];
    signal(SIGPIPE, SIG_IGN);
    mkdir("build/ntp", 0755);
    put("build/ntp/ntpd", "#!/bin/sh\necho \"$*\" >> build/ntp/args\ncat build/ntp/says\nexec sleep 60\n");
    chmod("build/ntp/ntpd", 0755);
    CHECK(getcwd(cwd, sizeof cwd) != NULL);
    snprintf(path, sizeof path, "%s/build/ntp:%s", cwd, getenv("PATH")); setenv("PATH", path, 1);
    test_servers(); test_again(); test_states(); test_noise();
    ntpsvc_stop(); CHECK(job.pid == 0);
    T_REPORT("test_ntpsvc");
}
