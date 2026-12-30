/* See line.h. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "line.h"

int line_open(line_t *l, const char *spec)
{
    memset(l, 0, sizeof *l); l->fd = -1;
    if (strncmp(spec, "fd:", 3) == 0) {
        char *end; long n = strtol(spec + 3, &end, 10);
        if (*end || end == spec + 3 || n < 0 || n > 1 << 20) { errno = EINVAL; return -1; }
        l->fd = (int)n;
        return 0;
    }
    if (strncmp(spec, "unix:", 5) == 0 || strncmp(spec, "seq:", 4) == 0) {
        /* seq: is the dev: protocol (one block per read) over a packet
         * socket, served by a line helper in user space (fw/obi/obiline) */
        int seq = spec[0] == 's';
        const char *path = spec + (seq ? 4 : 5);
        struct sockaddr_un sa;
        int fd, err;
        if (strlen(path) >= sizeof sa.sun_path) { errno = ENAMETOOLONG; return -1; }
        fd = socket(AF_UNIX, (seq ? SOCK_SEQPACKET : SOCK_STREAM) | SOCK_CLOEXEC, 0);
        if (fd < 0) return -1;
        memset(&sa, 0, sizeof sa); sa.sun_family = AF_UNIX; strcpy(sa.sun_path, path);
        if (connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0) { err = errno; close(fd); errno = err; return -1; }
        l->fd = fd; l->dev = l->helper = seq;
        /* tests: a helper that plays the line driver whole */
        l->sleeps = seq && getenv("V90D_LINE_SLEEPS") != NULL;
        return 0;
    }
    if (strncmp(spec, "dev:", 4) == 0) {
        int fd = open(spec + 4, O_RDWR | O_CLOEXEC);
        if (fd < 0) return -1;
        l->fd = fd; l->dev = l->sleeps = 1;
        return 0;
    }
    errno = EINVAL;
    return -1;
}

static int all(int fd, uint8_t *buf, size_t n, int wr)
{
    size_t done = 0;
    while (done < n) {
        ssize_t r = wr ? write(fd, buf + done, n - done) : read(fd, buf + done, n - done);
        if (r == 0 && !wr) return 0;
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        done += (size_t)r;
    }
    return 1;
}

int line_exchange(line_t *l, const uint8_t tx[LINE_BLOCK], int have_tx, uint8_t rx[LINE_BLOCK], int *offhook)
{
    uint8_t in[1 + LINE_BLOCK], out[LINE_BLOCK];
    int r;
    if (have_tx) {
        memcpy(out, tx, LINE_BLOCK);
        r = all(l->fd, out, LINE_BLOCK, 1);
        if (r < 0) return errno == EPIPE ? 0 : -1;
    }
    r = all(l->fd, in, sizeof in, 0);
    if (r <= 0) return r;
    *offhook = in[0] != 0;
    memcpy(rx, in + 1, LINE_BLOCK);
    return 1;
}

int16_t line_lin_sample(int16_t codec)
{
    long v = codec, a = v < 0 ? -v : v;
    a = (a * 7 + 1) / 2;
    if (a > 32767) a = 32767;
    return (int16_t)(v < 0 ? -a : a);
}

int line_read2(line_t *l, uint8_t rx[LINE_BLOCK], int16_t lin[LINE_BLOCK], int *linear, int *offhook)
{
    uint8_t in[1 + 2 * LINE_BLOCK];
    int i;
    *linear = 0;
    if (!l->dev) {
        int r = all(l->fd, in, 1 + LINE_BLOCK, 0);
        if (r <= 0) return r;
    } else {
        /* the driver hands out one whole block per read, in the format its
         * codec is in: the length says which */
        ssize_t r;
        do r = read(l->fd, in, sizeof in); while (r < 0 && errno == EINTR);
        if (r <= 0) return (int)r;
        if (r == 1 + 2 * LINE_BLOCK) *linear = 1;
        else if (r != 1 + LINE_BLOCK) { errno = EPROTO; return -1; }
    }
    l->state = l->dev ? in[0] : 0;
    *offhook = l->dev ? (in[0] & (LINE_OFFHOOK | LINE_ANSWERED)) != 0 : in[0] != 0;
    if (*linear) for (i = 0; i < LINE_BLOCK; i++) lin[i] = line_lin_sample((int16_t)(uint16_t)(in[1 + 2 * i] | (in[2 + 2 * i] << 8)));
    else memcpy(rx, in + 1, LINE_BLOCK);
    return 1;
}

int line_read(line_t *l, uint8_t rx[LINE_BLOCK], int *offhook)
{
    int16_t lin[LINE_BLOCK];
    int linear, r = line_read2(l, rx, lin, &linear, offhook);
    if (r == 1 && linear) { errno = EPROTO; return -1; }
    return r;
}

int line_write(line_t *l, const uint8_t tx[LINE_BLOCK])
{
    uint8_t out[LINE_BLOCK];
    memcpy(out, tx, LINE_BLOCK);
    if (all(l->fd, out, LINE_BLOCK, 1) < 0) return errno == EPIPE ? 0 : -1;
    return 0;
}

int line_set_law(line_t *l, int alaw)
{
    uint8_t c = alaw ? 'a' : 'u';
    if (!l->dev) return 0;
    return write(l->fd, &c, 1) == 1 ? 0 : -1;
}

int line_set_linear(line_t *l, int on)
{
    uint8_t c = on ? 'l' : 'c';
    if (!l->dev) { if (!on) return 0; errno = ENOTSUP; return -1; }
    return write(l->fd, &c, 1) == 1 ? 0 : -1;
}

int line_set_wideband(line_t *l, int wide)
{
    uint8_t c = wide ? 'w' : 'n';
    if (!l->dev) return 0;      /* the local codec path tunes its own filter */
    return write(l->fd, &c, 1) == 1 ? 0 : -1;
}

const char *line_driver_dir = "/sys/bus/platform/drivers/v90line";

/* writes a number to an attribute of the one device bound to the driver */
static int set_attr(const char *name, int port, int v)
{
    char path[300], text[16];
    int fd = -1, r = ENOENT, n = snprintf(text, sizeof text, "%d\n", v);
    struct dirent *e;
    DIR *d = opendir(line_driver_dir);
    if (!d) return ENOENT;
    while (fd < 0 && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%.100s/%.100s/%s%s", line_driver_dir, e->d_name, name, port ? "2" : "");
        fd = open(path, O_WRONLY | O_CLOEXEC);
    }
    closedir(d);
    if (fd >= 0) { r = write(fd, text, (size_t)n) == n ? 0 : errno; close(fd); }
    return r;
}
int line_set_ring(line_t *l, int port, int hz)
{
    const uint8_t c[2] = { 'M', (uint8_t)hz };
    const int r = set_attr("ring", port, hz);
    if (r != ENOENT || !l->helper) return r;
    return write(l->fd, c, 2) == 2 ? EINPROGRESS : errno;
}
int line_set_standby_v(line_t *l, int port, int volts)
{
    const uint8_t c[2] = { 'V', (uint8_t)volts };
    const int r = set_attr("standby", port, volts);
    if (r != ENOENT || !l->helper) return r;
    return write(l->fd, c, 2) == 2 ? 0 : errno;
}

int line_sleep(line_t *l)
{
    if (!l->sleeps) return -1;
    if (write(l->fd, "z", 1) == 1) return 0;
    if (errno == EINVAL) l->sleeps = 0;     /* a driver that does not know it */
    return -1;
}

int line_wake(line_t *l) { return write(l->fd, "s", 1) == 1 ? 0 : -1; }

int line_ring(line_t *l, int want, int offhook)
{
    static const char on[2] = { 'R', 'T' }, off[2] = { 'r', 't' };
    int i;
    if (!(l->state & LINE_CAN_RING) && !l->on) return 0;
    if (offhook) want = 0;
    if (offhook || !(l->on & ~want & LINE_ONHOOK)) l->tail = 0;
    else if (l->tail < LINE_TAIL) { l->tail++; want |= LINE_ONHOOK; }
    for (i = 0; i < 2; i++) {
        int bit = 1 << i;
        if (!((l->on ^ want) & bit)) continue;
        if (write(l->fd, want & bit ? &on[i] : &off[i], 1) != 1) return -1;
        l->on ^= (uint8_t)bit;
    }
    return 0;
}

void line_close(line_t *l) { if (l->fd >= 0) close(l->fd); l->fd = -1; }
