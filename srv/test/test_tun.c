/* Tests for the frames tun.c writes on a terminal (the PPP way, without a
 * TUN driver: the OBi200): a frame the terminal cannot take whole is
 * finished later, never waited for and never cut short. A pseudo-terminal
 * stands for the kernel's PPP channel; nothing reads it but the test. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include "test.h"
#include "tun.h"

#define FRAME 2500
#define FRAMES 24

static long now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000000L + ts.tv_nsec / 1000L;
}

static uint8_t want[FRAMES * FRAME + 262144], got[sizeof want];
static size_t n_want, n_got;
static tun_tail_t tail;

/* what the terminal has for the other side, up to max octets */
static void take(int s, size_t max)
{
    ssize_t r;
    while (max && n_got < sizeof got && (r = read(s, got + n_got, max < sizeof got - n_got ? max : sizeof got - n_got)) > 0) {
        n_got += (size_t)r; max -= (size_t)r;
    }
}

/* Made-up files as sysfs has them, for if_jack. */
static char sys[] = "/tmp/v90d-sys-XXXXXX";
static const char *const sys_dirs[] = { "class", "class/net", "class/net/eth0", "class/net/eth0/phydev",
                                        "devices", "devices/platform", "devices/platform/jacks" };
static void put(const char *file, const char *text)
{
    char path[160];
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", sys, file);
    if (!text) { unlink(path); return; }
    f = fopen(path, "w");
    CHECK(f && fputs(text, f) >= 0 && fclose(f) == 0);
}
static void sys_dir(int i, int make)
{
    char path[160];
    snprintf(path, sizeof path, "%s/%s", sys, sys_dirs[i]);
    CHECK((make ? mkdir(path, 0700) : rmdir(path)) == 0);
}
static void jack(const char *name, int link, int mbps, int full)
{
    int m = -1, f = -1;
    CHECK_EQ_I(if_jack(sys, "eth0", name, &m, &f), link);
    CHECK_EQ_I(m, mbps); CHECK_EQ_I(!!f, full);
}
static void test_jacks(void)
{
    int i;
    CHECK(mkdtemp(sys) != NULL);
    jack("lan", -1, 0, 0);                                      /* nothing there */
    for (i = 0; i < 3; i++) sys_dir(i, 1);
    put("class/net/eth0/carrier", "1\n"); put("class/net/eth0/speed", "1000\n"); put("class/net/eth0/duplex", "full\n");
    jack("lan", -1, 0, 0);                                      /* a fixed link to a switch: no PHY */
    sys_dir(3, 1);
    jack("lan", 1, 1000, 1); jack("wan", -1, 0, 0);
    put("class/net/eth0/speed", "10\n"); put("class/net/eth0/duplex", "half\n");
    jack("lan", 1, 10, 0);
    put("class/net/eth0/speed", "-1\n"); put("class/net/eth0/duplex", "unknown\n");
    jack("lan", 1, 0, 0);
    put("class/net/eth0/carrier", "0\n");
    jack("lan", 0, 0, 0);
    put("class/net/eth0/carrier", NULL);                        /* the interface is not up */
    jack("lan", -1, 0, 0);
    /* a driver for the jacks goes before the interface */
    for (i = 4; i < 7; i++) sys_dir(i, 1);
    put("devices/platform/jacks/lan", "1000 full\n"); put("devices/platform/jacks/wan", "down\n");
    jack("lan", 1, 1000, 1); jack("wan", 0, 0, 0);
    put("devices/platform/jacks/lan", "unknown\n"); put("devices/platform/jacks/wan", "100 half\n");
    jack("lan", -1, 0, 0); jack("wan", 1, 100, 0);
    put("devices/platform/jacks/lan", "0 half\n");
    jack("lan", 1, 0, 0);
    put("devices/platform/jacks/lan", NULL); put("devices/platform/jacks/wan", NULL);
    put("class/net/eth0/speed", NULL); put("class/net/eth0/duplex", NULL);
    for (i = 7; i-- > 0; ) sys_dir(i, 0);
    CHECK(rmdir(sys) == 0);
}

int main(void)
{
    struct termios t;
    uint8_t f[FRAME], fill[1000];
    int m, s, k, i, kept = 0, dropped = 0, whole = 0, rr;
    long t0, worst = 0;
    ssize_t r;

    (void)signal(SIGPIPE, SIG_IGN);
    m = posix_openpt(O_RDWR | O_NOCTTY);
    CHECK(m >= 0 && grantpt(m) == 0 && unlockpt(m) == 0);
    s = open(ptsname(m), O_RDWR | O_NOCTTY);
    CHECK(s >= 0);
    CHECK(tcgetattr(s, &t) == 0);
    cfmakeraw(&t);
    CHECK(tcsetattr(s, TCSANOW, &t) == 0);
    CHECK(fcntl(m, F_SETFL, O_NONBLOCK) == 0 && fcntl(s, F_SETFL, O_NONBLOCK) == 0);

    /* nothing waiting and room: a frame goes whole, nothing kept */
    for (i = 0; i < FRAME; i++) f[i] = (uint8_t)(i * 7);
    CHECK_EQ_I(tun_tail_write(&tail, m, f, 300), 300);
    CHECK_EQ_I(tail.n, 0);
    CHECK_EQ_I(tun_tail_flush(&tail, m), 0);
    for (i = 0; i < 1000 && n_got < 300; i++) { struct timespec ms = { 0, 1000000L }; take(s, 300 - n_got); if (n_got < 300) nanosleep(&ms, NULL); }
    CHECK_EQ_I(n_got, 300);
    CHECK(memcmp(got, f, 300) == 0);
    n_got = 0;

    /* the terminal full: what the other side has not read yet */
    for (i = 0; i < (int)sizeof fill; i++) fill[i] = (uint8_t)(0xa5 ^ i);
    for (k = 1; k; ) {                      /* until it takes no more, even after a pause */
        struct timespec ms = { 0, 20000000L };
        k = 0;
        while ((r = write(m, fill, sizeof fill)) > 0) { memcpy(want + n_want, fill, (size_t)r); n_want += (size_t)r; k = 1; }
        CHECK(r < 0 && errno == EAGAIN);
        nanosleep(&ms, NULL);
    }
    /* full: not one octet of a frame goes, and none is kept */
    errno = 0;
    CHECK_EQ_I(tun_tail_write(&tail, m, f, FRAME), -1);
    CHECK_EQ_I(errno, EAGAIN);
    CHECK_EQ_I(tail.n, 0);

    /* the other side reads a little at a time while frames come: each is
     * taken whole (its rest kept when it does not fit), or dropped whole
     * while a rest still waits; no call waits */
    for (k = 0; k < FRAMES; k++) {
        for (i = 0; i < FRAME; i++) f[i] = (uint8_t)(k * 31 + i);
        take(s, 37 + (size_t)k * 61);
        t0 = now_us();
        r = tun_tail_write(&tail, m, f, FRAME);
        if (now_us() - t0 > worst) worst = now_us() - t0;
        if (r == FRAME) {
            memcpy(want + n_want, f, FRAME); n_want += FRAME;
            if (tail.n) kept++; else whole++;
        } else {
            CHECK(r == -1 && errno == EAGAIN);
            dropped++;
        }
    }
    CHECK(kept > 0);                        /* a rest was kept at least once */
    CHECK(dropped > 0);                     /* and a frame dropped while it waited */
    CHECK(worst < 2000);
    printf("  %d frames whole, %d with a rest kept, %d dropped; slowest call %ld us\n", whole, kept, dropped, worst);

    /* the other side reads all: the rest goes on with tun_tail_flush, and
     * what came out is the frames taken, in order, none cut */
    for (i = 0; i < 100000; i++) {
        take(s, sizeof got);
        t0 = now_us();
        rr = tun_tail_flush(&tail, m);
        if (now_us() - t0 > worst) worst = now_us() - t0;
        if (rr <= 0) break;
    }
    CHECK_EQ_I(rr, 0);
    for (i = 0; i < 1000 && n_got < n_want; i++) {      /* the terminal passes it on in its own time */
        struct timespec ms = { 0, 1000000L };
        take(s, sizeof got);
        if (n_got < n_want) nanosleep(&ms, NULL);
    }
    CHECK_EQ_I(tail.n, 0);
    CHECK_EQ_I(n_got, n_want);
    CHECK(n_got == n_want && memcmp(got, want, n_want) == 0);
    CHECK(worst < 2000);

    /* a write that fails: the rest dropped */
    close(s); close(m);
    tail.n = 10; tail.off = 0;
    CHECK_EQ_I(tun_tail_flush(&tail, m), -1);
    CHECK_EQ_I(tail.n, 0);

    /* a descriptor that is no terminal of ours goes straight through, even
     * 0: no free place in tun.c's table is taken for one in use */
    {
        int pp[2]; uint8_t b[8];
        CHECK(pipe(pp) == 0);
        CHECK(dup2(pp[0], 0) == 0 && fcntl(0, F_SETFL, O_NONBLOCK) == 0);
        CHECK(write(pp[1], "abc", 3) == 3);
        CHECK_EQ_I(tun_read(0, b, sizeof b), 3);
        CHECK(memcmp(b, "abc", 3) == 0);
        close(pp[0]); close(pp[1]);
    }

    test_jacks();
    T_REPORT("tun");
}
