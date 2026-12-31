/* The data path: IP in (decompression, decryption, VJ) and out
 * (VJ, compression, encryption), and TCP MSS clamping. */
#include <string.h>
#include "ppp_int.h"

/* a network-layer packet, as it arrived or after decompression */

static const uint8_t *clamp_syn(ppp_bundle_t *b, const uint8_t *pkt, size_t len);
void net_input(ppp_bundle_t *b, uint16_t proto, const uint8_t *info, size_t n, int encrypted)
{
    if (n > PPP_MAX_MRU) {
        b->link->cnt.rx_bad_header++;
        return;
    }
    switch (proto) {
    case PPP_PROTO_IPCP:
        ppp_fsm_input(&b->ipcp, info, n);
        break;
    case PPP_PROTO_VJC:
    case PPP_PROTO_VJUC:
        /* Van Jacobson: only where we asked for it (otherwise as any
         * protocol not agreed), rebuilt into the datagram it was */
        if (!b->vj.rx_slots) {
            protocol_reject(b->link, proto, info, n);
            break;
        }
        if ((mppe_hold(b) && !encrypted) || b->ipcp.state != PPP_FSM_OPENED) {
            b->link->cnt.rx_discards++;
            break;
        }
        {
            int r = ppp_vj_uncompress(&b->vj, proto, info, n, b->vjbuf, sizeof b->vjbuf);
            if (r < 0) {
                b->cnt.vj_errors++;
                break;
            }
            if (proto == PPP_PROTO_VJC) b->cnt.vj_rx_comp++; else b->cnt.vj_rx_uncomp++;
            b->cnt.rx_ip++;
            if (b->cfg.ip_rx)
                b->cfg.ip_rx(b->cfg.ctx, clamp_syn(b, b->vjbuf, (size_t)r), (size_t)r);
        }
        break;
    case PPP_PROTO_IP:
        /* fail closed: with encryption required, IP only via MPPE, never a
         * cleartext datagram slipped past the negotiation */
        if (mppe_hold(b) && !encrypted) {
            b->link->cnt.rx_discards++;
        } else if (b->ipcp.state == PPP_FSM_OPENED) {
            b->cnt.rx_ip++;
            if (b->cfg.ip_rx)
                b->cfg.ip_rx(b->cfg.ctx, clamp_syn(b, info, n), n);
        } else {
            b->link->cnt.rx_discards++;
        }
        break;
    default:
        protocol_reject(b->link, proto, info, n);
        break;
    }
}

/* a compressed datagram (protocol 0x00FD) while a decompressor is on */
void comp_input(ppp_bundle_t *b, const uint8_t *info, size_t n)
{
    const uint8_t *d;
    unsigned hdr;
    uint16_t proto;
    size_t off;
    int r;

    b->cnt.comp_rx_in += (uint32_t)n;
    if (n < 3) {
        /* too short for a header and a protocol field. With MPPE it is
         * dropped like any bad frame, with no Reset-Request (see below) */
        if (b->rx_alg == PPP_COMP_MPPE)
            b->cnt.comp_rx_errors++;
        else if (!b->rx_wait)
            comp_rx_error(b);
        return;
    }
    hdr = (unsigned)info[0] << 8 | info[1];
    if (b->rx_alg == PPP_COMP_MPPE) {
        /* RFC 3078: decrypt; the plaintext begins with the PPP protocol
         * field, parsed below as for the compressors. With MPPC agreed as
         * well it is an MPPC packet (RFC 2118), whose A, B and C bits stand
         * in the same header. */
        uint8_t packed[sizeof b->cbuf_rx];
        uint8_t *to = b->rx_mppc ? packed : b->cbuf_rx;

        r = ppp_mppe_decrypt(&b->mppe, info, n, to, sizeof b->cbuf_rx);
        if (r < 1) {
            /* a bad coherency count or header: drop it and count it. The
             * stateless cipher resynchronises on the next good packet; a
             * stateful one asks the peer for a FLUSHED packet. Never a CCP
             * renegotiation: that would re-key MPPE and reuse the keystream. */
            mppe_rx_error(b);
            return;
        }
        b->rx_wait = 0;
        d = b->cbuf_rx;
        if (b->rx_mppc) {
            /* a stateless packet stands alone, so its history is empty */
            if ((hdr & PPP_MPPC_FLUSHED) || !b->mppe.rx.stateful)
                ppp_mppc_dec_flush(&b->cdec.m);
            if (hdr & PPP_MPPC_COMPRESSED) {
                r = ppp_mppc_decompress(&b->cdec.m, (hdr & PPP_MPPC_AT_FRONT) != 0, packed, (size_t)r,
                                        b->cbuf_rx, sizeof b->cbuf_rx);
                if (r < 1) {
                    ppp_mppe_rx_lost(&b->mppe);
                    mppe_rx_error(b);
                    return;
                }
            } else {
                memcpy(b->cbuf_rx, packed, (size_t)r);
            }
        }
    } else if (b->rx_alg == PPP_COMP_DEFLATE || b->rx_alg == PPP_COMP_BSD) {
        /* RFC 1979 and RFC 1977 section 2: everything is discarded between an error
         * and the Reset-Ack; the sequence number is checked before the
         * packet is decoded */
        if (b->rx_wait) {
            b->cnt.comp_rx_dropped++;
            ppp_vj_rx_lost(&b->vj);     /* a VJ packet may have been in it (RFC 1144 4.2) */
            return;
        }
        if (hdr != b->rx_seq)
            r = -1;
        else if (b->rx_alg == PPP_COMP_BSD)
            r = ppp_bsd_decompress(&b->cdec.b.s, b->cdec.b.tab, info + 2, n - 2, b->cbuf_rx, sizeof b->cbuf_rx);
        else
            r = ppp_deflate_decompress(&b->cdec.d.s, info + 2, n - 2, b->cbuf_rx, sizeof b->cbuf_rx);
        if (r < 1) {
            comp_rx_error(b);
            return;
        }
        b->rx_seq++;
        d = b->cbuf_rx;
    } else {
        /* RFC 2118 3.1 and 4.3 */
        if (hdr & PPP_MPPC_FLUSHED) {
            /* the peer started afresh with this packet: so do we, and its
             * count is the one to go by */
            ppp_mppc_dec_flush(&b->cdec.m);
            b->rx_seq = hdr & PPP_MPPC_COUNT_MASK;
            b->rx_wait = 0;
        } else if (b->rx_wait) {
            b->cnt.comp_rx_dropped++;
            ppp_vj_rx_lost(&b->vj);     /* a VJ packet may have been in it (RFC 1144 4.2) */
            /* still the old history, a Restart period after we asked */
            if (b->rr_timer == 0)
                comp_reset_again(b);
            return;
        }
        if ((hdr & PPP_MPPC_COUNT_MASK) != b->rx_seq || (hdr & PPP_MPPC_ENCRYPTED)) {
            comp_rx_error(b);
            return;
        }
        b->rx_seq = (b->rx_seq + 1) & PPP_MPPC_COUNT_MASK;
        if (hdr & PPP_MPPC_COMPRESSED) {
            r = ppp_mppc_decompress(&b->cdec.m, (hdr & PPP_MPPC_AT_FRONT) != 0,
                                    info + 2, n - 2, b->cbuf_rx, sizeof b->cbuf_rx);
            if (r < 1) {
                comp_rx_error(b);
                return;
            }
            d = b->cbuf_rx;
        } else {
            /* sent as it was because it would have grown (section 3,
             * "Data Expansion"); the peer flushes after it */
            d = info + 2;
            r = (int)(n - 2);
        }
    }
    /* The packet starts with its Protocol field (RFC 1979 and 1977 2.1: in one
     * octet where the number allows; RFC 2118 3.1 does not say, so either
     * form is taken: the first octet of a two-octet number is even, RFC
     * 1661 section 2). */
    if (d[0] & 1) {
        proto = d[0];
        off = 1;
    } else if (r >= 2 && (d[1] & 1)) {
        proto = (uint16_t)((unsigned)d[0] << 8 | d[1]);
        off = 2;
    } else {
        b->link->cnt.rx_bad_header++;
        return;
    }
    if (b->rx_alg == PPP_COMP_MPPE && (proto < 0x21 || proto > 0xfa)) {
        /* RFC 3078 section 3: MPPE carries 0x0021..0x00FA only. Anything
         * else decrypted with the wrong key: out of step */
        ppp_mppe_rx_lost(&b->mppe);
        mppe_rx_error(b);
        return;
    }
    b->cnt.comp_rx_out += (uint32_t)((size_t)r - off);
    /* only network-layer packets are ever compressed (RFC 1979 section 2,
     * RFC 2118 section 3) */
    if (proto >= 0x4000 || proto == PPP_PROTO_COMP || proto == 0x00fb) {
        b->link->cnt.rx_bad_header++;
        return;
    }
    net_input(b, proto, d + off, (size_t)r - off, 1);   /* came decrypted/decompressed */
}

/* With a compressor on: the packet must wait, whatever it is, because the
 * allowance is used up or more than the bound waits (ppp.h,
 * ppp_set_comp_queue); with multilink headers, on every link. 4: the
 * most that a packet which does not shrink grows by. */
static int comp_held(const ppp_bundle_t *b, size_t len)
{
    if (b->mp.tx_on || bundle_cuts(b, len + 4))
        return b->comp_credit <= 0 || !mp_room(b, len + 8);
    return b->comp_credit <= 0 ||
           (b->link->comp_queue && b->link->tx_tail - b->link->tx_head > b->link->comp_queue);
}

/* An IP packet through the compressor agreed for our direction. Whatever
 * comes of it must go out, in this order: the peer's history follows
 * ours packet by packet. So room for the worst case is made sure of
 * before the compressor sees the packet. */
static int send_compressed(ppp_bundle_t *b, uint16_t proto, const uint8_t *pkt, size_t len)
{
    /* every octet escaped, header, FCS, a pad octet, flags; and the
     * uncompressed MPPC form has four octets in front of the packet */
    size_t need = 2 * (len + 11 + fcs_more(b->link)) + 2 + PPP_TX_RESERVE;
    uint8_t h[4];
    size_t cn, sent;
    int r;

    /* (the allowance and the queue bound: comp_held, by the caller) */
    if (!b->mp.tx_on && PPP_TX_BUF - (b->link->tx_tail - b->link->tx_head) < need)
        return PPP_ERR_FULL;
    b->comp_credit -= (int32_t)len;

    if (b->tx_alg == PPP_COMP_MPPE) {
        /* RFC 3078: encrypt the PPP protocol (two octets) and the packet;
         * the 2-octet MPPE header (flags + coherency count) is the frame's
         * header, the ciphertext its information field. With MPPC agreed
         * as well they are compressed first, if that makes them shorter. */
        uint8_t plain[PPP_MAX_MRU + 2];
        size_t en, pn = 0;
        unsigned bits = 0;

        if (b->tx_mppc) {
            const uint8_t proto2[2] = { (uint8_t)(proto >> 8), (uint8_t)proto };
            if (ppp_mppe_tx_fresh(&b->mppe))
                ppp_mppc_enc_flush(&b->cenc.m);
            pn = ppp_mppc_compress(&b->cenc.m, proto2, 2, pkt, len, plain, len + 2, &bits);
            bits &= ~PPP_MPPC_FLUSHED;      /* set by ppp_mppe_encrypt_bits */
            if (!pn)
                b->cnt.comp_tx_native++;
        }
        if (!pn) {
            plain[0] = (uint8_t)(proto >> 8); plain[1] = (uint8_t)proto;
            memcpy(plain + 2, pkt, len);
            pn = len + 2;
        }
        en = ppp_mppe_encrypt_bits(&b->mppe, bits, plain, pn, b->cbuf_tx, sizeof b->cbuf_tx);
        if (!en) { b->link->cnt.tx_dropped++; return PPP_ERR_FULL; }
        /* RFC 2118 section 3, "Data Expansion": after a packet that did not
         * compress the next one has FLUSHED, whatever it is, and RC4 starts
         * again for it from the current key (RFC 3078 section 3) */
        if (b->tx_mppc && !(bits & PPP_MPPC_COMPRESSED))
            ppp_mppe_tx_resync(&b->mppe);
        r = bundle_frame(b, PPP_PROTO_COMP, b->cbuf_tx, 2, b->cbuf_tx + 2, en - 2, PPP_TX_RESERVE);
        sent = en;
    } else if (b->tx_alg == PPP_COMP_DEFLATE || b->tx_alg == PPP_COMP_BSD) {
        /* RFC 1979 and 1977 2.1: the Protocol field in one octet, then the packet.
         * The sequence number counts every packet, sent compressed or not. */
        const uint8_t proto1[1] = { (uint8_t)proto };     /* 0x0021, 0x002d or 0x002f: one octet */

        h[0] = (uint8_t)(b->tx_seq >> 8);
        h[1] = (uint8_t)b->tx_seq;
        b->tx_seq++;
        /* compressed only if that is shorter, sequence number included
         * (section 2 of both, "Data Expansion"); then it also fits the
         * peer's MRU, since the packet itself does */
        if (b->tx_alg == PPP_COMP_BSD)
            cn = ppp_bsd_compress(&b->cenc.b.s, b->cenc.b.tab, proto1, 1, pkt, len, b->cbuf_tx, len > 3 ? len - 3 : 0);
        else
            cn = ppp_deflate_compress(&b->cenc.d, proto1, 1, pkt, len, b->cbuf_tx, len > 3 ? len - 3 : 0);
        if (cn) {
            r = bundle_frame(b, PPP_PROTO_COMP, h, 2, b->cbuf_tx, cn, PPP_TX_RESERVE);
            sent = cn + 2;
        } else {
            r = bundle_frame(b, proto, NULL, 0, pkt, len, PPP_TX_RESERVE);
            sent = len;
            b->cnt.comp_tx_native++;
        }
    } else {
        /* RFC 2118 3.1: the Protocol field (two octets here), then the
         * packet. A compressed packet may be at most one octet longer
         * than the packet was (beyond that it has expanded, section 3)
         * and must fit the peer's MRU with its two-octet header. */
        const uint8_t proto2[2] = { (uint8_t)(proto >> 8), (uint8_t)proto };
        size_t max = len + 1;
        unsigned bits;

        if (max > (size_t)bundle_mru(b) - 2)
            max = (size_t)bundle_mru(b) - 2;
        cn = ppp_mppc_compress(&b->cenc.m, proto2, 2, pkt, len, b->cbuf_tx, max, &bits);
        h[0] = (uint8_t)((bits | b->tx_seq) >> 8);
        h[1] = (uint8_t)b->tx_seq;
        if (cn) {
            r = bundle_frame(b, PPP_PROTO_COMP, h, 2, b->cbuf_tx, cn, PPP_TX_RESERVE);
            sent = cn + 2;
            b->tx_seq = (b->tx_seq + 1) & PPP_MPPC_COUNT_MASK;
        } else if (len + 4 <= bundle_mru(b)) {
            /* "the original data is sent as an uncompressed MPPC packet" */
            h[2] = proto2[0];
            h[3] = proto2[1];
            r = bundle_frame(b, PPP_PROTO_COMP, h, 4, pkt, len, PPP_TX_RESERVE);
            sent = len + 4;
            b->tx_seq = (b->tx_seq + 1) & PPP_MPPC_COUNT_MASK;
            b->cnt.comp_tx_native++;
        } else {
            /* that would be longer than the peer's MRU: in its standard
             * form (RFC 1962 2.1), which MPPC does not count */
            r = bundle_frame(b, proto, NULL, 0, pkt, len, PPP_TX_RESERVE);
            sent = len;
            b->cnt.comp_tx_native++;
        }
    }
    if (r != 0) {
        /* not reached: the room was checked. If it were, the peer would
         * see a gap in the sequence and ask for a reset. */
        b->link->cnt.tx_dropped++;
        return PPP_ERR_FULL;
    }
    b->cnt.comp_tx_in += (uint32_t)len;
    b->cnt.comp_tx_out += (uint32_t)sent;
    b->cnt.tx_ip++;
    return 0;
}

void ppp_set_comp_queue(ppp_t *p, size_t octets)
{
    p->comp_queue = octets;
}

/* ---- TCP MSS clamping (ppp.h) --------------------------------------------- */

/* the IPv4 header length of a whole, unfragmented IPv4 TCP packet whose TCP
 * header is all there, 0 otherwise */
static size_t tcp_at(const uint8_t *ip, size_t n)
{
    size_t ihl;
    if (n < 40 || (ip[0] >> 4) != 4 || ip[9] != 6) return 0;
    ihl = (size_t)(ip[0] & 15) * 4;
    if (ihl < 20 || ((size_t)ip[2] << 8 | ip[3]) != n) return 0;
    if ((ip[6] & 0x1f) || ip[7] || (ip[6] & 0x20)) return 0;   /* a fragment */
    if (n < ihl + 20 || n < ihl + (size_t)(ip[ihl + 12] >> 4) * 4) return 0;
    return ihl;
}
static int is_syn(const uint8_t *ip, size_t n)
{
    size_t ihl = tcp_at(ip, n);
    return ihl && (ip[ihl + 13] & 0x02);
}

int ppp_mss_clamp(uint8_t *ip, size_t len, unsigned mss)
{
    size_t ihl = ip ? tcp_at(ip, len) : 0, i, end;
    uint8_t *t;
    if (!ihl || !(ip[ihl + 13] & 0x02) || mss == 0 || mss > 0xffff) return 0;
    t = ip + ihl;
    end = (size_t)(t[12] >> 4) * 4;
    for (i = 20; i < end; ) {
        if (t[i] == 0) break;                       /* end of options */
        if (t[i] == 1) { i++; continue; }           /* NOP */
        if (i + 1 >= end || t[i + 1] < 2 || i + t[i + 1] > end) break;
        if (t[i] == 2 && t[i + 1] == 4) {
            unsigned have = (unsigned)t[i + 2] << 8 | t[i + 3];
            uint32_t s = 0; size_t k, seg = len - ihl;
            if (have <= mss) return 0;
            t[i + 2] = (uint8_t)(mss >> 8); t[i + 3] = (uint8_t)mss;
            /* the checksum again, whole: a SYN is short */
            t[16] = t[17] = 0;
            for (k = 12; k < 20; k += 2) s += (uint32_t)ip[k] << 8 | ip[k + 1];
            s += 6u + (uint32_t)seg;
            for (k = 0; k + 1 < seg; k += 2) s += (uint32_t)t[k] << 8 | t[k + 1];
            if (seg & 1) s += (uint32_t)t[seg - 1] << 8;
            while (s >> 16) s = (s & 0xffff) + (s >> 16);
            s = ~s & 0xffff;
            t[16] = (uint8_t)(s >> 8); t[17] = (uint8_t)s;
            return 1;
        }
        i += t[i + 1];
    }
    return 0;
}

unsigned ppp_link_mss(const ppp_t *p)
{
    const ppp_bundle_t *b = p->b;
    unsigned ours = b->mp.mrru ? p->w_mrru : p->mru, m = bundle_mru(b) < ours ? bundle_mru(b) : ours;
    /* the header and the Protocol field of a packet that does not shrink;
     * MPPC's are as long as MPPE's */
    if (b->tx_alg == PPP_COMP_MPPE || b->rx_alg == PPP_COMP_MPPE ||
        b->tx_alg == PPP_COMP_MPPC || b->rx_alg == PPP_COMP_MPPC) m -= PPP_MPPE_OVERHEAD;
    m = m > 40 ? m - 40 : 0;
    if (b->cfg.mss_max && m > b->cfg.mss_max) m = b->cfg.mss_max;
    return m;
}

/* a SYN either way: its MSS lowered to fit the link, in buf (a copy when the
 * packet is someone else's); the packet to use */
static const uint8_t *clamp_syn(ppp_bundle_t *b, const uint8_t *pkt, size_t len)
{
    unsigned mss;
    if (!is_syn(pkt, len) || len > sizeof b->mssbuf) return pkt;
    mss = ppp_link_mss(b->link);
    b->cnt.mss = (uint16_t)mss;
    if (pkt != b->mssbuf && pkt != b->vjbuf) { memcpy(b->mssbuf, pkt, len); pkt = b->mssbuf; }
    if (ppp_mss_clamp((uint8_t *)(uintptr_t)pkt, len, mss)) b->cnt.mss_clamped++;
    return pkt;
}

int ppp_send_ip(ppp_t *p, const uint8_t *pkt, size_t len)
{
    ppp_bundle_t *b = p->b;

    if (p->phase != PPP_PHASE_NETWORK || b->ipcp.state != PPP_FSM_OPENED)
        return PPP_ERR_DOWN;
    /* fail closed: with encryption required, never put a datagram on the wire
     * until MPPE is up (IPCP can open before CCP does) */
    if (mppe_hold(b) && b->tx_alg != PPP_COMP_MPPE)
        return PPP_ERR_DOWN;
    if (len > bundle_mru(b)) {
        b->cnt.tx_too_big++;
        return PPP_ERR_SIZE;
    }
    /* MPPE has no native form to fall back on: the whole frame must fit */
    if (b->tx_alg == PPP_COMP_MPPE && len + PPP_MPPE_OVERHEAD > bundle_mru(b)) {
        b->cnt.tx_too_big++;
        return PPP_ERR_SIZE;
    }
    pkt = clamp_syn(b, pkt, len);
    {
        /* Van Jacobson first (RFC 1144, on the datagram), then CCP's
         * compression or encryption of whatever that made of it */
        uint16_t proto = PPP_PROTO_IP;
        const uint8_t *d = pkt;
        size_t n = len;
        int r;
        /* what keeps a packet back with a compressor on, whatever VJ makes
         * of it: no VJ work for a packet that cannot go now */
        if (b->tx_alg != PPP_COMP_NONE && len > 0 && comp_held(b, len))
            return PPP_ERR_FULL;
        if (b->vj.tx_slots && len > 0) {
            /* the slots change only once the packet is surely sent: room
             * in the buffer depends on what VJ made of it, so it is known
             * only afterwards; a refused packet leaves them as they were */
            ppp_vj_pend_t pend;
            proto = ppp_vj_compress_begin(&b->vj, pkt, len, b->vjbuf, sizeof b->vjbuf, &n, &pend);
            if (!proto) { proto = PPP_PROTO_IP; n = len; }
            else d = b->vjbuf;
            /* LCP, IPCP and CCP packets never come this way: only IP is compressed */
            r = b->tx_alg != PPP_COMP_NONE ? send_compressed(b, proto, d, n)
                : bundle_frame(b, proto, NULL, 0, d, n, PPP_TX_RESERVE) != 0 ? PPP_ERR_FULL : 0;
            if (r != 0)
                return r;
            ppp_vj_compress_commit(&b->vj, &pend, pkt);
            if (proto == PPP_PROTO_VJC) b->cnt.vj_tx_comp++;
            else if (proto == PPP_PROTO_VJUC) b->cnt.vj_tx_uncomp++;
            if (b->tx_alg == PPP_COMP_NONE) b->cnt.tx_ip++;
            return 0;
        }
        if (b->tx_alg != PPP_COMP_NONE && len > 0)
            return send_compressed(b, proto, d, n);
        if (bundle_frame(b, proto, NULL, 0, d, n, PPP_TX_RESERVE) != 0)
            return PPP_ERR_FULL;
        b->cnt.tx_ip++;
        return 0;
    }
}
