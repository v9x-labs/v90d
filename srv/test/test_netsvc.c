/* Tests for the daemon's network services (srv/netsvc.c): the lease a
 * console's port keeps on the network however long it is, a VPN switched on
 * when the box has been up for weeks, and what a call to a number with a
 * service of its own leaves alone. The programs are stand-ins (echo, a
 * script that sleeps); nothing is asked of the network and no device is
 * made. Needs /bin/sh, sleep. */
#define _GNU_SOURCE
#include "../netsvc.c"
#include <stdarg.h>
#include <time.h>
#include "test.h"
#include "waketest.h"

srv_t S[PORTS];
int n_ports = 1;
const char *lan_if = "lo", *spec_dir = "/tmp";
int tun_fd[PORTS] = { -1, -1 }, net_dirty;
uint32_t loop_ms;
char tun_name[PORTS][16] = { "ppp0", "ppp1" };
static char last[256];                          /* the last line logged */
void logf_(int level, const char *fmt, ...)
{
    va_list a;
    (void)level;
    va_start(a, fmt); vsnprintf(last, sizeof last, fmt, a); va_end(a);
}

static uint32_t now;
static wake_t W;
static void step(uint32_t ms) { loop_ms = now += ms; if (wake_step(&W, netsvc_wait, now)) netsvc_poll(now); }
static void nap(void) { struct timespec t = { 0, 10 * 1000000L }; nanosleep(&t, NULL); }
/* n seconds of the daemon's clock, with a little real time for the children */
static void run(int n) { while (n--) { step(1000); nap(); } }
/* days of the daemon's clock, an hour a poll */
static void days(int n) { int h; for (h = 0; h < 24 * n; h++) step(3600000u); }

int main(void)
{
    static const struct { const char *cmd; const char *what; } L[] = {
        { "echo 192.168.1.77 86400",   "a day" },
        { "echo 192.168.1.77 1209600", "two weeks" },
        { "echo 192.168.1.77 2592000", "30 days" },         /* over 2^31 ms */
        { "echo 192.168.1.77 3455999", "40 days" },
        { "echo 192.168.1.77 4294967295", "for ever" },
        { "echo 192.168.1.77", "not said" } };
    const uint32_t ip = 0xC0A8014Du;
    char dir[] = "/tmp/v90d-netsvc-XXXXXX", prof[64], prog[64];
    cfg_t c; cfg_service_t e;
    unsigned i;
    pid_t vpn;
    FILE *f;

    cfg_default(&c);
    c.service = CFG_SERVICE_DREAMCAST; c.nat = 0; c.dc_lan = 1;
    netsvc_set_dclist(""); netsvc_set_arch(""); netsvc_set_webtv(""); netsvc_set_vpnprog("");
    CHECK(mkdtemp(dir) != NULL);
    snprintf(prof, sizeof prof, "%s/vpn", dir); snprintf(prog, sizeof prog, "%s/prog", dir);

    /* the console's lease: kept whatever its length */
    for (i = 0; i < sizeof L / sizeof L[0]; i++) {
        memset(la, 0, sizeof la);
        srv_init(&S[0], &c, 1, 0, 0);
        netsvc_set_lease(L[i].cmd);
        run(8);
        if (la[0].ip != ip) printf("  a lease of %s: %s\n", L[i].what, last);
        CHECK(la[0].ip == ip);
    }
    /* one that is not renewed runs out */
    memset(la, 0, sizeof la);
    netsvc_set_lease("echo 192.168.1.77 60");
    run(5); CHECK(la[0].ip == ip);
    netsvc_set_lease("exit 1");
    run(70); CHECK(la[0].ip == 0);

    /* the VPN switched on after 30 days up (over 2^31 ms): it starts */
    f = fopen(prof, "w"); CHECK(f != NULL);
    if (f) { fputs("remote 203.0.113.9 1194\n", f); fclose(f); }
    f = fopen(prog, "w"); CHECK(f != NULL);
    if (f) { fputs("#!/bin/sh\nexec sleep 60\n", f); fclose(f); }
    CHECK(chmod(prog, 0755) == 0);
    netsvc_set_vpnpath(prof); netsvc_set_vpnprog(prog);
    c.dc_lan = 0; srv_init(&S[0], &c, 1, 0, 0);
    now = 0; days(30);
    CHECK(vp_job.pid == 0);
    S[0].cfg.dc_iwango = 1;
    run(3);
    CHECK(vp_job.pid > 0);

    /* a call on this port to a number whose service is the Internet: the
     * port's lease and VPN are for the console and stay */
    netsvc_set_lease("echo 192.168.1.77 86400");
    S[0].cfg.dc_lan = 1; run(5);
    CHECK(la[0].ip == ip);
    vpn = vp_job.pid;
    CHECK_EQ_I(srv_port_service(&S[0]), CFG_SERVICE_DREAMCAST);
    memset(&e, 0, sizeof e); e.mode = CFG_SVC_PPP;
    S[0].lent = 1 + S[0].cfg.service; S[0].cfg.service = CFG_SERVICE_INTERNET;      /* as srv.c's apply_route */
    run(5);
    CHECK_EQ_I(srv_port_service(&S[0]), CFG_SERVICE_DREAMCAST);
    CHECK(la[0].ip == ip);
    CHECK(vp_job.pid == vpn && !vp_stopping);

    /* the ports change devices in a connection of both lines: each device
     * keeps its MTU, and is not given it again */
    tun_fd[0] = 1000; tun_mtu[0] = 1400; tun_fd[1] = 1001; tun_mtu[1] = 1500;
    netsvc_swap_tun();
    CHECK(tun_fd[0] == 1001 && tun_fd[1] == 1000 && !strcmp(tun_name[0], "ppp1") && !strcmp(tun_name[1], "ppp0"));
    CHECK(tun_mtu[0] == 1500 && tun_mtu[1] == 1400);
    S[0].in_call = 0; last[0] = '\0';
    tun_mtu[0] = srv_call_mtu(&S[0]); netsvc_mtu(&S[0]);
    CHECK(last[0] == '\0');
    tun_fd[0] = tun_fd[1] = -1;

    job_kill(&vp_job);
    unlink(prof); unlink(prog); rmdir(dir);
    T_REPORT("netsvc");
}
