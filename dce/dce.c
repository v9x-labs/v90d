/* One answered call: modem + V.42 + PPP pumped from one sample clock.
 * See dce.h. */
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "dce.h"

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
     * itself. Acted upon in own_after(), not from inside PPP. */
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

static int on_callback(void *ctx, const char *user, ppp_callback_t *cb)
{
    dce_t *d = ctx;
    return d->cfg.ppp.callback_cb(d->cfg.ppp.ctx, user, cb);
}

static int on_callback_to(void *ctx, const char *number)
{
    dce_t *d = ctx;
    return d->cfg.ppp.callback_to(d->cfg.ppp.ctx, number);
}

static struct ppp *on_other_link(void *ctx, unsigned *max)
{
    dce_t *d = ctx;
    return d->cfg.ppp.other_link(d->cfg.ppp.ctx, max);
}

static void on_bap(void *ctx, const ppp_bap_request_t *q, ppp_bap_answer_t *a)
{
    dce_t *d = (dce_t *)ctx;
    d->cfg.ppp.bap_cb(d->cfg.ppp.ctx, q, a);
}

static void on_took_over(void *ctx, void *from)
{
    dce_t *d = ctx, *f = from;
    if (d->cfg.ppp.took_over) d->cfg.ppp.took_over(d->cfg.ppp.ctx, f->cfg.ppp.ctx);
}

static void on_trace(void *ctx, int out, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t n, size_t len)
{
    dce_t *d = ctx;
    d->cfg.ppp.trace(d->cfg.ppp.ctx, out, ms, proto, pkt, n, len);
}

/* ---------------------------------------------------------------- setup */
/* PPP's timers from the line rates, once known (dce_now(d)->bitrate > 0). The
 * Restart timer (3 s unless configured) has to cover a request and its
 * answer on the line. The automaton gives every retransmitted
 * Configure-Request a new identifier, so with a timer shorter than the
 * round trip the answers always come too late and LCP never converges:
 * that is the case at 300 bit/s. About 100 octets each way, each at the
 * rate of its direction, plus slack. */
static void ppp_line_timers(const dce_t *d, uint32_t *restart_ms, uint32_t *comp_reset_ms)
{
    uint32_t restart = d->cfg.ppp.restart_ms, reset = d->cfg.ppp.comp_reset_ms;

    if (!d->cfg.fixed_timers && dce_now(d)->bitrate > 0 && dce_now(d)->rx_bitrate > 0) {
        uint32_t rt = 1000000u / (uint32_t)dce_now(d)->bitrate + 1000000u / (uint32_t)dce_now(d)->rx_bitrate + 1500u;
        if (restart == 0) restart = 3000;
        if (restart < rt) restart = rt;
        /* a CCP Reset-Request and its answer each wait for the frame that
         * is going out, at worst a full one of 1500 octets (10 bits each
         * without error control) */
        if (reset == 0)
            reset = restart + 15000000u / (uint32_t)dce_now(d)->bitrate + 15000000u / (uint32_t)dce_now(d)->rx_bitrate;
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
    if (dce_now(d)->async) {
        size_t q = (size_t)(dce_now(d)->bitrate > 0 ? dce_now(d)->bitrate : 0) / 5;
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
    pc.callback_cb = d->cfg.ppp.callback_cb ? on_callback : NULL;
    pc.callback_to = d->cfg.ppp.callback_to ? on_callback_to : NULL;
    pc.other_link = d->cfg.ppp.other_link ? on_other_link : NULL;
    pc.bap_cb = d->cfg.ppp.bap_cb ? on_bap : NULL;
    pc.took_over = on_took_over;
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

static void ppp_snapshot_ip(dce_t *d)
{
    ppp_status_t ps;
    ppp_get_status(&d->ppp, &ps);
    if (ps.ip_up) {
        d->peer_ip = ps.peer_ip;
        if (d->away) d->away->ip_ms = d->away->now.call_ms ? d->away->now.call_ms : 1;
        else dce_line_ip_up(&d->line, d->line.now.call_ms);
    }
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

static dce_end_t reason_from_ppp(ppp_end_t e)
{
    switch (e) {
    case PPP_END_AUTH_REFUSED:
    case PPP_END_AUTH_FAILED:
    case PPP_END_AUTH_TIMEOUT:    return DCE_END_AUTH_FAILED;
    case PPP_END_PEER_TERMINATED: return DCE_END_PEER_CLOSED;
    case PPP_END_CALLBACK:
    case PPP_END_LINKS:
    case PPP_END_MEMORY:
    case PPP_END_LOCAL_CLOSE:     return DCE_END_LOCAL;
    case PPP_END_CALLBACK_REFUSED: return DCE_END_AUTH_FAILED;
    default:                      return DCE_END_PPP_FAILED;
    }
}

/* ------------------------------------------- the line half's owner (dce_line.h) */
/* Multilink divides packets by what waits in front of each line. ahead: octets
 * on their way to a line half on another core, not in its V.42 yet. */
static void own_line(dce_t *d, size_t ahead)
{
    const dce_now_t *n = dce_now(d);
    if (d->cfg.ppp.multilink && !d->raw) ppp_set_line(&d->ppp, (uint32_t)n->bitrate, n->queued + ahead);
}

static void own_tick(void *ctx) { dce_t *d = ctx; ppp_tick(&d->ppp, 1); }

static void own_link(void *ctx, dce_link_t what)
{
    dce_t *d = ctx;
    switch (what) {
    case DCE_LINK_RATES:
        ppp_retime(d);
        if (d->ppp_up && !d->raw) ppp_line_queue(d);
        break;
    case DCE_LINK_UP:
        if (!d->cfg.raw_rx) { ppp_begin(d); break; }
        d->raw_head = 0; d->raw_n = 0;
        d->raw = 1;
        d->det_n = 0; d->det_ms = 0; d->det_done = !d->cfg.ppp_detect;
        d->watch = d->cfg.ppp_detect; d->wn = 0;
        break;
    case DCE_LINK_DOWN:
        ppp_down(d);
        break;
    }
}

static size_t own_room(void *ctx) { (void)ctx; return SIZE_MAX; }

static void own_octets(void *ctx, const uint8_t *b, size_t n)
{
    dce_t *d = ctx;
    if (d->raw) raw_in(d, b, n);
    else ppp_input_bytes(&d->ppp, b, n);
}

static int own_pending(void *ctx)
{
    dce_t *d = ctx;
    return d->raw ? d->raw_n > 0 : ppp_output_pending(&d->ppp) > 0;
}

static size_t own_fill(void *ctx, uint8_t *b, size_t max)
{
    dce_t *d = ctx;
    size_t n;
    if (!d->raw) return ppp_output_bytes(&d->ppp, b, max);
    for (n = 0; n < max && d->raw_n; n++) {
        b[n] = d->raw_q[d->raw_head];
        d->raw_head = (d->raw_head + 1) % DCE_RAW_QUEUE; d->raw_n--;
    }
    return n;
}

static void own_turn(void *ctx)
{
    dce_t *d = ctx;
    if (d->raw) {
        /* a lone 7E (a terminal user's "~") is not held for ever */
        if (!d->det_done && d->det_n > 0 && ++d->det_ms >= DCE_DETECT_MS) {
            d->det_done = 1;
            d->cfg.raw_rx(d->cfg.ppp.ctx, d->det, (size_t)d->det_n);
        }
    } else if (d->hangup_req == 1) {        /* ask PPP to terminate, once */
        d->hangup_req = 2;
        ppp_close(&d->ppp);
    }
}

static dce_close_t own_after(void *ctx, int lost, dce_end_t *why)
{
    dce_t *d = ctx;
    if (!d->away) own_line(d, 0);
    if (d->raw) {
        if (lost) return DCE_GO_ON;
        if (d->hangup_req) { *why = DCE_END_LOCAL; return DCE_CLOSE_RELEASE; }
        if (d->to_ppp && d->raw_n == 0) go_ppp(d);      /* the text is out: PPP from here */
        return DCE_GO_ON;
    }
    if ((dce_now(d)->call_ms & 15) == 0 && d->peer_ip == 0) ppp_snapshot_ip(d);
    if (lost || !d->ppp_dead) return DCE_GO_ON;
    ppp_snapshot(d);
    *why = d->hangup_req ? DCE_END_LOCAL : reason_from_ppp(d->ppp_end);
    return DCE_CLOSE_FLUSH;
}

static const dce_owner_t OWNER = {
    own_tick, own_link, own_room, own_octets, own_pending, own_fill, own_turn, own_after
};

void dce_init(dce_t *d, const dce_cfg_t *cfg)
{
    memset(d, 0, sizeof *d);
    dce_init_zeroed(d, cfg);
}

void dce_init_zeroed(dce_t *d, const dce_cfg_t *cfg)
{
    dce_line_cfg_t c = {
        .tx_level = cfg->tx_level, .v34_precoding = cfg->v34_precoding, .exact_conn = cfg->exact_conn,
        .force_v22 = cfg->force_v22, .modulations = cfg->modulations, .options = cfg->options,
        .alaw = cfg->alaw, .echo_delay = cfg->echo_delay, .max_down = cfg->max_down, .max_up = cfg->max_up,
        .rx_linear = cfg->rx_linear, .max_tx_code = cfg->max_tx_code, .v42 = cfg->v42,
        .fixed_timers = cfg->fixed_timers, .originate = cfg->originate,
        .plain = cfg->raw_rx && !cfg->raw_ec, .flush_ms = cfg->flush_ms, .release_ms = cfg->release_ms,
        .mnp5 = cfg->mnp5
    };
    d->cfg = *cfg;
    dce_line_init_zeroed(&d->line, &c, &OWNER, d);
    d->cfg.v42 = d->line.cfg.v42; d->cfg.alaw = d->line.cfg.alaw;
    d->cfg.flush_ms = d->line.cfg.flush_ms; d->cfg.release_ms = d->line.cfg.release_ms;
    if (dce_now(d)->state != DCE_ENDED) ppp_setup_(d, 1);       /* d->ppp is still all 0 */
}

/* ------------------------------------------------------------ the line half */
int dce_tick_pcm(dce_t *d, uint8_t rx, uint8_t *tx) { return dce_line_tick_pcm(&d->line, rx, tx); }
int dce_tick(dce_t *d, int16_t rx, int16_t *tx) { return dce_line_tick(&d->line, rx, tx); }

int dce_tick_lin(dce_t *d, int16_t rx, uint8_t *tx)
{
    if (!d->away) return dce_line_tick_lin(&d->line, rx, tx);
    *tx = d->away->tx[d->away->pos++];
    return 1;
}

int dce_run_len(const dce_t *d)
{
    if (!d->away) return dce_line_run_len(&d->line);
    return d->away->now.state == DCE_TRAINING ? 0 : 8 - (d->away->pos & 7);
}

int dce_run_lin(dce_t *d, const int16_t *rx, uint8_t *tx, int n)
{
    if (!d->away) return dce_line_run_lin(&d->line, rx, tx, n);
    memcpy(tx, d->away->tx + d->away->pos, (size_t)n);
    d->away->pos += n;
    return 1;
}

int dce_rec_phase(const dce_t *d) { return d->away ? d->away->now.rec_phase : dce_line_rec_phase(&d->line); }

int dce_take_decision(dce_t *d, v90m_decision *r)
{
    dce_away_t *a = d->away;
    if (!a) return dce_line_take_decision(&d->line, r);
    if (a->dec_at >= a->report.dec_n) return 0;
    *r = a->report.dec[a->dec_at++];
    return 1;
}

unsigned dce_take_dec_lost(dce_t *d)
{
    unsigned n;
    if (!d->away) return dce_line_take_dec_lost(&d->line);
    n = d->away->report.dec_lost;
    d->away->report.dec_lost = 0;
    return n;
}

int dce_take_b1u(dce_t *d, int *fit, int *min, uint32_t *ms)
{
    dce_report_t *r;
    if (!d->away) return dce_line_take_b1u(&d->line, fit, min, ms);
    r = &d->away->report;
    if (!r->b1u) return 0;
    r->b1u = 0;
    *fit = r->b1u_fit; *min = r->b1u_min; *ms = r->b1u_ms;
    return 1;
}

void dce_note_decision(dce_t *d, const v90m_decision *r) { dce_line_note_decision(&d->line, r); }
void dce_note_b1u(dce_t *d, int fit, int min) { dce_line_note_b1u(&d->line, fit, min); }

unsigned dce_last_stop(const dce_t *d, dce_stop_t *k)
{
    if (!d->away) return dce_line_last_stop(&d->line, k);
    *k = d->away->report.last;
    return d->away->report.stops;
}

unsigned dce_stop_log(const dce_t *d, dce_stop_t *k, unsigned max, unsigned *total)
{
    const dce_report_t *r;
    unsigned n;
    if (!d->away) return dce_line_stop_log(&d->line, k, max, total);
    r = &d->away->report;
    n = r->log_n < max ? r->log_n : max;
    *total = r->log_total;
    memcpy(k, r->log + (r->log_n - n), n * sizeof *k);       /* the newest */
    return n;
}

void dce_get_shifts(const dce_t *d, dce_shifts_t *k) { if (d->away) *k = d->away->report.shifts; else dce_line_get_shifts(&d->line, k); }
uint32_t dce_moving_ms(const dce_t *d) { return d->away ? d->away->report.moving_ms : dce_line_moving_ms(&d->line); }

/* read by the call's log, when the line half is back */
void dce_get_neg(const dce_t *d, dce_neg_t *n)
{
    if (d->away) memset(n, 0, sizeof *n);
    else dce_line_get_neg(&d->line, n);
}

int dce_modem_status(const dce_t *d, v90m_status *s)
{
    if (!d->away) return d->line.modem ? v90m_get_status(d->line.modem, s, sizeof *s) : -1;
    *s = d->away->report.modem;
    return d->away->report.modem_r;
}

int dce_modem_line(const dce_t *d, v90m_line *n)
{
    if (!d->away) return d->line.modem ? v90m_get_line(d->line.modem, n, sizeof *n) : -1;
    *n = d->away->report.line;
    return d->away->report.line_r;
}

int dce_modem_step(const dce_t *d, v90m_step *s)
{
    if (!d->away) return d->line.modem ? v90m_get_step(d->line.modem, s, sizeof *s) : -1;
    *s = d->away->report.step;
    return d->away->report.step_r;
}

int dce_ec_status(const dce_t *d, v90m_ec_status *s)
{
    memset(s, 0, sizeof *s);
    if (d->away) *s = d->away->report.ec;
    else if (d->line.v42) v90m_ec_get_status(d->line.v42, s);
    else return -1;
    return 0;
}

int dce_remote_id(const dce_t *d, uint8_t *id, size_t max)
{
    const dce_report_t *r;
    if (!d->away) return d->line.v42 ? v90m_ec_get_remote_id(d->line.v42, id, max) : 0;
    r = &d->away->report;
    if (r->id_len > 0) memcpy(id, r->id, (size_t)r->id_len < max ? (size_t)r->id_len : max);
    return r->id_len;
}

/* ------------------------------------------- the line half on another core */
#define REPORT_MS 900           /* a report younger than this is shown again */

void dce_leave(dce_t *d, dce_away_t *a)
{
    void (*back)(void *) = a->back, *ctx = a->ctx;
    memset(a, 0, sizeof *a);
    a->back = back; a->ctx = ctx;
    a->now = d->line.now;
    dce_line_report(&d->line, &a->report);
    a->report_ms = a->now.call_ms; a->report_state = a->now.state;
    a->hangup = d->line.hangup;
    d->away = a;
}

void dce_away_now(dce_t *d, const dce_now_t *now) { d->away->now = *now; }
void dce_away_octets(dce_t *d, const uint8_t *b, size_t n) { own_octets(d, b, n); }
void dce_away_link(dce_t *d, dce_link_t what) { own_link(d, what); }

void dce_away_ticks(dce_t *d, uint32_t ticks)
{
    ppp_tick(&d->ppp, ticks);
    if (d->away->now.state == DCE_ONLINE) while (ticks--) own_turn(d);
}

int dce_away_report_due(const dce_t *d)
{
    const dce_away_t *a = d->away;
    return a->now.state != a->report_state || a->now.call_ms - a->report_ms >= REPORT_MS;
}

void dce_away_report(dce_t *d, const dce_report_t *r)
{
    dce_away_t *a = d->away;
    dce_status_t st;
    a->report = *r;
    memcpy(&st, r->status, sizeof st);
    a->report_ms = a->now.call_ms; a->report_state = st.state;
    a->dec_at = 0;
}

void dce_away_turn(dce_t *d)
{
    dce_away_t *a = d->away;
    dce_close_t how;
    if (a->now.state != DCE_ONLINE || a->close) return;
    if (!d->raw && d->peer_ip == 0) ppp_snapshot_ip(d);
    how = own_after(d, 0, &a->why);
    if (how) a->close = how;
}

size_t dce_away_fill(dce_t *d, uint8_t *b, size_t max, size_t ahead)
{
    size_t n = 0, k;
    max = max > ahead ? max - ahead : 0;
    while (n < max && own_pending(d) && (k = own_fill(d, b + n, max - n)) > 0) n += k;
    own_line(d, ahead + n);
    return n;
}

void dce_away_sent(dce_t *d, const uint8_t *tx) { d->away->tx = tx; d->away->pos = 0; }

void dce_return(dce_t *d)
{
    d->away = NULL;
    dce_line_finish(&d->line, &OWNER, d);
}

void dce_lost(dce_t *d)
{
    dce_now_t now = d->away->now;
    d->away = NULL;
    memset(&d->line, 0, sizeof d->line);
    d->line.now = now;
    d->line.now.state = DCE_ENDED;
    d->line.now.v42_on = 0;
    if (now.end_reason == DCE_END_NONE) d->line.now.end_reason = DCE_END_CORE;
    ppp_down(d);
}

int dce_send_ip(dce_t *d, const uint8_t *pkt, size_t len)
{
    if (dce_now(d)->state != DCE_ONLINE) return PPP_ERR_DOWN;
    return ppp_send_ip(&d->ppp, pkt, len);
}

size_t dce_raw_write(dce_t *d, const uint8_t *oct, size_t n)
{
    size_t i;
    if (dce_now(d)->state != DCE_ONLINE || !d->raw || d->to_ppp) return 0;
    for (i = 0; i < n && d->raw_n < DCE_RAW_QUEUE; i++) {
        d->raw_q[(d->raw_head + d->raw_n) % DCE_RAW_QUEUE] = oct[i];
        d->raw_n++;
    }
    return i;
}

int dce_forward_ppp(dce_t *d, void (*rx)(void *, const uint8_t *, size_t))
{
    if (!rx || dce_now(d)->state != DCE_ONLINE || d->raw || !ppp_auth_pending(&d->ppp)) return -1;
    ppp_setup(d);    /* drop local login state without transmitting a Terminate */
    d->cfg.raw_rx = rx; d->cfg.raw_ec = 1; d->cfg.ppp_detect = 0;
    d->det_done = d->raw = 1;
    d->watch = d->to_ppp = d->raw_head = d->raw_n = 0;
    return 0;
}

int dce_start_ppp(dce_t *d)
{
    if (dce_now(d)->state != DCE_ONLINE || !d->raw) return -1;
    if (!d->det_done && d->det_n > 0)          /* typed before the switch: still the owner's */
        d->cfg.raw_rx(d->cfg.ppp.ctx, d->det, (size_t)d->det_n);
    d->det_done = 1;
    d->to_ppp = 1;
    if (d->raw_n == 0) go_ppp(d);             /* nothing of the text left to send */
    return 0;
}


void dce_hangup(dce_t *d)
{
    if (!d->hangup_req) d->hangup_req = 1;
    if (d->away) d->away->hangup = 1;
    else dce_line_hangup(&d->line);
}

void dce_ppp_watch(dce_t *d, int on) { d->watch = on && d->cfg.ppp_detect; d->wn = 0; }

void dce_get_status(const dce_t *d, dce_status_t *st)
{
    ppp_status_t ps;

    memset(st, 0, sizeof *st);
    if (d->away) {
        const dce_away_t *a = d->away;
        memcpy(st, a->report.status, sizeof *st);
        st->state = a->report_state; st->end_reason = a->now.end_reason;
        st->call_ms = a->now.call_ms; st->online_ms = a->now.online_ms;
    } else dce_line_get_status(&d->line, st);
    st->raw = d->raw;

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
    case DCE_END_CORE:         return "second core stopped";
    }
    return "?";
}

static const char *ec_reason_name(int r)
{
    switch (r) {
    case V90M_EC_R_NONE:        return "none given";
    case V90M_EC_R_LOCAL:       return "ended here";
    case V90M_EC_R_PEER_DISC:   return "far end disconnected";
    case V90M_EC_R_PEER_DM:     return "far end not connected";
    case V90M_EC_R_N400:        return "no answer";
    case V90M_EC_R_PROTOCOL:    return "protocol error";
    case V90M_EC_R_NEGOTIATION: return "negotiation failed";
    case V90M_EC_R_NO_EC:       return "no error control at the far end";
    case V90M_EC_R_COMPRESSION: return "compression error";
    case V90M_EC_R_NO_SABME:    return "far end never began it";
    }
    return NULL;
}

const char *dce_end_text(const dce_status_t *s, char *b, size_t n)
{
    const char *why = ec_reason_name(s->v42_reason);
    if (s->end_reason != DCE_END_V42_FAILED) snprintf(b, n, "%s", dce_end_name(s->end_reason));
    else snprintf(b, n, "%s (reason %d%s%s)", dce_end_name(s->end_reason), s->v42_reason, why ? ", " : "", why ? why : "");
    return b;
}

int dce_octet_mode(const dce_t *d) { return d->raw; }
