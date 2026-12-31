/* PPP server session: the nonce pool, phases, the transmit path, the
 * option judging the control protocols share, the network phase, the
 * receive dispatch and the API. LCP, authentication, IPCP, CCP and the
 * data path are in ppp_lcp.c, ppp_auth.c, ppp_ipcp.c, ppp_ccp.c and
 * ppp_data.c. See ppp.h for the API. */
#include <string.h>
#include "ppp_int.h"

/* ---------------------------------------------------------------- */
/* nonce generator: an MD5-stirred pool. Its quality is that of the seed
 * and of whatever the caller feeds to ppp_add_entropy(). */

static void pool_mix(ppp_t *p, const uint8_t *data, size_t n, uint8_t tag,
                     uint8_t out[16])
{
    ppp_md5_t m;
    uint8_t extra[13];

    put32(extra, p->pool_ctr);
    put32(extra + 4, p->uptime_ms);
    put32(extra + 8, p->rx_octets);
    extra[12] = tag;
    ppp_md5_init(&m);
    ppp_md5_update(&m, p->pool, 16);
    ppp_md5_update(&m, extra, sizeof extra);
    ppp_md5_update(&m, data, n);
    ppp_md5_final(&m, out);
}

void ppp_add_entropy(ppp_t *p, const uint8_t *data, size_t n)
{
    p->pool_ctr++;
    pool_mix(p, data, n, 'e', p->pool);
}

void nonce(ppp_t *p, uint8_t *out, size_t n)
{
    uint8_t block[16];

    while (n > 0) {
        size_t k = n < 16 ? n : 16;
        p->pool_ctr++;
        pool_mix(p, NULL, 0, 'o', block);     /* output */
        pool_mix(p, NULL, 0, 'n', p->pool);   /* next pool state */
        memcpy(out, block, k);
        out += k;
        n -= k;
    }
}

uint32_t new_magic(ppp_t *p, uint32_t avoid)
{
    uint8_t b[4];
    uint32_t m;

    do {
        nonce(p, b, 4);
        m = get32(b);
    } while (m == 0 || m == avoid);
    return m;
}

/* ---------------------------------------------------------------- */
/* phase and termination bookkeeping */

void set_phase(ppp_t *p, ppp_phase_t ph)
{
    if (p->phase == ph)
        return;
    p->phase = ph;
    if (p->cfg.phase_cb)
        p->cfg.phase_cb(p->cfg.ctx, ph);
}

void set_end(ppp_t *p, ppp_end_t why)
{
    if (p->end_reason == PPP_END_NONE)
        p->end_reason = why;
}

/* ask for the link to be closed once the current packet is dealt with
 * (closing from inside an automaton callback would re-enter it) */
void request_close(ppp_t *p, ppp_end_t why)
{
    if (p->pending_close == PPP_END_NONE)
        p->pending_close = why;
}

static void do_close(ppp_t *p, ppp_end_t why)
{
    if (p->phase == PPP_PHASE_DEAD)
        return;
    set_end(p, why);
    ppp_fsm_close(&p->lcp);
    if (p->lcp.state == PPP_FSM_CLOSING)
        set_phase(p, PPP_PHASE_TERMINATE);
}

void run_pending(ppp_t *p)
{
    if (p->pending_close != PPP_END_NONE) {
        ppp_end_t why = p->pending_close;
        p->pending_close = PPP_END_NONE;
        do_close(p, why);
    }
}

/* ---------------------------------------------------------------- */
/* transmit path */

/* How many of the n octets of a control packet the trace may show. A
 * caller can send anything, a login protocol nobody asked for or text in
 * an LCP packet, so the content is shown only where it is known to hold no
 * name, password or text; of everything else the 4-octet header. */
static size_t trace_shown(unsigned proto, const uint8_t *d, size_t n)
{
    size_t len, keep = 4;

    if (n <= 4)
        return n;
    if (proto != PPP_PROTO_LCP && proto != PPP_PROTO_IPCP &&
        proto != PPP_PROTO_CCP && proto != PPP_PROTO_CBCP)
        return 4;
    /* octets past the Length are padding (RFC 1661 section 5) */
    len = (size_t)d[2] << 8 | d[3];
    if (len < 4)
        return 4;
    if (n > len)
        n = len;
    if (proto == PPP_PROTO_CBCP) {
        keep = n;                               /* callback types, delays and numbers */
    } else if (d[0] >= PPP_CONF_REQ && d[0] <= PPP_CONF_REJ) {
        keep = n;                               /* options */
    } else if (d[0] == PPP_CODE_REJ) {
        keep = 4 + 4;                           /* the header of the rejected packet */
    } else if (proto == PPP_PROTO_LCP) {
        static const uint8_t mark[4] = { 0x00, 0x3c, 0xcd, 0x74 };

        if (d[0] == LCP_PROTO_REJ && n >= 6) {
            /* the rejected protocol's number, then its packet: by the same
             * rule, and nothing of a network-layer packet */
            unsigned rp = (unsigned)d[4] << 8 | d[5];
            keep = 6 + (rp >= 0x8000 ? trace_shown(rp, d + 6, n - 6) : 0);
        } else if (d[0] >= LCP_ECHO_REQ && d[0] <= LCP_TIME_LEFT) {
            keep = ppp_ident_version(d, n) ? n : 4 + 4;     /* the magic number */
        } else if ((d[0] == PPP_TERM_REQ || d[0] == PPP_TERM_ACK) && n == 16 &&
                   memcmp(d + 8, mark, 4) == 0) {
            keep = n;                           /* magic number, this mark, error number */
        }
    }
    return keep < n ? keep : n;
}

/* cfg.trace: a control packet in or out, in up to three pieces */
static void trace(ppp_t *p, int out, uint16_t proto, const uint8_t *h, size_t hn,
                  const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
    uint8_t buf[PPP_TRACE_MAX];
    size_t len = hn + an + bn, cap = PPP_TRACE_MAX, n = 0, k;

    if (!p->cfg.trace || proto < 0x8000)
        return;
    k = hn < cap ? hn : cap; memcpy(buf, h, k); n = k;
    k = an < cap - n ? an : cap - n; if (k) memcpy(buf + n, a, k); n += k;
    k = bn < cap - n ? bn : cap - n; if (k) memcpy(buf + n, b, k); n += k;
    n = trace_shown(proto, buf, n);
    p->cfg.trace(p->cfg.ctx, out, p->uptime_ms, proto, buf, n, len);
}

void trace_rx(ppp_t *p, uint16_t proto, const uint8_t *info, size_t n)
{
    trace(p, 0, proto, info, n, NULL, 0, NULL, 0);
}

/* 1: a whole IPv4 packet, or the first fragment of one, with a checksum over
 * its data: TCP, or UDP where it is not left out */
static int ip_has_checksum(const uint8_t *d, size_t n)
{
    size_t ihl;

    if (n < 20 || d[0] >> 4 != 4 || get16(d + 2) != n || (get16(d + 6) & 0x1fff))
        return 0;
    ihl = (size_t)(d[0] & 15) * 4;
    if (ihl < 20)
        return 0;
    return (d[9] == 6 && n >= ihl + 20) || (d[9] == 17 && n >= ihl + 8 && get16(d + ihl + 6));
}

/* Frame one packet into the transmit buffer. The information field is
 * h + a + b. Returns 0, or -1 if there is no room (leaving `reserve`
 * octets untouched). */
int tx_frame(ppp_t *p, uint16_t proto,
                    const uint8_t *h, size_t hn,
                    const uint8_t *a, size_t an,
                    const uint8_t *b, size_t bn, size_t reserve)
{
    static const uint8_t one = 1;
    uint8_t hdr[4];
    size_t hl = 0, n, held, pad = 0;
    uint32_t accm;
    uint8_t fcs[4];
    int fcs_n = 2;              /* octets of the FCS field */

    if (proto == PPP_PROTO_LCP) {
        /* RFC 1662 7: LCP always goes out in the default framing, so the
         * peer can read it whatever state its negotiation is in */
        accm = 0xffffffffu;
        hdr[hl++] = 0xff;
        hdr[hl++] = 0x03;
        hdr[hl++] = (uint8_t)(proto >> 8);
        hdr[hl++] = (uint8_t)proto;
    } else {
        accm = p->tx_accm;
        if (!p->tx_acfc) {
            hdr[hl++] = 0xff;
            hdr[hl++] = 0x03;
        }
        if (!(p->tx_pfc && proto < 0x100))
            hdr[hl++] = (uint8_t)(proto >> 8);
        hdr[hl++] = (uint8_t)proto;
        /* RFC 1570 2.2: the peer takes self-describing pads off compressed
         * packets and fragments. An information field that ends like one
         * gets one pad octet, the 1, so that only that is taken off. */
        if (p->tx_pad && (proto == PPP_PROTO_COMP || proto == PPP_PROTO_MP)) {
            uint8_t last = bn ? b[bn - 1] : an ? a[an - 1] : hn ? h[hn - 1] : 0;

            pad = last >= 1 && last <= p->tx_pad;
        }
    }

    if (p->tx_fcs) {
        /* RFC 1570 2.4: with both options in force every frame has a pad */
        if (p->tx_compound)
            pad = 1;
        /* RFC 1570 2.1.2: no FCS only where the packet has a checksum of its
         * own. With Deflate or BSD Compress a packet in its native form
         * counts for the history too, so it keeps the FCS. With compound
         * frames agreed, what follows the packet has no checksum. */
        if ((p->tx_fcs & FCS_NULL) && !p->tx_compound && proto == PPP_PROTO_IP && !hn && !bn &&
            p->b->tx_alg == PPP_COMP_NONE && ip_has_checksum(a, an)) {
            fcs_n = 0;
        } else if (fcs_is_32(p->tx_fcs)) {
            uint32_t v = ppp_fcs32(PPP_FCS32_INIT, hdr, hl);

            v = ppp_fcs32(ppp_fcs32(ppp_fcs32(v, h, hn), a, an), b, bn);
            v = ~ppp_fcs32(v, &one, pad);
            for (fcs_n = 0; fcs_n < 4; fcs_n++)     /* least significant octet first */
                fcs[fcs_n] = (uint8_t)(v >> (8 * fcs_n));
        }
    }

    if (p->tx_head == p->tx_tail)
        p->tx_head = p->tx_tail = 0;
    held = p->tx_tail - p->tx_head;
    /* no room even without a single escape (FCS and flag: 3 more): the
     * owner offers a packet that has to wait again every 10 ms, and it is
     * not framed each time only to find that out */
    if (held + reserve + hl + hn + an + bn + pad + 3 > PPP_TX_BUF)
        return -1;
    for (;;) {
        ppp_hdlc_tx_t tx;
        size_t room = PPP_TX_BUF - p->tx_tail;

        room = room > reserve ? room - reserve : 0;
        /* an opening flag only when the line has been idle */
        ppp_hdlc_tx_begin(&tx, p->txbuf + p->tx_tail, room, accm, held == 0);
        ppp_hdlc_tx_add(&tx, hdr, hl);
        ppp_hdlc_tx_add(&tx, h, hn);
        ppp_hdlc_tx_add(&tx, a, an);
        ppp_hdlc_tx_add(&tx, b, bn);
        ppp_hdlc_tx_add(&tx, &one, pad);
        n = fcs_n == 2 ? ppp_hdlc_tx_end(&tx) : ppp_hdlc_tx_end_with(&tx, fcs, (size_t)fcs_n);
        if (n > 0)
            break;
        /* tx.n: the size it would have had */
        if (p->tx_head == 0 || tx.n > PPP_TX_BUF - held - reserve)
            return -1;
        /* slide the unsent octets down: now it fits */
        memmove(p->txbuf, p->txbuf + p->tx_head, held);
        p->tx_tail = held;
        p->tx_head = 0;
    }
    p->tx_tail += n;
    p->cnt.tx_frames++;
    trace(p, 1, proto, h, hn, a, an, b, bn);
    return 0;
}

/* a control-protocol style packet: code, identifier, length, data */
void tx_cp(ppp_t *p, uint16_t proto, uint8_t code, uint8_t id,
                  const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
    uint8_t h[4];
    size_t len = 4 + an + bn;

    h[0] = code;
    h[1] = id;
    h[2] = (uint8_t)(len >> 8);
    h[3] = (uint8_t)len;
    if (tx_frame(p, proto, h, 4, a, an, b, bn, 0) != 0)
        p->cnt.tx_dropped++;
}

/* The transmit buffer holds whole frames one behind the other, each ended
 * by a flag, and the flag octet occurs nowhere else in it (RFC 1662 4.2).
 * So the frames still waiting can be told apart, which the two functions
 * below use for the CCP reset exchange: on a slow line without error
 * control the buffer holds half a minute of traffic, and a reset that had
 * to queue behind it would leave the link decompressing nothing for that
 * long. */

/* index just behind the frame that is going out now */
static size_t tx_cut(const ppp_t *p)
{
    size_t i = p->tx_head;

    while (i < p->tx_tail && p->txbuf[i] != PPP_FLAG)
        i++;
    return i < p->tx_tail ? i + 1 : p->tx_tail;
}

/* Take the compressed datagrams that have not begun to go out back out of
 * the buffer: the peer has asked for a reset and discards them anyway
 * (RFC 1962 3.1). Everything else stays, in its order. */
void tx_purge_compressed(ppp_t *p)
{
    size_t rd = tx_cut(p), wr = rd;

    while (rd < p->tx_tail) {
        size_t e = rd, k = rd, hn = 0;
        uint8_t hd[4];

        while (e < p->tx_tail && p->txbuf[e] != PPP_FLAG)
            e++;
        if (e == p->tx_tail)
            e--;                            /* not reached: frames end in a flag */
        /* the start of the frame with the escapes undone: Address and
         * Control if they are there, then the Protocol field */
        while (k < e && hn < 4) {
            uint8_t c = p->txbuf[k++];

            if (c == PPP_ESCAPE && k < e)
                c = p->txbuf[k++] ^ 0x20;
            hd[hn++] = c;
        }
        k = hn >= 2 && hd[0] == 0xff && hd[1] == 0x03 ? 2 : 0;
        if (hn > k && (hd[k] == PPP_PROTO_COMP ||
                       (hn > k + 1 && hd[k] == 0 && hd[k + 1] == PPP_PROTO_COMP))) {
            p->b->cnt.comp_tx_purged++;
        } else {
            memmove(p->txbuf + wr, p->txbuf + rd, e + 1 - rd);
            wr += e + 1 - rd;
        }
        rd = e + 1;
    }
    p->tx_tail = wr;
}

/* A control packet without data that goes out next, in front of what is
 * waiting (its place among data frames means nothing). */
void tx_cp_next(ppp_t *p, uint16_t proto, uint8_t code, uint8_t id)
{
    uint8_t tmp[40];
    size_t held = p->tx_tail - p->tx_head, start, cut, n;

    tx_cp(p, proto, code, id, NULL, 0, NULL, 0);
    if (p->tx_tail - p->tx_head <= held)
        return;                             /* no room: it was dropped */
    start = p->tx_head + held;
    n = p->tx_tail - start;
    cut = tx_cut(p);
    if (cut >= start || n > sizeof tmp)
        return;
    memcpy(tmp, p->txbuf + start, n);
    memmove(p->txbuf + cut + n, p->txbuf + cut, start - cut);
    memcpy(p->txbuf + cut, tmp, n);
}

void fsm_send(ppp_fsm_t *f, uint8_t code, uint8_t id,
                     const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
    ppp_t *p = (ppp_t *)f->ctx;

    if (code == PPP_CONF_ACK) {
        p->acked_fcs = p->pend_fcs;
        p->acked_compound = p->pend_compound;
    } else if ((code == PPP_CONF_REQ || code == PPP_TERM_REQ) && fcs_is_32(p->acked_fcs)) {
        /* RFC 1570 2.1.1: the peer may still expect the 32-bit FCS: the
         * request goes with that one first, then again with the default */
        p->tx_fcs = p->acked_fcs;
        p->tx_compound = p->acked_compound;
        tx_cp(p, PPP_PROTO_LCP, code, id, a, an, b, bn);
        p->tx_fcs = p->tx_compound = 0;
    }
    tx_cp(p, PPP_PROTO_LCP, code, id, a, an, b, bn);
}

/* the same for the bundle's protocols */
void ncp_send(ppp_fsm_t *f, uint8_t code, uint8_t id,
              const uint8_t *a, size_t an, const uint8_t *b, size_t bn)
{
    ppp_bundle_t *u = (ppp_bundle_t *)f->ctx;

    tx_cp(u->link, f == &u->ipcp ? PPP_PROTO_IPCP : PPP_PROTO_CCP, code, id, a, an, b, bn);
}

/* ---------------------------------------------------------------- */
/* option judging shared by LCP and IPCP */

/* RFC 1661 5.3/5.4: if anything must be rejected, answer with a Reject
 * listing only those options; otherwise, if anything is unacceptable,
 * a Nak listing only those with acceptable values; otherwise Ack. Once
 * Max-Failure Naks have gone out, further Naks become Rejects (4.6). */
int negotiate(ppp_fsm_t *f, judge_fn judge,
                     const uint8_t *opts, size_t len,
                     uint8_t *out, size_t max, size_t *outlen)
{
    int exhausted = f->failures >= f->max_failure;
    int worst = PPP_CONF_ACK, pass;
    size_t n = 0, fit = (size_t)(f->peer_mru ? f->peer_mru : PPP_MAX_MRU) - 4u;

    /* the reply (its 4-octet header and the options) within the peer's MRU,
     * as every other packet we send: whole options, as many as fit */
    if (max > fit)
        max = fit;

    for (pass = 0; pass < 2; pass++) {
        size_t pos = 0, vlen, slen;
        uint8_t type, sugg[8];
        const uint8_t *val;

        while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
            int v;

            slen = 0;
            v = judge(f, type, val, vlen, sugg, &slen);
            if (v == PPP_CONF_NAK && exhausted)
                v = PPP_CONF_REJ;
            if (pass == 0) {
                if (v == PPP_CONF_REJ)
                    worst = PPP_CONF_REJ;
                else if (v == PPP_CONF_NAK && worst == PPP_CONF_ACK)
                    worst = PPP_CONF_NAK;
            } else if (v == worst) {
                if (worst == PPP_CONF_REJ) {
                    if (n + 2 + vlen <= max) {
                        memcpy(out + n, val - 2, 2 + vlen);
                        n += 2 + vlen;
                    }
                } else if (n + 2 + slen <= max) {
                    out[n] = type;
                    out[n + 1] = (uint8_t)(2 + slen);
                    memcpy(out + n + 2, sugg, slen);
                    n += 2 + slen;
                }
            }
        }
        if (worst == PPP_CONF_ACK)
            break;
    }
    *outlen = n;
    return worst;
}

/* ---------------------------------------------------------------- */
/* network phase: IPCP and CCP */

/* the bundle works with the keys and rules of this login */
static void bundle_login(ppp_bundle_t *b, const ppp_t *p)
{
    memcpy(b->mppe_send, p->mppe_send, sizeof b->mppe_send);
    memcpy(b->mppe_recv, p->mppe_recv, sizeof b->mppe_recv);
    memcpy(b->mppe_short_send, p->mppe_short_send, sizeof b->mppe_short_send);
    memcpy(b->mppe_short_recv, p->mppe_short_recv, sizeof b->mppe_short_recv);
    b->mppe_have = p->mppe_have;
    b->mppe_v1 = p->mppe_v1;
    b->login_mppe = p->login_mppe;
    b->login_lens = p->login_lens;
}

/* the login is over: its keys do not outlive it */
void bundle_forget(ppp_bundle_t *b)
{
    ppp_wipe(b->mppe_send, sizeof b->mppe_send);
    ppp_wipe(b->mppe_recv, sizeof b->mppe_recv);
    ppp_wipe(b->mppe_short_send, sizeof b->mppe_short_send);
    ppp_wipe(b->mppe_short_recv, sizeof b->mppe_short_recv);
    b->mppe_have = b->mppe_v1 = 0;
    b->login_mppe = b->login_lens = 0;
    b->mppe_started = 0;
    b->enc_wait_ms = 0;
    ppp_mppe_reset(&b->mppe);
}

void network_start(ppp_t *p)
{
    ppp_bundle_t *b = p->b;

    if (p->cfg.mppe_off || !mppe_allowed(p->cfg.mppe_lens, p->login_lens))
        p->mppe_have = 0;       /* as if the login had given no keys */
    if (login_must_encrypt(p) && !p->mppe_have) {
        /* encryption required, but the login gave no MPPE keys (it was not
         * MS-CHAPv2): nothing could ever be carried, so do not open IPCP */
        request_close(p, PPP_END_ENCRYPT_REQUIRED);
        return;
    }
    if (bundle_join(p))
        return;
    b->mp.mrru = p->mp_mrru;
    p->mp_last = 0xffffff;      /* the number before the first, 0 */
    p->mp_stalled = 0;
    p->mp_hold_ms = 0;
    bundle_login(b, p);
    set_phase(p, PPP_PHASE_NETWORK);
    ppp_fsm_open(&b->ipcp);
    ppp_fsm_up(&b->ipcp);
    /* RFC 1962 section 2: CCP belongs to the Network-Layer Protocol phase */
    b->cw_tried = 0;
    b->cw_want_h = 1;           /* stateless first, as pppd asks */
    b->mppe_key = mppe_first(b);    /* 128-bit until the peer shows it has less */
    b->mppe_floor = 0;          /* no request from the peer yet */
    b->mppe_asked = 0;
    b->mppc_asked = b->mppc_refused = 0;
    b->ccp_switch = 0;
    b->mppe_redos = 0;
    b->ccp_redo = 0;
    b->enc_wait_ms = 0;
    b->ccp_wait_ms = 0;
    if (ccp_wanted(b)) {
        if (b->mppe_have && (!mppe_need(b) || !b->mppe_key))
            /* encryption on request: wait (a Restart period at most) for
             * the caller's request, so that ours can be MPPE if it asks
             * for it -- pppd with require-mppe ends the link on a server
             * whose first request is anything else. The same where only
             * 56-bit keys are allowed (mppe_first). */
            b->ccp_wait_ms = b->ccp.restart_ms ? b->ccp.restart_ms : 3000;
        else
            ccp_start(b);
    }
}

/* take IPCP and CCP all the way back to Initial, whatever state they are in */
void network_stop(ppp_bundle_t *b)
{
    b->ipcp_closing = 1;
    ppp_fsm_down(&b->ipcp);
    ppp_fsm_close(&b->ipcp);
    b->ipcp_closing = 0;
    b->peer_ip = 0;
    ppp_fsm_down(&b->ccp);
    ppp_fsm_close(&b->ccp);
    mp_end(b);
    b->ccp_wait_ms = 0;         /* a wait for the caller's CCP request ends too */
}

/* ---------------------------------------------------------------- */
/* receive path */

void protocol_reject(ppp_t *p, uint16_t proto,
                            const uint8_t *info, size_t n)
{
    uint8_t pr[2];
    size_t room = (size_t)p->peer_mru - 6;   /* LCP header + protocol */

    p->cnt.rx_unknown_proto++;
    pr[0] = (uint8_t)(proto >> 8);
    pr[1] = (uint8_t)proto;
    if (n > room)
        n = room;
    tx_cp(p, PPP_PROTO_LCP, LCP_PROTO_REJ, ppp_fsm_new_id(&p->lcp),
          pr, 2, info, n);
}

static void handle_frame(ppp_t *p)
{
    const uint8_t *info;
    uint16_t proto;
    size_t off, n;

    if (ppp_hdlc_parse(p->rx.buf, p->rx.len, p->rx_acfc, p->rx_pfc,
                       &proto, &off) != 0) {
        p->cnt.rx_bad_header++;
        return;
    }
    info = p->rx.buf + off;
    n = p->rx.len - off;
    trace_rx(p, proto, info, n);

    /* any frame from the caller shows it is there: the keepalive counts only
     * echoes nobody else answered (a WebTV box answers no Echo-Request, and
     * had its busy V.34 call ended at 2:15). Our own echoes looped back,
     * with our magic number, show nothing. */
    if (p->echo_pending && p->lcp.state == PPP_FSM_OPENED) {
        uint32_t ours = p->w_magic ? p->magic : 0;
        int looped = proto == PPP_PROTO_LCP && n >= 8 &&
                     (info[0] == LCP_ECHO_REQ || info[0] == LCP_ECHO_REP) &&
                     ours != 0 && get32(info + 4) == ours;
        if (!looped)
            p->echo_pending = 0;
    }

    if (p->lcp_wait_ms) {
        /* the caller's first frame while ours waits: its LCP request says
         * whether it is Windows 98 (MS-CHAP v1 first); anything else lets
         * ours go as it is */
        if (proto == PPP_PROTO_LCP && n >= 4 && info[0] == PPP_CONF_REQ) {
            size_t l = ((size_t)info[2] << 8) | info[3];
            if (l >= 4 && l <= n)
                p->cnt.win98 = (uint8_t)is_win98_lcp(info + 4, l - 4);
        }
        lcp_release(p);
    }

    if (proto == PPP_PROTO_LCP) {
        int was_open = p->lcp.state == PPP_FSM_OPENED;

        if (n > 0 && (info[0] == PPP_CONF_REQ || info[0] == PPP_TERM_REQ))
            p->acked_fcs = 0;       /* the peer is back at the default FCS */
        ppp_fsm_input(&p->lcp, info, n);
        if (was_open && p->lcp.state == PPP_FSM_STOPPING &&
            n > 0 && info[0] == PPP_TERM_REQ)
            set_end(p, PPP_END_PEER_TERMINATED);
        return;
    }
    /* RFC 1661 3.4: before LCP is Opened everything else is discarded */
    if (p->lcp.state != PPP_FSM_OPENED) {
        p->cnt.rx_discards++;
        return;
    }
    if (proto == PPP_PROTO_PAP || proto == PPP_PROTO_CHAP) {
        int match = proto == PPP_PROTO_PAP
                        ? p->auth_proto == PPP_AUTH_PAP
                        : is_chap(p->auth_proto);

        if (match) {
            if (proto == PPP_PROTO_PAP)
                pap_input(p, info, n);
            else
                chap_input(p, info, n);
        } else if (p->phase == PPP_PHASE_NETWORK) {
            protocol_reject(p, proto, info, n);
        } else {
            p->cnt.rx_discards++;
        }
        return;
    }
    /* RFC 1661 3.5: network-layer traffic only after authentication */
    if (p->phase != PPP_PHASE_NETWORK) {
        p->cnt.rx_discards++;
        return;
    }
    if (proto == PPP_PROTO_MP && p->mp_rx)
        mp_input(p, info, n);
    else
        bundle_input(p, proto, info, n);
}

/* A packet for p's bundle, as it came on p or out of its fragments. */
void bundle_input(ppp_t *p, uint16_t proto, const uint8_t *info, size_t n)
{
    ppp_bundle_t *b = p->b;

    /* RFC 1979 and RFC 1977 section 2, "Data Expansion": with Deflate and
     * BSD Compress, a packet that arrives in its native form was sent that way because it did not
     * shrink. It still went through the peer's compressor, so it goes
     * into our history and takes a sequence number: every protocol number
     * from 0x0000 to 0x3FFF except the two for compressed datagrams. The
     * Protocol field is taken in its one-octet form where it has one
     * (2.1 of both), however it came. */
    if ((b->rx_alg == PPP_COMP_DEFLATE || b->rx_alg == PPP_COMP_BSD) && !b->rx_wait && proto < 0x4000 &&
        proto != PPP_PROTO_COMP && proto != 0x00fb) {
        uint8_t pf[2];
        size_t pl = 0;

        if (proto > 0xff)
            pf[pl++] = (uint8_t)(proto >> 8);
        pf[pl++] = (uint8_t)proto;
        if (b->rx_alg == PPP_COMP_BSD)
            ppp_bsd_compress(&b->cdec.b.s, b->cdec.b.tab, pf, pl, info, n, NULL, 0);
        else
            ppp_deflate_dec_add(&b->cdec.d.s, pf, pl, info, n);
        b->rx_seq++;
        b->cnt.comp_rx_in += (uint32_t)n;
        b->cnt.comp_rx_out += (uint32_t)n;
    }
    switch (proto) {
    case PPP_PROTO_CCP:
        if (ccp_wanted(b)) {
            if (b->ccp_wait_ms) {
                ccp_prescan(b, info, n);
                ccp_start(b);
            }
            if (ccp_repeated(b, info, n))
                break;
            ppp_fsm_input(&b->ccp, info, n);
            if (ccp_ended(b, info, n)) {
                /* RFC 1661 4.1, Close and Open: our side ends too, and a
                 * later request of the peer starts CCP anew */
                ppp_fsm_close(&b->ccp);
                ppp_fsm_open(&b->ccp);
            } else if (b->ccp_redo) {
                b->ccp_redo = 0;
                b->ccp_switch = 0;
                ccp_renegotiate(b);
            } else if (b->ccp_switch) {
                /* the caller asked for MPPE while our request is still for
                 * compression: the next one we send is MPPE */
                b->ccp_switch = 0;
                if (b->ccp.state != PPP_FSM_OPENED) {
                    /* send it now: back to Starting and up again (nothing
                     * was Opened, so nothing is torn down) */
                    b->cw_tried &= (uint8_t)~cw_bit(CCP_OPT_MPPC);
                    ppp_fsm_down(&b->ccp);
                    ppp_fsm_up(&b->ccp);
                }
            }
        } else
            protocol_reject(p, proto, info, n);
        break;
    case PPP_PROTO_COMP:
        if (b->rx_alg != PPP_COMP_NONE)
            comp_input(b, info, n);
        else if (ccp_wanted(b))
            p->cnt.rx_discards++;       /* RFC 1962 2.1: not before CCP is Opened */
        else
            protocol_reject(p, proto, info, n);
        break;
    default:
        net_input(b, proto, info, n, 0);        /* cleartext off the wire */
        break;
    }
}

/* ---------------------------------------------------------------- */
/* public API */

void ppp_config_default(ppp_config_t *c)
{
    memset(c, 0, sizeof *c);
    c->hostname = "v90d";
    c->mru = PPP_MAX_MRU;
    c->restart_ms = 3000;
    c->max_configure = 10;
    c->max_terminate = 2;
    c->max_failure = 5;
    c->echo_max_fail = 3;
    c->comp = PPP_COMP_DEFLATE | PPP_COMP_MPPC | PPP_COMP_BSD;
}

static void fsm_setup(const ppp_config_t *c, ppp_fsm_t *f, const ppp_fsm_ops_t *ops,
                      void *ctx, uint8_t *scratch, size_t n)
{
    ppp_fsm_init(f, ops, ctx, scratch, n);
    f->restart_ms = c->restart_ms;
    f->max_configure = c->max_configure;
    f->max_terminate = c->max_terminate;
    f->max_failure = c->max_failure;
}

/* p's own bundle, with p its only link */
void bundle_init(ppp_t *p)
{
    ppp_bundle_t *b = &p->own;

    p->b = b;
    b->link = b->links[0] = p;
    b->n_links = 1;
    b->cfg = p->cfg;
    fsm_setup(&b->cfg, &b->ipcp, &ipcp_ops, b, b->scratch, sizeof b->scratch);
    fsm_setup(&b->cfg, &b->ccp, &ccp_ops, b, b->scratch, sizeof b->scratch);
}

void ppp_init(ppp_t *p, const ppp_config_t *cfg)
{
    memset(p, 0, sizeof *p);
    ppp_init_zeroed(p, cfg);
}

void ppp_init_zeroed(ppp_t *p, const ppp_config_t *cfg)
{
    uint8_t seed[4];

    p->cfg = *cfg;
    /* zero means "default" for these */
    if (!p->cfg.hostname) p->cfg.hostname = "v90d";
    if (!p->cfg.restart_ms) p->cfg.restart_ms = 3000;
    if (!p->cfg.max_configure) p->cfg.max_configure = 10;
    if (!p->cfg.max_terminate) p->cfg.max_terminate = 2;
    if (!p->cfg.max_failure) p->cfg.max_failure = 5;
    if (!p->cfg.echo_max_fail) p->cfg.echo_max_fail = 3;
    if (p->cfg.mru == 0 || p->cfg.mru > PPP_MAX_MRU) p->cfg.mru = PPP_MAX_MRU;
    if (p->cfg.mru < PPP_MIN_MRU) p->cfg.mru = PPP_MIN_MRU;
    if (!p->cfg.users) p->cfg.n_users = 0;

    p->cfg.comp &= PPP_COMP_DEFLATE | PPP_COMP_MPPC | PPP_COMP_BSD;
    /* no larger than the decompressor's window (ppp_deflate.h) */
    if (p->cfg.deflate_wbits < PPP_DEFLATE_MIN_WBITS || p->cfg.deflate_wbits > PPP_DEFLATE_RX_MAX_WBITS)
        p->cfg.deflate_wbits = PPP_DEFLATE_RX_MAX_WBITS;
    bundle_init(p);
    fsm_setup(&p->cfg, &p->lcp, &lcp_ops, p, p->scratch, sizeof p->scratch);
    ppp_hdlc_rx_init(&p->rx, PPP_HDLC_BUF);
    p->peer_mru = PPP_MAX_MRU;
    p->tx_accm = 0xffffffffu;
    p->phase = PPP_PHASE_DEAD;

    put32(seed, cfg->seed);
    ppp_add_entropy(p, seed, 4);
    if (cfg->entropy && cfg->entropy_n) ppp_add_entropy(p, cfg->entropy, cfg->entropy_n);
    /* the logins handed to check_cb are numbered from somewhere new every
     * session, so that a late verdict on an earlier call's never fits */
    nonce(p, seed, 4);
    p->login_serial = get32(seed);
}

void ppp_set_timers(ppp_t *p, uint32_t restart_ms, uint32_t comp_reset_ms)
{
    ppp_bundle_t *b = p->b;

    p->cfg.restart_ms = p->lcp.restart_ms = restart_ms ? restart_ms : 3000;
    p->cfg.comp_reset_ms = comp_reset_ms;
    if (b->link != p)
        return;                 /* its packets go out on the other link */
    b->cfg.restart_ms = p->cfg.restart_ms;
    b->cfg.comp_reset_ms = comp_reset_ms;
    b->ipcp.restart_ms = b->ccp.restart_ms = p->cfg.restart_ms;
}

void ppp_lower_up(ppp_t *p)
{
    if (p->lcp.state != PPP_FSM_INITIAL || p->phase != PPP_PHASE_DEAD)
        ppp_lower_down(p);

    /* a new call: fresh framing state, counters and bookkeeping */
    ppp_hdlc_rx_init(&p->rx, PPP_HDLC_BUF);
    p->rx.rx_accm = p->cfg.accm;    /* see lcp_down */
    memset(&p->cnt, 0, sizeof p->cnt);
    memset(&p->b->cnt, 0, sizeof p->b->cnt);
    p->older_ms = 0;
    p->tx_head = p->tx_tail = 0;
    p->acked_fcs = 0;
    p->end_reason = PPP_END_NONE;
    p->pending_close = PPP_END_NONE;
    p->peer_name[0] = 0;
    p->b->peer_ip = 0;
    p->b->our_ip = p->b->cfg.our_ip;

    set_phase(p, PPP_PHASE_ESTABLISH);
    ppp_fsm_open(&p->lcp);
    p->lcp_wait_ms = 0;
    if ((p->cfg.auth & PPP_AUTH_MSCHAPV1) && (p->cfg.auth & PPP_AUTH_MSCHAPV2))
        /* which MS-CHAP goes first depends on who calls (lcp_reset): ours
         * waits for the caller's first request, which says, up to a second
         * (callers send theirs at once; Windows retries after 3 s) */
        p->lcp_wait_ms = 1000;
    else
        ppp_fsm_up(&p->lcp);
}

void ppp_lower_down(ppp_t *p)
{
    if (p->phase != PPP_PHASE_DEAD)
        set_end(p, PPP_END_LOWER_DOWN);
    ppp_fsm_down(&p->lcp);        /* This-Layer-Down if it was Opened */
    if (!bundle_leave(p))
        network_stop(p->b);
    ppp_fsm_close(&p->lcp);       /* settle in Initial */
    p->lcp_wait_ms = 0;
    p->pending_close = PPP_END_NONE;
    p->tx_head = p->tx_tail = 0;  /* nothing can be sent any more */
    set_phase(p, PPP_PHASE_DEAD);
}

void ppp_close(ppp_t *p)
{
    do_close(p, PPP_END_LOCAL_CLOSE);
}

/* RFC 1144 4.2: a frame lost or damaged on the way in may have been a
 * compressed TCP packet; the decompressor tosses until it is sure again */
static void vj_check_lost(ppp_t *p)
{
    uint32_t lost = p->rx.bad_fcs + p->rx.aborts + p->rx.overlong + p->rx.runts;
    if (lost != p->vj_lost_seen) {
        p->vj_lost_seen = lost;
        /* on two links the gap in the numbers shows it */
        if (!p->b->mp.rx_on || p->b->n_links < 2)
            ppp_vj_rx_lost(&p->b->vj);
    }
}

void ppp_input_bytes(ppp_t *p, const uint8_t *buf, size_t n)
{
    while (n > 0 && p->phase != PPP_PHASE_DEAD) {
        int good;
        size_t k = ppp_hdlc_rx(&p->rx, buf, n, &good);

        buf += k;
        n -= k;
        p->rx_octets += (uint32_t)k;
        if (good) {
            vj_check_lost(p);       /* one lost before this frame: toss first */
            handle_frame(p);
            run_pending(p);
        }
    }
    vj_check_lost(p);
}

size_t ppp_output_pending(const ppp_t *p)
{
    return p->tx_tail - p->tx_head;
}

size_t ppp_output_bytes(ppp_t *p, uint8_t *buf, size_t max)
{
    size_t n = p->tx_tail - p->tx_head;

    if (n > max)
        n = max;
    memcpy(buf, p->txbuf + p->tx_head, n);
    p->tx_octets += (uint32_t)n;
    p->tx_head += n;
    return n;
}

void ppp_tick(ppp_t *p, uint32_t ms)
{
    ppp_bundle_t *b;
    uint32_t b_ms;

    if (p->phase == PPP_PHASE_DEAD)
        return;
    p->uptime_ms += ms;
    if (p->lcp_wait_ms) {
        if (ms >= p->lcp_wait_ms)
            lcp_release(p);         /* no request from the caller: ours */
        else
            p->lcp_wait_ms -= ms;
    }
    ppp_fsm_tick(&p->lcp, ms);
    b = p->b;
    b_ms = mp_time(p, ms);
    if (b_ms) {
        if (b->ccp_wait_ms) {
            if (b_ms >= b->ccp_wait_ms)
                ccp_start(b);       /* the caller sent no request: ours */
            else
                b->ccp_wait_ms -= b_ms;
        }
        ppp_fsm_tick(&b->ipcp, b_ms);
        ppp_fsm_tick(&b->ccp, b_ms);
        ccp_tick(b, b_ms);
        encrypt_tick(b, b_ms);
        mp_tick(b, b_ms);
    }
    auth_tick(p, ms);
    keepalive_tick(p, ms);
    run_pending(p);
}

void ppp_get_status(const ppp_t *p, ppp_status_t *st)
{
    const ppp_bundle_t *b = p->b ? p->b : &p->own;     /* NULL before ppp_init */
    const size_t part = offsetof(ppp_counters_t, rx_ip);
    int lcp_open = p->lcp.state == PPP_FSM_OPENED;

    memset(st, 0, sizeof *st);
    st->phase = p->phase;
    st->end_reason = p->end_reason;
    st->lcp_state = p->lcp.state;
    st->ipcp_state = b->ipcp.state;
    st->ccp_state = b->ccp.state;
    st->comp_tx = b->tx_alg;
    st->comp_rx = b->rx_alg;
    st->auth = p->auth_proto;
    st->authenticated = p->auth_done && p->auth_ok;
    memcpy(st->peer_name, p->peer_name, sizeof st->peer_name);
    st->ip_up = p->phase == PPP_PHASE_NETWORK && b->ipcp.state == PPP_FSM_OPENED;
    st->our_ip = b->our_ip;
    st->peer_ip = st->ip_up ? b->peer_ip : 0;
    st->dns1 = b->cfg.dns1;
    st->dns2 = b->cfg.dns2;
    st->our_mru = lcp_open ? p->mru : PPP_MAX_MRU;
    st->peer_mru = p->peer_mru;
    st->tx_accm = p->tx_accm;
    st->rx_accm = p->rx.rx_accm;
    st->our_magic = p->w_magic ? p->magic : 0;
    st->peer_magic = p->peer_magic;
    st->multilink = p->mp_mrru != 0;
    st->links = b->n_links;
    st->rx_octets = p->rx_octets;
    st->tx_octets = p->tx_octets;
    st->counters = p->cnt;
    memcpy((uint8_t *)&st->counters + part, (const uint8_t *)&b->cnt + part, sizeof b->cnt - part);
    st->counters.rx_frames = p->rx.frames_ok;
    st->counters.rx_bad_fcs = p->rx.bad_fcs;
    st->counters.rx_runts = p->rx.runts;
    st->counters.rx_overlong = p->rx.overlong;
    st->counters.rx_aborts = p->rx.aborts;
    st->counters.tx_again = (uint32_t)p->lcp.again + b->ipcp.again + b->ccp.again;
    st->counters.rx_again = (uint32_t)p->lcp.peer_again + b->ipcp.peer_again + b->ccp.peer_again;
}
