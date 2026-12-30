/* The dial-out modem in the daemon (dialsvc.h). Ours; written for this project. */
#define _GNU_SOURCE                 /* MAP_ANONYMOUS */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/mman.h>
#include "daemon.h"
#include "dialsvc.h"
#include "comhost.h"
#include "config.h"

#define BLOCK   80
#define OUTQ    16384               /* to the host */

/* The modem, its calls and the queue to the host: over half a megabyte,
 * wanted only with the FXO line (-x, the HT813). Mapped once, by
 * dialsvc_open at start-up, before main() locks the memory; the boxes
 * without the line never have it. */
static struct fxo {
    dialout_t d;
    dce_t     dce;                  /* its calls */
    callspec_t spec;
    status_t  hist;                 /* the dial-out modem's calls (dialsvc_status) */
    uint8_t   outq[OUTQ];
} *F;                               /* NULL until dialsvc_open has the line */
static uint32_t calls_seen;
static int lfd = -1, hook_sent = -1;
/* the TCP ports: [0] telnet / RFC 2217, [1] raw */
static comport_t P[2] = { { .fd = -1 }, { .fd = -1 } };
static const char *const KIND[2] = { "dial-out modem (telnet, RFC 2217)", "dial-out modem (raw)" };
static comhost_t H = { .fd = -1 };
static const char *cap_path; static int cap_fd = -1; static long cap_n;
static int invert;                  /* dialsvc_invert: the line's samples negated */

void dialsvc_invert(int on) { invert = on != 0; }
#define CAP_BLOCKS 6000             /* 60 s of a call: 1.4 MB */

void dialsvc_capture(const char *path) { cap_path = path; }

/* bring-up: what the line gave and what we sent, per block, while off hook
 * (the daemon's -w format: "V90DLIN1", then 160 octets of linear samples
 * and 80 codewords per block); one call, until the file is taken away */
static void capture(const uint8_t *b, const uint8_t *tx, int offhook)
{
    if (!cap_path) return;
    if (offhook && cap_fd < 0 && cap_n == 0) {
        cap_fd = open(cap_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (cap_fd >= 0 && write(cap_fd, "V90DLIN1", 8) != 8) cap_n = CAP_BLOCKS;
    }
    if (cap_fd >= 0 && offhook && cap_n < CAP_BLOCKS) {
        if (write(cap_fd, b + 1, 2 * BLOCK) < 0 || write(cap_fd, tx, BLOCK) < 0) cap_n = CAP_BLOCKS;
        cap_n++;
    }
    if (!offhook && cap_fd >= 0) { close(cap_fd); cap_fd = -1; logf_(CFG_LOG_INFO, "dial-out: %ld blocks recorded in %s", cap_n, cap_path); }
    if (!offhook && cap_n && access(cap_path, F_OK) != 0) cap_n = 0;
}

static void log_line(void *ctx, const char *m) { (void)ctx; logf_(CFG_LOG_INFO, "%s", m); }

/* the driver's own path, samples (dialsvc.h), or -1 when it does not say */
static int driver_delay(const char *dev)
{
    char path[128], text[16];
    const char *name = strrchr(dev, '/');
    int fd, v = -1;
    ssize_t n;
    name = name ? name + 1 : dev;
    if ((size_t)snprintf(path, sizeof path, "/sys/class/misc/%s/device/echo_delay", name) >= sizeof path) return -1;
    if ((fd = open(path, O_RDONLY | O_CLOEXEC)) < 0) return -1;
    n = read(fd, text, sizeof text - 1);
    close(fd);
    if (n > 0) {
        char *end;
        long l;
        text[n] = 0;
        l = strtol(text, &end, 10);
        if (end != text && l >= 0 && l < 4000) v = (int)l;
    }
    return v;
}

int dialsvc_open(const char *dev, const dce_cfg_t *base)
{
    dce_cfg_t cfg = *base;
    int dd;
    lfd = open(dev, O_RDWR | O_CLOEXEC);
    if (lfd < 0) { logf_(CFG_LOG_WARN, "dial-out: %s: %s", dev, strerror(errno)); return -1; }
    if (!F) {
        void *m = mmap(NULL, sizeof *F, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) {
            logf_(CFG_LOG_WARN, "dial-out: no memory for the modem (%lu octets): %s", (unsigned long)sizeof *F, strerror(errno));
            close(lfd); lfd = -1;
            return -1;
        }
        F = m;                      /* zero, as the static data was */
    }
    if (write(lfd, "u", 1) != 1) logf_(CFG_LOG_WARN, "dial-out: cannot set the law: %s", strerror(errno));
    dd = driver_delay(dev);
    cfg.echo_delay = dd >= 0 && DIALSVC_LIB_TAKES_DELAY ? dd : 0;
    if (dd < 0) logf_(CFG_LOG_INFO, "dial-out: the driver does not say its delay: echo canceller from 0");
    else if (!DIALSVC_LIB_TAKES_DELAY) logf_(CFG_LOG_INFO, "dial-out: the driver's path is %d samples; libv90modem %d.%d.%d cannot take it (0.7.8 can): echo canceller from 0",
                                             dd, V90M_VERSION_MAJOR, V90M_VERSION_MINOR, V90M_VERSION_PATCH);
    else logf_(CFG_LOG_INFO, "dial-out: echo canceller from %d samples (the driver's own path)", dd);
    dialout_init(&F->d, &cfg, &F->dce, &F->spec, comhost_out, log_line, &H);
    comhost_init(&H, &F->d, "dial-out", F->outq, sizeof F->outq);
    status_init(&F->hist);
    calls_seen = F->d.calls_ended;
    hook_sent = -1;
    logf_(CFG_LOG_INFO, "dial-out modem on %s; its TCP ports as the settings say", dev);
    return 0;
}

void dialsvc_apply(const cfg_t *c)
{
    if (lfd < 0) return;
    (void)comport_set(&P[0], c->do_rfc2217_port, KIND[0]);
    (void)comport_set(&P[1], c->do_raw_port, KIND[1]);
}

int dialsvc_in_use(void) { return lfd >= 0 && (F->d.hook || F->d.in_call); }

int dialsvc_fd(void) { return lfd; }

/* the call that has just ended, into the history; the time it began is
 * the clock's (when it is set) less how long the modem ran */
static void record_call(void)
{
    st_call_t h = F->d.call;
    time_t t = time(NULL);
    calls_seen = F->d.calls_ended;
    h.start_time = t > 1600000000 ? (uint32_t)t - h.duration_s : 0;
    status_add_call(&F->hist, &h);
    logf_(CFG_LOG_INFO, "dial-out: call's log: /calls/log?port=%d&call=%lu", STATUS_PORT_FXO,
          (unsigned long)F->hist.calls_total);
    {
        const callspec_t *p;
        if (dialout_spec(&F->d, &p) && callspec_store(spec_dir, STATUS_PORT_FXO, F->hist.calls_total, p, CALLSPEC_KEEP) < 0)
            logf_(CFG_LOG_WARN, "dial-out: the start-up picture was not kept: %s", strerror(errno));
    }
}

const status_t *dialsvc_status(void) { return F ? &F->hist : NULL; }

void dialsvc_block(void)
{
    uint8_t b[1 + 2 * BLOCK], tx[BLOCK];
    ssize_t r = read(lfd, b, sizeof b);
    int i;
    if (r != (ssize_t)sizeof b) {
        if (r < 0 && (errno == EAGAIN || errno == EINTR)) return;
        logf_(CFG_LOG_ERROR, "dial-out: the line gave %ld octets (%s): closed", (long)r, r < 0 ? strerror(errno) : "short");
        close(lfd); lfd = -1;
        return;
    }
    for (i = 0; i < BLOCK; i++) {
        int16_t s = (int16_t)(b[1 + 2 * i] | b[2 + 2 * i] << 8);
        tx[i] = dialout_tick(&F->d, b[0], invert ? (int16_t)(s == -32768 ? 32767 : -s) : s);
    }
    if (write(lfd, tx, BLOCK) != BLOCK) logf_(CFG_LOG_WARN, "dial-out: line write: %s", strerror(errno));
    capture(b, tx, F->d.hook);
    if (F->d.calls_ended != calls_seen) record_call();
    if (F->d.hook != hook_sent) {
        char c = F->d.hook ? 'H' : 'h';
        if (write(lfd, &c, 1) == 1) hook_sent = F->d.hook;
    }
}

void dialsvc_wait(wake_t *w)
{
    int k;
    if (lfd < 0) return;
    for (k = 0; k < 2; k++) comport_wait(&P[k], w);
    if (H.fd >= 0) wake_in(w, WAKE_BLOCK_MS);
}

void dialsvc_poll(uint32_t now_ms)
{
    int k, fd;
    if (lfd < 0) return;
    for (k = 0; k < 2; k++)
        if ((fd = comport_accept(&P[k], now_ms, KIND[k])) >= 0) comhost_take(&H, fd, k, NULL);
    comhost_poll(&H);
}

void dialsvc_stop(void)
{
    if (H.fd >= 0) close(H.fd);
    comport_close(&P[0]);
    comport_close(&P[1]);
    if (lfd >= 0) { if (write(lfd, "h", 1) < 0) { /* going down anyway */ } close(lfd); }
    H.fd = lfd = -1;
}
