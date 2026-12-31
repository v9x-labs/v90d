/* Callback: the LCP option (RFC 1570 2.3) and the Callback Control
 * Protocol (draft-gidwani-ppp-callback-cp-00, MS-CBCP), the answerer's side.
 * Between the login and the network phase; see ppp.h, ppp_callback_t. */
#include <string.h>
#include "ppp_int.h"

/* CBCP codes and callback types */
enum { CB_REQUEST = 1, CB_RESPONSE = 2, CB_ACK = 3 };
enum { CB_NONE = 1, CB_CALLER = 2, CB_FIXED = 3 };
#define CB_PSTN 1               /* address type */
#define CB_LEAVE_MS 5000        /* for the caller to end the link after our Ack */

int cb_judge(ppp_t *p, const uint8_t *val, size_t vlen, uint8_t *sugg, size_t *slen)
{
    if (!p->cfg.callback || !p->w_auth) return PPP_CONF_REJ;
    if ((vlen == 1 && (val[0] == PPP_CB_BY_LOGIN || val[0] == PPP_CB_CBCP)) || (vlen >= 1 && val[0] == PPP_CB_E164)) {
        p->pend_cb = (uint8_t)(val[0] + 1);
        ppp_callback_text(p->cb_asked, val + 1, vlen - 1);
        return PPP_CONF_ACK;
    }
    sugg[0] = PPP_CB_BY_LOGIN;
    *slen = 1;
    return PPP_CONF_NAK;
}

/* the number the client gave, "" none; 0: the owner does not take it */
static int agreed(ppp_t *p, const char *number, unsigned delay)
{
    if (number[0] && p->cfg.callback_to && !p->cfg.callback_to(p->cfg.ctx, number)) return 0;
    p->cb.agreed = 1;
    p->cb.delay_s = (uint8_t)delay;
    memcpy(p->cb.number, number, strlen(number) + 1);
    return 1;
}

static void request(ppp_t *p)
{
    uint8_t o[16]; size_t n = 0;
    if (p->cb.allow & PPP_CB_NO) { o[n++] = CB_NONE; o[n++] = 2; }
    if (p->cb.allow & PPP_CB_ANY) { o[n++] = CB_CALLER; o[n++] = 5; o[n++] = 0; o[n++] = CB_PSTN; o[n++] = 0; }
    if (p->cb.allow & PPP_CB_SET) { o[n++] = CB_FIXED; o[n++] = 3; o[n++] = 0; }
    p->cb_id++;
    p->cb_timer = p->cfg.restart_ms;
    tx_cp(p, PPP_PROTO_CBCP, CB_REQUEST, p->cb_id, o, n, NULL, 0);
}

void login_accepted(ppp_t *p)
{
    unsigned how = p->pend_cb;
    memset(&p->cb, 0, sizeof p->cb);
    p->cb_state = CB_OFF;
    if (p->cfg.callback_cb && p->cfg.callback_cb(p->cfg.ctx, p->peer_name, &p->cb) < 0) {
        request_close(p, PPP_END_CALLBACK_REFUSED);
        return;
    }
    if (how == PPP_CB_CBCP + 1) {
        if (!p->cb.allow) p->cb.allow = PPP_CB_NO;
        p->cb_state = CB_ASKED; p->cb_tries = 0;
        request(p);
        return;
    }
    if ((p->cb.allow & (PPP_CB_ANY | PPP_CB_SET)) && (how || !(p->cb.allow & PPP_CB_NO)))
        (void)agreed(p, how == PPP_CB_E164 + 1 ? p->cb_asked : "", 0);
    if (p->cb.agreed) request_close(p, PPP_END_CALLBACK);
    else if (p->cb.allow && !(p->cb.allow & PPP_CB_NO)) request_close(p, PPP_END_CALLBACK_REFUSED);
    else network_start(p);
}

void cbcp_input(ppp_t *p, const uint8_t *q, size_t n)
{
    char number[PPP_CB_NUMBER_MAX + 1];
    size_t len, ol; const uint8_t *o; int ok = 0, none = 0;
    if (n < 4 || q[0] != CB_RESPONSE) { p->cnt.rx_discards++; return; }
    len = ((size_t)q[2] << 8) | q[3];
    if (len < 6 || len > n) { p->cnt.rx_discards++; return; }
    o = q + 4; ol = o[1];
    if (ol < 2 || ol > len - 4) { p->cnt.rx_discards++; return; }
    if (p->cb_state == CB_ACKED) {      /* our Ack was lost */
        if (q[1] == p->cb_id) tx_cp(p, PPP_PROTO_CBCP, CB_ACK, q[1], o, ol, NULL, 0);
        return;
    }
    if (p->cb_state != CB_ASKED || q[1] != p->cb_id) { p->cnt.rx_discards++; return; }
    switch (o[0]) {
    case CB_NONE: ok = none = (p->cb.allow & PPP_CB_NO) != 0; break;
    case CB_CALLER: case CB_FIXED:
        if (!(p->cb.allow & (PPP_CB_ANY | PPP_CB_SET)) || ol < 3) break;
        ppp_callback_text(number, o + 4, o[0] == CB_CALLER && ol > 4 ? ol - 4 : 0);
        ok = agreed(p, number, o[2]);
        break;
    default: break;
    }
    if (!ok) {                          /* not one of ours: ask again, a few times */
        if (++p->cb_tries >= p->cfg.max_failure) request_close(p, PPP_END_CALLBACK_REFUSED);
        else request(p);
        return;
    }
    tx_cp(p, PPP_PROTO_CBCP, CB_ACK, q[1], o, ol, NULL, 0);
    p->cb_state = CB_ACKED;
    p->cb_timer = CB_LEAVE_MS;
    if (none) network_start(p);
}

void cbcp_tick(ppp_t *p, uint32_t ms)
{
    if (p->cb_state == CB_OFF || p->phase != PPP_PHASE_AUTHENTICATE) return;
    if (ms < p->cb_timer) { p->cb_timer -= ms; return; }
    if (p->cb_state == CB_ACKED) request_close(p, PPP_END_CALLBACK);
    else if (++p->cb_tries >= p->cfg.max_configure) request_close(p, PPP_END_CALLBACK_REFUSED);
    else request(p);
}

int ppp_callback(const ppp_t *p, char number[PPP_CB_NUMBER_MAX + 1], unsigned *delay_s)
{
    if (!p->cb.agreed) return 0;
    memcpy(number, p->cb.number, sizeof p->cb.number);
    *delay_s = p->cb.delay_s;
    return 1;
}
