/* IPCP (RFC 1332, with the DNS and WINS (NBNS) options of RFC 1877 and VJ's option). */
#include "ppp_int.h"

/* ---------------------------------------------------------------- */
/* IPCP */

static void ipcp_reset(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    b->our_ip = b->cfg.our_ip;
    b->w_addr = (b->our_ip != 0);
    b->addr_naks = 0;
    b->w_vj = (uint8_t)!b->cfg.no_vj;
}

static size_t ipcp_build_cr(ppp_fsm_t *f, uint8_t *o, size_t max)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    size_t n = 0;

    (void)max;
    if (b->w_vj) {
        /* RFC 1332 3.2: VJ, Max-Slot-Id (slots - 1), Comp-Slot-Id (the
         * slot number may be left out of a compressed packet) */
        o[n++] = IPCP_OPT_COMP; o[n++] = 6;
        o[n++] = (uint8_t)(PPP_PROTO_VJC >> 8); o[n++] = (uint8_t)PPP_PROTO_VJC;
        o[n++] = PPP_VJ_SLOTS - 1; o[n++] = 1;
    }
    if (b->w_addr) {
        o[n++] = IPCP_OPT_ADDR;
        o[n++] = 6;
        put32(o + n, b->our_ip);
        n += 4;
    }
    return n;
}

static int ipcp_judge(ppp_fsm_t *f, uint8_t type, const uint8_t *val, size_t vlen,
                      uint8_t *sugg, size_t *slen)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    uint32_t v = vlen == 4 ? get32(val) : 0;
    uint32_t server;

    switch (type) {
    case IPCP_OPT_ADDR:
        if (b->cfg.peer_ip == 0) {
            /* no address to hand out: take what the peer brings */
            if (v == 0)
                return PPP_CONF_REJ;
            b->pend_peer_ip = v;
            return PPP_CONF_ACK;
        }
        if (v == b->cfg.peer_ip) {
            b->pend_peer_ip = v;
            return PPP_CONF_ACK;
        }
        put32(sugg, b->cfg.peer_ip);
        *slen = 4;
        return PPP_CONF_NAK;
    case IPCP_OPT_DNS1:
    case IPCP_OPT_DNS2:
    case IPCP_OPT_WINS1:
    case IPCP_OPT_WINS2:
        server = type == IPCP_OPT_DNS1 ? b->cfg.dns1 : type == IPCP_OPT_DNS2 ? b->cfg.dns2
               : type == IPCP_OPT_WINS1 ? b->cfg.wins1 : b->cfg.wins2;
        if (server == 0)
            return PPP_CONF_REJ;
        if (v == server)
            return PPP_CONF_ACK;
        put32(sugg, server);
        *slen = 4;
        return PPP_CONF_NAK;
    case IPCP_OPT_COMP:
        /* Van Jacobson (0x002d) in RFC 1332's form (Max-Slot-Id,
         * Comp-Slot-Id) or RFC 1172's older one without them (16 slots,
         * the slot number may be left out): how we compress towards the
         * peer. Any number of slots is fine: we use no more than 16 of
         * them. Another protocol (RFC 2507's IPHC, say) is not done here. */
        if (b->cfg.no_vj || vlen < 2 || get16(val) != PPP_PROTO_VJC || (vlen != 2 && vlen != 4))
            return PPP_CONF_REJ;
        b->pend_vj_slots = (uint8_t)(vlen == 4 ? (val[2] >= PPP_VJ_SLOTS ? PPP_VJ_SLOTS : val[2] + 1) : PPP_VJ_SLOTS);
        b->pend_vj_cid = (uint8_t)(vlen == 4 ? val[3] != 0 : 1);
        return PPP_CONF_ACK;
    case IPCP_OPT_ADDRS:
        /* The older form, the peer's address and then ours, a 0 asking for
         * one (RFC 1172 5.1). IP-Address is preferred to it (RFC 1332 3.1). */
        if (vlen != 8 || b->pend_addr || !b->cfg.peer_ip || !b->our_ip)
            return PPP_CONF_REJ;
        if (get32(val) == b->cfg.peer_ip && get32(val + 4) == b->our_ip) {
            b->pend_peer_ip = b->cfg.peer_ip;
            return PPP_CONF_ACK;
        }
        put32(sugg, b->cfg.peer_ip);
        put32(sugg + 4, b->our_ip);
        *slen = 8;
        return PPP_CONF_NAK;
    default:
        return PPP_CONF_REJ;
    }
}

static int ipcp_recv_cr(ppp_fsm_t *f, const uint8_t *opts, size_t len,
                        uint8_t *out, size_t max, size_t *outlen)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;
    int r;

    b->pend_peer_ip = 0;
    b->pend_addr = 0;
    b->pend_vj_slots = 0;
    b->pend_vj_cid = 0;
    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen))
        if (type == IPCP_OPT_ADDR)
            b->pend_addr = 1;
    r = negotiate(f, ipcp_judge, opts, len, out, max, outlen);
    if (r == PPP_CONF_ACK && !b->pend_addr && !b->pend_peer_ip && b->cfg.peer_ip != 0) {
        /* RFC 1332 3.3: the peer did not ask for an address; a Nak may
         * add the option to tell it which one to use */
        if (f->failures < f->max_failure && max >= 6) {
            out[0] = IPCP_OPT_ADDR;
            out[1] = 6;
            put32(out + 2, b->cfg.peer_ip);
            *outlen = 6;
            return PPP_CONF_NAK;
        }
        b->pend_peer_ip = b->cfg.peer_ip;   /* it will not; assume ours */
    }
    return r;
}

static void ipcp_recv_nak(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        if (type == IPCP_OPT_COMP) {
            /* a Nak toward another compression protocol: not one we do */
            if (vlen < 2 || get16(val) != PPP_PROTO_VJC)
                b->w_vj = 0;
            continue;
        }
        if (type != IPCP_OPT_ADDR || vlen != 4)
            continue;
        if (b->cfg.our_ip == 0) {
            /* we were not given an address: let the peer name ours */
            b->our_ip = get32(val);
            b->w_addr = (b->our_ip != 0);
        } else if (++b->addr_naks >= f->max_failure) {
            /* our address is configured and not up for discussion */
            bundle_close(b, PPP_END_IPCP_FAILED);
        }
    }
}

static void ipcp_recv_rej(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen)) {
        if (type == IPCP_OPT_ADDR)
            b->w_addr = 0;
        if (type == IPCP_OPT_COMP)
            b->w_vj = 0;
    }
}

static void ipcp_up(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    b->peer_ip = b->pend_peer_ip;
    if (!b->link->cnt.ip_up_ms)
        b->link->cnt.ip_up_ms = b->link->uptime_ms ? b->link->uptime_ms : 1;
    /* header compression as each request was Acked: towards the peer as it
     * asked, from it as we did; every slot empty */
    ppp_vj_tx_init(&b->vj, b->pend_vj_slots, b->pend_vj_cid);
    ppp_vj_rx_init(&b->vj, b->w_vj ? PPP_VJ_SLOTS : 0);
    b->cnt.vj_tx_slots = b->pend_vj_slots;
    b->cnt.vj_rx_slots = (uint8_t)(b->w_vj ? PPP_VJ_SLOTS : 0);
}

static void ipcp_finished(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    /* IPCP gave up or was closed by the peer. IP is the only network
     * protocol here, so the link has nothing left to carry. */
    if (!b->ipcp_closing && b->link->phase == PPP_PHASE_NETWORK)
        bundle_close(b, PPP_END_IPCP_FAILED);
}

const ppp_fsm_ops_t ipcp_ops = {
    ncp_send, ipcp_reset, ipcp_build_cr, ipcp_recv_cr,
    NULL, ipcp_recv_nak, ipcp_recv_rej,
    ipcp_up, NULL, NULL, ipcp_finished, NULL
};
