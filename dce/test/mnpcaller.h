/* Test side only: an MNP caller (libv90modem's sim/mnppeer) in the place of
 * the V.42 originator of a caller_t, with class 5 compression when its LR
 * offers it and the answer takes it. Call mnpcaller_start after caller_init
 * and mnpcaller_tick every millisecond. */
#ifndef V90D_DCE_TEST_MNPCALLER_H
#define V90D_DCE_TEST_MNPCALLER_H
#include <string.h>
#include "caller.h"
#include "mnppeer.h"
#include "mnp5.h"

#define MNPC_MAX 8192
typedef struct {
    caller_t *c;
    mnppeer_t p;
    int on;                      /* the modem is connected and the LR on its way */
    mnp5_t enc, dec;
    const uint8_t *say; size_t say_n, say_at;   /* to the box */
    int dirty;                   /* octets encoded since the last flush */
    uint8_t w[600]; size_t wn;   /* on their way into mnppeer */
    uint8_t r[600]; size_t rn;   /* from mnppeer, not decoded yet */
    uint8_t got[MNPC_MAX]; size_t got_n;
    unsigned long wire_tx, wire_rx;             /* LT octets each way */
    int bad;                     /* the decoder refused the stream */
} mnpcaller_t;

static int mnpc_get(void *u) { mnpcaller_t *m = u; return m->on ? mnppeer_tx_bit(&m->p) : 1; }
static void mnpc_put(void *u, int b) { mnpcaller_t *m = u; if (m->on) mnppeer_rx_bit(&m->p, b); }

/* framing 2 or 3; class5: parameter 9 of the LR */
static void mnpcaller_start(mnpcaller_t *m, caller_t *c, int framing, int class5)
{
    mnp_peer_cfg pc;
    memset(m, 0, sizeof *m); memset(&pc, 0, sizeof pc);
    pc.originator = 1; pc.framing = framing; pc.param9 = class5; pc.seed = 7;
    mnppeer_init(&m->p, &pc);
    mnp5_init(&m->enc); mnp5_init(&m->dec);
    m->c = c;
    callpeer_set_pump(&c->modem, mnpc_get, mnpc_put, m);
}
static void mnpcaller_say(mnpcaller_t *m, const uint8_t *b, size_t n) { m->say = b; m->say_n = n; m->say_at = 0; }
static int mnpcaller_class5(const mnpcaller_t *m) { return m->p.cfg.param9 && m->p.reply9; }

static void mnpcaller_tick(mnpcaller_t *m)
{
    size_t k;
    if (!m->on) { if (!m->c->modem.connected) return; m->on = 1; }
    mnppeer_tick(&m->p, 1);
    if (mnppeer_state(&m->p) != MNPP_CONNECTED) return;
    if (!mnpcaller_class5(m)) {
        k = mnppeer_write(&m->p, m->say + m->say_at, m->say_n - m->say_at); m->say_at += k; m->wire_tx += k;
        k = mnppeer_read(&m->p, m->got + m->got_n, sizeof m->got - m->got_n); m->got_n += k; m->wire_rx += k;
        return;
    }
    if (m->say_at < m->say_n) {
        k = mnp5_encode(&m->enc, m->say + m->say_at, m->say_n - m->say_at, m->w, sizeof m->w - 8, &m->wn);
        m->say_at += k; m->dirty |= k > 0;
    }
    if (m->say_at == m->say_n && m->dirty && mnp5_flush(&m->enc, m->w, sizeof m->w, &m->wn)) m->dirty = 0;
    k = mnppeer_write(&m->p, m->w, m->wn); m->wire_tx += k;
    memmove(m->w, m->w + k, m->wn - k); m->wn -= k;
    k = mnppeer_read(&m->p, m->r + m->rn, sizeof m->r - m->rn); m->rn += k; m->wire_rx += k;
    if (m->rn || mnp5_pending(&m->dec)) {
        size_t used = 0;
        if (mnp5_decode(&m->dec, m->r, m->rn, &used, m->got + m->got_n, sizeof m->got - m->got_n, &k) < 0) m->bad = 1;
        m->got_n += k;
        memmove(m->r, m->r + used, m->rn - used); m->rn -= used;
    }
}
#endif
