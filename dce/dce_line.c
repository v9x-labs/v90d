/* The line half of a call: modem, V.42, the call's states and its logs. See dce_line.h. */
#include <stddef.h>
#include <string.h>
#include "dce_line.h"
#include "dce.h"         /* dce_status_t */

#define SAMPLES_PER_MS   8
#define FLUSH_MS         5000
#define RELEASE_MS       3000
/* Line bits still sent once V.42 has nothing more to say, so that the last
 * frame makes it through the modem's transmitter and the far receiver
 * before the carrier stops: LINGER_BITS of them, or 50 ms worth at the
 * transmit rate where that is more (the delay through a modem is a matter
 * of time, not of bits: at V.90 speed 128 bits are 2.5 ms, which is just
 * about the transmit framing and no margin). And a time limit for that step. */
#define LINGER_BITS      128
#define LINGER_PER_S     20         /* 1/20 s */
#define LINGER_MS        6000
/* A backstop only: after v90m_cleardown() returns V90M_OK the modem ends the
 * call itself (V90M_END_CLEARDOWN_OURS, after_sample), V.90 in about 130 ms,
 * HST in about 230, V.FC in about 700 (its carrier held for the far modem's
 * decoder), V.92 answering up to 3.5 s for a caller that does not
 * acknowledge; this only stops a modem that never ends. */
#define CLEARDOWN_MS     4000
#define ODP_BYPASS_MS    5000    /* T400 when the caller bypasses ODP / ADP (V.92 9.3.1) */

static int linger_bits(const dce_line_t *d)
{
    int n = d->now.bitrate / LINGER_PER_S;
    return n > LINGER_BITS ? n : LINGER_BITS;
}

/* ------------------------------------------------- modem bit callbacks
 * getbit runs at the transmit rate, putbit at the receive rate; on a V.90
 * call these are far apart (see dce_status_t). */
#ifdef P34D_TRACE
void dce_trace_rx(int bit);
void dce_trace_tx(int bit);
#endif

static int line_getbit(void *user)
{
    dce_line_t *d = user;
    int bit;
    if (!d->now.v42_on) return 1;
    d->line_bits_tx++;
#ifndef P34D_TRACE
    if (d->linger_bits <= 0) return v90m_ec_tx_bit(d->v42);     /* all but a call's last bits */
#endif
    bit = v90m_ec_tx_bit(d->v42);
#ifdef P34D_TRACE
    dce_trace_tx(bit);
#endif
    if (d->linger_bits > 0) {
        /* the countdown only runs once the last frame (the UA or DM that
         * answers a release) has left the HDLC transmitter */
        if (v90m_ec_tx_busy(d->v42)) d->linger_bits = linger_bits(d);
        else d->linger_bits--;
    }
    return bit;
}

static void line_putbit(void *user, int bit)
{
    dce_line_t *d = user;
    if (!d->now.v42_on) return;
    d->line_bits_rx++;
#ifdef P34D_TRACE
    dce_trace_rx(bit);
#endif
    v90m_ec_rx_bit(d->v42, bit);
}

#if defined(V90M_HAS_BIT_GROUPS) && !defined(P34D_TRACE)
#define LINE_GROUPS 1
/* the same for up to 32 bits at once, the first one on the line in bit 0
 * (v90m_set_bit_groups) */
static uint32_t line_getbits(void *user, int n)
{
    dce_line_t *d = user;
    uint32_t w = 0;
    int i;
    if (d->now.v42_on && d->linger_bits <= 0) {
        d->line_bits_tx += (unsigned)n;
        return v90m_ec_tx_bits(d->v42, n);
    }
    for (i = 0; i < n; i++) w |= (uint32_t)(line_getbit(d) & 1) << i;
    return w;
}

static void line_putbits(void *user, uint32_t bits, int n)
{
    dce_line_t *d = user;
    if (!d->now.v42_on) return;
    d->line_bits_rx += (unsigned)n;
    v90m_ec_rx_bits(d->v42, bits, n);
}
#endif

/* the modem's events, inside v90m_process_*: noted, read after the sample */
static void modem_event(void *user, v90m_event ev)
{
    dce_line_t *d = user;
    d->modem_ev = 1;
    if (ev == V90M_EV_NEGOTIATION) d->neg_changed = 1;
    else if (ev == V90M_EV_DECISION) d->dec_pending = 1;
}

/* ------------------------------------------------- octets, to and from the owner */
/* What the far end's error control brought, to its owner: at most max
 * blocks of 256 octets, and no more than the owner has room for. A break
 * the caller sent (V.42 7.4, MNP's LN: a terminal program's Break) comes in
 * its place among the octets, and nothing behind it can be read until it is
 * taken: it is, and dropped. Neither PPP nor the octet calls have a use for
 * it. Returns 1 when the owner's room ended it with octets left to read. */
static int take_up(dce_line_t *d, int max)
{
    uint8_t buf[256];
    size_t n;
    int opt, len10ms;
    while (max-- > 0) {
        n = d->owner->room(d->ctx);
        if (n == 0) return v90m_ec_read_avail(d->v42) > 0;
        n = v90m_ec_read(d->v42, buf, n < sizeof buf ? n : sizeof buf);
        if (n == 0) {
            if (!v90m_ec_get_break(d->v42, &opt, &len10ms)) return 0;
            continue;
        }
        d->octets_up += n;
        d->owner->octets(d->ctx, buf, n);
    }
    return 0;
}

/* at most 1 KiB a millisecond (a line with V.42bis brings some 30): a
 * backlog, after a retransmission or an expanding burst, is spread over
 * the next milliseconds instead of all going through PPP in one */
static void pump_up(dce_line_t *d) { (void)take_up(d, 4); }

/* The end of a call: all that is left to read, at once (libv90modem 0.9.8
 * keeps what the far end was told had arrived readable after the link's
 * end; pump_up's 1 KiB a millisecond would leave a backlog behind, and
 * decompression can put more behind what is read) */
static int drain_up(dce_line_t *d)
{
    return d->now.v42_on ? take_up(d, 1024) : 0;
}

/* The link is gone: said behind the last octet, or later (close_step,
 * dce_line_finish) if the owner has no room for that one now. */
static void link_down(dce_line_t *d)
{
    d->down_due = drain_up(d);
    if (!d->down_due) d->owner->link(d->ctx, DCE_LINK_DOWN);
}

/* PPP octets kept queued inside V.42 ahead of the line. Small, so that PPP
 * control packets are not stuck behind seconds of data, but more than one
 * I frame so the line never runs dry. */
#define V42_TX_TARGET    512

static void pump_down(dce_line_t *d)
{
    uint8_t buf[256];
    size_t room, queued, n;

    while (d->owner->pending(d->ctx)) {
        /* what waits in V.42 (its status' tx_queued) is what its buffer
         * lacks of the room it had empty; no room at all once released */
        n = v90m_ec_write_space(d->v42);
        queued = d->v42_room - n;
        if (queued >= V42_TX_TARGET) break;
        room = V42_TX_TARGET - queued;
        if (room > n) room = n;
        if (room > sizeof buf) room = sizeof buf;
        if (room == 0) break;
        n = d->owner->fill(d->ctx, buf, room);
        if (n == 0) break;
        v90m_ec_write(d->v42, buf, n);       /* takes all of it: room was checked */
        d->octets_down += n;
    }
    d->now.queued = (unsigned)(d->v42_room - v90m_ec_write_space(d->v42));
}

/* ---------------------------------------------------------------- the logs */
void dce_line_note_decision(dce_line_t *d, const v90m_decision *r)
{
    /* V.92's upstream given up: the call's log names it at its time (the
     * record's own ms counts from data mode, still to come) */
    if (r->rule == V90M_RULE_V92_NO_RATE && !r->shadow && !d->no_rate_n++) {
        d->no_rate_ms = d->now.call_ms;
        d->no_rate_rec = *r;
    }
    if (d->dec_n == DCE_DEC_RING) {
        d->dec_head = (d->dec_head + 1) % DCE_DEC_RING; d->dec_n--; d->dec_lost++;
    }
    d->dec[(d->dec_head + d->dec_n) % DCE_DEC_RING] = *r;
    d->dec_n++;
}

int dce_line_take_decision(dce_line_t *d, v90m_decision *r)
{
    if (!d->dec_n) return 0;
    *r = d->dec[d->dec_head];
    d->dec_head = (d->dec_head + 1) % DCE_DEC_RING; d->dec_n--;
    return 1;
}

unsigned dce_line_take_dec_lost(dce_line_t *d)
{
    unsigned n = d->dec_lost;
    d->dec_lost = 0;
    return n;
}

int dce_line_take_b1u(dce_line_t *d, int *fit, int *min, uint32_t *ms)
{
    if (!d->b1u_new) return 0;
    d->b1u_new = 0;
    *fit = d->b1u_fit; *min = d->b1u_min; *ms = d->b1u_ms;
    return 1;
}

void dce_line_note_b1u(dce_line_t *d, int fit, int min)
{
    if (fit < 0) { d->b1u_taken = 0; return; }
    if (d->b1u_taken) return;
    d->b1u_taken = 1; d->b1u_new = 1;
    d->b1u_fit = fit; d->b1u_min = min; d->b1u_ms = d->now.call_ms;
}

/* the V.92 B1u record, every 10 ms while the modem trains or retrains */
static void watch_b1u(dce_line_t *d, int retraining)
{
    v90m_phase2_t p;
    if (d->now.state != DCE_TRAINING && !retraining) return;
    if (++d->b1u_tick % 80) return;
    memset(&p, 0, sizeof p);
    if (v90m_get_phase2(d->modem, &p, sizeof p) < 0) return;
    if (p.size < offsetof(v90m_phase2_t, build_b1u_min) + sizeof p.build_b1u_min) return;
    dce_line_note_b1u(d, p.b1u_fit, p.build_b1u_min);
}

unsigned dce_line_last_stop(const dce_line_t *d, dce_stop_t *k)
{
    if (d->stops) *k = d->stop;
    else { memset(k, 0, sizeof *k); k->since_ip_ms = -1; }
    return d->stops;
}

/* the stop under way (or the one the call ended in) is one for the log: a
 * retrain, or the call ended "retrain failed" in it; the cleardown's own
 * stop is not */
static int stop_open(const dce_line_t *d)
{
    return d->now.stopped && (d->stop.retrain || d->now.end_reason == DCE_END_RETRAIN_FAILED);
}

unsigned dce_line_stop_log(const dce_line_t *d, dce_stop_t *k, unsigned max, unsigned *total)
{
    unsigned kept = d->stops < DCE_STOP_LOG ? d->stops : DCE_STOP_LOG;
    unsigned open = stop_open(d) ? 1u : 0u;
    unsigned want = kept + open, n = 0, i;
    *total = d->stops + open;
    if (!max) return 0;
    if (want > max) want = max;
    /* the newest finished ones, room left for the open one */
    for (i = d->stops - (want - open); i < d->stops; i++) k[n++] = d->stop_log[i % DCE_STOP_LOG];
    if (open && want) {
        dce_stop_t *o = &k[n++];
        *o = d->stop;
        o->open = 1;
        o->dur_ms = d->now.call_ms - d->stop.at_ms;
        o->tx_after = o->rx_after = 0;
        o->cause = V90M_CAUSE_NONE;
        if (d->modem) {
            v90m_restarts rs;
            v90m_get_restarts(d->modem, &rs);
            o->cause = (int)rs.last;
            if (rs.last_retrain) o->retrain = 1;
        }
    }
    return n;
}

/* With data moving at tx + rx bit/s: what the modem has renegotiated since it
 * was last asked. now.bitrate and now.rx_bitrate are still the rates before. */
static void note_shifts(dce_line_t *d, int tx, int rx)
{
    v90m_restarts rs;
    unsigned ours, far_, retrains;
    v90m_get_restarts(d->modem, &rs);
    ours = rs.reneg_ours - d->seen_ours; far_ = rs.reneg_far - d->seen_far;
    retrains = rs.retrain_ours + rs.retrain_far;
    if (!ours && !far_) { d->seen_retrain = retrains; return; }
    if (retrains != d->seen_retrain) d->shifts.unfinished += ours;
    else {
        int before = d->now.bitrate + d->now.rx_bitrate, after = tx + rx;
        int kind = after > before ? DCE_SHIFT_UP : after < before ? DCE_SHIFT_DOWN : DCE_SHIFT_SAME;
        if (ours) d->shifts.ours[kind] += ours;
        else d->shifts.far_[kind] += far_;
    }
    d->seen_ours = rs.reneg_ours; d->seen_far = rs.reneg_far; d->seen_retrain = retrains;
}

void dce_line_get_shifts(const dce_line_t *d, dce_shifts_t *k)
{
    v90m_restarts rs;
    *k = d->shifts;
    if (!d->modem) return;
    v90m_get_restarts(d->modem, &rs);
    k->retrain_ours = rs.retrain_ours; k->retrain_far = rs.retrain_far;
    if (d->now.end_reason == DCE_END_RETRAIN_FAILED || d->now.end_reason == DCE_END_CARRIER_LOST)
        k->unfinished += rs.reneg_ours - d->seen_ours;
}

uint32_t dce_line_moving_ms(const dce_line_t *d)
{
    return d->now.moving && d->now.state != DCE_TRAINING && d->now.state != DCE_ENDED ? d->now.call_ms - d->moving_ms : 0;
}

/* v90m_stats.retrains, kept at its most: calling, V.22bis and V.32bis read
 * 0 once the call has ended */
static void note_retrains(dce_line_t *d)
{
    v90m_stats mx;
    v90m_get_stats(d->modem, &mx);
    if (mx.retrains > d->retrains) d->retrains = mx.retrains;
}

/* --------------------------------------------------------- ending a call */
static void set_reason(dce_line_t *d, dce_end_t why)
{
    if (d->now.end_reason == DCE_END_NONE) d->now.end_reason = why;
}

/* Stop the V.42 endpoint without a word to the far end. Since libv90modem
 * 0.9.8 its timers are held while the line is stopped in every state,
 * DETECT and ASYNC too, so it is aborted in every state (in DISCONNECTED
 * that does nothing): V90M_EC_DISCONNECTED on return. */
static void v42_down(dce_line_t *d)
{
    if (!d->now.v42_on) return;
    v90m_ec_abort(d->v42);
    v90m_ec_tick(d->v42, 0);
}

/* everything down, now */
static void end_now(dce_line_t *d, dce_end_t why)
{
    set_reason(d, why);
    link_down(d);
    v42_down(d);
    drain_up(d);
    d->now.state = DCE_ENDED;
}

/* orderly ending with the carrier still up; step 0 flush, 1 release, 2 linger */
static void begin_close(dce_line_t *d, dce_end_t why, int step)
{
    set_reason(d, why);
    d->now.state = DCE_CLOSING;
    d->close_step = step;
    d->close_ms = 0;
    if (step == 2) { drain_up(d); d->linger_bits = linger_bits(d); }
}

static dce_end_t reason_from_v42(int r)
{
    return r == V90M_EC_R_PEER_DISC || r == V90M_EC_R_PEER_DM ? DCE_END_V42_RELEASED
                                                              : DCE_END_V42_FAILED;
}

/* V.42 went to Disconnected under us */
static void v42_lost(dce_line_t *d)
{
    v90m_ec_status vs;
    v90m_ec_get_status(d->v42, &vs);
    set_reason(d, reason_from_v42(vs.reason));
    link_down(d);
    begin_close(d, d->now.end_reason, 2);       /* let the final UA or DM out */
}

static void close_step(dce_line_t *d)
{
    d->close_ms++;
    if (d->down_due) link_down(d);
    switch (d->close_step) {
    case 0:     /* PPP is finished: get its last frames to the far end */
        pump_up(d);
        pump_down(d);
        if (v90m_ec_state(d->v42) == V90M_EC_DISCONNECTED) { begin_close(d, d->now.end_reason, 2); break; }
        if ((!d->owner->pending(d->ctx) && v90m_ec_tx_idle(d->v42))
            || d->close_ms >= d->cfg.flush_ms) {
            v90m_ec_release(d->v42);
            begin_close(d, d->now.end_reason, 1);
        }
        break;
    case 1:     /* DISC sent: wait for the answer */
        pump_up(d);
        if (v90m_ec_state(d->v42) == V90M_EC_DISCONNECTED || d->close_ms >= d->cfg.release_ms)
            begin_close(d, d->now.end_reason, 2);
        break;
    case 2:     /* a few more line bits */
        if (d->linger_bits <= 0 || d->close_ms >= LINGER_MS) {
            /* then tell the calling modem, if the modulation can (V.90 9.7) */
            if (v90m_cleardown(d->modem) == V90M_OK) begin_close(d, d->now.end_reason, 3);
            else end_now(d, d->now.end_reason);
        }
        break;
    default:    /* the cleardown is on its way: the modem stops by itself */
        if (d->close_ms >= CLEARDOWN_MS) end_now(d, d->now.end_reason);
        break;
    }
}

/* T401 as shipped (1 s) is shorter than the time an acknowledgement needs
 * on a slow line: the frame itself (at our transmit rate), then the frame
 * the far end is in the middle of and the frame that carries the
 * acknowledgement back (both at our receive rate). */
static void v42_start(dce_line_t *d, int odp_bypass)
{
    int mnp5 = d->cfg.mnp5 && d->cfg.v42.mnp.enable && !d->cfg.originate;
    v90m_ec_cfg vc = d->cfg.v42;
    long frame_bits = ((long)vc.lapm.n401_tx + 8) * 8;
    long txr = d->now.bitrate > 0 ? d->now.bitrate : 300, rxr = d->now.rx_bitrate > 0 ? d->now.rx_bitrate : 300;
    long t401 = frame_bits * 1000 / txr + 2 * frame_bits * 1000 / rxr + 300;

    vc.originator = d->cfg.originate != 0;
    if (vc.originator) {
        /* dce_cfg_default's are the answerer's: its wait for the caller's
         * ODP is 3 s, the caller's own T400 is 750 ms. One the owner of
         * this call set stays. */
        v90m_ec_cfg ans, orig;
        v90m_ec_cfg_default(&ans, 0);
        v90m_ec_cfg_default(&orig, 1);
        if (vc.t400_ms == ans.t400_ms) vc.t400_ms = orig.t400_ms;
    }
    if (!d->cfg.fixed_timers && vc.lapm.t401_ms < t401) vc.lapm.t401_ms = (int)t401;
    if (d->cfg.plain) {
        /* octets as they are: straight to start-stop, as below */
        vc.detect = 1; vc.fallback = 1; vc.t400_ms = 1;
        vc.lapm.v42bis_tx = 0; vc.lapm.v42bis_rx = 0; vc.lapm.v44_tx = 0; vc.lapm.v44_rx = 0;
        mnp5 = 0;
    } else if (d->now.modulation == V90M_CONN_V21 || d->now.modulation == V90M_CONN_BELL103 || d->now.modulation == V90M_CONN_V23) {
        /* No error control at 300 bit/s FSK: the modem delivers characters,
         * not the bit-transparent stream LAPM needs. v42ec has no "start in
         * start-stop mode" switch; the shortest detection phase does it. */
        vc.detect = 1; vc.fallback = 1; vc.t400_ms = 1;
    } else if (odp_bypass && vc.originator) {
        /* V.92 9.3.1, calling: no ODP is sent, V.42 begins with its XID or SABME */
        vc.detect = 0;
    } else if (odp_bypass && vc.detect && vc.t400_ms < ODP_BYPASS_MS) {
        /* V.92 9.3.1: the caller sends no ODP and goes straight to its XID
         * or SABME. The detection phase here takes flags or a frame without
         * an ODP as the start of the protocol (and never sends an ADP that
         * was not asked for), so it stays; but its timer must not send a
         * caller that is committed to LAPM into start-stop mode. */
        vc.t400_ms = ODP_BYPASS_MS;
    }
    v90m_ec_reset(d->v42, &vc);
#ifdef V90M_HAS_MNP5
    /* a reset turns class 5 off; it has no effect on LAPM and HST, and is
     * refused with comp_policy NEVER and on an HST link already agreed */
    if (mnp5) (void)v90m_ec_set_mnp5(d->v42, 1);
#else
    (void)mnp5;
#endif
    /* MNP times its frames from them; LAPM's flag count needs them (0.9.6) */
    v90m_ec_set_rates(d->v42, (int)txr, (int)rxr);
    d->v42_room = v90m_ec_write_space(d->v42);      /* nothing written yet */
    d->now.v42_on = 1;
    d->owner->link(d->ctx, DCE_LINK_RATES);
}

static void ms_step(dce_line_t *d, int retraining)
{
    dce_end_t why = DCE_END_NONE;
    dce_close_t close;
    int vs;

    d->now.call_ms++;
    if (retraining) {
        /* The modem is retraining: no data moves for some seconds. Error
         * control and PPP are held as they are, timers included, the way a
         * modem holds its error control over a retrain. */
        if (d->hangup) end_now(d, DCE_END_LOCAL);
        return;
    }
    if (d->now.v42_on) {
        /* Supply physical feedback even without an HST pairing. A rejected
         * modem tick leaves timers untouched, so advance them once here. */
        if (v90m_ec_tick_modem(d->v42, d->modem, 1) != V90M_OK)
            v90m_ec_tick(d->v42, 1);
    }
    d->owner->tick(d->ctx);

    switch (d->now.state) {
    case DCE_TRAINING:
        if (d->hangup) end_now(d, DCE_END_LOCAL);
        break;
    case DCE_NEGOTIATING:
        vs = v90m_ec_state(d->v42);
        if (vs == V90M_EC_CONNECTED || vs == V90M_EC_ASYNC) {
            /* Courier HST starts on a provisional V.22bis carrier. Only
             * accept the switch to MNP-HST, never ordinary V.22bis. */
            if (d->cfg.exact_conn == V90M_CONN_HST) {
                v90m_ec_status ec;
                v90m_ec_get_status(d->v42, &ec);
                if (!ec.hst || ec.protocol != V90M_EC_PROTO_MNP) {
                    end_now(d, DCE_END_NO_CARRIER);
                    break;
                }
            }
            d->now.ec_established = 1;
        }
        if (d->hangup) {
            v90m_ec_release(d->v42);
            begin_close(d, DCE_END_LOCAL, 1);
        } else if (vs == V90M_EC_CONNECTED || vs == V90M_EC_ASYNC) {
            d->now.async = vs == V90M_EC_ASYNC;
            d->owner->link(d->ctx, DCE_LINK_UP);
            d->now.state = DCE_ONLINE;
        } else if (vs == V90M_EC_DISCONNECTED) {
            v42_lost(d);
        }
        break;
    case DCE_ONLINE:
        d->now.online_ms++;
        pump_up(d);
        d->owner->turn(d->ctx);
        pump_down(d);
        vs = v90m_ec_state(d->v42);
        close = d->owner->after(d->ctx, vs == V90M_EC_DISCONNECTED, &why);
        if (vs == V90M_EC_DISCONNECTED) v42_lost(d);
        else if (close == DCE_CLOSE_FLUSH) begin_close(d, why, 0);
        else if (close == DCE_CLOSE_RELEASE) { v90m_ec_release(d->v42); begin_close(d, why, 1); }
        break;
    case DCE_CLOSING:
        close_step(d);
        break;
    default:
        break;
    }
}

/* the modem's modulation is the one in force (during a retrain it still
 * names the one before) */
static int moving_mod(const dce_line_t *d, const v90m_state *ms) { return d->now.moving && ms->modulation != V90M_CONN_NONE; }

/* now.modulation named exactly (libv90modem 0.8.14, v90m_get_conn): the
 * V.32 family's V.32 and V.32terbo; any other modulation as it is */
static int conn_of(const dce_line_t *d)
{
    int c = (int)v90m_get_conn(d->modem);
    return d->now.modulation == V90M_CONN_V32BIS && (c == V90M_CONN_V32 || c == V90M_CONN_V32TERBO) ? c : d->now.modulation;
}

/* A name of the negotiation log (v90m_conn_name), V.32bis named exactly
 * as the call's first data mode was (d->conn_start): the diagnosis and the
 * start-up name the whole V.32 family V.32bis, and whether the far end is
 * a V.32 modem, or the rate a V.32terbo one, is known only once it is
 * agreed. Before data mode, or for any other name, as it is. */
static const char *neg_name(const dce_line_t *d, const char *name)
{
    if ((d->conn_start == V90M_CONN_V32 || d->conn_start == V90M_CONN_V32TERBO)
        && name && !strcmp(name, v90m_conn_name(V90M_CONN_V32BIS)))
        return v90m_conn_name((v90m_conn)d->conn_start);
    return name;
}

/* a line of the negotiation log, after the sample at which the modem said
 * that something of it changed (it says nothing more once data mode was
 * reached: the stops after it are logged apart) */
static void neg_record(dce_line_t *d, int used_v8)
{
    dce_neg_t *n = &d->neg;
    dce_neg_event_t now, *e;
    v90m_diag g;
    v90m_negotiation o;
    v90m_get_diag(d->modem, &g);
    v90m_get_negotiation(d->modem, &o);
    now.at_ms = d->now.call_ms;
    now.phase = v90m_phase_name(g.phase);
    now.selected = v90m_conn_name(g.selected);
    /* V.8 may have chosen (our JM) before the modem says it was used */
    now.used_v8 = used_v8 || o.basis == V90M_BASIS_V8;
    now.trying = v90m_conn_name(o.trying);
    now.basis = (int)o.basis;
    if (n->n_events) {          /* a change of nothing a line shows: the menus */
        e = &n->events[n->n_events - 1];
        if (!strcmp(e->phase, now.phase) && !strcmp(e->selected, now.selected) && e->used_v8 == now.used_v8
            && !strcmp(e->trying, now.trying) && e->basis == now.basis) return;
    }
    if (n->n_events < DCE_NEG_EVENTS) e = &n->events[n->n_events++];
    else { e = &n->events[DCE_NEG_EVENTS - 1]; n->dropped++; }   /* the newest keeps the last place */
    *e = now;
}

void dce_line_get_neg(const dce_line_t *d, dce_neg_t *n)
{
    v90m_diag g;
    v90m_state ms;
    v90m_negotiation o;
    v90m_qc qc;
    unsigned i;
    *n = d->neg;
    memset(&g, 0, sizeof g); memset(&ms, 0, sizeof ms); memset(&o, 0, sizeof o); memset(&qc, 0, sizeof qc);
    v90m_get_diag(d->modem, &g);
    v90m_get_state(d->modem, &ms);
    v90m_get_negotiation(d->modem, &o);
    v90m_get_qc(d->modem, &qc);
    n->used_v8 = ms.used_v8 || o.basis == V90M_BASIS_V8;
    n->quick_connect = qc.accepted && !qc.fallback;
    n->data_reached = g.data_reached;
    n->phase = v90m_phase_name(g.phase);
    n->selected = v90m_conn_name(g.selected);
    n->error = v90m_err_name(g.error);
    n->trying = v90m_conn_name(o.trying);
    n->basis = (int)o.basis;
    n->far_menu = o.far_menu;
    n->cm_modes = o.cm_modes; n->cm_pcm = o.cm_pcm;
    n->jm_modes = o.jm_modes; n->jm_pcm = o.jm_pcm;
    /* (0.8.14) V.32 and V.32terbo by their names, once data mode said which */
    n->selected = neg_name(d, n->selected);
    n->trying = neg_name(d, n->trying);
    for (i = 0; i < n->n_events && i < DCE_NEG_EVENTS; i++) {
        n->events[i].selected = neg_name(d, n->events[i].selected);
        n->events[i].trying = neg_name(d, n->events[i].trying);
    }
}

/* what the modem says of itself, taken over: its state, the logs' records,
 * the rates. Returns 1 while the call is alive */
static int modem_state(dce_line_t *d)
{
    v90m_state ms;
    v90m_get_state(d->modem, &ms);
    if (d->neg_changed) { d->neg_changed = 0; neg_record(d, ms.used_v8); }
    if (d->dec_pending) {
        v90m_decision r;
        d->dec_pending = 0;
        while (v90m_get_decision(d->modem, &r, sizeof r) > 0) dce_line_note_decision(d, &r);
    }
    watch_b1u(d, ms.retraining);
    if (ms.retraining != d->now.retraining) {    /* a retrain's edges: its count */
        d->now.retraining = ms.retraining;
        note_retrains(d);
    }
    if (ms.end != V90M_END_NONE) {
        note_retrains(d);
        end_now(d, ms.end == V90M_END_X2_FAILED ? DCE_END_X2_FAILED
                 : ms.end == V90M_END_K56_FAILED ? DCE_END_K56_FAILED
                 : ms.end == V90M_END_RETRAIN_FAILED ? DCE_END_RETRAIN_FAILED
                 : d->now.state == DCE_TRAINING ? DCE_END_NO_CARRIER
                 : ms.end == V90M_END_CLEARDOWN_FAR ? DCE_END_CLEARDOWN : DCE_END_CARRIER_LOST);
        return 0;
    }
    {
        /* data stops for a retrain or a rate renegotiation and comes back:
         * tell error control at both edges so it holds the frame the stop
         * cut and reopens with whole flags, then LAPM asks at once where the
         * caller stands */
        /* (V.90 and V.92: both directions out of a rate renegotiation,
         * which leaves the modem "connected" and not "retraining") */
        if (ms.moving && !d->now.moving && d->now.v42_on) v90m_ec_line_restored(d->v42);
        else if (!ms.moving && d->now.moving && d->now.v42_on) v90m_ec_line_stopped(d->v42);
        /* for the log: each stop after data first moved, its kind and rates */
        if (!ms.moving && d->now.moving && d->now.state != DCE_TRAINING) {
            d->now.stopped = 1;
            d->stop.at_ms = d->now.call_ms;
            d->stop.since_ip_ms = d->ip_ms ? (int32_t)(d->now.call_ms - d->ip_ms) : -1;
            d->stop.retrain = ms.retraining;
            d->stop.tx_before = d->now.bitrate; d->stop.rx_before = d->now.rx_bitrate;
        } else if (d->now.stopped) {
            if (ms.retraining) d->stop.retrain = 1;
            if (ms.moving) {
                v90m_restarts rs;
                v90m_get_restarts(d->modem, &rs);
                d->stop.cause = (int)rs.last;
                if (rs.last_retrain) d->stop.retrain = 1;
                d->now.stopped = 0;
                d->stop.dur_ms = d->now.call_ms - d->stop.at_ms;
                d->stop.tx_after = ms.tx_bps; d->stop.rx_after = ms.rx_bps;
                d->stop_log[d->stops % DCE_STOP_LOG] = d->stop;
                d->stops++;
                note_retrains(d);
            }
        }
        if (ms.moving && !d->now.moving) d->moving_ms = d->now.call_ms;
        d->now.moving = ms.moving;
        if (ms.moving && d->now.state != DCE_TRAINING) note_shifts(d, ms.tx_bps, ms.rx_bps);
    }
    if (d->now.state != DCE_TRAINING && ms.connected
        && (ms.tx_bps != d->now.bitrate
            || (moving_mod(d, &ms) && ((int)ms.modulation != d->now.modulation || ms.rx_bps != d->now.rx_bitrate)))) {
        /* a rate renegotiation, which may change the caller's direction
         * alone (V.90: our MP asks for a slower V.34 upstream on a noisy
         * line and the caller's CP stays, 9.6; V.92: CPd carries both,
         * 9.8; V.34's two directions are apart too); or a retrain after
         * which the caller chose the other upstream (V.92 PCM or V.90's
         * V.34, 9.3); HST: a channel reversal or a back channel's new rate */
        int moved = ms.tx_bps != d->now.bitrate || ms.rx_bps != d->now.rx_bitrate;
        if (moved && d->now.bitrate > 0 && d->now.rx_bitrate > 0 && ms.tx_bps > 0 && ms.rx_bps > 0)
            d->now.rate_changes++;
        if (moving_mod(d, &ms)) d->now.modulation = (int)ms.modulation;
        d->now.conn = conn_of(d);       /* V.32terbo renegotiated to 14400 is V.32bis */
        d->now.bitrate = ms.tx_bps;
        d->now.rx_bitrate = ms.rx_bps;
        if (d->now.v42_on && ms.tx_bps > 0 && ms.rx_bps > 0) v90m_ec_set_rates(d->v42, ms.tx_bps, ms.rx_bps);
        /* and PPP's timers and queue bound, as at the start */
        if (moved && d->now.v42_on && ms.tx_bps > 0 && ms.rx_bps > 0) {
            d->now.async = v90m_ec_state(d->v42) == V90M_EC_ASYNC;
            d->owner->link(d->ctx, DCE_LINK_RATES);
        }
    }
    if (d->now.state == DCE_TRAINING && ms.connected) {
        d->now.modulation = (int)ms.modulation;
        /* Some modes require a companion offer. Reject its fallback
         * before starting error control or passing any user data. */
        if (d->cfg.exact_conn && d->cfg.exact_conn != conn_of(d) &&
            !(d->cfg.exact_conn == V90M_CONN_HST && d->now.modulation == V90M_CONN_V22BIS)) {
            end_now(d, DCE_END_NO_CARRIER);
            return 0;
        }
        d->now.conn = d->conn_start = conn_of(d);
        d->now.bitrate = ms.tx_bps;
        d->now.rx_bitrate = ms.rx_bps;
        d->now.connect_ms = d->now.call_ms;
        v42_start(d, ms.odp_bypass);
        d->now.state = DCE_NEGOTIATING;
    }
    return 1;
}

/* after every modem sample; returns 1 while the call is alive. While data
 * moves, whatever changes in the modem's state comes with an event
 * (v90modem.h: DATA_STOPPED ahead of any retrain, RATES, ENDED), so
 * without one it is read every 8 ms only, in case one ever comes without. */
static int after_sample(dce_line_t *d)
{
    if (d->modem_ev || !d->now.moving) {
        d->modem_ev = 0;
        if (!modem_state(d)) return 0;
    }
    if (++d->now.sub == SAMPLES_PER_MS) {
        d->now.sub = 0;
        ms_step(d, d->now.retraining);
        if (d->now.state == DCE_ENDED) return 0;
        if (!(d->now.call_ms & 7)) d->modem_ev = 1;
    }
    return 1;
}

int dce_line_tick_pcm(dce_line_t *d, uint8_t rx, uint8_t *tx)
{
    if (d->now.state != DCE_ENDED) {
        v90m_process_g711(d->modem, &rx, tx, 1);
        if (after_sample(d)) return 1;
    }
    *tx = v90m_g711_encode(d->cfg.alaw, 0);
    return 0;
}

int dce_line_tick_lin(dce_line_t *d, int16_t rx, uint8_t *tx)
{
    if (d->now.state != DCE_ENDED) {
        v90m_process_lin_rx(d->modem, &rx, tx, 1);
        if (after_sample(d)) return 1;
    }
    *tx = v90m_g711_encode(d->cfg.alaw, 0);
    return 0;
}

int dce_line_run_len(const dce_line_t *d)
{
    if (d->now.state == DCE_ENDED || d->now.state == DCE_TRAINING || !d->now.moving || d->now.retraining || d->modem_ev) return 0;
    return SAMPLES_PER_MS - d->now.sub;
}

int dce_line_run_lin(dce_line_t *d, const int16_t *rx, uint8_t *tx, int n)
{
    int alive = 1;
    v90m_process_lin_rx(d->modem, rx, tx, (size_t)n);
    if (d->modem_ev) {
        d->modem_ev = 0;
        alive = modem_state(d);
    }
    if (alive && (d->now.sub += n) == SAMPLES_PER_MS) {
        d->now.sub = 0;
        ms_step(d, d->now.retraining);
        alive = d->now.state != DCE_ENDED;
        /* every 8 ms the modem's state is read without an event too */
        if (alive && !d->modem_ev && !(d->now.call_ms & 7)) alive = modem_state(d);
    }
    if (!alive) tx[n - 1] = v90m_g711_encode(d->cfg.alaw, 0);
    return alive;
}

int dce_line_rec_phase(const dce_line_t *d)
{
    int vs;
    if (d->now.state == DCE_TRAINING) return DCE_REC_TRAINING;
    if (!d->now.v42_on) return DCE_REC_PLAIN;
    vs = v90m_ec_state(d->v42);
    if (vs == V90M_EC_ESTABLISH || vs == V90M_EC_CONNECTED) return DCE_REC_EC;
    if (vs == V90M_EC_DETECT && d->now.state == DCE_NEGOTIATING) return DCE_REC_DETECT;
    return DCE_REC_PLAIN;
}

int dce_line_tick(dce_line_t *d, int16_t rx, int16_t *tx)
{
    if (d->now.state != DCE_ENDED) {
        v90m_process_linear(d->modem, &rx, tx, 1);
        if (after_sample(d)) return 1;
    }
    *tx = 0;
    return 0;
}

void dce_line_init_zeroed(dce_line_t *d, const dce_line_cfg_t *cfg, const dce_owner_t *owner, void *ctx)
{
    v90m_cfg mc;

    d->owner = owner; d->ctx = ctx;
    d->cfg = *cfg;
    d->cfg.v42.originator = cfg->originate != 0;     /* V.42: the calling DCE is the originator */
    d->cfg.alaw = cfg->alaw != 0;
    if (!d->cfg.flush_ms) d->cfg.flush_ms = FLUSH_MS;
    if (!d->cfg.release_ms) d->cfg.release_ms = RELEASE_MS;
    d->now.state = DCE_TRAINING;

    v90m_cfg_default(&mc);
    if (cfg->originate) mc.role = V90M_ROLE_ORIGINATE;
    mc.tx_level = cfg->tx_level;
    /* the modulations alone in .modulations, every option in .options (in
     * .modulations an option bit under 0x10000 is a modulation's): the
     * negotiation's and the decisions' events always, for neg_record and
     * dce_take_decision */
    mc.modulations = cfg->modulations;
    mc.options = cfg->options | V90M_OPT_NEG_EVENTS | V90M_OPT_DECISION_EVENTS;
    mc.alaw = d->cfg.alaw;
    mc.codec_linear_rx = cfg->rx_linear != 0;
    mc.max_tx_code = cfg->max_tx_code;
    mc.max_down_bps = cfg->max_down;
    mc.max_up_bps = cfg->max_up;
    mc.echo_delay = cfg->echo_delay;
    mc.getbit = line_getbit;
    mc.putbit = line_putbit;
    mc.user = d;
    mc.on_event = modem_event;
    d->modem = v90m_init(d->modem_mem.b, sizeof d->modem_mem.b, &mc, NULL);
    d->v42 = v90m_ec_init(d->v42_mem.b, sizeof d->v42_mem.b, &d->cfg.v42, NULL);
    int legacy = cfg->force_v22 ? V90M_CONN_V22 : cfg->exact_conn;
    if (!d->modem || !d->v42 ||
        ((legacy == V90M_CONN_V22 || legacy == V90M_CONN_V32 || legacy == V90M_CONN_BELL212A) &&
         v90m_set_legacy(d->modem, (v90m_conn)legacy) != V90M_OK)) {
        d->now.state = DCE_ENDED;           /* a configuration the modem refuses */
        d->now.end_reason = DCE_END_NO_CARRIER;
        return;
    }
    if (cfg->originate && cfg->v90_digital && (cfg->modulations & V90M_MOD_V90))
        (void)v90m_set_v90_sides(d->modem, V90M_V90_DIGITAL);
#ifdef LINE_GROUPS
    (void)v90m_set_bit_groups(d->modem, line_getbits, line_putbits);
#endif
#ifdef V90M_HAS_V34_PRECODING
    if (cfg->v34_precoding && !cfg->originate)
        (void)v90m_set_v34_precoding(d->modem, (v90m_v34_precoding)cfg->v34_precoding);
#endif
    /* HST, either role: the modem offers it only to an MNP endpoint linked
     * before the first sample (libv90modem docs/error-control.md). A link
     * the library refuses (MNP off) leaves the call as without HST
     * answering; calling, the modem itself refuses HST without it
     * (V90M_ENOTSUP), so the owner (srv.c) offers it only with MNP on. */
    if ((cfg->modulations & V90M_MOD_HST) && d->cfg.v42.mnp.enable)
        (void)v90m_ec_link_hst(d->v42, d->modem);
}

void dce_line_hangup(dce_line_t *d) { d->hangup = 1; }

void dce_line_ip_up(dce_line_t *d, uint32_t call_ms) { d->ip_ms = call_ms ? call_ms : 1; }

void dce_line_finish(dce_line_t *d, const dce_owner_t *owner, void *ctx)
{
    d->owner = owner; d->ctx = ctx;
    if (d->down_due) link_down(d);
    drain_up(d);
}

void dce_line_get_status(const dce_line_t *d, dce_status_t *st)
{
    v90m_ec_status vs;

    st->state = d->now.state;
    st->end_reason = d->now.end_reason;
    st->call_ms = d->now.call_ms;
    st->online_ms = d->now.online_ms;
    st->rate_changes = d->now.rate_changes;

    if (d->modem) {
        v90m_state ms;
        v90m_stats mx;
        v90m_get_state(d->modem, &ms);
        v90m_get_stats(d->modem, &mx);
        st->modem_connected = d->now.state != DCE_ENDED && ms.connected;
        st->used_v8 = ms.used_v8;
        st->snr_db10 = st->modem_connected ? mx.snr_db10 : -1;
        st->rtd = st->modem_connected ? mx.rtd : -1;
        st->retraining = d->now.state != DCE_ENDED && ms.retraining;
        st->retrains = mx.retrains > d->retrains ? mx.retrains : d->retrains;
    } else {
        st->snr_db10 = st->rtd = -1;
    }
    st->modulation = d->now.modulation;
    st->conn = d->now.conn;
    st->bitrate = d->now.bitrate;
    st->rx_bitrate = d->now.rx_bitrate;
    st->connect_ms = d->now.connect_ms;

    if (d->now.v42_on) {
        v90m_ec_get_status(d->v42, &vs);
        if (d->now.ec_established || vs.state == V90M_EC_CONNECTED || vs.state == V90M_EC_ASYNC) {
            st->ec_protocol = vs.protocol;
            st->agreed_alg = vs.comp_alg;
            if (vs.comp_alg == V90M_EC_COMP_V42BIS) {
                st->dict_tx = st->dict_rx = vs.comp_n2;
                st->max_string = vs.comp_n7;
            } else if (vs.comp_alg == V90M_EC_COMP_V44) {
                st->dict_tx = vs.v44_n2_tx;
                st->dict_rx = vs.v44_n2_rx;
            }
        }
        st->v42_state = vs.state;
        st->v42_reason = vs.reason;
        st->error_control = vs.state == V90M_EC_CONNECTED || vs.state == V90M_EC_RELEASING;
        st->comp_tx = st->error_control && vs.enc_on;
        st->comp_rx = st->error_control && vs.dec_on;
        st->comp_alg = st->comp_tx || st->comp_rx ? vs.alg_on : V90M_EC_COMP_NONE;
        st->lapm_tx_i = vs.tx_i; st->lapm_rx_i = vs.rx_i;
        st->lapm_retx = vs.tx_i_retx;
        st->lapm_rx_bad = vs.rx_frames_bad;
        st->lapm_t401_expiries = vs.t401_expiries;
        st->async_overruns = vs.async_overruns;
        st->async_framing = vs.async_framing;
    } else {
        st->v42_state = d->now.state == DCE_ENDED ? V90M_EC_DISCONNECTED : V90M_EC_DETECT;
    }
    st->line_bits_tx = d->line_bits_tx; st->line_bits_rx = d->line_bits_rx;
    st->octets_down = d->octets_down; st->octets_up = d->octets_up;
}

typedef char status_fits[sizeof(dce_status_t) <= sizeof ((dce_report_t *)0)->status
                         && offsetof(dce_report_t, status) % __alignof__(dce_status_t) == 0 ? 1 : -1];

void dce_line_report(dce_line_t *d, dce_report_t *r)
{
    memset(r, 0, sizeof *r);
    r->stops = dce_line_last_stop(d, &r->last);
    r->log_n = dce_line_stop_log(d, r->log, DCE_STOP_LOG + 1, &r->log_total);
    dce_line_get_shifts(d, &r->shifts);
    r->moving_ms = dce_line_moving_ms(d);
    r->modem_r = v90m_get_status(d->modem, &r->modem, sizeof r->modem);
    r->line_r = v90m_get_line(d->modem, &r->line, sizeof r->line);
    r->step_r = v90m_get_step(d->modem, &r->step, sizeof r->step);
    if (d->now.v42_on) {
        v90m_ec_get_status(d->v42, &r->ec);
        r->id_len = v90m_ec_get_remote_id(d->v42, r->id, V90M_REMOTE_ID_MAX);
    }
    r->b1u = dce_line_take_b1u(d, &r->b1u_fit, &r->b1u_min, &r->b1u_ms);
    r->dec_lost = dce_line_take_dec_lost(d);
    while (r->dec_n < DCE_REPORT_DECISIONS && dce_line_take_decision(d, &r->dec[r->dec_n])) r->dec_n++;
    dce_line_get_status(d, (dce_status_t *)r->status);
}
