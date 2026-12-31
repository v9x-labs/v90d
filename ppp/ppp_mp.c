/* Multilink (RFC 1990): one bundle over two links. Fragments in and out, and
 * the links that join and leave. What is negotiated for it is in ppp_lcp.c. */
#include <string.h>
#include "ppp_int.h"

#define MP_BEGIN  0x80u
#define MP_END    0x40u
#define MP_MASK   0xffffffu     /* sequence numbers have 24 bits, or 12 of these */
#define MP_MIN    64u           /* octets of a packet that are worth a fragment */
#define MP_ASTRAY 64u           /* fragments in a row with old numbers: the peer counts anew */
#define MP_TURN   100u          /* ms that one link is ticked before the other's turn, at most */
#define MP_HOLD   1000u         /* ms before a link that joined is used, when nothing comes on it */

/* how far a is ahead of b, below 0: behind */
static int32_t mp_ahead(uint32_t a, uint32_t b)
{
    uint32_t d = (a - b) & MP_MASK;
    return d < 0x800000u ? (int32_t)d : (int32_t)d - 0x1000000;
}

/* ---- receive ---- */

/* whether there is room for fragments that wait, taken now if need be */
static int mp_memory(ppp_bundle_t *b)
{
    if (!b->mp.kept && b->cfg.mp_get)
        b->mp.kept = b->cfg.mp_get(sizeof *b->mp.kept);
    return b->mp.kept != NULL;
}

void mp_end(ppp_bundle_t *b)
{
    if (b->mp.kept)
        b->cfg.mp_put(b->mp.kept);
    memset(&b->mp, 0, sizeof b->mp);
}

/* the first k fragments kept, n octets, go */
static void mp_drop(ppp_mp_t *m, unsigned k, size_t n)
{
    if (!k)
        return;
    m->used = (uint16_t)(m->used - n);
    m->n = (uint8_t)(m->n - k);
    memmove(m->kept->buf, m->kept->buf + n, m->used);
    memmove(m->kept->frag, m->kept->frag + k, m->n * sizeof m->kept->frag[0]);
}

/* RFC 1990 4.1's M: the lowest of the last numbers received on each link.
 * Nothing up to it can still arrive, since the numbers on one link only
 * rise. A link that has held the others up too long is left out. */
static uint32_t mp_low(const ppp_bundle_t *b)
{
    uint32_t low = (b->mp.next - 1u) & MP_MASK;
    unsigned i;
    int any = 0;

    for (i = 0; i < b->n_links; i++) {
        const ppp_t *l = b->links[i];
        if (l->mp_stalled)
            continue;
        if (!any || mp_ahead(l->mp_last, low) < 0)
            low = l->mp_last;
        any = 1;
    }
    return low;
}

/* A whole packet. Of LCP only what changes neither an option nor the state
 * of the link belongs in it (RFC 1990 section 2). */
static void mp_deliver(ppp_bundle_t *b, const uint8_t *d, size_t n)
{
    uint16_t proto;
    size_t off;

    if (n == 0)
        return;                     /* a null fragment (RFC 1990 4.1) */
    if (ppp_hdlc_parse(d, n, 1, 1, &proto, &off) != 0 || n - off > PPP_MAX_MRRU) {
        b->link->cnt.rx_bad_header++;
        return;
    }
    d += off;
    n -= off;
    trace_rx(b->link, proto, d, n);
    if (proto != PPP_PROTO_LCP)
        bundle_input(b->link, proto, d, n);
    else if (n >= 6 && (d[0] >= LCP_ECHO_REQ || (d[0] == LCP_PROTO_REJ && get16(d + 4) != PPP_PROTO_LCP)))
        ppp_fsm_input(&b->link->lcp, d, n);
}

/* Pass up the packets that are whole, and give up those that cannot be.
 * give_up: the first number missing counts as lost whatever M is. */
static void mp_run(ppp_bundle_t *b, int give_up)
{
    ppp_mp_t *m = &b->mp;
    unsigned done = 0;              /* fragments passed up or given up; they go at the end, with one move */
    size_t at = 0;                  /* and their octets */

    for (;;) {
        unsigned i = 0;
        size_t len = 0;             /* octets of the i fragments after them */
        uint32_t miss, last;

        while (done + i < m->n && m->kept->frag[done + i].seq == ((m->next + i) & MP_MASK)) {
            unsigned f = m->kept->frag[done + i].flags, end = f & MP_END;

            if (i == 0 ? !(f & MP_BEGIN) : (f & MP_BEGIN) != 0) {
                /* the rest of a packet whose beginning is lost, or a
                 * packet without an end */
                end = 1;
                if (i == 0)
                    len = m->kept->frag[done + i++].len;
            } else {
                len += m->kept->frag[done + i++].len;
                if (end) {
                    m->wait_ms = 0;
                    mp_deliver(b, m->kept->buf + at, len);
                }
            }
            if (end) {
                m->next = (m->next + i) & MP_MASK;
                done += i;
                at += len;
                i = 0;
                len = 0;
            }
        }
        /* miss: the first number that is not there; last: the last one that
         * is surely lost with it */
        miss = (m->next + i) & MP_MASK;
        last = give_up ? miss : mp_low(b);
        if (done + i < m->n && (give_up || mp_ahead(last, m->kept->frag[done + i].seq) >= 0))
            last = (m->kept->frag[done + i].seq - 1u) & MP_MASK;
        if (mp_ahead(last, miss) < 0) {
            mp_drop(m, done, at);
            if (!m->n)
                m->wait_ms = 0;
            return;
        }
        give_up = 0;
        b->cnt.mp_lost += (uint32_t)mp_ahead(last, miss) + 1u;
        ppp_vj_rx_lost(&b->vj);
        done += i;
        at += len;
        m->next = (last + 1u) & MP_MASK;
        m->wait_ms = 0;
    }
}

void mp_input(ppp_t *p, const uint8_t *d, size_t n)
{
    ppp_bundle_t *b = p->b;
    ppp_mp_t *m = &b->mp;
    size_t hn = p->mp_rx_short ? 2 : 4, at;
    unsigned flags, i;
    uint32_t seq;
    int32_t off;

    if (n < hn) {
        p->cnt.rx_bad_header++;
        return;
    }
    flags = d[0] & (MP_BEGIN | MP_END);
    if (p->mp_rx_short) {
        /* 12 bits: the number nearest to the one due */
        uint32_t low = (get16(d) - m->next) & 0xfffu;
        seq = (m->next + (low < 0x800u ? low : low | (MP_MASK & ~0xfffu))) & MP_MASK;
    } else {
        seq = get32(d) & MP_MASK;
    }
    d += hn;
    n -= hn;
    b->cnt.mp_rx++;
    p->mp_hold_ms = 0;
    off = mp_ahead(seq, m->next);
    if (off >= 0)
        m->astray = 0;
    if ((!m->rx_on && (off < 0 || off >= PPP_MP_FRAGS)) || (off < 0 && ++m->astray >= MP_ASTRAY)) {
        /* the first number of a bundle is 0 (RFC 1990 4.1); a peer that
         * counts from elsewhere is followed */
        m->n = 0;
        m->used = 0;
        m->next = seq;
        m->astray = 0;
        off = 0;
        for (i = 0; i < b->n_links; i++)
            b->links[i]->mp_last = (seq - 1u) & MP_MASK;
    }
    m->rx_on = 1;
    /* the link delivers, also when the number was given up already */
    p->mp_stalled = 0;
    if (mp_ahead(seq, p->mp_last) > 0)
        p->mp_last = seq;
    if (off < 0)
        return;                     /* given up already */
    if (off == 0 && !m->n && flags == (MP_BEGIN | MP_END)) {
        m->next = (seq + 1u) & MP_MASK;
        mp_deliver(b, d, n);
        return;
    }
    if (!mp_memory(b)) {
        mp_run(b, 0);               /* lost, like one that did not come */
        return;
    }
    while (m->n == PPP_MP_FRAGS || m->used + n > PPP_MP_BUF)
        mp_run(b, 1);
    if (mp_ahead(seq, m->next) < 0)
        return;
    /* kept in the order of the numbers, so that the fragments of a packet
     * lie one behind the other */
    for (i = m->n, at = m->used; i > 0 && mp_ahead(m->kept->frag[i - 1].seq, seq) > 0; i--)
        at -= m->kept->frag[i - 1].len;
    if (i == 0 || m->kept->frag[i - 1].seq != seq) {
        memmove(m->kept->buf + at + n, m->kept->buf + at, m->used - at);
        memcpy(m->kept->buf + at, d, n);
        memmove(m->kept->frag + i + 1, m->kept->frag + i, (m->n - i) * sizeof m->kept->frag[0]);
        m->kept->frag[i].seq = seq;
        m->kept->frag[i].len = (uint16_t)n;
        m->kept->frag[i].flags = (uint8_t)flags;
        m->used = (uint16_t)(m->used + n);
        m->n++;
    }
    mp_run(b, 0);
}

/* How much of the ms that pass on link p are new to its bundle. Both links
 * tell the time, in turns of some ms each, and either may stop for a while:
 * a modem that retrains has its PPP held (dce.c). What one link has run, the
 * other does not run again, up to MP_TURN: a link that comes back after a
 * long time is not waited for when the other one stops next. */
uint32_t mp_time(ppp_t *p, uint32_t ms)
{
    ppp_bundle_t *b = p->b;
    uint32_t ran = p->mp_ran_ms < ms ? p->mp_ran_ms : ms;
    ppp_t *q;

    if (b->n_links < 2)
        return ms;
    p->mp_ran_ms -= ran;
    ms -= ran;
    q = b->links[b->links[0] == p];
    q->mp_ran_ms += ms;
    if (q->mp_ran_ms > MP_TURN)
        q->mp_ran_ms = ms > MP_TURN ? ms : MP_TURN;
    return ms;
}

/* Time passes. A packet waits for a fragment that does not come: after
 * PPP_MP_WAIT_MS it is given up, and the links that are behind hold nothing
 * up any more until a fragment comes on them. */
void mp_tick(ppp_bundle_t *b, uint32_t ms)
{
    ppp_mp_t *m = &b->mp;
    unsigned i;

    for (i = 0; i < b->n_links; i++)
        b->links[i]->mp_hold_ms -= ms < b->links[i]->mp_hold_ms ? ms : b->links[i]->mp_hold_ms;
    if (m->tx_marked && m->tx_first && (int32_t)(m->tx_first->tx_octets - m->tx_mark) >= 0)
        m->tx_first = NULL;
    if (!m->n)
        return;
    m->wait_ms += ms;
    if (m->wait_ms < PPP_MP_WAIT_MS)
        return;
    for (i = 0; i < b->n_links; i++)
        if (mp_ahead(b->links[i]->mp_last, m->kept->frag[m->n - 1].seq) < 0)
            b->links[i]->mp_stalled = 1;
    mp_run(b, 1);
}

/* ---- transmit ---- */

/* the most octets of a packet in one fragment on this link */
static size_t mp_most(const ppp_t *l)
{
    return (size_t)l->peer_mru - (l->mp_tx_short ? 2 : 4);
}

static size_t mp_queued(const ppp_t *l)
{
    return l->tx_tail - l->tx_head;
}

/* Whether this link can take a packet of n octets now, at the worst with
 * every one escaped, and the headers, FCS and flag of its fragments. */
static int mp_usable(const ppp_bundle_t *b, const ppp_t *l, size_t n, size_t reserve)
{
    /* RFC 1990 section 6: a fragment goes out on the first link before any
     * goes on the one that has joined */
    if (l->mp_hold_ms || (b->mp.tx_first && b->mp.tx_first != l))
        return 0;
    if (b->tx_alg != PPP_COMP_NONE && l->comp_queue && mp_queued(l) > l->comp_queue)
        return 0;
    return mp_queued(l) + 2 * (n + 10 * (n / mp_most(l) + 1)) + 2 + reserve <= PPP_TX_BUF;
}

int mp_room(const ppp_bundle_t *b, size_t n)
{
    unsigned i;

    for (i = 0; i < b->n_links; i++)
        if (mp_usable(b, b->links[i], n, PPP_TX_RESERVE))
            return 1;
    return 0;
}

/* How many of n octets go on link a, the rest on c, so that both have sent
 * what they hold at the same time. Less than MP_MIN is not split off. */
static size_t mp_share(ppp_mp_t *m, const ppp_t *a, const ppp_t *c, size_t n)
{
    int known = a->line_rate && c->line_rate;
    int64_t ra = known ? a->line_rate : 1, rc = known ? c->line_rate : 1;
    int64_t qa = (int64_t)(mp_queued(a) + a->line_below), qc = (int64_t)(mp_queued(c) + c->line_below);
    int64_t x;

    if (n < 2 * MP_MIN) {
        int64_t d = (qa + (int64_t)n) * rc - (qc + (int64_t)n) * ra;
        /* alike: in turn, so that neither link is idle (RFC 1990 4.1) */
        if (d == 0)
            m->turn ^= 1;
        return d < 0 || (d == 0 && m->turn) ? n : 0;
    }
    x = (ra * (qc + (int64_t)n) - rc * qa) / (ra + rc);
    if (x < (int64_t)MP_MIN)
        return 0;
    return x > (int64_t)(n - MP_MIN) ? n : (size_t)x;
}

/* A packet of the bundle in fragments. 0, or -1 when no link has room. */
static int mp_send(ppp_bundle_t *b, uint16_t proto, const uint8_t *h, size_t hn,
                   const uint8_t *a, size_t an, size_t reserve)
{
    ppp_mp_t *m = &b->mp;
    ppp_t *to[PPP_MP_LINKS];
    size_t part[PPP_MP_LINKS] = { 0 }, n, done = 0, pn = 0;
    uint8_t pre[8];                 /* the Protocol field and h */
    unsigned i, k = 0;

    /* the Protocol field in one octet where the first link has that */
    if (!(b->link->tx_pfc && proto < 0x100))
        pre[pn++] = (uint8_t)(proto >> 8);
    pre[pn++] = (uint8_t)proto;
    if (hn)
        memcpy(pre + pn, h, hn);
    pn += hn;
    n = pn + an;
    for (i = 0; i < b->n_links; i++)
        if (mp_usable(b, b->links[i], n, reserve))
            to[k++] = b->links[i];
    if (!k)
        return -1;
    part[0] = k > 1 ? mp_share(m, to[0], to[1], n) : n;
    part[1] = n - part[0];
    for (i = 0; i < k; i++) {
        while (part[i]) {
            size_t len = part[i] < mp_most(to[i]) ? part[i] : mp_most(to[i]), hl, c;
            uint8_t hd[4 + sizeof pre];

            if (to[i]->mp_tx_short) {
                hl = 2;
                hd[0] = (uint8_t)(m->tx_seq >> 8 & 0x0f);
                hd[1] = (uint8_t)m->tx_seq;
            } else {
                hl = 4;
                put32(hd, m->tx_seq);
            }
            hd[0] |= (uint8_t)((done == 0 ? MP_BEGIN : 0) | (done + len == n ? MP_END : 0));
            c = done < pn ? pn - done : 0;      /* octets of pre in this one */
            if (c > len)
                c = len;
            memcpy(hd + hl, pre + pn - (done < pn ? pn - done : 0), c);
            if (tx_frame(to[i], PPP_PROTO_MP, hd, hl + c, c < len ? a + (done + c - pn) : NULL, len - c,
                         NULL, 0, reserve) != 0)
                return -1;          /* not reached: the room was checked */
            m->tx_seq = (m->tx_seq + 1u) & MP_MASK;
            b->cnt.mp_tx++;
            done += len;
            part[i] -= len;
        }
    }
    if (m->tx_first == to[0] && !m->tx_marked) {
        m->tx_marked = 1;
        m->tx_mark = to[0]->tx_octets + (uint32_t)mp_queued(to[0]);
    }
    return 0;
}

int bundle_frame(ppp_bundle_t *b, uint16_t proto, const uint8_t *h, size_t hn,
                 const uint8_t *a, size_t an, size_t reserve)
{
    if (b->mp.tx_on || bundle_cuts(b, hn + an))
        return mp_send(b, proto, h, hn, a, an, reserve);
    return tx_frame(b->link, proto, h, hn, a, an, NULL, 0, reserve);
}

/* RFC 1990 5.1.1: the MRRU is the MRU of the bundle, from its first link on */
unsigned bundle_mru(const ppp_bundle_t *b)
{
    return b->mp.mrru ? b->mp.mrru : b->link->peer_mru;
}

/* whether a packet with n octets of information is too long for the only
 * link and goes in fragments for that */
int bundle_cuts(const ppp_bundle_t *b, size_t n)
{
    return b->mp.mrru && n > b->link->peer_mru;
}

unsigned ppp_session_mru(const ppp_t *p) { return bundle_mru(p->b); }

int ppp_login_is(const ppp_t *p, const char *name)
{
    size_t n = strlen(name);
    return n == p->login_ulen && memcmp(name, p->login_user, n) == 0;
}

int ppp_same_client(const ppp_t *p, const ppp_t *q)
{
    return p->mp_mrru && q->mp_mrru && p->peer_disc_n == q->peer_disc_n &&
           memcmp(p->peer_disc, q->peer_disc, p->peer_disc_n) == 0;
}

/* ---- links that join and leave ---- */

/* The login on p is good. When it is that of a client with a link here
 * already, the same user at the same end point (RFC 1990 5.1.3), p joins that
 * bundle, or is ended because it may not. 0: p begins a bundle of its own. */
int bundle_join(ppp_t *p)
{
    unsigned max = 0;
    ppp_t *q = p->cfg.other_link && p->mp_mrru ? p->cfg.other_link(p->cfg.ctx, &max) : NULL;
    ppp_bundle_t *b;
    uint8_t both = 0;

    if (!q || q == p || q->phase != PPP_PHASE_NETWORK || !p->auth_ok || !q->auth_ok ||
        p->login_ulen != q->login_ulen || memcmp(p->login_user, q->login_user, p->login_ulen) != 0 ||
        !ppp_same_client(p, q))
        return 0;
    b = q->b;
    if (b->n_links >= max || b->n_links >= PPP_MP_LINKS) {
        request_close(p, PPP_END_LINKS);
        return 1;
    }
    if (login_must_encrypt(p) && !mppe_hold(b)) {
        request_close(p, PPP_END_ENCRYPT_REQUIRED);
        return 1;
    }
    if (b->mppe_have && p->login_lens) {
        /* the key lengths that both logins allow; what is in use already must be one of them */
        both = b->login_lens ? b->login_lens & p->login_lens : p->login_lens;
        if (!both || (mppe_hold(b) && b->mppe_key && !(b->mppe_key & mppe_allowed(b->cfg.mppe_lens, both)))) {
            request_close(p, PPP_END_ENCRYPT_REQUIRED);
            return 1;
        }
    }
    if (!mp_memory(b)) {
        request_close(p, PPP_END_MEMORY);
        return 1;
    }
    if (both) {
        b->login_lens = both;
        if (!mppe_hold(b))
            b->mppe_key = mppe_first(b);
    }
    if (!b->mp.tx_on) {
        b->mp.tx_on = 1;
        b->mp.tx_first = q;
        b->mp.tx_marked = 0;
    }
    p->b = b;
    b->links[b->n_links++] = p;
    p->mp_last = (b->mp.next - 1u) & MP_MASK;
    p->mp_stalled = 0;
    p->mp_hold_ms = MP_HOLD;
    p->mp_ran_ms = q->mp_ran_ms = 0;
    p->cnt.ip_up_ms = q->cnt.ip_up_ms ? p->uptime_ms : 0;
    p->older_ms = q->cnt.ip_up_ms ? q->uptime_ms - q->cnt.ip_up_ms + q->older_ms : 0;
    set_phase(p, PPP_PHASE_NETWORK);
    return 1;
}

/* p goes. When the other link stays, the bundle goes on with it, in its
 * storage. 0: p is the only link, and nothing is done. */
int bundle_leave(ppp_t *p)
{
    ppp_bundle_t *b = p->b;
    ppp_t *q = b->links[b->links[0] == p];

    if (b->n_links < 2)
        return 0;
    p->own.cnt = b->cnt;
    if (b == &p->own) {
        ppp_bundle_t *t = &q->own;
        uint32_t ip = p->cfg.peer_ip;

        /* the client keeps its address, so what p begins next has q's */
        p->cfg.peer_ip = q->cfg.peer_ip;
        q->cfg.peer_ip = ip;
        memcpy(t, b, sizeof *t);
        t->link = q;
        t->cfg.ctx = q->cfg.ctx;
        t->ipcp.ctx = t->ccp.ctx = t->bacp.ctx = t;
        t->ipcp.scratch = t->ccp.scratch = t->bacp.scratch = t->scratch;
        if (t->rx_alg == PPP_COMP_DEFLATE)
            t->cdec.d.s.win = t->cdec.d.win;
        q->b = t;
        ppp_wipe(b, offsetof(ppp_bundle_t, cnt));
        memset(&b->mp, 0, sizeof b->mp);
        bundle_init(p);
        b = t;
        if (q->cfg.took_over)
            q->cfg.took_over(q->cfg.ctx, p->cfg.ctx);
        /* Windows 98 has its IP on the first link alone */
        if (p->cnt.win98)
            request_close(q, PPP_END_LOWER_DOWN);
    }
    p->b = &p->own;
    b->links[0] = q;
    b->n_links = 1;
    b->mp.tx_first = NULL;
    q->mp_hold_ms = 0;
    mp_run(b, 0);
    return 1;
}

/* the client's session is over: every link of it ends */
void bundle_close(ppp_bundle_t *b, ppp_end_t why)
{
    unsigned i;

    for (i = 0; i < b->n_links; i++)
        request_close(b->links[i], why);
}

void ppp_set_line(ppp_t *p, uint32_t bit_s, size_t below)
{
    p->line_rate = bit_s;
    p->line_below = below;
}
