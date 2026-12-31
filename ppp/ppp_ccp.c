/* CCP (RFC 1962) with Deflate (RFC 1979), MPPC (RFC 2118), BSD Compress
 * (RFC 1977) and MPPE (RFC 3078) negotiation, and the reset exchange. */
#include "ppp_int.h"

/* ---------------------------------------------------------------- */
/* CCP (RFC 1962)
 *
 * An option in a Configure-Request names an algorithm the sender of the
 * request is willing to decompress (RFC 1962 section 4). So our request
 * is about the direction we receive and the peer's request about the
 * direction we transmit; the two are settled independently and may come
 * out different, or one of them empty.
 *
 * Our request carries one algorithm at a time: PPP Deflate, then the same
 * under its draft number, then MPPC, then BSD Compress, each dropped when
 * the peer rejects it; in the end an empty request (nothing compressed towards us). That
 * way an Ack never leaves open which algorithm the peer will use.
 *
 * Of the peer's request we take one option: Deflate before Deflate under
 * the draft number before MPPC before BSD Compress. Everything else in it is rejected, so the
 * peer comes back with that one alone and gets its Ack. */

static unsigned comp_of(unsigned opt)
{
    return opt == CCP_OPT_MPPC ? PPP_COMP_MPPC : opt == CCP_OPT_BSD ? PPP_COMP_BSD : opt ? PPP_COMP_DEFLATE : PPP_COMP_NONE;
}

/* MPPE key lengths, strongest first: the strength of a key bit, and the
 * strongest one in a set of them */
static int mppe_rank(uint32_t bit)
{
    return bit == MPPE_BIT_S ? 3 : bit == MPPE_BIT_M ? 2 : bit == MPPE_BIT_L ? 1 : 0;
}

static uint32_t mppe_best(uint32_t v)
{
    return v & MPPE_BIT_S ? MPPE_BIT_S : v & MPPE_BIT_M ? MPPE_BIT_M : v & MPPE_BIT_L ? MPPE_BIT_L : 0;
}

/* encryption required: by the settings, or by this login */
int mppe_need(const ppp_bundle_t *b)
{
    return b->cfg.encrypt || b->login_mppe;
}

/* the key length bits of a set of PPP_MPPE_LEN_*, 0 = all */
static uint32_t len_bits(unsigned l)
{
    return !l ? MPPE_KEYS : (l & PPP_MPPE_LEN_128 ? MPPE_BIT_S : 0) |
                            (l & PPP_MPPE_LEN_56 ? MPPE_BIT_M : 0) |
                            (l & PPP_MPPE_LEN_40 ? MPPE_BIT_L : 0);
}

/* the key length bits that the settings and this login both allow */
uint32_t mppe_allowed(unsigned lens, unsigned login_lens)
{
    return len_bits(lens) & len_bits(login_lens);
}

/* the length we ask for until the peer shows what it has. 56-bit keys are
 * named only to a peer that has named them, since some have no such keys:
 * where nothing else is allowed it is 0, and nothing is asked for yet. */
uint32_t mppe_first(const ppp_bundle_t *b)
{
    return mppe_best(mppe_allowed(b->cfg.mppe_lens, b->login_lens) & ~MPPE_BIT_M);
}

/* the compressors that may be agreed: none where encryption is required,
 * since compression alone would leave the packets in the clear */
static unsigned comp_allowed(const ppp_bundle_t *b)
{
    return mppe_need(b) ? 0 : b->cfg.comp;
}

/* MPPC inside MPPE: the packets are compressed and then encrypted, so it is
 * good under required encryption too. Each direction has it or not by its
 * own request, as RFC 1962 has it. */
static int mppc_inside(const ppp_bundle_t *b)
{
    return (b->cfg.comp & PPP_COMP_MPPC) != 0;
}

/* whether our next request for MPPE asks for MPPC as well: only a peer that
 * has shown it does both is asked, since one that does MPPE alone may take
 * the unknown bit for a reason to refuse */
static int mppc_want(const ppp_bundle_t *b)
{
    return mppc_inside(b) && !b->cfg.comp_no_rx && b->mppc_asked && !b->mppc_refused;
}

/* The peer has shown which key lengths it has. Its own Configure-Request
 * says so with authority: the length becomes the strongest it offers (and
 * that is the floor from then on). A Nak (one frame anyone on the line
 * could inject) may only bring the length down to a shorter one the peer
 * offers, never below the strongest of its own request: a peer that asked
 * for 128-bit is not talked down to 40. */
static void mppe_settle(ppp_bundle_t *b, uint32_t v, int request)
{
    uint32_t best = mppe_best(v & mppe_allowed(b->cfg.mppe_lens, b->login_lens));
    if (!best)
        return;                 /* nothing in it that this login may use */
    if (request) {
        /* the floor only ever rises: a later request that claims less
         * than an earlier one offered (one injected, say) changes nothing */
        if (mppe_rank(best) >= mppe_rank(b->mppe_floor)) {
            b->mppe_key = best;
            b->mppe_floor = best;
        }
        return;
    }
    if (!(v & b->mppe_key) && mppe_rank(best) < mppe_rank(b->mppe_key) &&
        mppe_rank(best) >= mppe_rank(b->mppe_floor))
        b->mppe_key = best;
}

/* whether CCP is spoken at all: for compression, or for MPPE once the keys
 * are in hand (MPPE is negotiated inside CCP) */
int ccp_wanted(const ppp_bundle_t *b)
{
    return b->cfg.comp != 0 || b->mppe_have;
}

/* On request: does this option-18 value ask for encryption? It names an
 * MPPE key length, and the keys are in hand. MPPC asked as well does not
 * change that: a client may ask for both at once and hang up when it is
 * Nak'd toward MPPC alone, and one that leaves encryption to us asks for
 * MPPC only. It gets both, or MPPE alone where MPPC is off. A client that
 * names only lengths the settings do not allow has not asked; where it is the
 * login that does not allow them, nothing goes in the clear. */
static int mppe_asks(const ppp_bundle_t *b, uint32_t v)
{
    return (v & len_bits(b->cfg.mppe_lens)) && b->mppe_have;
}

/* MPPE is what our request carries and what we take: encryption required,
 * or (on request, the default) the caller has asked for it; with the keys
 * of an MS-CHAPv2 login either way */
static int mppe_want(const ppp_bundle_t *b)
{
    return b->mppe_have && (mppe_need(b) || b->mppe_asked);
}

/* nothing in the clear: encryption required, a caller that has asked for
 * it, or MPPE that has run (a CCP gone down must not leave the clear) */
int mppe_hold(const ppp_bundle_t *b)
{
    return mppe_need(b) || (b->mppe_asked && b->mppe_have) || b->mppe_started;
}

unsigned cw_bit(unsigned opt)
{
    return opt == CCP_OPT_DEFLATE ? 1u : opt == CCP_OPT_DEFLATE_DRAFT ? 2u : opt == CCP_OPT_MPPC ? 4u : 8u;
}

/* the next algorithm to ask the peer for, 0 when none is left */
static void ccp_pick(ppp_bundle_t *b)
{
    static const uint8_t order[] = { CCP_OPT_DEFLATE, CCP_OPT_DEFLATE_DRAFT, CCP_OPT_MPPC, CCP_OPT_BSD };
    unsigned i;

    b->cw_opt = 0;
    b->cw_naks = 0;
    /* set again by ccp_build_cr if the new wish is MPPE: an MPPE request the
     * peer refused must not count as agreed when CCP opens on another one */
    b->cw_mppe = 0;
    if (b->cfg.comp_no_rx && !mppe_want(b))
        return;
    /* MPPE, when it is wanted, before any compression: the caller asked */
    if (mppe_want(b) && b->mppe_key && !(b->cw_tried & cw_bit(CCP_OPT_MPPC))) {
        b->cw_opt = CCP_OPT_MPPC;
        return;
    }
    for (i = 0; i < sizeof order; i++) {
        unsigned opt = order[i];
        int want = (comp_allowed(b) & comp_of(opt)) != 0;
        if (mppe_want(b))
            want = 0;               /* MPPE or nothing */
        if (want && !(b->cw_tried & cw_bit(opt))) {
            b->cw_opt = opt;
            if (opt == CCP_OPT_BSD)
                b->cw_wbits = PPP_BSD_RX_BITS;
            return;
        }
    }
}

static void ccp_drop_wish(ppp_bundle_t *b)
{
    if (b->cw_opt)
        b->cw_tried |= (uint8_t)cw_bit(b->cw_opt);
    ccp_pick(b);
}

static void ccp_reset(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    /* what the peer refused earlier in this session stays refused */
    b->cw_wbits = b->cfg.deflate_wbits;
    b->cw_mppe = b->cpend_mppe = 0;
    ccp_pick(b);
}

static size_t ccp_build_cr(ppp_fsm_t *f, uint8_t *o, size_t max)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    (void)max;
    if (b->cw_opt == CCP_OPT_MPPC) {
        /* option 18: MPPE 128-bit when we encrypt and have keys (RFC 3078;
         * stateless unless the peer has asked for stateful), otherwise MPPC
         * (RFC 2118 section 2) */
        o[0] = CCP_OPT_MPPC;
        o[1] = 6;
        b->cw_mppe = (uint8_t)mppe_want(b);
        /* the mode is that of this request: what an Ack of it agrees */
        b->cw_mppe_h = b->cw_want_h;
        b->cw_mppe_key = b->mppe_key;
        b->cw_mppc = (uint8_t)(b->cw_mppe && mppc_want(b));
        put32(o + 2, b->cw_mppe ? (b->mppe_key | (b->cw_mppe_h ? MPPE_BIT_H : 0) | (b->cw_mppc ? MPPC_BIT : 0))
                                : MPPC_BIT);
        return 6;
    }
    if (b->cw_opt == CCP_OPT_BSD) {
        o[0] = CCP_OPT_BSD;
        o[1] = 3;
        o[2] = (uint8_t)(BSD_VERSION | b->cw_wbits);
        return 3;
    }
    if (b->cw_opt) {
        /* RFC 1979 section 3: window (log2 - 8) and method in one octet,
         * then MBZ and the check method, both zero. Four octets in all,
         * as the figure there shows (its text says "Length 3"). */
        o[0] = b->cw_opt;
        o[1] = 4;
        o[2] = (uint8_t)((b->cw_wbits - 8) << 4 | DEFLATE_METHOD);
        o[3] = 0;
        return 4;
    }
    return 0;
}

static int ccp_judge(ppp_fsm_t *f, uint8_t type, const uint8_t *val, size_t vlen,
                     uint8_t *sugg, size_t *slen)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    /* RFC 1962 section 4: an option we do not know MUST be rejected; one
     * we know but will not use next to the one we chose is rejected too */
    if (type != b->cchosen)
        return PPP_CONF_REJ;
    if (type == CCP_OPT_MPPC) {
        /* Option 18 carries MPPC (RFC 2118) and/or the MPPE encryption bits
         * (RFC 3078). We accept MPPE at one key length, stateless or stateful
         * (when we encrypt and have keys), with MPPC inside it or not, or
         * plain MPPC; anything else is Nak'd toward what we do. Every copy of
         * the option is judged here, not only the one ccp_recv_cr chose, so
         * the length is checked here. */
        uint32_t v = vlen == 4 ? get32(val) : 0;
        if (vlen == 4) {
            /* for the log, whether or not we encrypt: what the peer asked */
            b->cnt.mppe_peer_req = v;
            b->cnt.mppe_seen |= PPP_MPPE_SEEN_REQ;
            /* on request: a caller that asks for MPPE (with the keys in
             * hand) gets it, and from now on nothing in the clear */
            if (mppe_asks(b, v) && !b->mppe_asked) {
                b->mppe_asked = 1;
                if (b->cw_opt != CCP_OPT_MPPC || !b->cw_mppe)
                    b->ccp_switch = 1;      /* our own request becomes MPPE */
            }
        }
        if (mppe_want(b)) {
            uint32_t h = v & MPPE_BIT_H, c = mppc_inside(b) && (v & MPPE_KEYS) ? v & MPPC_BIT : 0;
            if (vlen == 4 && (v & MPPE_KEYS) && !h)
                /* a peer that asks for stateful MPPE (Windows on a modem
                 * link) gets asked for the same from now on: it would Nak
                 * stateless down to it anyway */
                b->cw_want_h = 0;
            if (vlen == 4) {
                uint32_t before = b->mppe_key;
                mppe_settle(b, v, 1);
                if (!before && b->mppe_key)
                    b->ccp_switch = 1;      /* now ours can ask for it */
            }
            if (!b->mppe_key)
                return PPP_CONF_REJ;        /* no length to name in a Nak */
            if (c)
                b->mppc_asked = 1;
            if (vlen == 4 && (v & ~MPPE_BIT_H) == (b->mppe_key | c)) {
                b->cpend_opt = type;
                b->cpend_wbits = 0;
                b->cpend_mppe = 1;
                b->cpend_mppe_h = (uint8_t)(h != 0);
                b->cpend_mppe_key = b->mppe_key;
                b->cpend_mppc = (uint8_t)(c != 0);
                return PPP_CONF_ACK;
            }
            /* RFC 3078 section 2: Nak with the one key length we do, in the
             * mode the peer asked for, and MPPC if it asked and we have it;
             * the others and the obsolete D bit come off */
            if (mppc_want(b) && b->cw_opt == CCP_OPT_MPPC && b->cw_mppe && !b->cw_mppc)
                b->ccp_switch = 1;          /* our own request gets MPPC too */
            put32(sugg, b->mppe_key | h | c);
            *slen = 4;
            return PPP_CONF_NAK;
        }
        /* plain MPPC is a downgrade when encryption is required: only when
         * we are not encrypting do we accept compression alone */
        if ((comp_allowed(b) & PPP_COMP_MPPC) && v == MPPC_BIT) {
            b->cpend_opt = type;
            b->cpend_wbits = 0;
            b->cpend_mppe = 0;
            return PPP_CONF_ACK;
        }
        put32(sugg, MPPC_BIT);
        *slen = 4;
        return PPP_CONF_NAK;
    }
    if (type == CCP_OPT_BSD) {
        /* RFC 1977 section 3: both ends use the code size agreed exactly,
         * so a larger one than we have tables for is Nak'd toward ours */
        const unsigned bits = vlen == 1 ? val[0] ^ BSD_VERSION : 0;
        if (bits >= PPP_BSD_MIN_BITS && bits <= PPP_BSD_TX_BITS) {
            b->cpend_opt = type;
            b->cpend_wbits = (uint8_t)bits;
            return PPP_CONF_ACK;
        }
        sugg[0] = BSD_VERSION | PPP_BSD_TX_BITS;
        *slen = 1;
        return PPP_CONF_NAK;
    }
    /* PPP Deflate. The window is the most the peer's decompressor holds;
     * we may use less (RFC 1979 section 3), so any valid size is fine. */
    if (vlen == 2 && (val[0] & 0x0f) == DEFLATE_METHOD && val[1] == 0 &&
        (val[0] >> 4) + 8 <= 15) {
        b->cpend_opt = type;
        b->cpend_wbits = (uint8_t)((val[0] >> 4) + 8);
        return PPP_CONF_ACK;
    }
    sugg[0] = (uint8_t)((15 - 8) << 4 | DEFLATE_METHOD);
    if (vlen >= 1 && (val[0] >> 4) + 8 <= 15)
        sugg[0] = (uint8_t)((val[0] & 0xf0) | DEFLATE_METHOD);
    sugg[1] = 0;
    *slen = 2;
    return PPP_CONF_NAK;
}

static int ccp_recv_cr(ppp_fsm_t *f, const uint8_t *opts, size_t len,
                       uint8_t *out, size_t max, size_t *outlen)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;
    int rank = 0;

    b->cpend_opt = 0;
    b->cpend_wbits = 0;
    b->cpend_mppe = 0;
    b->cchosen = 0;
    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        int r = 0;

        if (type == CCP_OPT_DEFLATE && (comp_allowed(b) & PPP_COMP_DEFLATE)) r = 4;
        else if (type == CCP_OPT_DEFLATE_DRAFT && (comp_allowed(b) & PPP_COMP_DEFLATE)) r = 3;
        else if (type == CCP_OPT_MPPC && vlen == 4 && mppe_asks(b, get32(val))) r = 5;  /* encryption first */
        else if (type == CCP_OPT_MPPC && vlen == 4 &&
                 ((comp_allowed(b) & PPP_COMP_MPPC) || mppe_want(b))) r = 2;
        else if (type == CCP_OPT_BSD && (comp_allowed(b) & PPP_COMP_BSD)) r = 1;
        if (r > rank) {
            rank = r;
            b->cchosen = type;
        }
    }
    return negotiate(f, ccp_judge, opts, len, out, max, outlen);
}

static void ccp_recv_nak(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;
    int ours = 0;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        if (type != b->cw_opt)
            continue;
        ours = 1;
        if (type == CCP_OPT_MPPC && b->cw_mppe) {
            /* RFC 3078 section 2: the Nak names the one MPPE setting the
             * peer will do. 128-bit in either mode is ours too: ask for
             * that. Without the S bit (40/56-bit only) it is not with us,
             * and with encryption required the link will end. */
            uint32_t v = vlen == 4 ? get32(val) : 0;
            if (vlen == 4) {
                b->cnt.mppe_peer_nak = v;
                b->cnt.mppe_seen |= PPP_MPPE_SEEN_NAK;
            }
            if (vlen == 4)
                mppe_settle(b, v, 0);
            if (b->cw_mppc && !(v & MPPC_BIT))
                b->mppc_refused = 1;        /* MPPE alone, then */
            else if (v & MPPC_BIT)
                b->mppc_asked = 1;
            if ((v & b->mppe_key) && ++b->cw_naks <= CW_NAK_LIMIT)
                b->cw_want_h = (uint8_t)((v & MPPE_BIT_H) != 0);
            else
                ccp_drop_wish(b);
            continue;
        }
        if (type == CCP_OPT_BSD && vlen == 1 && (val[0] ^ BSD_VERSION) >= PPP_BSD_MIN_BITS &&
            (val[0] ^ BSD_VERSION) <= PPP_BSD_RX_BITS) {
            /* the peer compresses with shorter codes than we asked for */
            b->cw_wbits = val[0] ^ BSD_VERSION;
            if (++b->cw_naks > CW_NAK_LIMIT)
                ccp_drop_wish(b);
        } else if (type != CCP_OPT_MPPC && type != CCP_OPT_BSD && vlen == 2 && (val[0] & 0x0f) == DEFLATE_METHOD &&
            val[1] == 0 && (val[0] >> 4) + 8 <= b->cw_wbits) {
            /* the peer compresses with a smaller window than we offered */
            b->cw_wbits = (uint8_t)((val[0] >> 4) + 8);
            if (++b->cw_naks > CW_NAK_LIMIT)
                ccp_drop_wish(b);
        } else {
            /* a larger window or code size than we have, another method, or MPPC with
             * bits we do not do: not with us */
            ccp_drop_wish(b);
        }
    }
    /* RFC 1962 section 4: a Nak lists what would be acceptable. If ours is
     * not in it, try the next one; the order gets to whatever it names. */
    if (!ours && len > 0)
        ccp_drop_wish(b);
}

static void ccp_recv_rej(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        if (type != b->cw_opt)
            continue;
        /* MPPE at a key length the peer has since shown it lacks (pppd
         * Rejects where Windows Naks): ask again at the one now settled */
        if (type == CCP_OPT_MPPC && b->cw_mppe && b->cw_mppe_key != b->mppe_key &&
            ++b->cw_naks <= CW_NAK_LIMIT)
            continue;
        if (type == CCP_OPT_MPPC && b->cw_mppc && !b->mppc_refused) {
            b->mppc_refused = 1;            /* once more, for MPPE alone */
            continue;
        }
        ccp_drop_wish(b);
    }
}

/* option 18 as one direction agreed it */
static uint32_t mppe_agreed(uint32_t key, int stateless, int mppc)
{
    return key | (stateless ? MPPE_BIT_H : 0) | (mppc ? MPPC_BIT : 0);
}

static void ccp_up(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    /* MPPE is symmetric: only when both directions agreed it (and the keys
     * are in hand) do we encrypt, keying both from the MS-CHAPv2 master keys.
     * Otherwise the option-18 result is MPPC, settled below. */
    if (b->cw_mppe && b->cpend_mppe && b->mppe_have) {
        uint32_t to = mppe_agreed(b->cpend_mppe_key, b->cpend_mppe_h, b->cpend_mppc);
        uint32_t from = mppe_agreed(b->cw_mppe_key, b->cw_mppe_h, b->cw_mppc);

        /* The master keys are used once in an authentication: started from
         * them again, MPPE would send new data under the same key stream.
         * When the peer has negotiated CCP again, key, count and history go
         * on where they were, if both options are the same; if not, the link
         * ends. */
        if (b->mppe_started) {
            if (to != b->mppe_to || from != b->mppe_from) {
                b->tx_alg = b->rx_alg = PPP_COMP_NONE;
                bundle_close(b, PPP_END_ENCRYPT_REQUIRED);
                return;
            }
            b->tx_mppc = b->cpend_mppc;
            b->rx_mppc = b->cw_mppc;
            b->tx_alg = b->rx_alg = PPP_COMP_MPPE;
            b->enc_wait_ms = 0;
            b->cnt.ccp_opens++;
            if (b->cnt.mppe_again < 255) b->cnt.mppe_again++;
            return;
        }
        if (b->cw_mppe_key != b->cpend_mppe_key) {
            /* our request was Acked at one key length and the peer's at
             * another (it showed its shorter keys only after Acking ours):
             * MPPE is one length both ways, so ask again at the one now
             * settled, before anything is keyed */
            b->tx_alg = b->rx_alg = PPP_COMP_NONE;
            b->ccp_redo = 1;
            return;
        }
        /* RFC 3079 3.3: the short keys are the first 8 octets of the
         * master start keys, their first octets then forced (3.4) */
        ppp_mppe_begin(&b->mppe, b->mppe_key == MPPE_BIT_S ? b->mppe_send : b->mppe_short_send,
                       b->mppe_key == MPPE_BIT_S ? b->mppe_recv : b->mppe_short_recv,
                       b->mppe_key == MPPE_BIT_S ? 16 : 8,
                       b->mppe_key == MPPE_BIT_M ? PPP_MPPE_FORCE_56
                       : b->mppe_key == MPPE_BIT_L ? PPP_MPPE_FORCE_40 : PPP_MPPE_FORCE_NONE);
        b->cnt.mppe_keybits = (uint8_t)(b->mppe_key == MPPE_BIT_S ? 128 : b->mppe_key == MPPE_BIT_M ? 56 : 40);
        b->cnt.mppe_v1 = b->mppe_v1;
        /* the mode of each direction is the one its Ack agreed: the peer's
         * request is our transmit direction, ours our receive */
        ppp_mppe_stateful(&b->mppe, !b->cpend_mppe_h, !b->cw_mppe_h);
        b->cnt.mppe_stateful = (uint8_t)((b->cpend_mppe_h ? 0 : 1) | (b->cw_mppe_h ? 0 : 2));
        b->tx_mppc = b->cpend_mppc;
        b->rx_mppc = b->cw_mppc;
        if (b->tx_mppc) {
            ppp_mppc_enc_init(&b->cenc.m);
            ppp_mppe_tx_resync(&b->mppe);       /* the first packet has the A bit */
        }
        if (b->rx_mppc) {
            ppp_mppc_dec_init(&b->cdec.m);
            ppp_mppe_history(&b->mppe);
        }
        b->cnt.mppe_mppc = (uint8_t)(b->tx_mppc | b->rx_mppc << 1);
        b->mppe_started = 1;
        b->mppe_to = to;
        b->mppe_from = from;
        b->tx_alg = b->rx_alg = PPP_COMP_MPPE;
        b->tx_seq = b->rx_seq = 0;
        b->rx_wait = 0;
        b->comp_credit = PPP_MAX_MRU;
        b->cnt.ccp_opens++;
        b->cnt.comp_tx = b->cnt.comp_rx = PPP_COMP_MPPE;
        b->cnt.comp_tx_wbits = b->cnt.comp_rx_wbits = 0;
        return;
    }
    if (mppe_need(b)) {
        /* encryption is required but MPPE was not agreed both ways: fail
         * closed. Never fall back to compression or cleartext -- end the
         * link instead of carrying the caller's traffic unencrypted. */
        b->tx_alg = b->rx_alg = PPP_COMP_NONE;
        bundle_close(b, PPP_END_ENCRYPT_REQUIRED);
        return;
    }
    if (mppe_want(b)) {
        /* on request: the caller asked for MPPE, but CCP came up without it
         * both ways (it also Acked our compression): ask again with MPPE,
         * a few times, then end rather than carry its traffic in the clear */
        b->tx_alg = b->rx_alg = PPP_COMP_NONE;
        if (++b->mppe_redos > 3) {
            bundle_close(b, PPP_END_ENCRYPT_REQUIRED);
            return;
        }
        b->cw_tried &= (uint8_t)~cw_bit(CCP_OPT_MPPC);
        b->ccp_redo = 1;
        return;
    }
    b->tx_alg = (uint8_t)comp_of(b->cpend_opt);
    b->rx_alg = (uint8_t)comp_of(b->cw_opt);
    /* RFC 1979 2.1, RFC 1977 2.1, RFC 2118 3.1: both counts start at 0 with
     * an empty history */
    b->tx_seq = b->rx_seq = 0;
    b->rx_wait = 0;
    b->comp_credit = PPP_MAX_MRU;
    b->cnt.ccp_opens++;
    if (b->tx_alg == PPP_COMP_DEFLATE) {
        ppp_deflate_enc_init(&b->cenc.d, b->cpend_wbits, NULL);
        b->cnt.comp_tx_wbits = b->cenc.d.wbits;
    } else if (b->tx_alg == PPP_COMP_MPPC) {
        ppp_mppc_enc_init(&b->cenc.m);
        b->cnt.comp_tx_wbits = 0;
    } else if (b->tx_alg == PPP_COMP_BSD) {
        ppp_bsd_init(&b->cenc.b.s, b->cenc.b.tab, b->cpend_wbits);
        b->cnt.comp_tx_wbits = b->cpend_wbits;
    }
    if (b->rx_alg == PPP_COMP_DEFLATE) {
        ppp_deflate_dec_init(&b->cdec.d.s, b->cdec.d.win, b->cw_wbits);
        b->cnt.comp_rx_wbits = b->cw_wbits;
    } else if (b->rx_alg == PPP_COMP_MPPC) {
        ppp_mppc_dec_init(&b->cdec.m);
        b->cnt.comp_rx_wbits = 0;
    } else if (b->rx_alg == PPP_COMP_BSD) {
        ppp_bsd_init(&b->cdec.b.s, b->cdec.b.tab, b->cw_wbits);
        b->cnt.comp_rx_wbits = b->cw_wbits;
    }
    if (b->tx_alg) b->cnt.comp_tx = b->tx_alg;
    if (b->rx_alg) b->cnt.comp_rx = b->rx_alg;
}

static void ccp_down(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    /* RFC 1962 2.1: compressed datagrams only while CCP is Opened */
    b->tx_alg = b->rx_alg = PPP_COMP_NONE;
    b->tx_mppc = b->rx_mppc = 0;
    b->rx_wait = 0;
    /* MPPE that has run waits for CCP to open again */
    if (!b->mppe_started)
        ppp_mppe_reset(&b->mppe);
}

/* Negotiate CCP anew from the Opened state (RFC 1979 section 2 allows
 * this in place of a Reset-Request; here it is the way out when resets
 * get no answer). */
void ccp_renegotiate(ppp_bundle_t *b)
{
    if (b->ccp.state != PPP_FSM_OPENED)
        return;
    ppp_fsm_down(&b->ccp);
    ppp_fsm_up(&b->ccp);
}

/* RFC 1962 3.1: the decompressor has lost step. Ask the peer to start its
 * compressor afresh; until it has, compressed packets are discarded. */
void comp_rx_error(ppp_bundle_t *b)
{
    ppp_vj_rx_lost(&b->vj);
    b->cnt.comp_rx_errors++;
    b->cnt.comp_rx_dropped++;
    if (b->ccp.rejected_codes & (1u << CCP_RESET_REQ)) {
        ccp_renegotiate(b);                 /* the peer has no Reset-Request */
        return;
    }
    b->rx_wait = 1;
    b->rr_id = ppp_fsm_new_id(&b->ccp);
    b->rr_tries = 1;
    b->rr_timer = b->cfg.comp_reset_ms ? b->cfg.comp_reset_ms : b->ccp.restart_ms;
    tx_cp_next(b->link, PPP_PROTO_CCP, CCP_RESET_REQ, b->rr_id);
}

/* RFC 1962 3.1: the request again, with the same identifier; when that has
 * been done often enough, CCP from the start */
void comp_reset_again(ppp_bundle_t *b)
{
    if (b->rr_tries >= RESET_TRIES) {
        ccp_renegotiate(b);
        return;
    }
    b->rr_tries++;
    b->rr_timer = b->cfg.comp_reset_ms ? b->cfg.comp_reset_ms : b->ccp.restart_ms;
    tx_cp_next(b->link, PPP_PROTO_CCP, CCP_RESET_REQ, b->rr_id);
}

/* An MPPE packet that could not be used. Stateful and out of step: one CCP
 * Reset-Request (RFC 3078 8.2), repeated a Restart period later only while
 * packets keep coming that cannot be decrypted. The peer's next FLUSHED
 * packet, or its next flag packet if it has no Reset-Request, brings us
 * back. No Reset-Ack is waited for. */
void mppe_rx_error(ppp_bundle_t *b)
{
    ppp_vj_rx_lost(&b->vj);
    b->cnt.comp_rx_errors++;
    if (ppp_mppe_rx_late(&b->mppe) >= PPP_MPPE_LATE_MAX) {
        /* the peer sends one count over and over: end the link rather than
         * stay up carrying nothing (a re-key would reuse the keystream) */
        b->tx_alg = b->rx_alg = PPP_COMP_NONE;
        bundle_close(b, PPP_END_MPPE_LOST);
        return;
    }
    if (!ppp_mppe_rx_out_of_step(&b->mppe))
        return;
    b->cnt.comp_rx_dropped++;
    ppp_vj_rx_lost(&b->vj);     /* a VJ packet may have been in it (RFC 1144 4.2) */
    if (b->rx_wait && b->rr_timer > 0)
        return;
    if (b->ccp.rejected_codes & (1u << CCP_RESET_REQ))
        return;
    if (!b->rx_wait)
        b->rr_id = ppp_fsm_new_id(&b->ccp);
    b->rx_wait = 1;
    b->rr_timer = b->cfg.comp_reset_ms ? b->cfg.comp_reset_ms : b->ccp.restart_ms;
    tx_cp_next(b->link, PPP_PROTO_CCP, CCP_RESET_REQ, b->rr_id);
}

/* Encryption required: MPPE must be up both ways within CCP's own retry
 * span (a request every restart_ms, max_configure of them, and one more for
 * slack) of the network phase starting. CCP that never converges, a peer
 * that never answers it, anything that leaves IPCP up with MPPE down: the
 * link ends instead of staying up carrying nothing. */
void encrypt_tick(ppp_bundle_t *b, uint32_t ms)
{
    uint32_t limit = b->cfg.restart_ms * (b->cfg.max_configure + 1u);

    if (!mppe_hold(b) || b->link->phase != PPP_PHASE_NETWORK || b->tx_alg == PPP_COMP_MPPE)
        return;
    b->enc_wait_ms += ms;
    if (b->enc_wait_ms >= limit)
        bundle_close(b, PPP_END_ENCRYPT_REQUIRED);
}

void ccp_tick(ppp_bundle_t *b, uint32_t ms)
{
    uint32_t rate = b->cfg.comp_rate ? b->cfg.comp_rate : PPP_COMP_RATE;

    if (b->ccp.state != PPP_FSM_OPENED)
        return;
    if (b->comp_credit < PPP_MAX_MRU) {
        b->comp_credit += (int32_t)(ms * rate);
        if (b->comp_credit > PPP_MAX_MRU)
            b->comp_credit = PPP_MAX_MRU;
    }
    if (!b->rx_wait)
        return;
    if (ms < b->rr_timer) {
        b->rr_timer -= ms;
        return;
    }
    b->rr_timer = 0;
    /* With MPPC nothing answers a Reset-Request but the next packet, which
     * carries FLUSHED (RFC 2118 4.3; the Reset-Ack is not used). A peer
     * with nothing to send is not a peer that did not hear us: there the
     * request is repeated only when a packet shows that it is needed
     * (comp_input). */
    if (b->rx_alg == PPP_COMP_DEFLATE || b->rx_alg == PPP_COMP_BSD)
        comp_reset_again(b);
}

static int ccp_ext_code(ppp_fsm_t *f, uint8_t code, uint8_t id,
                        const uint8_t *data, size_t len)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    (void)data; (void)len;
    switch (code) {
    case CCP_RESET_REQ:
        if (f->state != PPP_FSM_OPENED)
            return PPP_FSM_EXT_NONE;
        if (b->tx_alg == PPP_COMP_MPPE) {
            /* RFC 3078 8.2: the next packet resynchronises the peer
             * (stateful; stateless packets all do). What waits in the
             * buffer the peer would only drop. MPPE needs no Reset-Ack,
             * but the Linux kernel's receiver stays in its error state
             * until it sees one; Windows Code-Rejects it (which the FSM
             * notes), after which none is sent. */
            b->cnt.comp_tx_resets++;
            if (b->mppe.tx.stateful) {
                tx_purge_compressed(b->link);
                ppp_mppe_tx_resync(&b->mppe);
            }
            if (!(f->rejected_codes & (1u << CCP_RESET_ACK)))
                f->ops->send(f, CCP_RESET_ACK, id, NULL, 0, NULL, 0);
            return PPP_FSM_EXT_NONE;
        }
        /* RFC 1962 3.1: reset the compressor, and a Reset-Ack MUST go out
         * with the request's identifier, every time. */
        if (b->tx_alg == PPP_COMP_DEFLATE) {
            /* RFC 1979 section 2: history cleared, sequence number 0 */
            ppp_deflate_enc_reset(&b->cenc.d);
            b->tx_seq = 0;
        } else if (b->tx_alg == PPP_COMP_BSD) {
            /* RFC 1977 section 2: dictionary cleared, sequence number 0 */
            ppp_bsd_reset(&b->cenc.b.s, b->cenc.b.tab);
            b->tx_seq = 0;
        } else if (b->tx_alg == PPP_COMP_MPPC) {
            /* RFC 2118 4.3: history flushed, FLUSHED on the next packet;
             * the coherency count goes on */
            ppp_mppc_enc_flush(&b->cenc.m);
        }
        b->cnt.comp_tx_resets++;
        /* what is still waiting was compressed before the reset: the peer
         * could do nothing with it, and the Reset-Ack would wait behind it */
        tx_purge_compressed(b->link);
        f->ops->send(f, CCP_RESET_ACK, id, NULL, 0, NULL, 0);
        return PPP_FSM_EXT_NONE;
    case CCP_RESET_ACK:
        /* RFC 1962 3.1: for each Reset-Ack with the expected identifier.
         * MPPC does not use it: there the FLUSHED bit of a packet says
         * where the peer started afresh (RFC 2118 4.3). */
        if (f->state == PPP_FSM_OPENED && b->rx_wait && id == b->rr_id &&
            (b->rx_alg == PPP_COMP_DEFLATE || b->rx_alg == PPP_COMP_BSD)) {
            if (b->rx_alg == PPP_COMP_BSD)
                ppp_bsd_reset(&b->cdec.b.s, b->cdec.b.tab);
            else
                ppp_deflate_dec_reset(&b->cdec.d.s);
            b->rx_seq = 0;
            b->rx_wait = 0;
        }
        return PPP_FSM_EXT_NONE;
    default:
        return PPP_FSM_EXT_RUC;
    }
}

const ppp_fsm_ops_t ccp_ops = {
    ncp_send, ccp_reset, ccp_build_cr, ccp_recv_cr,
    NULL, ccp_recv_nak, ccp_recv_rej,
    ccp_up, ccp_down, NULL, NULL, ccp_ext_code
};

/* CCP from Initial: open it and send our request */
void ccp_start(ppp_bundle_t *b)
{
    b->ccp_wait_ms = 0;
    ppp_fsm_open(&b->ccp);
    ppp_fsm_up(&b->ccp);
}

/* While packets are encrypted: a copy of the Configure-Request that was
 * Acked, sent again before the Ack arrived. It gets the same Ack and changes
 * nothing: CCP is not negotiated again for it. */
int ccp_repeated(ppp_bundle_t *b, const uint8_t *info, size_t n)
{
    uint32_t v = mppe_agreed(b->cpend_mppe_key, b->cpend_mppe_h, b->cpend_mppc);

    if (b->tx_alg != PPP_COMP_MPPE || n < 10 || info[0] != PPP_CONF_REQ || info[1] != b->ccp.acked_id ||
        info[2] != 0 || info[3] != 10 || info[4] != CCP_OPT_MPPC || info[5] != 6 || get32(info + 6) != v)
        return 0;
    b->ccp.ops->send(&b->ccp, PPP_CONF_ACK, info[1], info + 4, 6, NULL, 0);
    return 1;
}

/* 1: this packet is the peer's Terminate-Request while CCP was still being
 * negotiated, and the connection may go on without CCP */
int ccp_ended(const ppp_bundle_t *b, const uint8_t *info, size_t n)
{
    size_t len = n < 4 ? 0 : (size_t)info[2] << 8 | info[3];

    return len >= 4 && len <= n && info[0] == PPP_TERM_REQ && b->ccp.state == PPP_FSM_REQ_SENT && !mppe_hold(b);
}

/* While CCP waits for the caller (encryption on request): what its first
 * request says about MPPE, before ours is built from it */
void ccp_prescan(ppp_bundle_t *b, const uint8_t *info, size_t n)
{
    size_t len, pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    if (n < 4 || info[0] != PPP_CONF_REQ)
        return;
    len = (size_t)info[2] << 8 | info[3];
    if (len < 4 || len > n)
        return;
    while (ppp_fsm_next_option(info + 4, len - 4, &pos, &type, &val, &vlen)) {
        uint32_t v;
        if (type != CCP_OPT_MPPC || vlen != 4)
            continue;
        v = get32(val);
        if (!mppe_asks(b, v))
            continue;
        b->mppe_asked = 1;
        if (v & MPPC_BIT)
            b->mppc_asked = 1;
        mppe_settle(b, v, 1);
        b->cw_want_h = (uint8_t)((v & MPPE_BIT_H) != 0);
    }
}
