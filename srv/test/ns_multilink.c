/* Multilink through the real daemon, in a private network namespace (run
 * through `unshare -Urn`, see the Makefile): v90d with two packet sockets as
 * its telephone lines, which sleep on hook as the driver's do, a computer with
 * two modems on the other ends, and the kernel's UDP over the daemon's TUN
 * devices. The connection keeps its address, device and MTU when either line
 * goes.
 *
 *   ns_multilink PATH-TO-v90d SCRATCH-DIR */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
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
#include "tun.h"

#define BLK 80
#define LOCAL 0x0a404001u           /* the server's end of both devices */
#define PEER1 0x0a404002u           /* the client's address on port 1 */
#define PEER2 0x0a404003u           /* and on port 2 */
#define PORT 7000

static int line_fd[2], udp, dead;
static int asleep[2], slept[2];     /* the line gives no blocks (srv/line.h, line_sleep); how often it began to */
static uint8_t heard[2][BLK];       /* the daemon's last block on each line */
static int c_got, c_bad;            /* the kernel's datagrams at the client */
static uint32_t my_ip;              /* the address the client was given */

/* datagram k: 40 octets and more made from k; every fifth has longest, 1372 for
 * an IP packet with the 1400 of the client's MRRU */
static size_t longest = 1372;
static size_t mkd(int k, uint8_t *p)
{
    size_t n = k % 5 == 4 ? longest : 40 + (size_t)k * 131 % 1300, i;
    for (i = 0; i < n; i++) p[i] = (uint8_t)(i * 31 + (size_t)k * 7);
    p[0] = (uint8_t)k;
    return n;
}
static uint32_t rd(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void wr(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* what else the kernel sends of its own is no matter here */
static void arrived(const uint8_t *p, size_t n)
{
    uint8_t w[1700];
    if (n < 28 || p[0] != 0x45 || p[9] != 17 || (p[22] << 8 | p[23]) != PORT) return;
    c_got++;
    if (rd(p + 12) != LOCAL || rd(p + 16) != my_ip || mkd(p[28], w) != n - 28 || memcmp(w, p + 28, n - 28) != 0) c_bad++;
}
static void from_client(int k)
{
    uint8_t p[1700]; size_t n = mkd(k, p + 28) + 28, i; uint32_t s = 0;
    memset(p, 0, 28);
    p[0] = 0x45; p[2] = (uint8_t)(n >> 8); p[3] = (uint8_t)n; p[8] = 64; p[9] = 17;
    wr(p + 12, my_ip); wr(p + 16, LOCAL);
    for (i = 0; i < 20; i += 2) s += (uint32_t)(p[i] << 8 | p[i + 1]);
    s = (s & 0xffff) + (s >> 16); s = ~(s + (s >> 16));
    p[10] = (uint8_t)(s >> 8); p[11] = (uint8_t)s;
    p[20] = p[22] = PORT >> 8; p[21] = p[23] = PORT & 255;
    p[24] = (uint8_t)((n - 20) >> 8); p[25] = (uint8_t)(n - 20);
    client_send(p, n, 0);
}

/* what the daemon says on a line: with wait its answer to a block, else what
 * is there already. It puts a line to sleep that is on hook and has no block
 * to answer. */
static void hear(int p, int wait)
{
    uint8_t m[256]; ssize_t n;
    for (;;) {
        n = recv(line_fd[p], m, sizeof m, wait ? 0 : MSG_DONTWAIT);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && !wait && errno == EAGAIN) return;
        if (n <= 0) { dead = 1; return; }
        if (n == 1 && m[0] == 'z' && !wait && !P[p].off) { asleep[p] = 1; slept[p]++; memset(heard[p], 0xff, BLK); }
        else if (n == 1 && m[0] == 's') asleep[p] = 0;
        else if (n == BLK) { memcpy(heard[p], m, BLK); if (wait) return; }
    }
}
/* 10 ms of both lines */
static void go(void)
{
    uint8_t o[1 + BLK]; int p, k;
    for (p = 0; p < 2 && !dead; p++) {
        o[0] = (uint8_t)P[p].off;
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

static int mtu_of(const char *dev)
{
    struct ifreq r;
    memset(&r, 0, sizeof r); strcpy(r.ifr_name, dev);
    return ioctl(udp, SIOCGIFMTU, &r) < 0 ? -1 : r.ifr_mtu;
}
/* the far address of a device */
static uint32_t peer_of(const char *dev)
{
    struct ifreq r; struct sockaddr_in a;
    memset(&r, 0, sizeof r); strcpy(r.ifr_name, dev);
    if (ioctl(udp, SIOCGIFDSTADDR, &r) < 0) return 0;
    memcpy(&a, &r.ifr_dstaddr, sizeof a);
    return ntohl(a.sin_addr.s_addr);
}

static void call(int p)
{
    int i;
    client_dial(p, V90M_MOD_V34, "5550123");
    for (i = 0; i < 6000 && L[p].login != 2 && !dead; i++) go();
    CHECK_EQ_I(L[p].login, 2);
    go_ms(4000);
    if (L[p].ip) my_ip = L[p].ip;
}
static void hang_up(int p) { P[p].off = 0; go_ms(1000); }

/* 20 datagrams each way between the kernel and the client: from the client
 * they come in on dev */
static void traffic(const char *dev)
{
    struct sockaddr_in to;
    uint8_t b[1700], w[1700]; int k, i, got = 0, bad = 0;
    const unsigned want = if_nametoindex(dev);
    memset(&to, 0, sizeof to); to.sin_family = AF_INET; to.sin_port = htons(PORT); to.sin_addr.s_addr = htonl(my_ip);
    c_got = c_bad = 0;
    for (k = i = 0; i < 4000 && !dead && (got < 20 || c_got < 20); i++) {
        if (i % 60 == 0 && k < 20) {
            size_t n = mkd(k, b);
            from_client(k++);
            CHECK_EQ_I(sendto(udp, b, n, 0, (struct sockaddr *)(void *)&to, sizeof to), (long)n);
        }
        go();
        for (;;) {
            char ctl[CMSG_SPACE(sizeof(struct in_pktinfo))]; struct sockaddr_in a; struct in_pktinfo pi; struct cmsghdr *h;
            struct iovec v = { b, sizeof b };
            struct msghdr m; ssize_t n;
            memset(&m, 0, sizeof m); memset(&pi, 0, sizeof pi);
            m.msg_name = &a; m.msg_namelen = sizeof a; m.msg_iov = &v; m.msg_iovlen = 1; m.msg_control = ctl; m.msg_controllen = sizeof ctl;
            if ((n = recvmsg(udp, &m, MSG_DONTWAIT)) < 0) break;
            for (h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h))
                if (h->cmsg_level == IPPROTO_IP && h->cmsg_type == IP_PKTINFO) memcpy(&pi, CMSG_DATA(h), sizeof pi);
            got++;
            if (n < 1 || mkd(b[0], w) != (size_t)n || memcmp(w, b, (size_t)n) != 0 || ntohl(a.sin_addr.s_addr) != my_ip || (unsigned)pi.ipi_ifindex != want) bad++;
        }
    }
    printf("  %s, lines %d%d: %d datagrams from the client, %d to it, %.1f s\n", dev, P[0].off, P[1].off, got, c_got, i / 100.0);
    CHECK_EQ_I(got, 20); CHECK_EQ_I(bad, 0); CHECK_EQ_I(c_got, 20); CHECK_EQ_I(c_bad, 0);
}
/* A datagram that is longer than the device's MTU: the kernel takes it from
 * the client whole. */
static void over_mtu(const char *dev)
{
    uint8_t b[1700], w[1700]; ssize_t n = -1; int i;
    longest = PPP_MAX_MRRU - 28;
    CHECK(mtu_of(dev) < PPP_MAX_MRRU);
    from_client(4);
    for (i = 0; i < 300 && n < 0; i++) { go(); n = recv(udp, b, sizeof b, MSG_DONTWAIT); }
    CHECK_EQ_I(n, PPP_MAX_MRRU - 28); CHECK(n > 0 && mkd(4, w) == (size_t)n && !memcmp(w, b, (size_t)n));
    longest = 1372;
}
/* the connection of port 1: on ppp0 whichever line carries it */
static void as_before(void)
{
    CHECK_EQ_I(peer_of("ppp0"), PEER1); CHECK_EQ_I(mtu_of("ppp0"), 1400);
    CHECK_EQ_I(peer_of("ppp1"), PEER2); CHECK_EQ_I(mtu_of("ppp1"), 1500);
    traffic("ppp0");
}

int main(int argc, char **argv)
{
    char conf[300], log[300], err[CFG_ERR_MAX]; char spec[2][300]; struct sockaddr_un un; cfg_t c; int lis[2], i, st, one = 1; pid_t pid; struct ifreq ifr; struct sockaddr_in sa; struct rlimit lim = { 0, 0 };
    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGPIPE, SIG_IGN);
    udp = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    memset(&ifr, 0, sizeof ifr); strcpy(ifr.ifr_name, "lo"); ifr.ifr_flags = IFF_UP;
    CHECK(ioctl(udp, SIOCSIFFLAGS, &ifr) == 0);
    CHECK(setsockopt(udp, IPPROTO_IP, IP_PKTINFO, &one, sizeof one) == 0);
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(PORT);
    CHECK(bind(udp, (struct sockaddr *)(void *)&sa, sizeof sa) == 0);

    cfg_default(&c);
    c.multilink = 1; c.auth = CFG_AUTH_LOGIN; c.logins = CFG_LOGIN_PAP; c.v42 = c.v42bis = 0; c.status_port = 8080;
    strcpy(c.line_number, "5550123"); c.rings = 1; c.svc_menu = 0;
    c.n_users = 1; strcpy(c.users[0].name, "alice"); strcpy(c.users[0].secret, "pw"); c.users[0].two_links = 1;
    c.ppp_local = LOCAL; c.ppp_peer = PEER1; c.port2.ppp_peer = PEER2;
    snprintf(conf, sizeof conf, "%s/ns_multilink.conf", argv[2]);
    snprintf(log, sizeof log, "%s/ns_multilink.log", argv[2]);
    i = cfg_save(&c, conf, err, sizeof err); if (i != CFG_OK) { printf("  %s\n", err); return 1; }
    for (i = 0; i < 2; i++) {
        snprintf(spec[i], sizeof spec[i], "seq:%s/ml-line%d", argv[2], i);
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
    client_reset(); K.mrru = 1400;
    go_ms(2500);
    CHECK_EQ_I(if_address("ppp0"), LOCAL); CHECK_EQ_I(peer_of("ppp0"), PEER1); CHECK_EQ_I(peer_of("ppp1"), PEER2);

    /* two lines, and both carry the packets */
    call(0); CHECK_EQ_I(my_ip, PEER1); as_before();
    call(1); CHECK(!L[1].network && !L[1].ended); as_before(); CHECK(L[0].frags > 5 && L[1].frags > 5);
    /* the first goes: port 2 has its device and address, also when the first
     * line sleeps; it comes back */
    hang_up(0); as_before(); CHECK(asleep[0]); as_before();
    call(0); CHECK(!L[0].network && !L[0].ended); as_before(); CHECK(L[0].frags > 5);
    /* the second goes and comes back, and then the first is the one to go first */
    hang_up(1); as_before();
    call(1); as_before();
    hang_up(0); as_before();
    hang_up(1);
    /* the next calls have what belongs to their ports */
    for (i = 1; i >= 0; i--) {
        const char *dev = i ? "ppp1" : "ppp0";
        client_reset(); K.mrru = 1400;
        call(i); CHECK_EQ_I(my_ip, i ? PEER2 : PEER1);
        CHECK_EQ_I(peer_of("ppp0"), PEER1); CHECK_EQ_I(peer_of("ppp1"), PEER2);
        CHECK_EQ_I(mtu_of(dev), 1400); CHECK_EQ_I(mtu_of(i ? "ppp0" : "ppp1"), 1500);
        traffic(dev);
        hang_up(i);
        CHECK_EQ_I(mtu_of(dev), 1500);
    }
    /* an MRRU of 1614: whole packets of 1500 octets, and longer ones from the client */
    client_reset(); K.mrru = PPP_MAX_MRRU;
    call(0); call(1); CHECK_EQ_I(mtu_of("ppp0"), 1500);
    longest = 1472; traffic("ppp0"); over_mtu("ppp0");
    hang_up(0); hang_up(1);
    CHECK(!dead); CHECK(slept[0] > 1 && slept[1] > 0);
    kill(pid, SIGTERM);
    for (i = 0; i < 400 && !dead; i++) go();
    for (i = 0; i < 2; i++) close(line_fd[i]);
    CHECK_EQ_I(waitpid(pid, &st, 0), pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    T_REPORT("ns_multilink");
}
