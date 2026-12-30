/* See tun.h. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <net/route.h>
#include <linux/if_tun.h>
#include <linux/ppp_defs.h>
#include <linux/ppp-ioctl.h>
#include "ppp_hdlc.h"
#include "tun.h"

#ifndef N_PPP
#define N_PPP 3
#endif

/* A device made the PPP way (no TUN driver): the kernel's PPP unit pppN,
 * with an asynchronous PPP channel on a pseudo-terminal under it. We hold
 * the terminal's master end and speak HDLC-framed PPP with the kernel's
 * framer on the other side; it carries bare IP (protocol 0x0021) and
 * nothing else, no LCP: the kernel's PPP needs none to pass packets. */
typedef struct {
    int master, slave, unit, chan;      /* master is the descriptor the caller holds; -1 = free */
    ppp_hdlc_rx_t rx;
    uint8_t in[2048];
    int in_n, in_pos;
    tun_tail_t tail;                    /* the rest of a frame the terminal could not take yet */
} pppdev;

#define PPPDEV_MAX 4
static pppdev P[PPPDEV_MAX];           /* zero (bss): ppp_slots marks them free before the first look */
/* the table, every place free (master -1) from the first use on; set here
 * rather than by an initialiser, which would put the whole table in the
 * image's data */
static pppdev *ppp_slots(void)
{
    static int ready;
    int i;
    if (!ready) {
        for (i = 0; i < PPPDEV_MAX; i++) P[i].master = P[i].slave = P[i].unit = P[i].chan = -1;
        ready = 1;
    }
    return P;
}
/* the rest of a frame fits however it was escaped (tun.h cannot see ppp_hdlc.h) */
typedef char tun_tail_fits[TUN_TAIL_MAX >= 2 * PPP_HDLC_BUF + 8 ? 1 : -1];

static pppdev *ppp_of(int fd)
{
    pppdev *slots = ppp_slots();
    int i;
    if (fd < 0) return NULL;
    for (i = 0; i < PPPDEV_MAX; i++) if (slots[i].master == fd) return &slots[i];
    return NULL;
}

static void set_addr(struct sockaddr *sa, uint32_t ip)
{
    struct sockaddr_in *in = (struct sockaddr_in *)(void *)sa;
    memset(in, 0, sizeof *in);
    in->sin_family = AF_INET; in->sin_addr.s_addr = htonl(ip);
}

/* address, peer, MTU and up, on whichever device `name` is */
static int if_setup(const char *name, uint32_t local, uint32_t peer, int mtu)
{
    struct ifreq ifr;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), err;
    if (s < 0) return -1;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    set_addr(&ifr.ifr_addr, local);
    if (ioctl(s, SIOCSIFADDR, &ifr) < 0) goto fail;
    set_addr(&ifr.ifr_dstaddr, peer);
    if (ioctl(s, SIOCSIFDSTADDR, &ifr) < 0) goto fail;
    set_addr(&ifr.ifr_netmask, 0xFFFFFFFFu);
    if (ioctl(s, SIOCSIFNETMASK, &ifr) < 0) goto fail;
    ifr.ifr_mtu = mtu;
    if (ioctl(s, SIOCSIFMTU, &ifr) < 0) goto fail;
    if (ioctl(s, SIOCGIFFLAGS, &ifr) < 0) goto fail;
    ifr.ifr_flags |= IFF_UP | IFF_RUNNING | IFF_POINTOPOINT;
    if (ioctl(s, SIOCSIFFLAGS, &ifr) < 0) goto fail;
    close(s);
    return 0;
fail:
    err = errno;
    close(s);
    errno = err;
    return -1;
}

static void ppp_free(pppdev *d)
{
    if (d->chan >= 0) close(d->chan);
    if (d->unit >= 0) close(d->unit);
    if (d->slave >= 0) close(d->slave);
    if (d->master >= 0) close(d->master);
    d->master = d->slave = d->unit = d->chan = -1;
}

/* pppN on a pseudo-terminal; name must be "ppp" and a number */
static int ppp_open(const char *name, uint32_t local, uint32_t peer, int mtu)
{
    pppdev *d = NULL, *slots = ppp_slots();
    struct termios t;
    struct npioctl np;
    int i, ldisc = N_PPP, unit, chan, err;
    char *end;
    if (strncmp(name, "ppp", 3) != 0) { errno = EINVAL; return -1; }
    unit = (int)strtol(name + 3, &end, 10);
    if (*end || end == name + 3) { errno = EINVAL; return -1; }
    for (i = 0; i < PPPDEV_MAX; i++) if (slots[i].master < 0) { d = &slots[i]; break; }
    if (!d) { errno = EMFILE; return -1; }
    memset(d, 0, sizeof *d);
    d->master = d->slave = d->unit = d->chan = -1;

    d->master = posix_openpt(O_RDWR | O_NOCTTY);
    if (d->master < 0 || grantpt(d->master) < 0 || unlockpt(d->master) < 0) goto fail;
    (void)fcntl(d->master, F_SETFD, FD_CLOEXEC);     /* posix_openpt takes no O_CLOEXEC: not for the children */
    d->slave = open(ptsname(d->master), O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (d->slave < 0) goto fail;
    if (tcgetattr(d->slave, &t) == 0) { cfmakeraw(&t); tcsetattr(d->slave, TCSANOW, &t); }
    if (ioctl(d->slave, TIOCSETD, &ldisc) < 0) goto fail;
    if (ioctl(d->slave, PPPIOCGCHAN, &chan) < 0) goto fail;
    d->unit = open("/dev/ppp", O_RDWR | O_CLOEXEC);
    if (d->unit < 0 || ioctl(d->unit, PPPIOCNEWUNIT, &unit) < 0) goto fail;
    d->chan = open("/dev/ppp", O_RDWR | O_CLOEXEC);
    if (d->chan < 0 || ioctl(d->chan, PPPIOCATTCHAN, &chan) < 0 || ioctl(d->chan, PPPIOCCONNECT, &unit) < 0) goto fail;
    np.protocol = PPP_IP; np.mode = NPMODE_PASS;
    if (ioctl(d->unit, PPPIOCSNPMODE, &np) < 0) goto fail;
    fcntl(d->master, F_SETFD, FD_CLOEXEC);
    fcntl(d->master, F_SETFL, fcntl(d->master, F_GETFL) | O_NONBLOCK);
    if (if_setup(name, local, peer, mtu) < 0) goto fail;
    ppp_hdlc_rx_init(&d->rx, PPP_HDLC_BUF);
    d->rx.rx_accm = 0;      /* take control characters as they come */
    return d->master;
fail:
    err = errno;
    ppp_free(d);
    errno = err;
    return -1;
}

int tun_readdress(const char *name, uint32_t local, uint32_t peer, int mtu)
{
    return if_setup(name, local, peer, mtu);
}

int tun_set_mtu(const char *name, int mtu)
{
    struct ifreq ifr;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0), r, err;
    if (s < 0) return -1;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    ifr.ifr_mtu = mtu;
    r = ioctl(s, SIOCSIFMTU, &ifr);
    err = errno;
    close(s);
    errno = err;
    return r < 0 ? -1 : 0;
}

/* A client gets IPv4 only (there is no IPV6CP), so its device has no IPv6. A
 * kernel without IPv6 has no such file. */
static void no_ipv6(const char *name)
{
    char path[64];
    int fd;
    snprintf(path, sizeof path, "/proc/sys/net/ipv6/conf/%s/disable_ipv6", name);
    fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return;
    if (write(fd, "1", 1) < 0) { }
    close(fd);
}

int tun_open(const char *name, uint32_t local, uint32_t peer, int mtu)
{
    struct ifreq ifr;
    int fd, err;
    fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        /* no TUN driver (the OBi200's Linux 2.6.30): the PPP way */
        if ((errno == ENOENT || errno == ENODEV || errno == ENXIO) && access("/dev/ppp", F_OK) == 0)
            return ppp_open(name, local, peer, mtu);
        return -1;
    }
    memset(&ifr, 0, sizeof ifr);
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
    strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    if (ioctl(fd, TUNSETIFF, &ifr) < 0) goto fail;
    no_ipv6(name);
    if (if_setup(name, local, peer, mtu) < 0) goto fail;
    return fd;
fail:
    err = errno;
    close(fd);
    errno = err;
    return -1;
}

int tun_open6(const char *name, int mtu, const uint8_t prefix[16], int plen)
{
    struct ifreq ifr;
    struct in6_rtmsg rt;
    int fd, s, err;
    fd = open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return -1;
    memset(&ifr, 0, sizeof ifr);
    ifr.ifr_flags = IFF_TUN | IFF_NO_PI;
    strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    if (ioctl(fd, TUNSETIFF, &ifr) < 0) goto fail;
    s = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) goto fail;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, name, IFNAMSIZ - 1);
    ifr.ifr_mtu = mtu;
    if (ioctl(s, SIOCSIFMTU, &ifr) < 0) goto fail_s;
    if (ioctl(s, SIOCGIFFLAGS, &ifr) < 0) goto fail_s;
    ifr.ifr_flags |= IFF_UP;
    if (ioctl(s, SIOCSIFFLAGS, &ifr) < 0) goto fail_s;
    memset(&rt, 0, sizeof rt);
    memcpy(&rt.rtmsg_dst, prefix, 16);
    rt.rtmsg_dst_len = (unsigned short)plen;
    rt.rtmsg_metric = 1;
    rt.rtmsg_flags = RTF_UP;
    rt.rtmsg_ifindex = (int)if_nametoindex(name);
    if (ioctl(s, SIOCADDRT, &rt) < 0 && errno != EEXIST) goto fail_s;
    close(s);
    return fd;
fail_s:
    err = errno; close(s); errno = err;
fail:
    err = errno; close(fd); errno = err;
    return -1;
}

ssize_t tun_read(int fd, uint8_t *buf, size_t cap)
{
    pppdev *d = ppp_of(fd);
    if (!d) return read(fd, buf, cap);
    if (d->tail.n) (void)tun_tail_flush(&d->tail, fd);
    for (;;) {
        while (d->in_pos < d->in_n) {
            const uint8_t *f;
            size_t n, h = 0;
            int good;
            d->in_pos += (int)ppp_hdlc_rx(&d->rx, d->in + d->in_pos, (size_t)(d->in_n - d->in_pos), &good);
            if (!good) continue;
            f = d->rx.buf; n = d->rx.len;
            if (n >= 2 && f[0] == 0xff && f[1] == 0x03) h = 2;     /* address and control */
            if (n < h + 1) continue;
            if (f[h] & 1) {                                         /* one-octet protocol */
                if (f[h] != 0x21) continue;
                h += 1;
            } else {
                if (n < h + 2 || f[h] != 0x00 || f[h + 1] != 0x21) continue;
                h += 2;
            }
            if (n - h > cap) continue;
            memcpy(buf, f + h, n - h);
            return (ssize_t)(n - h);
        }
        {
            ssize_t r = read(fd, d->in, sizeof d->in);
            if (r <= 0) return r;
            d->in_n = (int)r; d->in_pos = 0;
        }
    }
}

int tun_tail_flush(tun_tail_t *t, int fd)
{
    while (t->off < t->n) {
        ssize_t r = write(fd, t->buf + t->off, t->n - t->off);
        if (r < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return 1;
            t->n = t->off = 0;
            return -1;
        }
        t->off += (size_t)r;
    }
    t->n = t->off = 0;
    return 0;
}

ssize_t tun_tail_write(tun_tail_t *t, int fd, const uint8_t *f, size_t n)
{
    size_t done = 0;
    int k = tun_tail_flush(t, fd);
    if (k < 0) return -1;
    if (k > 0) { errno = EAGAIN; return -1; }       /* the one before is not done: this one is dropped */
    if (n > sizeof t->buf) { errno = EMSGSIZE; return -1; }
    while (done < n) {
        ssize_t r = write(fd, f + done, n - done);
        if (r < 0) {
            if (errno == EINTR) continue;
            /* the terminal's buffer is full: the kernel's side is behind.
             * Half a frame would corrupt the next: the rest goes later
             * (tun_flush), the loop does not wait for it */
            if ((errno == EAGAIN || errno == EWOULDBLOCK) && done) break;
            return -1;
        }
        done += (size_t)r;
    }
    if (done < n) { memcpy(t->buf, f + done, n - done); t->n = n - done; t->off = 0; }
    return (ssize_t)n;
}

ssize_t tun_write(int fd, const uint8_t *pkt, size_t len)
{
    static const uint8_t head[4] = { 0xff, 0x03, 0x00, 0x21 };
    uint8_t out[2 * PPP_HDLC_BUF + 8];
    pppdev *d = ppp_of(fd);
    size_t n;
    if (!d) return write(fd, pkt, len);
    n = ppp_hdlc_encode(out, sizeof out, head, sizeof head, pkt, len, 0xffffffffu, 1);
    if (!n) { errno = EMSGSIZE; return -1; }
    return tun_tail_write(&d->tail, fd, out, n) < 0 ? -1 : (ssize_t)len;
}

void tun_flush(int fd)
{
    pppdev *d = ppp_of(fd);
    if (d && d->tail.n) (void)tun_tail_flush(&d->tail, fd);
}

void tun_close(int fd)
{
    pppdev *d = ppp_of(fd);
    if (d) ppp_free(d);
    else if (fd >= 0) close(fd);
}

uint32_t if_address(const char *ifname)
{
    struct ifreq ifr;
    uint32_t ip = 0;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return 0;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    if (ioctl(s, SIOCGIFADDR, &ifr) == 0)
        ip = ntohl(((struct sockaddr_in *)(void *)&ifr.ifr_addr)->sin_addr.s_addr);
    close(s);
    return ip;
}

int if_mac(const char *ifname, uint8_t mac[6])
{
    struct ifreq ifr;
    int r = -1;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -1;
    memset(&ifr, 0, sizeof ifr);
    strncpy(ifr.ifr_name, ifname, IFNAMSIZ - 1);
    if (ioctl(s, SIOCGIFHWADDR, &ifr) == 0) {
        memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
        r = 0;
    }
    close(s);
    return r;
}

/* the text of the file sys/dir/name/file, "" when it cannot be read; 0 or -1 */
static int sys_text(const char *sys, const char *dir, const char *name, const char *file, char *b, size_t cap)
{
    char path[128];
    ssize_t n = -1;
    int fd;
    b[0] = 0;
    if ((size_t)snprintf(path, sizeof path, "%s/%s/%s%s", sys, dir, name, file) >= sizeof path) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    n = read(fd, b, cap - 1);
    close(fd);
    b[n > 0 ? n : 0] = 0;
    return n > 0 ? 0 : -1;
}

int if_jack(const char *sys, const char *ifname, const char *jack, int *mbps, int *full)
{
    char b[24], phy[128];
    *mbps = *full = 0;
    if (sys_text(sys, "devices/platform/jacks", jack, "", b, sizeof b) == 0) {
        if (strncmp(b, "down", 4) == 0) return 0;
        if (b[0] < '0' || b[0] > '9') return -1;
        *mbps = atoi(b);
        *full = strstr(b, "full") != NULL;
        return 1;
    }
    if ((size_t)snprintf(phy, sizeof phy, "%s/class/net/%s/phydev", sys, ifname) >= sizeof phy ||
        strcmp(jack, "lan") != 0 || access(phy, F_OK) != 0) return -1;
    if (sys_text(sys, "class/net", ifname, "/carrier", b, sizeof b) != 0) return -1;
    if (b[0] != '1') return 0;
    /* the kernel says -1 for a speed it does not know */
    if (sys_text(sys, "class/net", ifname, "/speed", b, sizeof b) == 0 && atoi(b) > 0) *mbps = atoi(b);
    *full = sys_text(sys, "class/net", ifname, "/duplex", b, sizeof b) == 0 && strncmp(b, "full", 4) == 0;
    return 1;
}
