/* LCP (RFC 1661): our request, the judgement of the peer's, the
 * Echo keepalive, Protocol-Reject handling. */
#include <string.h>
#include "ppp_int.h"

/* The Authentication-Protocol option's value for each method we do
 * (RFC 1334 2.1.1, RFC 1994 3, RFC 2433 and 2759): what our request
 * carries, and what a Nak of it is read as. */
static const struct {
    uint8_t auth;               /* PPP_AUTH_* */
    uint8_t len;                /* of the value */
    uint8_t val[3];
} auth_opt[] = {
    { PPP_AUTH_PAP,      2, { PPP_PROTO_PAP >> 8,  PPP_PROTO_PAP & 0xff,  0 } },
    { PPP_AUTH_CHAP,     3, { PPP_PROTO_CHAP >> 8, PPP_PROTO_CHAP & 0xff, CHAP_ALG_MD5 } },
    { PPP_AUTH_MSCHAPV1, 3, { PPP_PROTO_CHAP >> 8, PPP_PROTO_CHAP & 0xff, CHAP_ALG_MSCHAP1 } },
    { PPP_AUTH_MSCHAPV2, 3, { PPP_PROTO_CHAP >> 8, PPP_PROTO_CHAP & 0xff, CHAP_ALG_MSCHAP2 } },
};
#define N_AUTH_OPT (sizeof auth_opt / sizeof auth_opt[0])

/* ---------------------------------------------------------------- */
/* LCP */

/* Windows 98 SE Dial-Up Networking's first LCP request, and only it: ACCM,
 * magic number, PFC, ACFC and callback by CBCP (13, operation 6), in that
 * order. Set to use two modems it adds an MRRU of 1500 and an Endpoint
 * Discriminator of class 1 with 16 octets. Nothing else. (Windows ME, 2000
 * and XP add options; pppd asks for no callback.) */
int is_win98_lcp(const uint8_t *o, size_t len)
{
    static const uint8_t want[5][2] = {
        { LCP_OPT_ACCM, 6 }, { LCP_OPT_MAGIC, 6 }, { LCP_OPT_PFC, 2 }, { LCP_OPT_ACFC, 2 }, { 13, 3 } };
    size_t pos = 0, vlen, i = 0;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(o, len, &pos, &type, &val, &vlen)) {
        if ((type == LCP_OPT_MRRU && vlen == 2 && get16(val) == 1500) ||
            (type == LCP_OPT_DISC && vlen == 17 && val[0] == 1))
            continue;
        if (i == 5 || type != want[i][0] || vlen + 2 != want[i][1])
            return 0;
        if (type == 13 && val[0] != 6)
            return 0;
        i++;
    }
    return i == 5 && pos == len;
}

/* our first LCP request goes out: the caller's came (or none in time) */
void lcp_release(ppp_t *p)
{
    p->lcp_wait_ms = 0;
    ppp_fsm_up(&p->lcp);
}

static void lcp_reset(ppp_fsm_t *f)
{
    ppp_t *p = (ppp_t *)f->ctx;

    p->mru = p->cfg.mru;
    p->w_mru = (p->mru != PPP_MAX_MRU);
    p->accm = p->cfg.accm;
    p->w_accm = (p->accm != 0xffffffffu);
    p->w_magic = !p->cfg.no_magic;
    p->magic = p->w_magic ? new_magic(p, 0) : 0;
    p->w_pfc = !p->cfg.no_pfc;
    p->w_acfc = !p->cfg.no_acfc;
    /* MS-CHAPv2 first; MS-CHAP v1 first for Windows 98 (it logs in with v2,
     * then cannot make MPPE keys from it and hangs up: error 742), or where
     * v1 is the only one allowed; then CHAP-MD5, PAP */
    if ((p->cfg.auth & PPP_AUTH_MSCHAPV1) &&
        (p->cnt.win98 || !(p->cfg.auth & PPP_AUTH_MSCHAPV2)))
        p->w_auth = PPP_AUTH_MSCHAPV1;
    else if (p->cfg.auth & PPP_AUTH_MSCHAPV2)
        p->w_auth = PPP_AUTH_MSCHAPV2;
    else if (p->cfg.auth & PPP_AUTH_CHAP)
        p->w_auth = PPP_AUTH_CHAP;
    else if (p->cfg.auth & PPP_AUTH_PAP)
        p->w_auth = PPP_AUTH_PAP;
    else
        p->w_auth = PPP_AUTH_NONE;
    p->auth_tried = p->w_auth;
    p->loop_count = 0;
    p->w_mrru = p->cfg.multilink ? PPP_MAX_MRU : 0;
    p->w_disc = p->w_mrru && p->cfg.disc_n;
    p->w_short = p->mrru_naks = 0;
}

static size_t lcp_build_cr(ppp_fsm_t *f, uint8_t *o, size_t max)
{
    ppp_t *p = (ppp_t *)f->ctx;
    size_t n = 0, i;

    (void)max;   /* at most 54 octets; the scratch area is far larger */
    if (p->w_mru) {
        o[n++] = LCP_OPT_MRU;
        o[n++] = 4;
        o[n++] = (uint8_t)(p->mru >> 8);
        o[n++] = (uint8_t)p->mru;
    }
    if (p->w_accm) {
        o[n++] = LCP_OPT_ACCM;
        o[n++] = 6;
        put32(o + n, p->accm);
        n += 4;
    }
    for (i = 0; i < N_AUTH_OPT; i++) {
        if (auth_opt[i].auth != p->w_auth)
            continue;
        o[n++] = LCP_OPT_AUTH;
        o[n++] = (uint8_t)(2 + auth_opt[i].len);
        memcpy(o + n, auth_opt[i].val, auth_opt[i].len);
        n += auth_opt[i].len;
    }
    if (p->w_magic) {
        o[n++] = LCP_OPT_MAGIC;
        o[n++] = 6;
        put32(o + n, p->magic);
        n += 4;
    }
    if (p->w_pfc) {
        o[n++] = LCP_OPT_PFC;
        o[n++] = 2;
    }
    if (p->w_acfc) {
        o[n++] = LCP_OPT_ACFC;
        o[n++] = 2;
    }
    if (p->w_mrru) {
        o[n++] = LCP_OPT_MRRU;
        o[n++] = 4;
        o[n++] = (uint8_t)(p->w_mrru >> 8);
        o[n++] = (uint8_t)p->w_mrru;
    }
    if (p->w_short) {
        o[n++] = LCP_OPT_SHORT;
        o[n++] = 2;
    }
    if (p->w_disc) {
        o[n++] = LCP_OPT_DISC;
        o[n++] = (uint8_t)(2 + p->cfg.disc_n);
        memcpy(o + n, p->cfg.disc, p->cfg.disc_n);
        n += p->cfg.disc_n;
    }
    return n;
}

static int lcp_judge(ppp_fsm_t *f, uint8_t type, const uint8_t *val, size_t vlen,
                     uint8_t *sugg, size_t *slen)
{
    ppp_t *p = (ppp_t *)f->ctx;

    if (type >= LCP_OPT_MRRU && type <= LCP_OPT_DISC && !p->cfg.multilink)
        return PPP_CONF_REJ;
    switch (type) {
    case LCP_OPT_MRRU:
    case LCP_OPT_MRU: {
        unsigned mru = vlen == 2 ? ((unsigned)val[0] << 8) | val[1] : 0;
        if (mru >= PPP_MIN_MRU) {
            /* a larger MRU than we can ever fill is fine: we just never
             * send more than PPP_MAX_MRU */
            if (mru > PPP_MAX_MRU)
                mru = PPP_MAX_MRU;
            if (type == LCP_OPT_MRU)
                p->pend_mru = (uint16_t)mru;
            else
                p->pend_mrru = (uint16_t)mru;
            return PPP_CONF_ACK;
        }
        sugg[0] = (uint8_t)(PPP_MAX_MRU >> 8);
        sugg[1] = (uint8_t)(PPP_MAX_MRU & 0xff);
        *slen = 2;
        return PPP_CONF_NAK;
    }
    case LCP_OPT_ACCM:
        if (vlen != 4)
            return PPP_CONF_REJ;
        p->pend_accm = get32(val);
        return PPP_CONF_ACK;
    case LCP_OPT_MAGIC: {
        uint32_t m = vlen == 4 ? get32(val) : 0;
        /* zero is not a magic number; our own number means we may be
         * talking to ourselves (RFC 1661 6.4): Nak with a fresh one */
        if (m != 0 && !(p->w_magic && m == p->magic)) {
            p->pend_magic = m;
            return PPP_CONF_ACK;
        }
        put32(sugg, new_magic(p, p->magic));
        *slen = 4;
        return PPP_CONF_NAK;
    }
    case LCP_OPT_PFC:
        if (vlen != 0 || p->cfg.no_pfc)
            return PPP_CONF_REJ;
        p->pend_pfc = 1;
        return PPP_CONF_ACK;
    case LCP_OPT_ACFC:
        if (vlen != 0 || p->cfg.no_acfc)
            return PPP_CONF_REJ;
        p->pend_acfc = 1;
        return PPP_CONF_ACK;
    case LCP_OPT_FCS:
        if (vlen != 1)
            return PPP_CONF_REJ;
        if (val[0] && !(val[0] & ~(FCS_NULL | FCS_16 | FCS_32))) {
            p->pend_fcs = val[0];
            return PPP_CONF_ACK;
        }
        /* of what it names, the ones that there are; the default if none */
        sugg[0] = val[0] & (FCS_NULL | FCS_16 | FCS_32);
        if (!sugg[0])
            sugg[0] = FCS_16;
        *slen = 1;
        return PPP_CONF_NAK;
    case LCP_OPT_PAD:
        if (vlen != 1)
            return PPP_CONF_REJ;
        if (val[0] != 0)
            return PPP_CONF_ACK;
        sugg[0] = 1;                /* the range is 1 to 255 */
        *slen = 1;
        return PPP_CONF_NAK;
    case LCP_OPT_COMPOUND:
        /* Only together with Self-Describing-Padding. It allows us to put
         * several packets in a frame and does not oblige us to: one packet
         * goes in each. */
        if (vlen != 0 || !p->pend_pad)
            return PPP_CONF_REJ;
        p->pend_compound = 1;
        return PPP_CONF_ACK;
    case LCP_OPT_SHORT:
        if (vlen != 0)
            return PPP_CONF_REJ;
        p->pend_short = 1;
        return PPP_CONF_ACK;
    case LCP_OPT_DISC:
        /* never Naked (RFC 1990 5.1.3); the null class is as none */
        if (vlen == 0 || vlen > PPP_DISC_MAX)
            return PPP_CONF_REJ;
        p->pend_disc_n = (uint8_t)(val[0] ? vlen : 0);
        memcpy(p->pend_disc, val, vlen);
        return PPP_CONF_ACK;
    default:
        /* includes Authentication-Protocol (we are the authenticator and
         * do not authenticate ourselves) and Quality-Protocol */
        return PPP_CONF_REJ;
    }
}

static int lcp_recv_cr(ppp_fsm_t *f, const uint8_t *opts, size_t len,
                       uint8_t *out, size_t max, size_t *outlen)
{
    ppp_t *p = (ppp_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    /* defaults for whatever the peer does not mention */
    p->pend_mru = PPP_MAX_MRU;
    p->pend_accm = 0xffffffffu;
    p->pend_magic = 0;
    p->pend_pfc = p->pend_acfc = p->pend_pad = p->pend_compound = 0;
    p->pend_fcs = 0;
    p->pend_mrru = 0;
    p->pend_short = p->pend_disc_n = 0;

    /* Loopback detection (RFC 1661 6.4): a request carrying the magic
     * number of our own last request may be that request coming back. A
     * Nak with a different number MUST be sent; this takes precedence over
     * judging the other options. Several in a row and we call it a loop. */
    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        if (type == LCP_OPT_PAD && vlen == 1)
            p->pend_pad = val[0];
        if (type != LCP_OPT_MAGIC || vlen != 4)
            continue;
        if (p->w_magic && get32(val) == p->magic) {
            if (++p->loop_count >= LOOP_LIMIT)
                request_close(p, PPP_END_LOOPBACK);
            if (max >= 6) {
                out[0] = LCP_OPT_MAGIC;
                out[1] = 6;
                put32(out + 2, new_magic(p, p->magic));
                *outlen = 6;
                return PPP_CONF_NAK;
            }
        } else {
            p->loop_count = 0;
        }
    }
    return negotiate(f, lcp_judge, opts, len, out, max, outlen);
}

/* The peer will not do the method we asked for. Pick another one we are
 * allowed to use and have not tried, or give up: authentication is not
 * optional on a dial-in server. */
static void lcp_auth_refused(ppp_t *p, unsigned suggestion)
{
    unsigned left = p->cfg.auth & ~(unsigned)p->auth_tried;
    unsigned next = 0;

    if (p->cfg.encrypt)
        left &= PPP_AUTH_MSCHAPV1 | PPP_AUTH_MSCHAPV2;
    if (p->cfg.encrypt && !left) {
        /* MPPE is keyed from MS-CHAP only. Falling back to another login
         * would have the caller send its password (in clear, for PAP) for a
         * link that is then ended for want of keys: end it now. */
        request_close(p, PPP_END_ENCRYPT_REQUIRED);
        return;
    }
    /* the peer's suggestion if we allow it, else the strongest left: never
     * PAP (a password in clear) while CHAP-MD5 is still to be tried */
    if (suggestion & left)
        next = suggestion;
    else if (left & PPP_AUTH_MSCHAPV1)
        next = PPP_AUTH_MSCHAPV1;
    else if (left & PPP_AUTH_MSCHAPV2)
        next = PPP_AUTH_MSCHAPV2;
    else if (left & PPP_AUTH_CHAP)
        next = PPP_AUTH_CHAP;
    else if (left & PPP_AUTH_PAP)
        next = PPP_AUTH_PAP;
    if (!next) {
        request_close(p, PPP_END_AUTH_REFUSED);
        return;
    }
    p->w_auth = (uint8_t)next;
    p->auth_tried |= (uint8_t)next;
}

static void lcp_recv_nak(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_t *p = (ppp_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        switch (type) {
        case LCP_OPT_MRU:
            if (p->w_mru && vlen == 2) {
                unsigned mru = ((unsigned)val[0] << 8) | val[1];
                if (mru >= PPP_MIN_MRU && mru <= PPP_MAX_MRU) {
                    p->mru = (uint16_t)mru;
                    p->w_mru = (mru != PPP_MAX_MRU);
                }
            }
            break;
        case LCP_OPT_ACCM:
            /* the peer needs more characters escaped: take the union */
            if (p->w_accm && vlen == 4)
                p->accm |= get32(val);
            break;
        case LCP_OPT_AUTH:
            if (p->w_auth) {
                unsigned sug = 0;
                size_t i;
                for (i = 0; i < N_AUTH_OPT; i++)
                    if (vlen == auth_opt[i].len && memcmp(val, auth_opt[i].val, vlen) == 0)
                        sug = auth_opt[i].auth;
                /* anything else (EAP, say) is no suggestion we can take */
                lcp_auth_refused(p, sug);
            }
            break;
        case LCP_OPT_MRRU:
            if (p->w_mrru && vlen == 2) {
                unsigned v = get16(val);
                p->w_mrru = (uint16_t)(++p->mrru_naks > 3 ? 0 : v >= PPP_MIN_MRU && v < PPP_MAX_MRU ? v : PPP_MAX_MRU);
                p->w_disc &= p->w_mrru != 0;
            }
            break;
        case LCP_OPT_SHORT:
            p->w_short = p->w_mrru != 0;
            break;
        case LCP_OPT_DISC:
            p->w_disc = 0;
            break;
        case LCP_OPT_MAGIC:
            if (p->w_magic)
                p->magic = new_magic(p, p->magic);
            break;
        default:
            /* options we did not request: the peer would like us to ask
             * for them; we do not have to */
            break;
        }
    }
}

static void lcp_recv_rej(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_t *p = (ppp_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        switch (type) {
        case LCP_OPT_MRU:   p->w_mru = 0; p->mru = PPP_MAX_MRU; break;
        case LCP_OPT_ACCM:  p->w_accm = 0; break;
        case LCP_OPT_MAGIC: p->w_magic = 0; p->magic = 0; break;
        case LCP_OPT_PFC:   p->w_pfc = 0; break;
        case LCP_OPT_ACFC:  p->w_acfc = 0; break;
        case LCP_OPT_MRRU:  p->w_mrru = 0; p->w_short = p->w_disc = 0; break;
        case LCP_OPT_SHORT: p->w_short = 0; break;
        case LCP_OPT_DISC:  p->w_disc = 0; break;
        case LCP_OPT_AUTH:
            /* the peer will not do this method: some old stacks Reject a
             * method they do not know (MS-CHAPv2) where they should Nak.
             * The next one allowed, if any is left; authentication stays
             * mandatory, so with none left the link ends. */
            if (p->w_auth)
                lcp_auth_refused(p, 0);
            break;
        default:
            break;
        }
    }
}


static void lcp_up(ppp_fsm_t *f)
{
    ppp_t *p = (ppp_t *)f->ctx;

    /* what the peer asked for governs what we send ... */
    p->tx_pad = p->pend_pad;
    p->tx_compound = p->pend_compound;
    p->peer_mru = (uint16_t)(p->pend_mru - (p->tx_pad != 0));   /* the MRU counts padding too */
    p->tx_accm = p->pend_accm;
    p->peer_magic = p->pend_magic;
    p->tx_pfc = p->pend_pfc;
    p->tx_acfc = p->pend_acfc;
    p->tx_fcs = p->pend_fcs;
    p->lcp.peer_mru = p->peer_mru;
    p->b->ipcp.peer_mru = p->peer_mru;
    p->b->ccp.peer_mru = p->peer_mru;
    p->cnt.peer_mru = p->pend_mru;
    p->cnt.our_mru = p->mru;
    p->b->cnt.mss = (uint16_t)ppp_link_mss(p);
    /* ... and what we asked for governs what we accept */
    p->rx.rx_accm = p->w_accm ? p->accm : 0xffffffffu;
    p->rx_pfc = p->w_pfc;
    p->rx_acfc = p->w_acfc;
    /* fragments are sent only where both sides have multilink */
    p->mp_rx = p->w_mrru != 0;
    p->mp_mrru = p->mp_rx ? p->pend_mrru : 0;
    p->mp_rx_short = p->w_short;
    p->mp_tx_short = p->pend_short;
    p->peer_disc_n = p->pend_disc_n;
    memcpy(p->peer_disc, p->pend_disc, sizeof p->peer_disc);

    p->echo_timer = 0;
    p->echo_pending = 0;
    p->auth_proto = p->w_auth;
    p->auth_done = p->auth_ok = 0;
    p->login_wait = 0;          /* (a login handed to check_cb belongs to the last LCP) */
    if (p->auth_proto) {
        set_phase(p, PPP_PHASE_AUTHENTICATE);
        auth_start(p);
    } else {
        network_start(p);
    }
}

static void lcp_down(ppp_fsm_t *f)
{
    ppp_t *p = (ppp_t *)f->ctx;

    if (!bundle_leave(p)) {
        network_stop(p->b);
        bundle_forget(p->b);
    }
    p->mp_mrru = p->mp_rx = 0;
    p->auth_proto = PPP_AUTH_NONE;
    p->auth_done = p->auth_ok = 0;
    p->login_wait = 0;
    ppp_wipe(p->login_val, sizeof p->login_val);
    p->mppe_have = 0;
    p->mppe_v1 = 0;
    p->login_mppe = p->login_lens = 0;
    /* the keys of this login do not outlive it */
    ppp_wipe(p->mppe_send, sizeof p->mppe_send);
    ppp_wipe(p->mppe_recv, sizeof p->mppe_recv);
    ppp_wipe(p->mppe_short_send, sizeof p->mppe_short_send);
    ppp_wipe(p->mppe_short_recv, sizeof p->mppe_short_recv);
    ppp_wipe(p->mschap2_resp, sizeof p->mschap2_resp);
    /* back to the default framing */
    p->peer_mru = PPP_MAX_MRU;
    p->tx_accm = 0xffffffffu;
    p->peer_magic = 0;
    p->tx_pfc = p->tx_acfc = p->rx_pfc = p->rx_acfc = p->tx_pad = p->tx_compound = 0;
    p->tx_fcs = 0;
    /* Until LCP is Opened again, the octets our own ACCM leaves alone are
     * taken as they come, escaped or not, and only those it maps are
     * removed (RFC 1662 4.2). A caller that keeps sending in the map it
     * Acked, its LCP included, is heard while the link renegotiates:
     * KallistiOS libppp (Dreamcast, openMenu) does, and with the default
     * map of all ones here it was never heard again (issue #113). What we
     * send stays in the default map until LCP is Opened (tx_frame). */
    p->rx.rx_accm = p->cfg.accm;
    p->lcp.peer_mru = 0;

    if (f->state == PPP_FSM_CLOSING || f->state == PPP_FSM_STOPPING)
        set_phase(p, PPP_PHASE_TERMINATE);
    else if (f->state != PPP_FSM_STARTING)
        set_phase(p, PPP_PHASE_ESTABLISH);   /* renegotiation */
}

static void lcp_finished(ppp_fsm_t *f)
{
    ppp_t *p = (ppp_t *)f->ctx;

    set_end(p, PPP_END_NEGOTIATION);
    set_phase(p, PPP_PHASE_DEAD);
}

static int lcp_ext_code(ppp_fsm_t *f, uint8_t code, uint8_t id,
                        const uint8_t *data, size_t len)
{
    ppp_t *p = (ppp_t *)f->ctx;
    uint32_t ours = p->w_magic ? p->magic : 0;

    switch (code) {
    case LCP_PROTO_REJ: {
        unsigned proto;
        /* RFC 1661 5.7: only meaningful in the Opened state */
        if (f->state != PPP_FSM_OPENED || len < 2)
            return PPP_FSM_EXT_NONE;
        proto = ((unsigned)data[0] << 8) | data[1];
        if (proto == PPP_PROTO_LCP)
            return PPP_FSM_EXT_RXJ_BAD;
        if (proto == PPP_PROTO_VJC || proto == PPP_PROTO_VJUC) {
            /* it will not take VJ after all: plain IP from now on */
            ppp_vj_tx_init(&p->b->vj, 0, 0);
            p->b->cnt.vj_tx_slots = 0;
            return PPP_FSM_EXT_NONE;
        }
        if (proto == PPP_PROTO_IPCP || proto == PPP_PROTO_IP) {
            /* without IP this link has no purpose */
            if (p->phase == PPP_PHASE_NETWORK)
                ppp_fsm_protocol_rejected(&p->b->ipcp);
            request_close(p, PPP_END_IPCP_FAILED);
        } else if (proto == PPP_PROTO_CCP) {
            /* the peer has no CCP: the link goes on uncompressed -- unless
             * we require encryption, which only CCP can bring */
            ppp_fsm_protocol_rejected(&p->b->ccp);
            if (login_must_encrypt(p))
                request_close(p, PPP_END_ENCRYPT_REQUIRED);
        } else if (proto == PPP_PROTO_COMP) {
            /* it will not take compressed datagrams after all */
            ppp_fsm_close(&p->b->ccp);
        } else if ((proto == PPP_PROTO_PAP && p->auth_proto == PPP_AUTH_PAP) ||
                   (proto == PPP_PROTO_CHAP && is_chap(p->auth_proto))) {
            if (!p->auth_ok)
                request_close(p, PPP_END_AUTH_REFUSED);
        }
        return PPP_FSM_EXT_RXJ_GOOD;
    }
    case LCP_ECHO_REQ:
        if (f->state == PPP_FSM_OPENED && len >= 4) {
            uint8_t m[4];
            size_t room = (size_t)p->peer_mru - 8;
            size_t dn = len - 4;

            /* our own number in a request: the line is looped; no reply */
            if (ours != 0 && get32(data) == ours)
                return PPP_FSM_EXT_RXR;
            put32(m, ours);
            if (dn > room)
                dn = room;
            p->cnt.echo_peer++;
            f->ops->send(f, LCP_ECHO_REP, id, m, 4, data + 4, dn);
        }
        return PPP_FSM_EXT_RXR;
    case LCP_ECHO_REP:
        if (f->state == PPP_FSM_OPENED && len >= 4) {
            /* a reply with our own magic number is our request coming
             * back, not a live peer */
            if (ours == 0 || get32(data) != ours) {
                p->echo_pending = 0;
                if (p->echo_open && id == p->echo_id) {
                    p->echo_open = 0;
                    p->cnt.echo_rx++;
                    p->cnt.echo_ms = p->echo_timer;
                }
            }
        }
        return PPP_FSM_EXT_RXR;
    case LCP_DISCARD_REQ:
    case LCP_IDENT:             /* RFC 1570 1.1 and 1.2: there is no response to these */
    case LCP_TIME_LEFT:
        return PPP_FSM_EXT_RXR;
    default:
        return PPP_FSM_EXT_RUC;
    }
}

const ppp_fsm_ops_t lcp_ops = {
    fsm_send, lcp_reset, lcp_build_cr, lcp_recv_cr,
    /* no recv_ack: the automaton already checked the Ack equals our
     * request; the requested values take effect in lcp_up() */
    NULL, lcp_recv_nak, lcp_recv_rej,
    lcp_up, lcp_down, NULL, lcp_finished, lcp_ext_code
};

void keepalive_tick(ppp_t *p, uint32_t ms)
{
    uint8_t m[4];

    if (!p->cfg.echo_interval_ms || p->lcp.state != PPP_FSM_OPENED)
        return;
    /* a peer that Code-Rejected Echo-Request cannot be probed */
    if (p->lcp.rejected_codes & (1u << LCP_ECHO_REQ))
        return;
    p->echo_timer += ms;
    if (p->echo_timer < p->cfg.echo_interval_ms)
        return;
    p->echo_timer = 0;
    if (p->echo_pending >= p->cfg.echo_max_fail) {
        request_close(p, PPP_END_KEEPALIVE);
        return;
    }
    p->echo_pending++;
    p->cnt.echo_tx++;
    p->echo_open = 1;
    p->echo_id = ppp_fsm_new_id(&p->lcp);
    put32(m, p->w_magic ? p->magic : 0);
    tx_cp(p, PPP_PROTO_LCP, LCP_ECHO_REQ, p->echo_id, m, 4, NULL, 0);
}
