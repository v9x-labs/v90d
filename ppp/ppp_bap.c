/* BACP and BAP (RFC 2125): the client of a multilink bundle asks, before it
 * adds or drops a link. This side answers, and asks for nothing itself. See
 * ppp.h, ppp_bap_request_t. */
#include <string.h>
#include "ppp_int.h"

#define BACP_FAVORED    1
/* BAP options (section 6) */
enum { O_LINK_TYPE = 1, O_PHONE_DELTA, O_NO_NUMBER, O_REASON, O_LINK_DISC, O_CALL_STATUS };
/* sub-options of O_PHONE_DELTA */
enum { S_UNIQUE = 1, S_NUMBER };
#define TYPE_ANALOG     0x04u   /* of the link types: a modem */
#define BAP_REPEAT_MS   90000u  /* a request with the same identifier is the same one: ten
                                   transmissions 7 s apart are the most that is known */
#define BAP_SAMPLE_MS   10000u  /* what is sent is counted over this time */

/* whether the bundle may use BAP: option 23 was agreed on its first link, and
 * the user may have more than one */
static int bap_allowed(const ppp_bundle_t *b)
{
    unsigned max = 0;

    if (!b->bap.on || !b->cfg.other_link)
        return 0;
    (void)b->cfg.other_link(b->cfg.ctx, &max);
    return max > 1;
}

/* ---- BACP ---- */

static void bacp_reset(ppp_fsm_t *f)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    unsigned i;
    int mixed = 0;

    for (i = 1; i < b->n_links; i++)
        mixed |= !b->links[i]->cfg.caller != !b->links[0]->cfg.caller;
    /* RFC 2125 4.1: 1 for who has called, all ones for who has answered, and a
     * random number when each has called on one link */
    b->bap.favored = mixed ? new_magic(b->link, 0) : b->link->cfg.caller ? 1 : 0xffffffffu;
}

static size_t bacp_build_cr(ppp_fsm_t *f, uint8_t *o, size_t max)
{
    const ppp_bundle_t *b = (const ppp_bundle_t *)f->ctx;

    (void)max;
    if (!b->bap.favored)
        return 0;
    o[0] = BACP_FAVORED;
    o[1] = 6;
    put32(o + 2, b->bap.favored);
    return 6;
}

static int bacp_judge(ppp_fsm_t *f, uint8_t type, const uint8_t *val, size_t vlen,
                      uint8_t *sugg, size_t *slen)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;

    if (type != BACP_FAVORED)
        return PPP_CONF_REJ;
    if (vlen == 4 && get32(val) && get32(val) != b->bap.favored)
        return PPP_CONF_ACK;
    put32(sugg, new_magic(b->link, b->bap.favored));
    *slen = 4;
    return PPP_CONF_NAK;
}

static int bacp_recv_cr(ppp_fsm_t *f, const uint8_t *opts, size_t len,
                        uint8_t *out, size_t max, size_t *outlen)
{
    return negotiate(f, bacp_judge, opts, len, out, max, outlen);
}

static void bacp_recv_nak(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    ppp_bundle_t *b = (ppp_bundle_t *)f->ctx;
    size_t pos = 0, vlen;
    uint8_t type;
    const uint8_t *val;

    while (ppp_fsm_next_option(opts, len, &pos, &type, &val, &vlen))
        if (type == BACP_FAVORED && b->bap.favored)
            b->bap.favored = vlen == 4 && get32(val) ? get32(val) : new_magic(b->link, b->bap.favored);
}

static void bacp_recv_rej(ppp_fsm_t *f, const uint8_t *opts, size_t len)
{
    (void)opts;
    if (len)
        ((ppp_bundle_t *)f->ctx)->bap.favored = 0;
}

/* what belongs to requests made while BACP was open */
static void bacp_down(ppp_fsm_t *f)
{
    ppp_bap_t *s = &((ppp_bundle_t *)f->ctx)->bap;

    s->answer_n = 0;
    s->call_open = 0;
    s->tries = 0;
}

const ppp_fsm_ops_t bacp_ops = {
    ncp_send, bacp_reset, bacp_build_cr, bacp_recv_cr,
    NULL, bacp_recv_nak, bacp_recv_rej,
    NULL, bacp_down, NULL, NULL, NULL
};

/* ---- BAP ---- */

int ppp_bap_number(const ppp_bap_request_t *q, size_t *pos, char number[PPP_BAP_NUMBER_MAX + 1], unsigned *unique)
{
    const uint8_t *val, *sub;
    size_t vlen, at, n;
    uint8_t type;

    while (ppp_fsm_next_option(q->opts, q->len, pos, &type, &val, &vlen)) {
        if (type != O_PHONE_DELTA || !ppp_fsm_options_ok(val, vlen))
            continue;
        number[0] = 0;
        *unique = 0;
        for (at = 0; ppp_fsm_next_option(val, vlen, &at, &type, &sub, &n); ) {
            if (type == S_UNIQUE && n == 1) {
                *unique = sub[0];
            } else if (type == S_NUMBER) {
                size_t k = n < PPP_BAP_NUMBER_MAX ? n : PPP_BAP_NUMBER_MAX;
                /* the digits that count are the last ones */
                memcpy(number, sub + n - k, k);
                number[k] = 0;
            }
        }
        return 1;
    }
    return 0;
}

/* one BAP packet, in front of the data that waits (RFC 2125 5.3) */
static void bap_send(ppp_bundle_t *b, uint8_t type, uint8_t id, const uint8_t *d, size_t n)
{
    tx_cp_next(b->link, PPP_PROTO_BAP, type, id, d, n);
}

/* whether what went out lately fits on the bundle without link gone, with a
 * quarter to spare */
static int fits_without(const ppp_bundle_t *b, const ppp_t *gone)
{
    uint64_t rate = 0;
    unsigned i;

    for (i = 0; i < b->n_links; i++) {
        if (b->links[i] == gone)
            continue;
        if (!b->links[i]->line_rate)
            return 1;               /* not known: nothing speaks against it */
        rate += b->links[i]->line_rate;
    }
    return (uint64_t)b->bap.sent * 8u * 1000u / BAP_SAMPLE_MS <= rate * 3u / 4u;
}

static int judge_drop(const ppp_bundle_t *b, const ppp_bap_request_t *q)
{
    unsigned i;

    if (b->n_links < 2)
        return PPP_BAP_FULL_NAK;
    for (i = 0; i < b->n_links; i++)
        if (q->has_disc && b->links[i]->w_link_disc && b->links[i]->cfg.link_disc == q->disc)
            return fits_without(b, b->links[i]) ? PPP_BAP_ACK : PPP_BAP_NAK;
    return PPP_BAP_NAK;
}

/* the data of an answer: its code, and with an Ack the number to call */
static size_t put_answer(uint8_t *d, const ppp_bap_answer_t *a, int number)
{
    size_t k = strlen(a->number);

    d[0] = a->code;
    if (a->code != PPP_BAP_ACK || !number || !k)
        return 1;
    d[1] = O_PHONE_DELTA; d[2] = (uint8_t)(7 + k);
    d[3] = S_UNIQUE;      d[4] = 3; d[5] = a->unique;
    d[6] = S_NUMBER;      d[7] = (uint8_t)(2 + k);
    memcpy(d + 8, a->number, k);
    return 8 + k;
}

static void bap_request(ppp_bundle_t *b, uint8_t type, uint8_t id, const uint8_t *opts, size_t len)
{
    ppp_bap_t *s = &b->bap;
    ppp_bap_request_t q;
    ppp_bap_answer_t a;
    size_t pos = 0, vlen;
    uint8_t t, kinds = 0;
    const uint8_t *val;

    if (s->answer_n && s->type == type && s->id == id && s->age_ms < BAP_REPEAT_MS) {
        bap_send(b, (uint8_t)(type + 1), id, s->answer, s->answer_n);
        return;
    }
    memset(&q, 0, sizeof q);
    memset(&a, 0, sizeof a);
    q.type = type; q.opts = opts; q.len = len;
    while (ppp_fsm_next_option(opts, len, &pos, &t, &val, &vlen)) {
        if (t == O_LINK_TYPE && vlen > 2)
            kinds = val[2];
        else if (t == O_NO_NUMBER)
            q.no_number = 1;
        else if (t == O_LINK_DISC && vlen == 2) {
            q.has_disc = 1;
            q.disc = get16(val);
        } else if (t == O_CALL_STATUS && vlen == 2) {
            q.status = val[0];
            q.action = val[1];
        }
    }
    a.code = PPP_BAP_NAK;
    q.settled = 1;
    if (type == PPP_BAP_LINK_DROP)
        a.code = (uint8_t)judge_drop(b, &q);
    else if (type == PPP_BAP_CALL_STATUS)
        a.code = PPP_BAP_ACK;
    else if (b->n_links >= PPP_MP_LINKS)
        a.code = PPP_BAP_FULL_NAK;
    else if (!b->cfg.bap_cb)
        a.code = PPP_BAP_REJ;
    else if (!kinds || (kinds & TYPE_ANALOG))
        q.settled = 0;              /* else it wants a line of another kind */
    if (b->cfg.bap_cb)
        b->cfg.bap_cb(b->cfg.ctx, &q, &a);
    s->type = type;
    s->id = id;
    s->age_ms = 0;
    s->answer_n = (uint8_t)put_answer(s->answer, &a, type == PPP_BAP_CALL && !q.no_number);
    if (type == PPP_BAP_CALLBACK && a.code == PPP_BAP_ACK) {
        s->call_open = 1;
        s->call_id = id;
        s->tries = 0;
    }
    bap_send(b, (uint8_t)(type + 1), id, s->answer, s->answer_n);
}

void bap_input(ppp_t *p, uint16_t proto, const uint8_t *info, size_t n)
{
    ppp_bundle_t *b = p->b;
    size_t len;

    if (b->bacp.state == PPP_FSM_INITIAL) {
        if (!bap_allowed(b)) {
            protocol_reject(p, proto, info, n);
            return;
        }
        if (proto == PPP_PROTO_BACP) {
            ppp_fsm_open(&b->bacp);
            ppp_fsm_up(&b->bacp);
        }
    }
    if (proto == PPP_PROTO_BACP) {
        ppp_fsm_input(&b->bacp, info, n);
        return;
    }
    len = n >= 4 ? get16(info + 2) : 0;
    if (b->bacp.state == PPP_FSM_OPENED && len >= 4 && len <= n) {
        if (info[0] == PPP_BAP_CALL_STATUS + 1) {
            if (b->bap.tries && info[1] == b->bap.status_id)
                b->bap.tries = 0;
            return;
        }
        if ((info[0] & 1) && info[0] <= PPP_BAP_CALL_STATUS && ppp_fsm_options_ok(info + 4, len - 4)) {
            bap_request(b, info[0], info[1], info + 4, len - 4);
            return;
        }
    }
    p->cnt.rx_discards++;
}

static void send_status(ppp_bundle_t *b)
{
    const uint8_t o[4] = { O_CALL_STATUS, 4, b->bap.status, 0 };

    b->bap.tries--;
    b->bap.timer = b->bacp.restart_ms;
    bap_send(b, PPP_BAP_CALL_STATUS, b->bap.status_id, o, sizeof o);
}

void ppp_bap_called(ppp_t *p, unsigned status)
{
    ppp_bundle_t *b = p->b;

    if (!b || b->bacp.state != PPP_FSM_OPENED || !b->bap.call_open)
        return;
    b->bap.call_open = 0;
    b->bap.status_id = b->bap.call_id;
    b->bap.status = (uint8_t)status;
    b->bap.tries = (uint8_t)(b->bacp.max_configure + 1u);
    send_status(b);
}

void bap_tick(ppp_bundle_t *b, uint32_t ms)
{
    ppp_bap_t *s = &b->bap;
    uint32_t now = 0;
    unsigned i;

    if (b->bacp.state == PPP_FSM_INITIAL)
        return;
    ppp_fsm_tick(&b->bacp, ms);
    if (s->answer_n && s->age_ms < BAP_REPEAT_MS)
        s->age_ms += ms;
    if (s->tries) {
        if (ms < s->timer)
            s->timer -= ms;
        else if (s->tries == 1)
            s->tries = 0;
        else
            send_status(b);
    }
    s->sample_ms += ms;
    if (s->sample_ms < BAP_SAMPLE_MS)
        return;
    for (i = 0; i < b->n_links; i++)
        now += b->links[i]->tx_octets;
    s->sent = s->links == b->n_links ? (uint32_t)((uint64_t)(now - s->mark) * BAP_SAMPLE_MS / s->sample_ms) : 0;
    s->mark = now;
    s->links = b->n_links;
    s->sample_ms = 0;
}

int ppp_bacp_open(const ppp_t *p) { return p->b && p->b->bacp.state == PPP_FSM_OPENED; }
