/* HT80xV2 userspace line adapter for v90d.
 *
 * The stock RK3308 kernel owns the SLIC and exposes 8-channel, 8 kHz,
 * 16-bit interleaved audio through ALSA. This program supplies v90d's
 * seq: line protocol without touching SLIC registers or replacing the kernel.
 *
 * PHONE 1: /dev/fxs00, capture/playback slot 0 (playback needs validation).
 * PHONE 2: /dev/fxs01, capture/playback slot 1 (playback needs validation).
 *
 * The original v90d pump.c is linked, retaining its fixed-latency queue.
 * Receive is initially sent as G.711 codewords (81-byte messages). v90d's
 * request for linear receive is accepted but companded receive is retained;
 * this avoids the Si3217x-specific 7/2 gain in srv/line.c on this board.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <tinyalsa/asoundlib.h>
#include "pump.h"

#define PORTS 2
#define CHANNELS 8
#define BLOCK PUMP_BLOCK
#define PERIODS 5
#define LATENCY 240
#define HOOK_IOCTL 0x7184u

typedef struct {
    int number, fxs, listen_fd, notify[2];
    const char *path;
    pthread_t thread;
    pthread_mutex_t lock;
    pump_t pump;
    int hook, law;
    unsigned long hook_errors, stale, blocks;
} line_port;

static line_port port[PORTS];
/* Physical slots, fixed before any threads start. */
static unsigned first_slot, end_slot = PORTS;
static int16_t decode[2][256];
static uint8_t encode[2][65536];
static atomic_int running = 1;
static atomic_int kmsg_hook[PORTS];

static void stop_now(int sig) { (void)sig; running = 0; }
static uint8_t idle(int law) { return law ? 0xd5 : 0xff; }

static void *kmsg_loop(void *unused)
{
    (void)unused;
    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "ht8xxv2line: open /dev/kmsg: %s\n", strerror(errno));
        return NULL;
    }
    if (lseek(fd, 0, SEEK_END) < 0) {
        fprintf(stderr, "ht8xxv2line: seek /dev/kmsg tail: %s\n", strerror(errno));
        close(fd);
        return NULL;
    }
    fprintf(stderr, "ht8xxv2line: watching live SLIC hook events in /dev/kmsg\n");
    while (running) {
        struct pollfd pf = { fd, POLLIN, 0 };
        int ready = poll(&pf, 1, 1000);
        if (ready < 0) { if (errno == EINTR) continue; break; }
        if (ready == 0) continue;
        char record[1024];
        ssize_t n = read(fd, record, sizeof record - 1);
        if (n < 0) { if (errno == EAGAIN || errno == EPIPE) continue; break; }
        if (n == 0) continue;
        record[n] = 0;
        char *message = strchr(record, ';');
        if (!message) continue;
        message++;
        char *event = strstr(message, "SI: INT: Loop Closure (");
        if (!event) continue;
        unsigned dev, ch;
        int off;
        if (sscanf(event, "SI: INT: Loop Closure (OFF-HOOK) detected on Dev %u Ch %u", &dev, &ch) == 2)
            off = 1;
        else if (sscanf(event, "SI: INT: Loop Closure (ON-HOOK) detected on Dev %u Ch %u", &dev, &ch) == 2)
            off = 0;
        else continue;
        if (dev != 0 || ch < first_slot || ch >= end_slot) continue;
        atomic_store_explicit(&kmsg_hook[ch], off, memory_order_relaxed);
        fprintf(stderr, "ht8xxv2line: kernel reports PHONE %u %s-hook\n",
                ch + 1, off ? "off" : "on");
    }
    close(fd);
    return NULL;
}

static void priority(int n)
{
    struct sched_param sp = { .sched_priority = n };
    if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0)
        fprintf(stderr, "ht8xxv2line: SCHED_FIFO %d: %s\n", n, strerror(errno));
}

static void codec_tables(void)
{
    for (int law = 0; law < 2; law++) {
        const int16_t *level = decode[law];
        uint8_t order[256];
        int count = 0;
        pump_lin16_table(law, decode[law]);

        /* Sort by level once. Keep the first code for duplicate levels
         * (mu-law has two zeros), as in the original nearest-code scan. */
        for (int code = 0; code < 256; code++) {
            int i = 0;
            while (i < count && level[order[i]] < level[code]) i++;
            if (i < count && level[order[i]] == level[code]) continue;
            memmove(order + i + 1, order + i, count - i);
            order[i] = (uint8_t)code;
            count++;
        }

        /* The nearest level only moves forward. At an exact midpoint
         * the smaller code wins, regardless of the ordering of levels. */
        int i = 0;
        for (int v = INT16_MIN; v <= INT16_MAX; v++) {
            while (i + 1 < count) {
                int lo = order[i], hi = order[i + 1];
                int mid2 = level[lo] + level[hi];
                if (2 * v < mid2 || (2 * v == mid2 && lo < hi)) break;
                i++;
            }
            encode[law][(uint16_t)v] = order[i];
        }
    }
}

static int hook_read(line_port *p)
{
    int state = 0;
    if (ioctl(p->fxs, HOOK_IOCTL, &state) < 0) {
        if (++p->hook_errors == 1)
            fprintf(stderr, "ht8xxv2line: /dev/fxs0%d hook ioctl: %s\n",
                    p->number, strerror(errno));
        return atomic_load_explicit(&kmsg_hook[p->number], memory_order_relaxed);
    }
    return state == 1;
}

static int make_listener(line_port *p)
{
    struct sockaddr_un sa;
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (strlen(p->path) >= sizeof sa.sun_path) { close(fd); errno = ENAMETOOLONG; return -1; }
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, p->path);
    unlink(p->path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(fd, 1) < 0) {
        int saved = errno; close(fd); errno = saved; return -1;
    }
    chmod(p->path, 0600);
    return fd;
}

/* Bound each batch so incoming commands cannot starve the audio clock.
 * Return 1 if the law changed and an unsent old-law block must be discarded. */
static int read_replies(line_port *p, int cl)
{
    uint8_t msg[1 + 2 * BLOCK];
    int reset = 0;
    for (unsigned i = 0; i < 16; i++) {
        ssize_t n = recv(cl, msg, sizeof msg, MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        pthread_mutex_lock(&p->lock);
        if (n == 1) {
            if (msg[0] == 'u' || msg[0] == 'a') {
                reset = 1;
                p->law = msg[0] == 'a';
                pump_start(&p->pump, idle(p->law), LATENCY);
            }
            /* l/c, w/n and LED 0/1: receive format, filter and light.
             * The stock driver owns the filter and LED; G.711 receive
             * is retained until this board's linear gain is calibrated. */
        } else if (n == BLOCK) {
            if (pump_write(&p->pump, msg) < 0) p->stale++;
        }
        pthread_mutex_unlock(&p->lock);
    }
    return reset;
}

static void serve(line_port *p, int cl)
{
    uint8_t out[PUMP_READ_LINEAR];
    unsigned pending = 0;
    int16_t samples[BLOCK];
    int hook = hook_read(p);
    pthread_mutex_lock(&p->lock);
    p->hook = hook;
    pump_start(&p->pump, idle(p->law), LATENCY);
    pthread_mutex_unlock(&p->lock);

    while (running) {
        /* Never block in send: the daemon may itself be waiting to write
         * a reply. Keep one complete packet until the socket is writable.
         * The pump holds subsequent samples while that packet is pending. */
        struct pollfd pf[2] = {
            { cl, POLLIN | (pending ? POLLOUT : 0), 0 },
            { pending ? -1 : p->notify[0], POLLIN, 0 }
        };
        int r = poll(pf, 2, 1000);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (pf[1].revents & POLLIN) {
            char trash[128];
            while (read(p->notify[0], trash, sizeof trash) > 0) {}
        }
        if (pf[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        if (pf[0].revents & POLLIN) {
            int reset = read_replies(p, cl);
            if (reset < 0) break;
            if (reset) pending = 0;
        }
        if (pending && !(pf[0].revents & POLLOUT)) continue;
        while (running) {
            if (pending) {
                ssize_t sent = send(cl, out, pending, MSG_NOSIGNAL | MSG_DONTWAIT);
                if (sent < 0 && errno == EINTR) continue;
                if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
                if (sent != (ssize_t)pending) return;
                p->blocks++;
                pending = 0;
            }
            int got, changed, h = hook_read(p);
            pthread_mutex_lock(&p->lock);
            changed = h != p->hook;
            if (changed) {
                p->hook = h;
                pump_start(&p->pump, idle(p->law), LATENCY);
            }
            got = pump_read(&p->pump, samples);
            pthread_mutex_unlock(&p->lock);
            if (changed)
                fprintf(stderr, "ht8xxv2line: PHONE %d %s hook\n",
                        p->number + 1, h ? "off" : "on");
            if (!got) break;
            pending = pump_block_out(h, 0, samples, out);
        }
    }
}

static void *socket_loop(void *arg)
{
    line_port *p = arg;
    priority(50);
    fprintf(stderr, "ht8xxv2line: PHONE %d serving %s\n", p->number + 1, p->path);
    while (running) {
        int cl = accept(p->listen_fd, NULL, NULL);
        if (cl < 0) { if (errno == EINTR) continue; break; }
        fprintf(stderr, "ht8xxv2line: PHONE %d v90d connected\n", p->number + 1);
        serve(p, cl);
        close(cl);
        fprintf(stderr, "ht8xxv2line: PHONE %d v90d disconnected\n", p->number + 1);
    }
    return NULL;
}

static struct pcm *open_pcm(unsigned flags)
{
    struct pcm_config cfg;
    struct pcm *p;
    memset(&cfg, 0, sizeof cfg);
    cfg.channels = CHANNELS;
    cfg.rate = 8000;
    cfg.period_size = BLOCK;
    cfg.period_count = PERIODS;
    cfg.format = PCM_FORMAT_S16_LE;
    /* A capture read is 80 frames: its threshold must be <= 80. */
    cfg.start_threshold = flags & PCM_IN ? 1 : BLOCK * 3;
    cfg.stop_threshold = flags & PCM_IN ? 0 : BLOCK * PERIODS;
    cfg.avail_min = BLOCK;
    p = pcm_open(0, 0, flags, &cfg);
    if (!p || !pcm_is_ready(p)) {
        fprintf(stderr, "ht8xxv2line: PCM %s: %s\n",
                flags & PCM_IN ? "capture" : "playback", p ? pcm_get_error(p) : "open failed");
        if (p) pcm_close(p);
        return NULL;
    }
    return p;
}

static void pcm_status(const char *label, const char *path)
{
    char line[160];
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "ht8xxv2line: %s status: %s\n", label, strerror(errno));
        return;
    }
    fprintf(stderr, "ht8xxv2line: %s status:\n", label);
    while (fgets(line, sizeof line, f)) fputs(line, stderr);
    fclose(f);
}

static int audio_loop(struct pcm *capture, struct pcm *playback)
{
    int16_t in[BLOCK * CHANNELS], out[BLOCK * CHANNELS];
    unsigned read_errors = 0, write_errors = 0, periods = 0;
    memset(out, 0, sizeof out);
    priority(70);
    /* Prime the playback ring before the capture clock starts. */
    for (int i = 0; i < 3; i++)
        if (pcm_writei(playback, out, BLOCK) != BLOCK) {
            fprintf(stderr, "ht8xxv2line: prime playback: %s\n", pcm_get_error(playback));
            pcm_status("playback", "/proc/asound/card0/pcm0p/sub0/status");
            pcm_status("capture", "/proc/asound/card0/pcm0c/sub0/status");
            return 1;
        }
    while (running) {
        if (pcm_readi(capture, in, BLOCK) != BLOCK) {
            fprintf(stderr, "ht8xxv2line: capture: %s\n", pcm_get_error(capture));
            if (read_errors == 0) {
                pcm_status("playback", "/proc/asound/card0/pcm0p/sub0/status");
                pcm_status("capture", "/proc/asound/card0/pcm0c/sub0/status");
            }
            if (++read_errors >= 3 || pcm_prepare(capture) < 0) return 1;
            continue;
        }
        read_errors = 0;
        /* Unused slots stay zero from priming. */
        for (unsigned k = first_slot; k < end_slot; k++) {
            line_port *p = &port[k];
            int16_t rx[BLOCK];
            uint8_t tx[BLOCK];
            int law, ready;
            pthread_mutex_lock(&p->lock);
            law = p->law;
            for (int j = 0; j < BLOCK; j++)
                rx[j] = encode[law][(uint16_t)in[j * CHANNELS + k]];
            pump_tick(&p->pump, rx, tx, BLOCK);
            ready = pump_ready(&p->pump);
            pthread_mutex_unlock(&p->lock);
            for (int j = 0; j < BLOCK; j++)
                out[j * CHANNELS + k] = decode[law][tx[j]];
            if (ready) {
                char mark = 1;
                (void)!write(p->notify[1], &mark, 1);
            }
        }
        if (pcm_writei(playback, out, BLOCK) != BLOCK) {
            fprintf(stderr, "ht8xxv2line: playback: %s\n", pcm_get_error(playback));
            if (++write_errors >= 3 || pcm_prepare(playback) < 0) return 1;
        } else {
            write_errors = 0;
        }
        if (++periods == 1000) {
            for (unsigned k = first_slot; k < end_slot; k++) {
                pthread_mutex_lock(&port[k].lock);
                unsigned long under = port[k].pump.underruns;
                unsigned long over = port[k].pump.overruns;
                pthread_mutex_unlock(&port[k].lock);
                fprintf(stderr, "ht8xxv2line: 10 s: p%u underrun %lu overrun %lu\n",
                        k + 1, under, over);
            }
            periods = 0;
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    static const char *fxs[PORTS] = { "/dev/fxs00", "/dev/fxs01" };
    static const char *paths[PORTS] = { "/tmp/v90d-line0", "/tmp/v90d-line1" };
    struct pcm *capture, *playback;
    pthread_attr_t attr;
    pthread_t kmsg_thread;
    int result;
    if (argc == 2 && (!strcmp(argv[1], "0") || !strcmp(argv[1], "1"))) {
        first_slot = argv[1][0] - '0';
        end_slot = first_slot + 1;
    } else if (argc != 1) {
        fprintf(stderr, "usage: %s [0|1] (default: both slots)\n", argv[0]);
        return 2;
    }
    signal(SIGINT, stop_now);
    signal(SIGTERM, stop_now);
    signal(SIGPIPE, SIG_IGN);
    codec_tables();
    if (mlockall(MCL_CURRENT | MCL_FUTURE) < 0)
        fprintf(stderr, "ht8xxv2line: mlockall: %s\n", strerror(errno));
    for (unsigned k = first_slot; k < end_slot; k++) atomic_init(&kmsg_hook[k], 0);
    if (pthread_create(&kmsg_thread, NULL, kmsg_loop, NULL) != 0)
        fprintf(stderr, "ht8xxv2line: cannot start kernel hook event reader\n");
    for (unsigned k = first_slot; k < end_slot; k++) {
        line_port *p = &port[k];
        p->number = k;
        p->path = paths[k];
        p->fxs = open(fxs[k], O_RDWR | O_CLOEXEC);
        if (p->fxs < 0) { perror(fxs[k]); return 1; }
        pthread_mutex_init(&p->lock, NULL);
        p->law = 0;
        p->hook = hook_read(p);
        pump_start(&p->pump, idle(0), LATENCY);
        if (pipe2(p->notify, O_CLOEXEC | O_NONBLOCK) < 0) { perror("pipe2"); return 1; }
        p->listen_fd = make_listener(p);
        if (p->listen_fd < 0) { perror(p->path); return 1; }
    }
    playback = open_pcm(PCM_OUT);
    capture = open_pcm(PCM_IN);
    if (!playback || !capture) return 1;
    if (pcm_prepare(playback) < 0 || pcm_prepare(capture) < 0) {
        fprintf(stderr, "ht8xxv2line: prepare PCM: playback=%s capture=%s\n",
                pcm_get_error(playback), pcm_get_error(capture));
        pcm_status("playback", "/proc/asound/card0/pcm0p/sub0/status");
        pcm_status("capture", "/proc/asound/card0/pcm0c/sub0/status");
        return 1;
    }
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    for (unsigned k = first_slot; k < end_slot; k++)
        if (pthread_create(&port[k].thread, &attr, socket_loop, &port[k]) != 0) {
            fprintf(stderr, "ht8xxv2line: cannot start PHONE %u socket thread\n", k + 1);
            return 1;
        }
    pthread_attr_destroy(&attr);
    result = audio_loop(capture, playback);
    pcm_close(capture);
    pcm_close(playback);
    for (unsigned k = first_slot; k < end_slot; k++) unlink(port[k].path);
    return result;
}
