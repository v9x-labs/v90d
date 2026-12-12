/* RFC 2661 incoming calls. One independent LAC tunnel per calling line.
 * Control uses a window of one. The modem callback only assembles frames,
 * all socket operations run in the daemon's nonblocking poll. */
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include "daemon.h"
#include "l2tp.h"
#include "ppp_hdlc.h"
#include "ppp_md5.h"

#ifndef L2TP_PORT
#define L2TP_PORT 1701
#endif
enum { SCCRQ=1, SCCRP, SCCCN, STOP, HELLO=6, ICRQ=10, ICRP, ICCN, CDN=14, SLI=16 };
enum { IDLE, START, CONNECT, CALL, UP, FAILED };
typedef struct {
    int fd, state, retries, auth_failed;
    uint32_t deadline, started, keepalive, serial;
    uint16_t local_t, local_s, peer_t, peer_s, ns, nr;
    struct sockaddr_in peer;
    uint8_t challenge[16], control[256];
    size_t pending;
    ppp_hdlc_rx_t rx;
    uint8_t out[4096], in[PPP_HDLC_BUF*2+8];
    size_t send_n, pos, len;
} tunnel;
static tunnel lines[PORTS];

static unsigned get16(const uint8_t *p) { return ((unsigned)p[0]<<8) | p[1]; }
static void put16(uint8_t *p, unsigned x) { p[0] = x>>8; p[1] = x; }

static void transmit(tunnel *t, const uint8_t *p, size_t n)
{
    (void)sendto(t->fd, p, n, 0, (struct sockaddr *)&t->peer, sizeof t->peer);
}

static void header(tunnel *t, uint8_t *p, unsigned size, unsigned session)
{
    put16(p, 0xc802); put16(p+2, size); put16(p+4, t->peer_t);
    put16(p+6, session); put16(p+8, t->ns); put16(p+10, t->nr);
}

static void ack(tunnel *t)
{
    uint8_t z[12];
    header(t, z, sizeof z, 0);
    transmit(t, z, sizeof z);
}

static void avp(tunnel *t, unsigned attr, const void *v, size_t n)
{
    uint8_t *p = t->control+t->pending;
    if (n+6 > sizeof t->control-t->pending) { t->state = FAILED; return; }
    put16(p, 0x8000 | (n+6)); put16(p+2, 0); put16(p+4, attr);
    memcpy(p+6, v, n); t->pending += 6+n;
}

static void number(tunnel *t, unsigned attr, unsigned x, int width)
{
    uint8_t b[4];
    put16(b, x>>16); put16(b+2, x); avp(t, attr, b+4-width, width);
}

static void begin(tunnel *t, int msg)
{
    t->pending = 12; number(t, 0, msg, 2);
}

static void commit(tunnel *t, uint32_t now, unsigned session)
{
    header(t, t->control, t->pending, session);
    t->ns++; t->retries = 0; t->deadline = now+1000;
    transmit(t, t->control, t->pending);
}

static void digest(uint8_t id, const char *secret, const uint8_t *p, size_t n, uint8_t out[16])
{
    ppp_md5_t m;
    ppp_md5_init(&m); ppp_md5_update(&m, &id, 1);
    ppp_md5_update(&m, (const uint8_t *)secret, strlen(secret));
    ppp_md5_update(&m, p, n); ppp_md5_final(&m, out);
}

static int start(tunnel *t, const cfg_t *c, uint32_t now)
{
    uint8_t random[24];
    int fd;
    if (!c->lns) return -1;
    fd = open("/dev/urandom", O_RDONLY|O_CLOEXEC);
    if (fd < 0) return -1;
    if (read(fd, random, sizeof random) != sizeof random) { close(fd); return -1; }
    close(fd);
    t->fd = socket(AF_INET, SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC, 0);
    if (t->fd < 0) return -1;
    t->peer.sin_family = AF_INET; t->peer.sin_addr.s_addr = htonl(c->lns);
    t->peer.sin_port = htons(L2TP_PORT);
    t->local_t = get16(random)|1; t->local_s = get16(random+2)|1;
    memcpy(&t->serial, random+4, 4); memcpy(t->challenge, random+8, 16);
    t->state = START; t->started = now;
    ppp_hdlc_rx_init(&t->rx, PPP_HDLC_BUF); t->rx.rx_accm = 0;
    begin(t, SCCRQ); number(t, 2, 0x100, 2); number(t, 3, 2, 4);
    avp(t, 7, "v90d", 4); number(t, 9, t->local_t, 2); number(t, 10, 1, 2);
    if (c->tunnel_secret[0]) avp(t, 11, t->challenge, 16);
    commit(t, now, 0);
    return 0;
}

static void stop(tunnel *t)
{
    if (t->state == IDLE) return;
    if (t->fd >= 0) {
        if (t->peer_t) {
            begin(t, STOP); number(t, 9, t->local_t, 2); number(t, 1, 1, 2);
            commit(t, 0, 0);
        }
        close(t->fd);
    }
    memset(t, 0, sizeof *t);
}

typedef struct {
    unsigned msg, tunnel_id, session_id;
    const uint8_t *challenge, *response;
    size_t size;
} reply;

static int parse(reply *r, const uint8_t *p, size_t n)
{
    int version = 0, framing = 0, host = 0;
    while (n) {
        unsigned f, len, attr;
        if (n < 6) return -1;
        f = get16(p); len = f & 1023; attr = get16(p+4);
        if (len < 6 || len > n || (f & 0x4000)) return -1;
        if (!r->msg && (attr || get16(p+2))) return -1;
        if (get16(p+2)) { if (f & 0x8000) return -1; }
        else switch (attr) {
        case 0: if (len != 8 || r->msg) return -1;
            r->msg = get16(p+6); if (!r->msg) return -1; break;
        case 2: version = len == 8 && get16(p+6) == 0x100; break;
        case 3: framing = len == 10 && (p[9] & 2); break;
        case 7: host = len > 6; break;
        case 9: if (len != 8 || r->tunnel_id) return -1;
            r->tunnel_id = get16(p+6); break;
        case 11: if (len <= 6 || r->challenge) return -1;
            r->challenge = p+6; r->size = len-6; break;
        case 13: if (len != 22 || r->response) return -1;
            r->response = p+6; break;
        case 14: if (len != 8 || r->session_id) return -1;
            r->session_id = get16(p+6); break;
        case 1: case 4: case 6: case 8: case 10: case 32: case 34: case 36: break;
        default: if (f & 0x8000) return -1;
        }
        p += len; n -= len;
    }
    if (r->msg == SCCRP && !(version && framing && host && r->tunnel_id)) return -1;
    return 0;
}

static void control(tunnel *t, const srv_t *s, const uint8_t *p, size_t n, uint16_t port, uint32_t now)
{
    reply r = {0};
    unsigned sid, ns, nr;
    const char *secret = s->cfg.tunnel_secret;
    if (n < 12 || get16(p) != 0xc802 || get16(p+2) != n || get16(p+4) != t->local_t) return;
    sid = get16(p+6); ns = get16(p+8); nr = get16(p+10);
    if (sid && sid != t->local_s) return;
    if (ns != t->nr) { if (n > 12 && t->peer_t) ack(t); return; }
    if (n == 12) { if (nr == t->ns && t->peer_t) t->pending = 0; return; }
    if (parse(&r, p+12, n-12)) return;
    if (r.msg == STOP || (r.msg == CDN && sid == t->local_s)) {
        t->nr++; ack(t); t->state = FAILED; return;
    }
    if (nr != t->ns) return;
    if (t->state == START && r.msg == SCCRP && !sid) {
        uint8_t hash[16];
        if (secret[0]) {
            int i, diff = 0;
            if (!r.response) { t->auth_failed = 1; return; }
            digest(SCCRP, secret, t->challenge, 16, hash);
            for (i = 0; i < 16; i++) diff |= hash[i]^r.response[i];
            if (diff) { t->auth_failed = 1; return; }
        } else if (r.challenge || r.response) { t->auth_failed = 1; return; }
        t->auth_failed = 0;
        t->peer.sin_port = port; t->peer_t = r.tunnel_id;
        t->nr++; t->state = CONNECT;
        begin(t, SCCCN);
        if (r.challenge) { digest(SCCCN, secret, r.challenge, r.size, hash); avp(t, 13, hash, 16); }
        commit(t, now, 0);
    } else if (t->state == CALL && r.msg == ICRP && r.session_id && sid == t->local_s) {
        t->peer_s = r.session_id; t->nr++; t->state = UP;
        begin(t, ICCN); number(t, 24, s->ds.bitrate > 0 ? (unsigned)s->ds.bitrate : 33600, 4);
        number(t, 19, 2, 4); commit(t, now, t->peer_s);
        t->keepalive = now+30000;
    } else if (t->peer_t && (r.msg == HELLO || r.msg == SLI)) {
        t->pending = 0; t->nr++; ack(t);
    }
}

/* Accept length, sequence and offset fields. Data delivery is best effort. */
static void data(tunnel *t, const uint8_t *p, size_t n)
{
    unsigned flags = get16(p);
    size_t off = 2;
    if (t->state != UP || t->len || (flags & 0x800f) != 2) return;
    if (flags & 0x4000) { if (n < 4 || get16(p+2) != n) return; off += 2; }
    if (off+4 > n || get16(p+off) != t->local_t || get16(p+off+2) != t->local_s) return;
    off += 4;
    if (flags & 0x0800) off += 4;
    if (flags & 0x0200) { if (off+2 > n) return; off += 2+get16(p+off); }
    if (off >= n || n-off > PPP_HDLC_BUF-2) return;
    t->pos = 0;
    t->len = ppp_hdlc_encode(t->in, sizeof t->in, p+off, n-off, NULL, 0, 0xffffffffu, 1);
}

void l2tp_from_modem(void *ctx, const uint8_t *oct, size_t n)
{
    tunnel *t = &lines[(srv_t *)ctx-S];
    if (t->state != UP) return;
    /* Several short frames can arrive together following decompression. */
    while (n--) if (ppp_hdlc_rx_byte(&t->rx, *oct++)) {
        size_t size = t->rx.len+6;
        uint8_t *p = t->out+t->send_n;
        if (size+2 > sizeof t->out-t->send_n) continue;
        put16(p, size); put16(p+2, 2); put16(p+4, t->peer_t); put16(p+6, t->peer_s);
        memcpy(p+8, t->rx.buf, t->rx.len); t->send_n += size+2;
    }
}

void l2tp_poll(uint32_t now)
{
    int i;
    for (i = 0; i < n_ports; i++) {
        tunnel *t = &lines[i];
        srv_t *s = &S[i];
        uint32_t addr;
        int online, j;
        if (srv_link(s, &addr, &online) != SRV_LINK_L2TP) { stop(t); continue; }
        if (!online || t->state == FAILED) continue;
        if (!t->state && start(t, &s->cfg, now)) { t->fd = -1; goto failed; }
        for (j = 0; !t->len && j < 8; j++) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            uint8_t b[2048];
            ssize_t n = recvfrom(t->fd, b, sizeof b, 0, (struct sockaddr *)&from, &fl);
            if (n < 0) break;
            if (n < 2 || n == sizeof b || from.sin_addr.s_addr != t->peer.sin_addr.s_addr ||
                (t->peer_t && from.sin_port != t->peer.sin_port)) continue;
            if (b[0] & 128) {
                int before = t->state;
                control(t, s, b, n, from.sin_port, now);
                if (before == CALL && t->state == UP)
                    logf_(CFG_LOG_INFO, "port %d: L2TP connected, forwarding PPP", i+1);
            } else data(t, b, n);
            if (t->state == FAILED) goto failed;
        }
        if (t->state != UP && now-t->started > 30000) goto failed;
        if (t->pending && (int32_t)(now-t->deadline) >= 0) {
            if (++t->retries > 4) goto failed;
            put16(t->control+10, t->nr); transmit(t, t->control, t->pending);
            t->deadline = now+(1000u<<t->retries);
        }
        if (!t->pending && t->state == CONNECT) {
            const char *num = srv_dialed(s);
            t->state = CALL; begin(t, ICRQ); number(t, 14, t->local_s, 2);
            number(t, 15, t->serial, 4); avp(t, 21, num, strlen(num));
            commit(t, now, 0);
        }
        if (!t->pending && t->state == UP && (int32_t)(now-t->keepalive) >= 0) {
            begin(t, HELLO); commit(t, now, 0); t->keepalive = now+30000;
        }
        if (t->send_n) {
            size_t offset = 0;
            while (offset < t->send_n) {
                size_t size = get16(t->out+offset);
                transmit(t, t->out+offset+2, size);
                offset += size+2;
            }
            t->send_n = 0;
        }
        if (t->len) {
            t->pos += srv_send_raw(s, t->in+t->pos, t->len-t->pos);
            if (t->pos == t->len) t->len = 0;
        }
        continue;
failed:
        logf_(CFG_LOG_WARN, "port %d: L2TP: %s", i+1,
              t->auth_failed ? "tunnel authentication failed" :
              t->state == IDLE ? "could not open the tunnel socket or obtain random bytes" :
              t->state == START ? "no valid start reply from the LNS" :
              t->state == CONNECT ? "tunnel confirmation timed out" :
              t->state == CALL ? "incoming call request timed out" :
              t->state == UP ? "control acknowledgement timed out" : "peer closed the session");
        t->state = FAILED; srv_hangup(s);
    }
}

void l2tp_stop(void)
{
    int i;
    for (i = 0; i < PORTS; i++) stop(&lines[i]);
}
