/* Loopback LNS with synthetic PPP frames, no PPP device needed. */
#include <assert.h>
#include <stdio.h>
#include <poll.h>
static unsigned port;
#define L2TP_PORT port
#include "../l2tp.c"

srv_t S[PORTS];
int n_ports = 1;
static int ended;
static ppp_hdlc_rx_t modem;
static const uint8_t frame[] = {255,3,192,33,1,0x7d,0,8,0x7e,3,2,1};

void logf_(int level, const char *fmt, ...) { (void)level; (void)fmt; }
const char *srv_dialed(const srv_t *s) { (void)s; return "5551111"; }
void srv_hangup(srv_t *s) { (void)s; ended++; }
int srv_link(const srv_t *s, uint32_t *a, int *on)
{
    (void)s; (void)a; *on = 1; return SRV_LINK_L2TP;
}
size_t srv_send_raw(srv_t *s, const uint8_t *p, size_t n)
{
    size_t i;
    (void)s;
    if (n > 5) n = 5;
    for (i = 0; i < n; i++) ppp_hdlc_rx_byte(&modem, p[i]);
    return n;
}

static int receive(tunnel *peer, uint8_t *b, int msg)
{
    struct pollfd f = {peer->fd, POLLIN, 0};
    socklen_t len = sizeof peer->peer;
    int n;
    assert(poll(&f, 1, 500) == 1);
    n = recvfrom(peer->fd, b, 512, 0, (struct sockaddr *)&peer->peer, &len);
    assert(n >= 6);
    if (msg) {
        assert(n >= 20 && get16(b) == 0xc802 && get16(b+2) == (unsigned)n && get16(b+18) == (unsigned)msg);
        peer->nr = get16(b+8)+1;
    }
    return n;
}

static const uint8_t *field(uint8_t *p, int n, int attr)
{
    int at = 12;
    while (at+6 <= n) {
        int size = get16(p+at)&1023;
        assert(size >= 6 && at+size <= n);
        if (get16(p+at+4) == (unsigned)attr) return p+at+6;
        at += size;
    }
    assert(0); return NULL;
}

int main(void)
{
    tunnel peer = {0};
    struct sockaddr_in a;
    socklen_t al = sizeof a;
    uint8_t b[512], hash[16], challenge[16] = {1,2,3};
    int n, i;
    memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    peer.fd = socket(AF_INET, SOCK_DGRAM, 0);
    assert(peer.fd >= 0 && !bind(peer.fd, (struct sockaddr *)&a, al));
    assert(!getsockname(peer.fd, (struct sockaddr *)&a, &al));
    port = ntohs(a.sin_port);
    S[0].cfg.lns = INADDR_LOOPBACK; strcpy(S[0].cfg.tunnel_secret, "sample");
    l2tp_poll(0); receive(&peer, b, SCCRQ);
    l2tp_poll(1001); n = receive(&peer, b, SCCRQ);
    assert(get16(b+8) == 0);
    peer.peer_t = get16(field(b, n, 9));
    digest(2, "sample", field(b, n, 11), 16, hash);
    begin(&peer, SCCRP); number(&peer, 9, 123, 2); number(&peer, 2, 256, 2);
    number(&peer, 3, 3, 4); avp(&peer, 7, "lns", 3); avp(&peer, 11, challenge, 16);
    hash[0] ^= 1; avp(&peer, 13, hash, 16); commit(&peer, 1002, 0);
    l2tp_poll(1003); assert(lines[0].state == START);
    peer.control[peer.pending-16] ^= 1; transmit(&peer, peer.control, peer.pending);
    l2tp_poll(1004); n = receive(&peer, b, SCCCN);
    digest(3, "sample", challenge, 16, hash);
    assert(!memcmp(field(b, n, 13), hash, 16));
    ack(&peer); l2tp_poll(1005); n = receive(&peer, b, ICRQ);
    peer.peer_s = get16(field(b, n, 14));
    begin(&peer, ICRP); number(&peer, 14, 321, 2); commit(&peer, 1006, peer.peer_s);
    l2tp_poll(1007); receive(&peer, b, ICCN);
    assert(get16(b+4) == 123 && get16(b+6) == 321); ack(&peer);
    n = ppp_hdlc_encode(b, sizeof b, frame, sizeof frame, NULL, 0, 0xffffffffu, 1);
    l2tp_from_modem(S, b, n); l2tp_from_modem(S, b, n); l2tp_poll(1008);
    assert(receive(&peer, b, 0) == sizeof frame+6);
    n = receive(&peer, b, 0);
    assert(n == sizeof frame+6 && !memcmp(b+6, frame, sizeof frame));
    assert(get16(b) == 2 && get16(b+2) == 123 && get16(b+4) == 321);
    ppp_hdlc_rx_init(&modem, PPP_HDLC_BUF);
    put16(b+2, peer.peer_t); put16(b+4, 0);
    transmit(&peer, b, n); l2tp_poll(1009); assert(!modem.pos);
    put16(b+4, peer.peer_s); transmit(&peer, b, n);
    for (i = 0; i < 20; i++) l2tp_poll(1010+i);
    assert(modem.frames_ok == 1 && modem.len == sizeof frame && !memcmp(modem.buf, frame, sizeof frame));
    begin(&peer, CDN); number(&peer, 14, 321, 2); number(&peer, 1, 1, 2);
    commit(&peer, 1100, peer.peer_s); l2tp_poll(1101);
    assert(ended == 1); l2tp_stop();
    l2tp_poll(2000); l2tp_poll(32001);
    assert(ended == 2);
    l2tp_stop(); close(peer.fd);
    puts("L2TP: loopback negotiation, retry, mutual challenge, PPP framing and disconnect passed");
    return 0;
}
