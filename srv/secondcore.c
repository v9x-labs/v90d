#define _DEFAULT_SOURCE    /* madvise */
/* See secondcore.h. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "secondcore.h"
#include "../core/xchg.h"
#include "../core/core.h"
#include "../core/pages.h"
#include "../fw/kernel/include/uapi/linux/v90core.h"

#ifdef SECONDCORE_TEST
int secondcore_test_open(void);
int secondcore_test_ioctl(int fd, unsigned long what, void *arg);
#define DEVICE_OPEN() secondcore_test_open()
#define core_hot_end ((const uint8_t *)CORE_HOT + 40000)
#define core_cold_end ((const uint8_t *)CORE_COLD + 0x7000)
#define ioctl secondcore_test_ioctl
#else
/* where the modem's two parts end (core/image.lds); absent in a daemon that
 * was not built for the box */
extern const uint8_t core_hot_end[] __attribute__((weak)), core_cold_end[] __attribute__((weak));
#define DEVICE_OPEN() open("/dev/v90core", O_RDWR | O_CLOEXEC)
#endif

extern uint32_t core_report(void *line, void *buf, uint32_t n) __attribute__((weak));

#define ADDRESS(p) ((uint32_t)(uintptr_t)(p))
#define LOAD_PIECE 16384        /* octets of the program loaded in one block's time */
#define FAULTS_WITHIN_MS 600000u

enum { OFF = 0, LOADING, MEMORY, READY };

static struct {
    srv_t   *s;
    line_t  *line;
    int      n;
    secondcore_log_fn log;
    int      fd, tried, given_up;
    int      phase;
    uint32_t at;                /* octets loaded, or ranges of memory handed over */
    uint32_t now_ms, fault_ms;
    int      faults;
    struct port {
        dce_away_t away;
        int      done;          /* this call had its turn on the core */
        uint32_t close, hangup, ip_ms;      /* told to the core */
        uint32_t used;          /* octets it has not taken yet */
        uint32_t lost;          /* blocks this process read too late */
    } port[XCHG_LINES];
    uint32_t up[X_UP / 4], down[X_DOWN / 4];
    uint8_t  quiet[LINE_BLOCK];
    uint32_t page[CORE_SLOTS];
    int      reporting;         /* the line whose report the core makes, -1: none */
} c = { .fd = -1, .reporting = -1 };
static dce_report_t last_report;

/* While the driver holds the pages of the calls, a fork() would copy each of
 * them at once; no child needs them. */
static void children(int have_them)
{
    int p;
    for (p = 0; p < c.n; p++) {
        (void)madvise(&c.s[p].dce.line, sizeof c.s[p].dce.line, have_them ? MADV_DOFORK : MADV_DONTFORK);
        (void)madvise(&c.s[p].spec, sizeof c.s[p].spec, have_them ? MADV_DOFORK : MADV_DONTFORK);
    }
}

static void stop_core(void)
{
    (void)ioctl(c.fd, V90CORE_STOP, NULL);
    children(1);
    c.phase = OFF; c.reporting = -1;
}

/* codec: the line's samples are the codec's own (linsample.h) */
static int command_as(uint32_t cmd, uint32_t line, const void *obj, unsigned pages, uint32_t codec)
{
    struct v90core_cmd a;
    memset(&a, 0, sizeof a);
    a.cmd = cmd; a.line = line; a.arg[0] = ADDRESS(obj); a.arg[3] = codec;
    a.page = ADDRESS(c.page); a.pages = pages;
    return ioctl(c.fd, V90CORE_CMD, &a) ? -1 : (int)a.result;
}

static int command(uint32_t cmd, uint32_t line, const void *obj, unsigned pages) { return command_as(cmd, line, obj, pages, 1); }

/* the core's calls are over, and so is its run */
static void fault(const char *what)
{
    struct v90core_state st;
    int p, e = errno;
    memset(&st, 0, sizeof st);
    (void)ioctl(c.fd, V90CORE_STATE, &st);
    c.log(CFG_LOG_ERROR, "second core: %s (%s); mark %08lx, at %08lx, status %lx, address %08lx, command %lu of %lu", what, strerror(e),
          (unsigned long)st.mark, (unsigned long)st.fault[0], (unsigned long)st.fault[2], (unsigned long)st.fault[3],
          (unsigned long)st.done, (unsigned long)st.asked);
    stop_core();
    for (p = 0; p < c.n; p++) if (c.s[p].dce.away) dce_lost(&c.s[p].dce);
    if (c.faults++ && c.now_ms - c.fault_ms < FAULTS_WITHIN_MS) {
        c.given_up = 1;
        c.log(CFG_LOG_ERROR, "second core: two faults within ten minutes, not used again until the next start");
    }
    c.fault_ms = c.now_ms;
}

/* ------------------------------------------------------------- the start */
/* one piece of it, some milliseconds at most */
static void start_step(void)
{
    if (c.phase == OFF) {
        struct v90core_open a = { CORE_COLD, ADDRESS(core_cold_end) - CORE_COLD };
        if (c.fd < 0) {
            if (c.tried || !core_report) return;
            c.tried = 1;
            c.fd = DEVICE_OPEN();
            if (c.fd < 0) { c.given_up = 1; c.log(CFG_LOG_INFO, "second core: not available (%s)", strerror(errno)); return; }
        }
        if (ioctl(c.fd, V90CORE_OPEN, &a)) { fault("cannot be opened"); return; }
        c.phase = LOADING; c.at = 0;
    } else if (c.phase == LOADING) {
        struct v90core_load a = { CORE_HOT + c.at, c.at, ADDRESS(core_hot_end) - CORE_HOT - c.at };
        if (a.len) {
            if (a.len > LOAD_PIECE) a.len = LOAD_PIECE;
            if (ioctl(c.fd, V90CORE_LOAD, &a)) { fault("cannot be loaded"); return; }
            c.at += a.len;
            return;
        }
        if (ioctl(c.fd, V90CORE_RUN, NULL)) { fault("does not start"); return; }
        c.phase = MEMORY; c.at = 0;
        children(0);
    } else if (c.phase == MEMORY) {
        uint32_t i;
        if (c.at < 2u * (unsigned)c.n) {
            srv_t *s = &c.s[c.at / 2];
            struct v90core_mem a = { ADDRESS(&s->dce.line), sizeof s->dce.line };
            if (c.at & 1) { a.at = ADDRESS(&s->spec); a.len = sizeof s->spec; }
            if (ioctl(c.fd, V90CORE_MEM, &a)) { fault("does not get its memory"); return; }
            c.at++;
            return;
        }
        for (i = 0; i < CORE_TABLES; i++) c.page[i] = CORE_COLD + 4096 * i;
        if (command(XC_TAKE, XCHG_LINES, NULL, CORE_TABLES)) { fault("does not answer"); return; }
        c.phase = READY;
        c.log(CFG_LOG_DEBUG, "second core: running");
    }
}

/* -------------------------------------------------------- a call over there */
/* the report asked for in an earlier block, or a new one asked for: no waiting here */
static void report(int p)
{
    dce_t *d = &c.s[p].dce;
    if (c.reporting == p) {
        struct v90core_report a = { ADDRESS(&last_report), sizeof last_report, 0 };
        if (ioctl(c.fd, V90CORE_REPORT, &a)) return;
        c.reporting = -1;
        if (!a.result) dce_away_report(d, &last_report);
    }
    if (c.reporting < 0 && dce_away_report_due(d)) {
        struct v90core_cmd a;
        memset(&a, 0, sizeof a);
        a.cmd = XC_CALL; a.line = (uint32_t)p;
        a.arg[0] = ADDRESS(core_report); a.arg[1] = ADDRESS(&d->line); a.arg[2] = sizeof last_report;
        if (!ioctl(c.fd, V90CORE_CMD, &a)) c.reporting = p;
    }
}

/* what the core said since the last time; 1: something, 0: nothing, -1: a fault */
static int listen_to(int p, struct v90core_xfer *x)
{
    dce_t *d = &c.s[p].dce;
    uint32_t at, n;
    memset(x, 0, sizeof *x);
    x->line = (uint32_t)p; x->up = ADDRESS(c.up); x->up_max = sizeof c.up;
    if (ioctl(c.fd, V90CORE_XFER, x)) { fault("cannot be read"); return -1; }
    if (x->answers) dce_away_now(d, (const dce_now_t *)x->now);
    for (at = 0; at < x->up_n; at += xm_size(n)) {
        uint32_t kind = c.up[at / 4] & 0xFFFF, v = c.up[at / 4 + 1];
        n = c.up[at / 4] >> 16;
        if (kind == XM_OCTETS) dce_away_octets(d, (const uint8_t *)&c.up[at / 4 + 2], n);
        else if (kind == XM_LINK) dce_away_link(d, (dce_link_t)v);
        else if (kind == XM_TICKS) dce_away_ticks(d, v);
    }
    c.port[p].used = x->down_used;
    if (x->copy_lost != c.port[p].lost) {
        c.log(CFG_LOG_WARN, "port %d: %lu blocks read too late", p + 1, (unsigned long)(x->copy_lost - c.port[p].lost));
        c.port[p].lost = x->copy_lost;
    }
    if (x->dead || x->mark != MARK_RUNNING) { fault("has stopped"); return -1; }
    return x->up_n > 0;
}

/* Octets that wait in the exchange area: some 30 ms of line at 6 : 1
 * compression, so that PPP's own order of what goes first still counts. */
static uint32_t ahead(const dce_now_t *n)
{
    uint32_t v = n->bitrate > 0 ? (uint32_t)n->bitrate * 9 / 400 : 0;
    return v < 32 ? 32 : v > 1400 ? 1400 : v;
}

static void tell(int p)
{
    struct port *o = &c.port[p];
    dce_t *d = &c.s[p].dce;
    struct v90core_xfer x;
    uint32_t n;
    memset(&x, 0, sizeof x);
    n = (uint32_t)dce_away_fill(d, (uint8_t *)&c.down[2], ahead(dce_now(d)), o->used);
    c.down[0] = XM_OCTETS | n << 16; c.down[1] = 0;
    x.line = (uint32_t)p;
    x.close = o->away.close ? (uint32_t)o->away.close | (uint32_t)o->away.why << 16 : 0;
    x.hangup = (uint32_t)o->away.hangup; x.ip_ms = o->away.ip_ms;
    if (!n && x.close == o->close && x.hangup == o->hangup && x.ip_ms == o->ip_ms) return;
    if (n) { x.down = ADDRESS(c.down); x.down_n = xm_size(n); }
    if (ioctl(c.fd, V90CORE_XFER, &x) || x.down_done != x.down_n) { fault("cannot be written"); return; }
    o->close = x.close; o->hangup = x.hangup; o->ip_ms = x.ip_ms;
}

/* the line half back into this process */
static void back(void *ctx)
{
    srv_t *s = ctx;
    int p = (int)(s - c.s), r;
    struct v90core_port off = { (uint32_t)p, 0 };
    struct v90core_xfer x;
    if (c.reporting == p) c.reporting = -1;
    if (ioctl(c.fd, V90CORE_PORT, &off)) { fault("does not give the line back"); return; }
    while ((r = listen_to(p, &x)) > 0) { }
    if (r < 0) return;
    if (command(XC_GIVE, (uint32_t)p, NULL, 0) < 0) { fault("does not give the call back"); return; }
    if (listen_to(p, &x) < 0) return;       /* a block it was still at */
    dce_return(&s->dce);
}

static int attach(int p)
{
    struct v90core_port on = { (uint32_t)p, 1 };
    if (!ioctl(c.fd, V90CORE_PORT, &on)) return 0;
    fault("does not get the line");
    return -1;
}

static void hand_over(int p)
{
    struct port *o = &c.port[p];
    dce_t *d = &c.s[p].dce;
    uint32_t i;
    memset(o, 0, sizeof *o);
    o->done = 1;
    o->away.back = back; o->away.ctx = &c.s[p];
    dce_leave(d, &o->away);
    for (i = 0; i < CORE_LINE_SHARE; i++) c.page[i] = ADDRESS(&d->line) + 4096u * CORE_LINE_PAGES[i];
    if (command(XC_TAKE, (uint32_t)p, &d->line, CORE_LINE_SHARE)) { fault("does not take the call"); return; }
    if (attach(p) == 0) c.log(CFG_LOG_INFO, "port %d: the call runs on the second core", p + 1);
}

/* -------------------------------------------------------------- the blocks */
void secondcore_init(srv_t *s, line_t *line, int n, secondcore_log_fn log)
{
    c.s = s; c.line = line; c.log = log;
    c.n = n < XCHG_LINES ? n : XCHG_LINES;
}

void secondcore_block(int p)
{
    dce_t *d;
    struct v90core_xfer x;
    if (p >= c.n || !c.s[p].dce.away) return;
    d = &c.s[p].dce;
    memset(c.quiet, srv_silence(&c.s[p]), sizeof c.quiet);
    dce_away_sent(d, c.line[p].answered ? c.line[p].sent : c.quiet);
    if (listen_to(p, &x) < 0) return;
    if (dce_now(d)->state == DCE_ENDED) { back(&c.s[p]); return; }
    report(p);
    dce_away_turn(d);
    tell(p);
    if (d->away && !x.attached) (void)attach(p);
}

static int wanted(int p) { return CFG_ON(&c.s[p].cfg, CFG_OPT_SECOND_CORE) && c.line[p].dev; }

void secondcore_after(int p, int linear, uint32_t now_ms)
{
    int q, use = 0, off_hook_any = 0;
    c.now_ms = now_ms;
    if (p >= c.n || c.given_up) return;
    if (!c.s[p].in_call) c.port[p].done = 0;
    for (q = 0; q < c.n; q++) {
        int off_hook = c.s[q].tel.state != TEL_ONHOOK || c.s[q].tel.hook;
        off_hook_any |= off_hook;
        use |= off_hook && wanted(q);
    }
    if (c.phase != READY) {
        if (use) { start_step(); return; }
    } else if (!c.port[p].done && c.reporting < 0 && linear && wanted(p) && srv_core_may_take(&c.s[p])
               && dce_now(&c.s[p].dce)->state < DCE_CLOSING) {
        hand_over(p);
        return;
    }
    if (c.phase != OFF && !off_hook_any) stop_core();
}

void secondcore_stop(void)
{
    int p;
    for (p = 0; p < c.n; p++) dce_fetch(&c.s[p].dce);
    if (c.fd >= 0) close(c.fd);
    c.fd = -1; c.phase = OFF; c.given_up = 1;
}
