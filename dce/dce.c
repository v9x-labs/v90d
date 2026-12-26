/* One answered call: modem + V.42 + PPP pumped from one sample clock.
 * See dce.h. */
#include <stddef.h>
#include <string.h>
#include "dce.h"

#define SAMPLES_PER_MS   8
/* PPP octets kept queued inside V.42 ahead of the line. Small, so that PPP
 * control packets are not stuck behind seconds of data, but more than one
 * I frame so the line never runs dry. */
#define V42_TX_TARGET    512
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

static int linger_bits(const dce_t *d)
{
    int n = d->bitrate / LINGER_PER_S;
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
    dce_t *d = user;
    int bit;
    if (!d->v42_on) return 1;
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
    dce_t *d = user;
    if (!d->v42_on) return;
    d->line_bits_rx++;
#ifdef P34D_TRACE
    dce_trace_rx(bit);
#endif
    v90m_ec_rx_bit(d->v42, bit);
}

/* ------------------------------------------------ PPP callback wrappers */
static void on_ip(void *ctx, const uint8_t *pkt, size_t len)
{
    dce_t *d = ctx;
    if (d->cfg.ppp.ip_rx) d->cfg.ppp.ip_rx(d->cfg.ppp.ctx, pkt, len);
}

static void on_phase(void *ctx, ppp_phase_t ph)
{
    dce_t *d = ctx;
    /* Dead while we still hold the lower layer up: PPP ended the session
     * itself. Acted upon in ms_step(), not from inside PPP. */
    if (ph == PPP_PHASE_DEAD && d->ppp_up) d->ppp_dead = 1;
    if (d->cfg.ppp.phase_cb) d->cfg.ppp.phase_cb(d->cfg.ppp.ctx, ph);
}

static int on_secret(void *ctx, const uint8_t *user, size_t ulen, uint8_t *secret, size_t max)
{
    dce_t *d = ctx;
    return d->cfg.ppp.secret_cb(d->cfg.ppp.ctx, user, ulen, secret, max);
}

static int on_pap(void *ctx, const uint8_t *user, size_t ulen, const uint8_t *pass, size_t plen)
{
    dce_t *d = ctx;
    return d->cfg.ppp.pap_cb(d->cfg.ppp.ctx, user, ulen, pass, plen);
}

static int on_check(void *ctx, const ppp_login_t *l)
{
    dce_t *d = ctx;
    return d->cfg.ppp.check_cb(d->cfg.ppp.ctx, l);
}

static void on_trace(void *ctx, int out, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t n, size_t len)
{
    dce_t *d = ctx;
    d->cfg.ppp.trace(d->cfg.ppp.ctx, out, ms, proto, pkt, n, len);
}

/* ---------------------------------------------------------------- setup */
/* PPP's timers from the line rates, once known (d->bitrate > 0). The
 * Restart timer (3 s unless configured) has to cover a request and its
 * answer on the line. The automaton gives every retransmitted
 * Configure-Request a new identifier, so with a timer shorter than the
 * round trip the answers always come too late and LCP never converges:
 * that is the case at 300 bit/s. About 100 octets each way, each at the
 * rate of its direction, plus slack. */
static void ppp_line_timers(const dce_t *d, uint32_t *restart_ms, uint32_t *comp_reset_ms)
{
    uint32_t restart = d->cfg.ppp.restart_ms, reset = d->cfg.ppp.comp_reset_ms;

    if (!d->cfg.fixed_timers && d->bitrate > 0 && d->rx_bitrate > 0) {
        uint32_t rt = 1000000u / (uint32_t)d->bitrate + 1000000u / (uint32_t)d->rx_bitrate + 1500u;
        if (restart == 0) restart = 3000;
        if (restart < rt) restart = rt;
        /* a CCP Reset-Request and its answer each wait for the frame that
         * is going out, at worst a full one of 1500 octets (10 bits each
         * without error control) */
        if (reset == 0)
            reset = restart + 15000000u / (uint32_t)d->bitrate + 15000000u / (uint32_t)d->rx_bitrate;
    }
    *restart_ms = restart;
    *comp_reset_ms = reset;
}

/* the session's timers for the rates as they are now, the session left as
 * it is (a timer running keeps its time) */
static void ppp_retime(dce_t *d)
{
    uint32_t restart, reset;
    ppp_line_timers(d, &restart, &reset);
    ppp_set_timers(&d->ppp, restart, reset);
}

/* Without error control a damaged frame is a lost one, and a lost
 * compressed packet takes those queued behind it along (ppp.h). Not more
 * than two seconds of line in that queue, and room for a packet or two at
 * the slow rates. */
static void ppp_line_queue(dce_t *d)
{
    if (v90m_ec_state(d->v42) == V90M_EC_ASYNC) {
        size_t q = (size_t)(d->bitrate > 0 ? d->bitrate : 0) / 5;
        ppp_set_comp_queue(&d->ppp, q < 600 ? 600 : q);
    }
}

/* (Re)initialise PPP. zeroed: d->ppp is all 0 already (dce_init_zeroed),
 * so ppp_init_zeroed does. */
static void ppp_setup_(dce_t *d, int zeroed)
{
    ppp_config_t pc = d->cfg.ppp;

    pc.ctx = d;
    pc.ip_rx = on_ip;
    pc.phase_cb = on_phase;
    pc.secret_cb = d->cfg.ppp.secret_cb ? on_secret : NULL;
    pc.pap_cb = d->cfg.ppp.pap_cb ? on_pap : NULL;
    pc.check_cb = d->cfg.ppp.check_cb ? on_check : NULL;
    pc.trace = d->cfg.ppp.trace ? on_trace : NULL;
    ppp_line_timers(d, &pc.restart_ms, &pc.comp_reset_ms);
    if (zeroed) ppp_init_zeroed(&d->ppp, &pc);
    else ppp_init(&d->ppp, &pc);
}
static void ppp_setup(dce_t *d) { ppp_setup_(d, 0); }

void dce_cfg_default(dce_cfg_t *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->tx_level = 3000;
    cfg->modulations = V90M_MOD_V22 | V90M_MOD_V21;
    v90m_ec_cfg_default(&cfg->v42, 0);
    ppp_config_default(&cfg->ppp);
}

/* the modem's events, inside v90m_process_*: noted, read after the sample */
static void modem_event(void *user, v90m_event ev)
{
    dce_t *d = user;
    d->modem_ev = 1;
    if (ev == V90M_EV_NEGOTIATION) d->neg_changed = 1;
    else if (ev == V90M_EV_DECISION) d->dec_pending = 1;
}

void dce_init(dce_t *d, const dce_cfg_t *cfg)
{
    memset(d, 0, sizeof *d);
    dce_init_zeroed(d, cfg);
}

void dce_init_zeroed(dce_t *d, const dce_cfg_t *cfg)
{
    v90m_cfg mc;

    d->cfg = *cfg;
    d->cfg.v42.originator = cfg->originate != 0;     /* V.42: the calling DCE is the originator */
    d->cfg.alaw = cfg->alaw != 0;
    if (!d->cfg.flush_ms) d->cfg.flush_ms = FLUSH_MS;
    if (!d->cfg.release_ms) d->cfg.release_ms = RELEASE_MS;
    d->state = DCE_TRAINING;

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
        d->state = DCE_ENDED;           /* a configuration the modem refuses */
        d->end_reason = DCE_END_NO_CARRIER;
        return;
    }
    /* HST, either role: the modem offers it only to an MNP endpoint linked
     * before the first sample (libv90modem docs/error-control.md). A link
     * the library refuses (MNP off) leaves the call as without HST
     * answering; calling, the modem itself refuses HST without it
     * (V90M_ENOTSUP), so the owner (srv.c) offers it only with MNP on. */
    if ((cfg->modulations & V90M_MOD_HST) && d->cfg.v42.mnp.enable)
        (void)v90m_ec_link_hst(d->v42, d->modem);

    ppp_setup_(d, 1);       /* d->ppp is still all 0 */
}

/* --------------------------------------------------------- the data pump */
/* PPP comes up on the error-controlled (or start-stop) link */
static void ppp_begin(dce_t *d)
{
    d->ppp_dead = 0;
    d->ppp_up = 1;
    ppp_line_queue(d);
    ppp_lower_up(&d->ppp);
}

/* an octet-mode call goes over to PPP (dce_start_ppp, ppp_detect) */
static void go_ppp(dce_t *d)
{
    d->raw = 0;
    d->to_ppp = 0;
    d->det_done = 1;
    d->raw_head = d->raw_n = 0;
    ppp_begin(d);
}

/* how the octets held so far compare with the start of a PPP frame:
 * 2 = they are one, 1 = they may become one, 0 = they are not */
static int det_match(const uint8_t *b, int n)
{
    static const uint8_t a[3] = { 0x7e, 0xff, 0x03 }, e[4] = { 0x7e, 0xff, 0x7d, 0x23 };
    int pa = n <= 3 && memcmp(b, a, (size_t)n) == 0, pe = n <= 4 && memcmp(b, e, (size_t)n) == 0;
    if ((pa && n == 3) || (pe && n == 4)) return 2;
    return pa || pe;
}

/* octets from the caller of an octet-mode call */
static void raw_in(dce_t *d, const uint8_t *b, size_t n)
{
    size_t i;
    if (d->to_ppp) { ppp_input_bytes(&d->ppp, b, n); return; }   /* PPP is asked for: the caller's are its */
    if (d->det_done) {
        for (i = 0; d->watch && i < n; i++) {
            if (b[i] == 0x7e) d->wn = 0;
            else if (!d->wn) continue;
            d->wb[d->wn++] = b[i];
            switch (det_match(d->wb, d->wn)) {
            case 0: d->wn = 0; break;
            case 2:                         /* a PPP program after all: from its frame on */
                d->cfg.raw_rx(d->cfg.ppp.ctx, b, i + 1);
                go_ppp(d);
                ppp_input_bytes(&d->ppp, d->wb, (size_t)d->wn);
                if (i + 1 < n) ppp_input_bytes(&d->ppp, b + i + 1, n - i - 1);
                return;
            }
        }
        d->cfg.raw_rx(d->cfg.ppp.ctx, b, n);
        return;
    }
    for (i = 0; i < n; i++) {
        int m;
        d->det[d->det_n++] = b[i];
        m = det_match(d->det, d->det_n);
        if (m == 1) continue;
        d->det_done = 1;
        if (m == 2) {                       /* Dial-Up Networking: its first frame goes to PPP whole */
            go_ppp(d);
            ppp_input_bytes(&d->ppp, d->det, (size_t)d->det_n);
            if (i + 1 < n) ppp_input_bytes(&d->ppp, b + i + 1, n - i - 1);
        } else {                            /* someone at a terminal: all of it, as it came */
            d->cfg.raw_rx(d->cfg.ppp.ctx, d->det, (size_t)d->det_n);
            if (i + 1 < n) raw_in(d, b + i + 1, n - i - 1);     /* watched (d->watch) */
        }
        return;
    }
}

/* What the far end's error control brought, to its owner: at most max
 * blocks of 256 octets. A break the caller sent (V.42 7.4, MNP's LN: a
 * terminal program's Break) comes in its place among the octets, and
 * nothing behind it can be read until it is taken: it is, and dropped.
 * Neither PPP nor the octet calls have a use for it. */
static void take_up(dce_t *d, int max)
{
    uint8_t buf[256];
    size_t n;
    int opt, len10ms;
    while (max-- > 0) {
        n = v90m_ec_read(d->v42, buf, sizeof buf);
        if (n == 0) {
            if (!v90m_ec_get_break(d->v42, &opt, &len10ms)) return;
            continue;
        }
        d->octets_up += n;
        if (d->raw) raw_in(d, buf, n);
        else ppp_input_bytes(&d->ppp, buf, n);
    }
}

/* at most 1 KiB a millisecond (a line with V.42bis brings some 30): a
 * backlog, after a retransmission or an expanding burst, is spread over
 * the next milliseconds instead of all going through PPP in one */
static void pump_up(dce_t *d) { take_up(d, 4); }

/* The end of a call: all that is left to read, at once (libv90modem 0.9.8
 * keeps what the far end was told had arrived readable after the link's
 * end; pump_up's 1 KiB a millisecond would leave a backlog behind, and
 * decompression can put more behind what is read) */
static void drain_up(dce_t *d)
{
    if (d->v42_on) take_up(d, 1024);
}

static void pump_down(dce_t *d)
{
    uint8_t buf[256];
    size_t room, queued, n;

    while (d->raw ? d->raw_n > 0 : ppp_output_pending(&d->ppp) > 0) {
        /* what waits in V.42 (its status' tx_queued) is what its buffer
         * lacks of the room it had empty; no room at all once released */
        n = v90m_ec_write_space(d->v42);
        queued = d->v42_room - n;
        if (queued >= V42_TX_TARGET) break;
        room = V42_TX_TARGET - queued;
        if (room > n) room = n;
        if (room > sizeof buf) room = sizeof buf;
        if (room == 0) break;
        if (d->raw) {
            for (n = 0; n < room && d->raw_n; n++) {
                buf[n] = d->raw_q[d->raw_head];
                d->raw_head = (d->raw_head + 1) % DCE_RAW_QUEUE; d->raw_n--;
            }
        } else {
            n = ppp_output_bytes(&d->ppp, buf, room);
        }
        if (n == 0) break;
        v90m_ec_write(d->v42, buf, n);       /* takes all of it: room was checked */
        d->octets_down += n;
    }
}

static void ppp_snapshot_ip(dce_t *d)
{
    ppp_status_t ps;
    ppp_get_status(&d->ppp, &ps);
    if (ps.ip_up) { d->peer_ip = ps.peer_ip; if (!d->ip_ms) d->ip_ms = d->call_ms ? d->call_ms : 1; }
}

void dce_note_decision(dce_t *d, const v90m_decision *r)
{
    /* V.92's upstream given up: the call's log names it at its time (the
     * record's own ms counts from data mode, still to come) */
    if (r->rule == V90M_RULE_V92_NO_RATE && !r->shadow && !d->no_rate_n++) {
        d->no_rate_ms = d->call_ms;
        d->no_rate_rec = *r;
    }
    if (d->dec_n == DCE_DEC_RING) {
        d->dec_head = (d->dec_head + 1) % DCE_DEC_RING; d->dec_n--; d->dec_lost++;
    }
    d->dec[(d->dec_head + d->dec_n) % DCE_DEC_RING] = *r;
    d->dec_n++;
}

int dce_take_decision(dce_t *d, v90m_decision *r)
{
    if (!d->dec_n) return 0;
    *r = d->dec[d->dec_head];
    d->dec_head = (d->dec_head + 1) % DCE_DEC_RING; d->dec_n--;
    return 1;
}

int dce_take_b1u(dce_t *d, int *fit, int *min, uint32_t *ms)
{
    if (!d->b1u_new) return 0;
    d->b1u_new = 0;
    *fit = d->b1u_fit; *min = d->b1u_min; *ms = d->b1u_ms;
    return 1;
}

void dce_note_b1u(dce_t *d, int fit, int min)
{
    if (fit < 0) { d->b1u_taken = 0; return; }
    if (d->b1u_taken) return;
    d->b1u_taken = 1; d->b1u_new = 1;
    d->b1u_fit = fit; d->b1u_min = min; d->b1u_ms = d->call_ms;
}

/* the V.92 B1u record, every 10 ms while the modem trains or retrains */
static void watch_b1u(dce_t *d, int retraining)
{
    v90m_phase2_t p;
    if (d->state != DCE_TRAINING && !retraining) return;
    if (++d->b1u_tick % 80) return;
    memset(&p, 0, sizeof p);
    if (v90m_get_phase2(d->modem, &p, sizeof p) < 0) return;
    if (p.size < offsetof(v90m_phase2_t, build_b1u_min) + sizeof p.build_b1u_min) return;
    dce_note_b1u(d, p.b1u_fit, p.build_b1u_min);
}

unsigned dce_last_stop(const dce_t *d, dce_stop_t *k)
{
    if (d->stops) *k = d->stop;
    else { memset(k, 0, sizeof *k); k->since_ip_ms = -1; }
    return d->stops;
}

/* the stop under way (or the one the call ended in) is one for the log: a
 * retrain, or the call ended "retrain failed" in it; the cleardown's own
 * stop is not */
static int stop_open(const dce_t *d)
{
    return d->stopped && (d->stop.retrain || d->end_reason == DCE_END_RETRAIN_FAILED);
}

unsigned dce_stop_log(const dce_t *d, dce_stop_t *k, unsigned max, unsigned *total)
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
        o->dur_ms = d->call_ms - d->stop.at_ms;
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
 * was last asked. d->bitrate and d->rx_bitrate are still the rates before. */
static void note_shifts(dce_t *d, int tx, int rx)
{
    v90m_restarts rs;
    unsigned ours, far_, retrains;
    v90m_get_restarts(d->modem, &rs);
    ours = rs.reneg_ours - d->seen_ours; far_ = rs.reneg_far - d->seen_far;
    retrains = rs.retrain_ours + rs.retrain_far;
    if (!ours && !far_) { d->seen_retrain = retrains; return; }
    if (retrains != d->seen_retrain) d->shifts.unfinished += ours;
    else {
        int before = d->bitrate + d->rx_bitrate, after = tx + rx;
        int kind = after > before ? DCE_SHIFT_UP : after < before ? DCE_SHIFT_DOWN : DCE_SHIFT_SAME;
        if (ours) d->shifts.ours[kind] += ours;
        else d->shifts.far_[kind] += far_;
    }
    d->seen_ours = rs.reneg_ours; d->seen_far = rs.reneg_far; d->seen_retrain = retrains;
}

void dce_get_shifts(const dce_t *d, dce_shifts_t *k)
{
    v90m_restarts rs;
    *k = d->shifts;
    if (!d->modem) return;
    v90m_get_restarts(d->modem, &rs);
    k->retrain_ours = rs.retrain_ours; k->retrain_far = rs.retrain_far;
    if (d->end_reason == DCE_END_RETRAIN_FAILED || d->end_reason == DCE_END_CARRIER_LOST)
        k->unfinished += rs.reneg_ours - d->seen_ours;
}

uint32_t dce_moving_ms(const dce_t *d)
{
    return d->moving && d->state != DCE_TRAINING && d->state != DCE_ENDED ? d->call_ms - d->moving_ms : 0;
}

/* v90m_stats.retrains, kept at its most: calling, V.22bis and V.32bis read
 * 0 once the call has ended */
static void note_retrains(dce_t *d)
{
    v90m_stats mx;
    v90m_get_stats(d->modem, &mx);
    if (mx.retrains > d->retrains) d->retrains = mx.retrains;
}

/* --------------------------------------------------------- ending a call */
static void set_reason(dce_t *d, dce_end_t why)
{
    if (d->end_reason == DCE_END_NONE) d->end_reason = why;
}

/* remember what PPP knew before it is taken down */
static void ppp_snapshot(dce_t *d)
{
    ppp_status_t ps;
    ppp_get_status(&d->ppp, &ps);
    if (ps.ip_up) d->peer_ip = ps.peer_ip;
    if (d->ppp_end == PPP_END_NONE) d->ppp_end = ps.end_reason;
}

static void ppp_down(dce_t *d)
{
    if (!d->ppp_up) return;
    ppp_snapshot(d);
    d->ppp_up = 0;                  /* first: on_phase must not take this for PPP's own end */
    ppp_lower_down(&d->ppp);
    if (d->ppp_end == PPP_END_NONE) d->ppp_end = PPP_END_LOWER_DOWN;
}

/* Stop the V.42 endpoint without a word to the far end. Since libv90modem
 * 0.9.8 its timers are held while the line is stopped in every state,
 * DETECT and ASYNC too, so it is aborted in every state (in DISCONNECTED
 * that does nothing): V90M_EC_DISCONNECTED on return. */
static void v42_down(dce_t *d)
{
    if (!d->v42_on) return;
    v90m_ec_abort(d->v42);
    v90m_ec_tick(d->v42, 0);
}

/* everything down, now */
static void end_now(dce_t *d, dce_end_t why)
{
    set_reason(d, why);
    drain_up(d);
    ppp_down(d);
    v42_down(d);
    drain_up(d);
    d->state = DCE_ENDED;
}

/* orderly ending with the carrier still up; step 0 flush, 1 release, 2 linger */
static void begin_close(dce_t *d, dce_end_t why, int step)
{
    set_reason(d, why);
    d->state = DCE_CLOSING;
    d->close_step = step;
    d->close_ms = 0;
    if (step == 2) { drain_up(d); d->linger_bits = linger_bits(d); }
}

static dce_end_t reason_from_ppp(ppp_end_t e)
{
    switch (e) {
    case PPP_END_AUTH_REFUSED:
    case PPP_END_AUTH_FAILED:
    case PPP_END_AUTH_TIMEOUT:    return DCE_END_AUTH_FAILED;
    case PPP_END_PEER_TERMINATED: return DCE_END_PEER_CLOSED;
    case PPP_END_LOCAL_CLOSE:     return DCE_END_LOCAL;
    default:                      return DCE_END_PPP_FAILED;
    }
}

static dce_end_t reason_from_v42(int r)
{
    return r == V90M_EC_R_PEER_DISC || r == V90M_EC_R_PEER_DM ? DCE_END_V42_RELEASED
                                                              : DCE_END_V42_FAILED;
}

/* V.42 went to Disconnected under us */
static void v42_lost(dce_t *d)
{
    v90m_ec_status vs;
    v90m_ec_get_status(d->v42, &vs);
    set_reason(d, reason_from_v42(vs.reason));
    drain_up(d);                            /* the last of it, before PPP goes */
    ppp_down(d);
    begin_close(d, d->end_reason, 2);       /* let the final UA or DM out */
}

static void close_step(dce_t *d)
{
    d->close_ms++;
    switch (d->close_step) {
    case 0:     /* PPP is finished: get its last frames to the far end */
        pump_up(d);
        pump_down(d);
        if (v90m_ec_state(d->v42) == V90M_EC_DISCONNECTED) { begin_close(d, d->end_reason, 2); break; }
        if ((ppp_output_pending(&d->ppp) == 0 && v90m_ec_tx_idle(d->v42))
            || d->close_ms >= d->cfg.flush_ms) {
            v90m_ec_release(d->v42);
            begin_close(d, d->end_reason, 1);
        }
        break;
    case 1:     /* DISC sent: wait for the answer */
        pump_up(d);
        if (v90m_ec_state(d->v42) == V90M_EC_DISCONNECTED || d->close_ms >= d->cfg.release_ms)
            begin_close(d, d->end_reason, 2);
        break;
    case 2:     /* a few more line bits */
        if (d->linger_bits <= 0 || d->close_ms >= LINGER_MS) {
            /* then tell the calling modem, if the modulation can (V.90 9.7) */
            if (v90m_cleardown(d->modem) == V90M_OK) begin_close(d, d->end_reason, 3);
            else end_now(d, d->end_reason);
        }
        break;
    default:    /* the cleardown is on its way: the modem stops by itself */
        if (d->close_ms >= CLEARDOWN_MS) end_now(d, d->end_reason);
        break;
    }
}

/* T401 as shipped (1 s) is shorter than the time an acknowledgement needs
 * on a slow line: the frame itself (at our transmit rate), then the frame
 * the far end is in the middle of and the frame that carries the
 * acknowledgement back (both at our receive rate). */
static void v42_start(dce_t *d, int odp_bypass)
{
    v90m_ec_cfg vc = d->cfg.v42;
    long frame_bits = ((long)vc.lapm.n401_tx + 8) * 8;
    long txr = d->bitrate > 0 ? d->bitrate : 300, rxr = d->rx_bitrate > 0 ? d->rx_bitrate : 300;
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
    if (d->cfg.raw_rx && !d->cfg.raw_ec) {
        /* octets as they are: straight to start-stop, as below */
        vc.detect = 1; vc.fallback = 1; vc.t400_ms = 1;
        vc.lapm.v42bis_tx = 0; vc.lapm.v42bis_rx = 0; vc.lapm.v44_tx = 0; vc.lapm.v44_rx = 0;
    } else if (d->modulation == V90M_CONN_V21 || d->modulation == V90M_CONN_BELL103 || d->modulation == V90M_CONN_V23) {
        /* No error control at 300 bit/s FSK: the modem delivers characters,
         * not the bit-transparent stream LAPM needs. v42ec has no "start in
         * start-stop mode" switch; the shortest detection phase does it. */
        vc.detect = 1; vc.fallback = 1; vc.t400_ms = 1;
    } else if (odp_bypass && vc.detect && vc.t400_ms < ODP_BYPASS_MS) {
        /* V.92 9.3.1: the caller sends no ODP and goes straight to its XID
         * or SABME. The detection phase here takes flags or a frame without
         * an ODP as the start of the protocol (and never sends an ADP that
         * was not asked for), so it stays; but its timer must not send a
         * caller that is committed to LAPM into start-stop mode. */
        vc.t400_ms = ODP_BYPASS_MS;
    }
    v90m_ec_reset(d->v42, &vc);
    /* MNP times its frames from them; LAPM's flag count needs them (0.9.6) */
    v90m_ec_set_rates(d->v42, (int)txr, (int)rxr);
    d->v42_room = v90m_ec_write_space(d->v42);      /* nothing written yet */
    d->v42_on = 1;
    ppp_retime(d);          /* set up in dce_init and not used yet: only the rates are new */
}

static void ms_step(dce_t *d, int retraining)
{
    int vs;

    d->call_ms++;
    if (retraining) {
        /* The modem is retraining: no data moves for some seconds. Error
         * control and PPP are held as they are, timers included, the way a
         * modem holds its error control over a retrain. */
        if (d->hangup_req) end_now(d, DCE_END_LOCAL);
        return;
    }
    if (d->v42_on) {
        /* Supply physical feedback even without an HST pairing. A rejected
         * modem tick leaves timers untouched, so advance them once here. */
        if (v90m_ec_tick_modem(d->v42, d->modem, 1) != V90M_OK)
            v90m_ec_tick(d->v42, 1);
    }
    ppp_tick(&d->ppp, 1);

    switch (d->state) {
    case DCE_TRAINING:
        if (d->hangup_req) end_now(d, DCE_END_LOCAL);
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
            d->ec_established = 1;
        }
        if (d->hangup_req) {
            v90m_ec_release(d->v42);
            begin_close(d, DCE_END_LOCAL, 1);
        } else if (d->cfg.raw_rx && (vs == V90M_EC_CONNECTED || vs == V90M_EC_ASYNC)) {
            d->raw_head = 0; d->raw_n = 0;
            d->raw = 1;
            d->det_n = 0; d->det_ms = 0; d->det_done = !d->cfg.ppp_detect;
            d->watch = d->cfg.ppp_detect; d->wn = 0;
            d->state = DCE_ONLINE;
        } else if (vs == V90M_EC_CONNECTED || vs == V90M_EC_ASYNC) {
            ppp_begin(d);
            d->state = DCE_ONLINE;
        } else if (vs == V90M_EC_DISCONNECTED) {
            v42_lost(d);
        }
        break;
    case DCE_ONLINE:
        d->online_ms++;
        pump_up(d);
        if (d->raw) {
            /* a lone 7E (a terminal user's "~") is not held for ever */
            if (!d->det_done && d->det_n > 0 && ++d->det_ms >= DCE_DETECT_MS) {
                d->det_done = 1;
                d->cfg.raw_rx(d->cfg.ppp.ctx, d->det, (size_t)d->det_n);
            }
            pump_down(d);
            if (v90m_ec_state(d->v42) == V90M_EC_DISCONNECTED) v42_lost(d);
            else if (d->hangup_req) { v90m_ec_release(d->v42); begin_close(d, DCE_END_LOCAL, 1); }
            else if (d->to_ppp && d->raw_n == 0) go_ppp(d);    /* the text is out: PPP from here */
            break;
        }
        if (d->hangup_req == 1) {           /* ask PPP to terminate, once */
            d->hangup_req = 2;
            ppp_close(&d->ppp);
        }
        pump_down(d);
        if ((d->call_ms & 15) == 0 && d->peer_ip == 0) ppp_snapshot_ip(d);
        if (v90m_ec_state(d->v42) == V90M_EC_DISCONNECTED) {
            v42_lost(d);
        } else if (d->ppp_dead) {
            ppp_snapshot(d);
            begin_close(d, d->hangup_req ? DCE_END_LOCAL : reason_from_ppp(d->ppp_end), 0);
        }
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
static int moving_mod(const dce_t *d, const v90m_state *ms) { return d->moving && ms->modulation != V90M_CONN_NONE; }

/* d->modulation named exactly (libv90modem 0.8.14, v90m_get_conn): the
 * V.32 family's V.32 and V.32terbo; any other modulation as it is */
static int conn_of(const dce_t *d)
{
    int c = (int)v90m_get_conn(d->modem);
    return d->modulation == V90M_CONN_V32BIS && (c == V90M_CONN_V32 || c == V90M_CONN_V32TERBO) ? c : d->modulation;
}

/* A name of the negotiation log (v90m_conn_name), V.32bis named exactly
 * as the call's first data mode was (d->conn_start): the diagnosis and the
 * start-up name the whole V.32 family V.32bis, and whether the far end is
 * a V.32 modem, or the rate a V.32terbo one, is known only once it is
 * agreed. Before data mode, or for any other name, as it is. */
static const char *neg_name(const dce_t *d, const char *name)
{
    if ((d->conn_start == V90M_CONN_V32 || d->conn_start == V90M_CONN_V32TERBO)
        && name && !strcmp(name, v90m_conn_name(V90M_CONN_V32BIS)))
        return v90m_conn_name((v90m_conn)d->conn_start);
    return name;
}

/* a line of the negotiation log, after the sample at which the modem said
 * that something of it changed (it says nothing more once data mode was
 * reached: the stops after it are logged apart) */
static void neg_record(dce_t *d, int used_v8)
{
    dce_neg_t *n = &d->neg;
    dce_neg_event_t now, *e;
    v90m_diag g;
    v90m_negotiation o;
    v90m_get_diag(d->modem, &g);
    v90m_get_negotiation(d->modem, &o);
    now.at_ms = d->call_ms;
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

void dce_get_neg(const dce_t *d, dce_neg_t *n)
{
    v90m_diag g;
    v90m_state ms;
    v90m_negotiation o;
    v90m_qc qc;
    unsigned i;
    *n = d->neg;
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
static int modem_state(dce_t *d)
{
    v90m_state ms;
    v90m_get_state(d->modem, &ms);
    if (d->neg_changed) { d->neg_changed = 0; neg_record(d, ms.used_v8); }
    if (d->dec_pending) {
        v90m_decision r;
        d->dec_pending = 0;
        while (v90m_get_decision(d->modem, &r, sizeof r) > 0) dce_note_decision(d, &r);
    }
    watch_b1u(d, ms.retraining);
    if (ms.retraining != d->retraining) {    /* a retrain's edges: its count */
        d->retraining = ms.retraining;
        note_retrains(d);
    }
    if (ms.end != V90M_END_NONE) {
        note_retrains(d);
        end_now(d, ms.end == V90M_END_X2_FAILED ? DCE_END_X2_FAILED
                 : ms.end == V90M_END_K56_FAILED ? DCE_END_K56_FAILED
                 : ms.end == V90M_END_RETRAIN_FAILED ? DCE_END_RETRAIN_FAILED
                 : d->state == DCE_TRAINING ? DCE_END_NO_CARRIER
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
        if (ms.moving && !d->moving && d->v42_on) v90m_ec_line_restored(d->v42);
        else if (!ms.moving && d->moving && d->v42_on) v90m_ec_line_stopped(d->v42);
        /* for the log: each stop after data first moved, its kind and rates */
        if (!ms.moving && d->moving && d->state != DCE_TRAINING) {
            d->stopped = 1;
            d->stop.at_ms = d->call_ms;
            d->stop.since_ip_ms = d->ip_ms ? (int32_t)(d->call_ms - d->ip_ms) : -1;
            d->stop.retrain = ms.retraining;
            d->stop.tx_before = d->bitrate; d->stop.rx_before = d->rx_bitrate;
        } else if (d->stopped) {
            if (ms.retraining) d->stop.retrain = 1;
            if (ms.moving) {
                v90m_restarts rs;
                v90m_get_restarts(d->modem, &rs);
                d->stop.cause = (int)rs.last;
                if (rs.last_retrain) d->stop.retrain = 1;
                d->stopped = 0;
                d->stop.dur_ms = d->call_ms - d->stop.at_ms;
                d->stop.tx_after = ms.tx_bps; d->stop.rx_after = ms.rx_bps;
                d->stop_log[d->stops % DCE_STOP_LOG] = d->stop;
                d->stops++;
                note_retrains(d);
            }
        }
        if (ms.moving && !d->moving) d->moving_ms = d->call_ms;
        d->moving = ms.moving;
        if (ms.moving && d->state != DCE_TRAINING) note_shifts(d, ms.tx_bps, ms.rx_bps);
    }
    if (d->state != DCE_TRAINING && ms.connected
        && (ms.tx_bps != d->bitrate
            || (moving_mod(d, &ms) && ((int)ms.modulation != d->modulation || ms.rx_bps != d->rx_bitrate)))) {
        /* a rate renegotiation, which may change the caller's direction
         * alone (V.90: our MP asks for a slower V.34 upstream on a noisy
         * line and the caller's CP stays, 9.6; V.92: CPd carries both,
         * 9.8; V.34's two directions are apart too); or a retrain after
         * which the caller chose the other upstream (V.92 PCM or V.90's
         * V.34, 9.3); HST: a channel reversal or a back channel's new rate */
        int moved = ms.tx_bps != d->bitrate || ms.rx_bps != d->rx_bitrate;
        if (moved && d->bitrate > 0 && d->rx_bitrate > 0 && ms.tx_bps > 0 && ms.rx_bps > 0)
            d->rate_changes++;
        if (moving_mod(d, &ms)) d->modulation = (int)ms.modulation;
        d->conn = conn_of(d);       /* V.32terbo renegotiated to 14400 is V.32bis */
        d->bitrate = ms.tx_bps;
        d->rx_bitrate = ms.rx_bps;
        if (d->v42_on && ms.tx_bps > 0 && ms.rx_bps > 0) v90m_ec_set_rates(d->v42, ms.tx_bps, ms.rx_bps);
        /* and PPP's timers and queue bound, as at the start */
        if (moved && d->v42_on && ms.tx_bps > 0 && ms.rx_bps > 0) {
            ppp_retime(d);
            if (d->ppp_up && !d->raw) ppp_line_queue(d);
        }
    }
    if (d->state == DCE_TRAINING && ms.connected) {
        d->modulation = (int)ms.modulation;
        /* Some modes require a companion offer. Reject its fallback
         * before starting error control or passing any user data. */
        if (d->cfg.exact_conn && d->cfg.exact_conn != conn_of(d) &&
            !(d->cfg.exact_conn == V90M_CONN_HST && d->modulation == V90M_CONN_V22BIS)) {
            end_now(d, DCE_END_NO_CARRIER);
            return 0;
        }
        d->conn = d->conn_start = conn_of(d);
        d->bitrate = ms.tx_bps;
        d->rx_bitrate = ms.rx_bps;
        d->connect_ms = d->call_ms;
        v42_start(d, ms.odp_bypass);
        d->state = DCE_NEGOTIATING;
    }
    return 1;
}

/* after every modem sample; returns 1 while the call is alive. While data
 * moves, whatever changes in the modem's state comes with an event
 * (v90modem.h: DATA_STOPPED ahead of any retrain, RATES, ENDED), so
 * without one it is read every 8 ms only, in case one ever comes without. */
static int after_sample(dce_t *d)
{
    if (d->modem_ev || !d->moving) {
        d->modem_ev = 0;
        if (!modem_state(d)) return 0;
    }
    if (++d->sub == SAMPLES_PER_MS) {
        d->sub = 0;
        ms_step(d, d->retraining);
        if (d->state == DCE_ENDED) return 0;
        if (!(d->call_ms & 7)) d->modem_ev = 1;
    }
    return 1;
}

int dce_tick_pcm(dce_t *d, uint8_t rx, uint8_t *tx)
{
    if (d->state != DCE_ENDED) {
        v90m_process_g711(d->modem, &rx, tx, 1);
        if (after_sample(d)) return 1;
    }
    *tx = v90m_g711_encode(d->cfg.alaw, 0);
    return 0;
}

int dce_tick_lin(dce_t *d, int16_t rx, uint8_t *tx)
{
    if (d->state != DCE_ENDED) {
        v90m_process_lin_rx(d->modem, &rx, tx, 1);
        if (after_sample(d)) return 1;
    }
    *tx = v90m_g711_encode(d->cfg.alaw, 0);
    return 0;
}

int dce_rec_phase(const dce_t *d)
{
    int vs;
    if (d->state == DCE_TRAINING) return DCE_REC_TRAINING;
    if (!d->v42_on) return DCE_REC_PLAIN;
    vs = v90m_ec_state(d->v42);
    if (vs == V90M_EC_ESTABLISH || vs == V90M_EC_CONNECTED) return DCE_REC_EC;
    if (vs == V90M_EC_DETECT && d->state == DCE_NEGOTIATING) return DCE_REC_DETECT;
    return DCE_REC_PLAIN;
}

int dce_tick(dce_t *d, int16_t rx, int16_t *tx)
{
    if (d->state != DCE_ENDED) {
        v90m_process_linear(d->modem, &rx, tx, 1);
        if (after_sample(d)) return 1;
    }
    *tx = 0;
    return 0;
}

int dce_send_ip(dce_t *d, const uint8_t *pkt, size_t len)
{
    if (d->state != DCE_ONLINE) return PPP_ERR_DOWN;
    return ppp_send_ip(&d->ppp, pkt, len);
}

size_t dce_raw_write(dce_t *d, const uint8_t *oct, size_t n)
{
    size_t i;
    if (d->state != DCE_ONLINE || !d->raw || d->to_ppp) return 0;
    for (i = 0; i < n && d->raw_n < DCE_RAW_QUEUE; i++) {
        d->raw_q[(d->raw_head + d->raw_n) % DCE_RAW_QUEUE] = oct[i];
        d->raw_n++;
    }
    return i;
}

int dce_forward_ppp(dce_t *d, void (*rx)(void *, const uint8_t *, size_t))
{
    if (!rx || d->state != DCE_ONLINE || d->raw || !ppp_auth_pending(&d->ppp)) return -1;
    ppp_setup(d);    /* drop local login state without transmitting a Terminate */
    d->cfg.raw_rx = rx; d->cfg.raw_ec = 1; d->cfg.ppp_detect = 0;
    d->det_done = d->raw = 1;
    d->watch = d->to_ppp = d->raw_head = d->raw_n = 0;
    return 0;
}

int dce_start_ppp(dce_t *d)
{
    if (d->state != DCE_ONLINE || !d->raw) return -1;
    if (!d->det_done && d->det_n > 0)          /* typed before the switch: still the owner's */
        d->cfg.raw_rx(d->cfg.ppp.ctx, d->det, (size_t)d->det_n);
    d->det_done = 1;
    d->to_ppp = 1;
    if (d->raw_n == 0) go_ppp(d);             /* nothing of the text left to send */
    return 0;
}

void dce_hangup(dce_t *d) { if (!d->hangup_req) d->hangup_req = 1; }

void dce_ppp_watch(dce_t *d, int on) { d->watch = on && d->cfg.ppp_detect; d->wn = 0; }

void dce_get_status(const dce_t *d, dce_status_t *st)
{
    ppp_status_t ps;
    v90m_ec_status vs;

    memset(st, 0, sizeof *st);
    st->state = d->state;
    st->end_reason = d->end_reason;
    st->call_ms = d->call_ms;
    st->online_ms = d->online_ms;
    st->rate_changes = d->rate_changes;
    st->raw = d->raw;

    if (d->modem) {
        v90m_state ms;
        v90m_stats mx;
        v90m_get_state(d->modem, &ms);
        v90m_get_stats(d->modem, &mx);
        st->modem_connected = d->state != DCE_ENDED && ms.connected;
        st->used_v8 = ms.used_v8;
        st->snr_db10 = st->modem_connected ? mx.snr_db10 : -1;
        st->rtd = st->modem_connected ? mx.rtd : -1;
        st->retraining = d->state != DCE_ENDED && ms.retraining;
        st->retrains = mx.retrains > d->retrains ? mx.retrains : d->retrains;
    } else {
        st->snr_db10 = st->rtd = -1;
    }
    st->modulation = d->modulation;
    st->conn = d->conn;
    st->bitrate = d->bitrate;
    st->rx_bitrate = d->rx_bitrate;
    st->connect_ms = d->connect_ms;

    if (d->v42_on) {
        v90m_ec_get_status(d->v42, &vs);
        if (d->ec_established || vs.state == V90M_EC_CONNECTED || vs.state == V90M_EC_ASYNC) {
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
        st->v42_state = d->state == DCE_ENDED ? V90M_EC_DISCONNECTED : V90M_EC_DETECT;
    }

    ppp_get_status(&d->ppp, &ps);
    st->ppp_phase = ps.phase;
    st->ppp_end = d->ppp_end != PPP_END_NONE ? d->ppp_end : ps.end_reason;
    st->authenticated = ps.authenticated;
    st->ip_up = ps.ip_up;
    st->ppp_comp_tx = ps.comp_tx; st->ppp_comp_rx = ps.comp_rx;
    memcpy(st->peer_name, ps.peer_name, sizeof st->peer_name);
    st->our_ip = ps.our_ip;
    st->peer_ip = ps.ip_up ? ps.peer_ip : d->peer_ip;
    st->ppp_counters = ps.counters;

    st->line_bits_tx = d->line_bits_tx; st->line_bits_rx = d->line_bits_rx;
    st->octets_down = d->octets_down; st->octets_up = d->octets_up;
}

const char *dce_end_name(dce_end_t why)
{
    switch (why) {
    case DCE_END_NONE:         return "none";
    case DCE_END_NO_CARRIER:   return "no carrier";
    case DCE_END_CARRIER_LOST: return "carrier lost";
    case DCE_END_V42_FAILED:   return "error control failed";
    case DCE_END_V42_RELEASED: return "released by the far end";
    case DCE_END_AUTH_FAILED:  return "authentication failed";
    case DCE_END_PEER_CLOSED:  return "closed by the peer";
    case DCE_END_PPP_FAILED:   return "PPP failed";
    case DCE_END_LOCAL:        return "local hangup";
    case DCE_END_CLEARDOWN:    return "caller cleared down";
    case DCE_END_X2_FAILED:    return "x2 failed";
    case DCE_END_RETRAIN_FAILED: return "retrain failed";
    case DCE_END_K56_FAILED:   return "k56flex failed";
    }
    return "?";
}
int dce_octet_mode(const dce_t *d) { return d->raw; }
