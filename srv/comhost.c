/* A computer on the network and a modem of the box (comhost.h). Ours;
 * written for this project. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                 /* SO_BINDTODEVICE, TCP_KEEPIDLE */
#endif
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <linux/filter.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include "daemon.h"
#include "comhost.h"

/* a computer that is gone without a word: asked after 60 s of silence, and
 * given up 30 s later, or when it has acknowledged nothing for 2 minutes */
#define KEEP_IDLE_S     60
#define KEEP_EVERY_S    10
#define KEEP_TRIES      3
#define UNACKED_MS      120000

static int nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    return fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ? -1 : 0;
}

/* A classic BPF program on the listener, which the kernel runs on every
 * segment for it, the SYN included; 0 drops the segment without an answer. The
 * program sees the segment from the TCP header on, so the source address,
 * octet 12 of the IP header, is read at SKF_NET_OFF. */
static int filter_ips(int fd, const cfg_net_t nets[CFG_NETS_MAX])
{
    struct sock_filter f[3 * CFG_NETS_MAX + 2];
    struct sock_fprog prog;
    int i, n = 0, k = 0;
    while (k < CFG_NETS_MAX && nets[k].mask) k++;
    for (i = 0; i < k; i++) {
        f[n++] = (struct sock_filter)BPF_STMT(BPF_LD | BPF_W | BPF_ABS, (uint32_t)(SKF_NET_OFF + 12));
        f[n++] = (struct sock_filter)BPF_STMT(BPF_ALU | BPF_AND | BPF_K, nets[i].mask);
        /* a match jumps over the other entries and the drop */
        f[n++] = (struct sock_filter)BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nets[i].addr, (uint8_t)(3 * (k - 1 - i) + 1), 0);
    }
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, 0);
    f[n++] = (struct sock_filter)BPF_STMT(BPF_RET | BPF_K, 0xFFFFFFFFu);    /* the whole segment */
    prog.len = (unsigned short)n; prog.filter = f;
    return setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof prog);
}

static int listen_lan(const comport_t *p)
{
    struct sockaddr_in sa;
    int fd, one = 1;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (nonblock(fd) < 0 || setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) < 0) goto fail;
    /* the LAN only: never a dial-up caller (their ppp interfaces) */
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, lan_if, (socklen_t)(strlen(lan_if) + 1)) < 0) goto fail;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(p->port);
    if (p->filtered && filter_ips(fd, p->nets) < 0) goto fail;
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(fd, 2) < 0) goto fail;
    return fd;
fail:
    { int e = errno; close(fd); errno = e; }
    return -1;
}

void comport_close(comport_t *p)
{
    if (p->fd >= 0) close(p->fd);
    p->fd = -1;
}

int comport_set(comport_t *p, int port, const char *name)
{
    if (port == p->port) return 0;
    comport_close(p);
    p->port = (uint16_t)port;
    p->retry_ms = 0;
    if (!port) { logf_(CFG_LOG_INFO, "%s: off", name); return 1; }
    p->fd = listen_lan(p);
    if (p->fd < 0) logf_(CFG_LOG_WARN, "%s: cannot listen on %s port %u: %s (trying again)", name, lan_if, p->port, strerror(errno));
    else logf_(CFG_LOG_INFO, "%s: TCP port %u on %s", name, p->port, lan_if);
    return 1;
}

/* the list or, when it is empty, the subnet of the LAN interface; without an
 * address there none */
static void nets_now(const cfg_net_t allow[CFG_NETS_MAX], cfg_net_t out[CFG_NETS_MAX])
{
    struct ifreq r;
    struct sockaddr_in a, m;
    int i, s;
    memset(out, 0, CFG_NETS_MAX * sizeof *out);
    for (i = 0; i < CFG_NETS_MAX && allow[i].mask; i++) out[i] = allow[i];
    if (i || (s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0)) < 0) return;
    memset(&r, 0, sizeof r);
    strncpy(r.ifr_name, lan_if, IFNAMSIZ - 1);
    if (ioctl(s, SIOCGIFADDR, &r) == 0) {
        memcpy(&a, &r.ifr_addr, sizeof a);
        if (a.sin_addr.s_addr && ioctl(s, SIOCGIFNETMASK, &r) == 0) {
            memcpy(&m, &r.ifr_netmask, sizeof m);
            out[0].mask = ntohl(m.sin_addr.s_addr);
            out[0].addr = ntohl(a.sin_addr.s_addr) & out[0].mask;
        }
    }
    close(s);
}

void comport_allow(comport_t *p, const cfg_net_t allow[CFG_NETS_MAX], const char *name)
{
    cfg_net_t nets[CFG_NETS_MAX];
    nets_now(allow, nets);
    if (p->filtered && !memcmp(nets, p->nets, sizeof nets)) return;
    memcpy(p->nets, nets, sizeof nets);
    p->filtered = 1;
    if (p->fd < 0 || filter_ips(p->fd, nets) == 0) return;
    logf_(CFG_LOG_WARN, "%s: cannot filter TCP port %u by IP: %s (trying again)", name, p->port, strerror(errno));
    comport_close(p);
    p->retry_ms = 0;
}

int comport_accept(comport_t *p, uint32_t now_ms, const char *name)
{
    int fd;
    if (!p->port) return -1;
    if (p->fd < 0) {
        if (p->retry_ms && (int32_t)(now_ms - p->retry_ms) < 0) return -1;
        p->retry_ms = (now_ms + 10000) | 1;     /* never 0, which is "at once" */
        if ((p->fd = listen_lan(p)) < 0) return -1;
        logf_(CFG_LOG_INFO, "%s: TCP port %u on %s", name, p->port, lan_if);
    }
    fd = accept(p->fd, NULL, NULL);
    /* a connection inherits the filter; it is of use on the listener only */
    if (fd >= 0 && p->filtered) (void)setsockopt(fd, SOL_SOCKET, SO_DETACH_FILTER, NULL, 0);
    return fd;
}

void comport_wait(const comport_t *p, wake_t *w)
{
    if (!p->port) return;
    if (p->fd >= 0) wake_fd(w, p->fd, POLLIN);
    else if (p->retry_ms) wake_at(w, p->retry_ms);
    else wake_in(w, 0);
}

void comhost_init(comhost_t *h, dialout_t *modem, const char *name, uint8_t *q, size_t cap)
{
    memset(h, 0, sizeof *h);
    h->fd = -1; h->modem = modem; h->name = name; h->q = q; h->cap = cap;
}

/* one octet of what we send, in telnet's grammar: st 0 between octets of
 * data, else inside a command. Returns whether the octet belongs to the data. */
static int skip(int *st, uint8_t c)
{
    enum { DATA, IAC, VERB, SB, SB_IAC };
    switch (*st) {
    case DATA: if (c == TN_IAC) *st = IAC; return c != TN_IAC;
    case IAC:
        if (c == TN_IAC) { *st = DATA; return 1; }
        *st = c == TN_SB ? SB : c >= TN_WILL ? VERB : DATA;
        return 0;
    case VERB: *st = DATA; return 0;
    case SB: if (c == TN_IAC) *st = SB_IAC; return 0;
    default: *st = c == TN_SE ? DATA : SB; return 0;
    }
}

/* the data out of the queue, telnet's commands stay */
static void drop_data(comhost_t *h)
{
    size_t i, n = 0;
    int st = h->cut;
    for (i = 0; i < h->n; i++) {
        uint8_t c = h->q[i];
        /* the first half of a doubled IAC goes with the second, unless it has been sent */
        if (st == 0 && c == TN_IAC && i + 1 < h->n && h->q[i + 1] == TN_IAC) { i++; continue; }
        if (!skip(&st, c) || (i == 0 && h->cut)) h->q[n++] = c;
    }
    h->n = n;
    h->t.cr_tx = 0;
}

static void lost(comhost_t *h)
{
    h->tell_lost = 1;
    if (!h->lost) logf_(CFG_LOG_WARN, "%s: the computer does not keep up: octets lost", h->name);
    h->lost = 1;
}

/* telnet's own words: whole or not at all */
static void say(comhost_t *h, const uint8_t *p, size_t n)
{
    if (n > h->cap - h->n) { lost(h); return; }
    memcpy(h->q + h->n, p, n);
    h->n += n;
}

void comhost_out(void *ctx, const uint8_t *p, size_t n)
{
    comhost_t *h = ctx;
    size_t room = h->cap - h->n, taken = n;
    if (h->fd < 0) return;
    if (!h->raw) h->n += rfc2217_tx(&h->t, p, n, h->q + h->n, room, &taken);
    else {
        if (taken > room) taken = room;
        memcpy(h->q + h->n, p, taken);
        h->n += taken;
    }
    h->to_host += taken;
    if (taken < n) lost(h);
}

int comhost_allows(const cfg_net_t allow[CFG_NETS_MAX], uint32_t ip)
{
    cfg_net_t nets[CFG_NETS_MAX];
    nets_now(allow, nets);
    return cfg_nets_have(nets, ip);
}

void comhost_take(comhost_t *h, int fd, int raw, const cfg_net_t *allow)
{
    static const char busy[] = "\r\nThe modem is in use.\r\n";
    struct sockaddr_in sa;
    socklen_t sn = sizeof sa;
    uint32_t peer = getpeername(fd, (struct sockaddr *)&sa, &sn) == 0 && sa.sin_family == AF_INET ? ntohl(sa.sin_addr.s_addr) : 0;
    uint8_t b[32];
    int v = 1;
    /* connected just before the list or the box's address changed */
    if (allow && !comhost_allows(allow, peer)) { close(fd); return; }
    if (h->fd >= 0 || h->modem->state != DIALOUT_IDLE) {
        if (send(fd, busy, sizeof busy - 1, MSG_DONTWAIT) < 0) { /* nothing more to say */ }
        close(fd);
        return;
    }
    if (nonblock(fd) < 0) { close(fd); return; }
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &v, sizeof v);
    (void)setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &v, sizeof v);
    v = KEEP_IDLE_S; (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &v, sizeof v);
    v = KEEP_EVERY_S; (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &v, sizeof v);
    v = KEEP_TRIES; (void)setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &v, sizeof v);
#ifdef TCP_USER_TIMEOUT
    v = UNACKED_MS; (void)setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &v, sizeof v);
#endif
    h->fd = fd; h->raw = raw; h->n = 0; h->lost = h->tell_lost = h->cut = 0;
    h->peer = peer; h->from_host = h->to_host = 0;
    rfc2217_init(&h->t);
    if (!raw) say(h, b, rfc2217_hello(&h->t, b, sizeof b));
    logf_(CFG_LOG_INFO, "%s: a computer connected from %u.%u.%u.%u (%s)", h->name,
          peer >> 24, peer >> 16 & 255, peer >> 8 & 255, peer & 255, raw ? "raw" : "telnet, RFC 2217");
}

void comhost_drop(comhost_t *h, const char *why)
{
    if (h->fd < 0) return;
    logf_(CFG_LOG_INFO, "%s: the computer has gone (%s)", h->name, why);
    close(h->fd);
    h->fd = -1; h->n = 0;
    dialout_host_gone(h->modem);
}

/* The modem takes the octets up to a command that changes its state in one go,
 * and the rest after it. */
static void feed(comhost_t *h, const uint8_t *p, size_t n)
{
    size_t k;
    while (n && (k = dialout_host(h->modem, p, n)) > 0) { p += k; n -= k; }
}

void comhost_wait(const comhost_t *h, wake_t *w)
{
    if (h->fd < 0) return;
    /* octets that the modem has no room for stay in the socket for a while */
    if (dialout_room(h->modem)) wake_fd(w, h->fd, POLLIN);
    else wake_in(w, WAKE_BLOCK_MS);
    if (h->n ? !h->t.suspended : h->tell_lost) wake_in(w, WAKE_BLOCK_MS);
}

void comhost_poll(comhost_t *h)
{
    uint8_t in[512], data[512], rep[512 * 4];
    size_t dn, rn, room;
    ssize_t r;

    if (h->fd < 0) return;
    /* from the computer: as much as the modem can take */
    room = dialout_room(h->modem);
    if (room > sizeof in) room = sizeof in;
    r = room ? read(h->fd, in, room) : 0;
    if (r == 0 && room) { comhost_drop(h, "closed"); return; }
    if (r < 0 && errno != EAGAIN && errno != EINTR) { comhost_drop(h, strerror(errno)); return; }
    if (r > 0 && h->raw) { h->from_host += (size_t)r; feed(h, in, (size_t)r); }
    else {
        size_t at = 0;
        while (r > 0 && at < (size_t)r) {
            at += rfc2217_rx(&h->t, in + at, (size_t)r - at, data, &dn, rep, &rn, sizeof rep);
            h->from_host += dn;
            feed(h, data, dn);
            if (h->t.purge & RFC2217_PURGE_OUT) drop_data(h);
            if (h->t.purge & RFC2217_PURGE_IN) dialout_purge(h->modem);
            h->t.purge = 0;
            say(h, rep, rn);
        }
    }
    /* the control lines: raw has none, there closing the connection is the
     * hang-up. A change that finds the queue full waits for room. */
    if (!h->raw) {
        int ch, dtr = rfc2217_dtr(&h->t, &ch);
        if (ch) dialout_dtr(h->modem, dtr);
        h->n += rfc2217_modemstate(&h->t, dialout_dcd(h->modem), dialout_ri(h->modem), h->q + h->n, h->cap - h->n);
        if (h->tell_lost && h->cap - h->n >= RFC2217_REPLY_MAX) {
            h->n += rfc2217_overrun(&h->t, h->q + h->n, h->cap - h->n);
            h->tell_lost = 0;
        }
    }
    if (h->n && !h->t.suspended) {
        r = write(h->fd, h->q, h->n);
        if (r < 0 && errno != EAGAIN && errno != EINTR) { comhost_drop(h, strerror(errno)); return; }
        if (r > 0) {
            ssize_t i;
            for (i = 0; !h->raw && i < r; i++) (void)skip(&h->cut, h->q[i]);
            memmove(h->q, h->q + r, h->n - (size_t)r); h->n -= (size_t)r;
        }
    }
    if (!h->n) h->lost = 0;
}
