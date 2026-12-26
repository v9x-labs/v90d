/* The line report of the call in progress. See linerep.h. */
#include <stddef.h>
#include <string.h>
#include "linerep.h"
#include "report.h"

typedef char linerep_same[(ST_TONES == V90M_PROBE_TONES && ST_BANDS == V90M_SPEC_BANDS
    && ST_NO_FIGURE == V90M_NA && (int)ST_SHIFT_KINDS == (int)DCE_SHIFT_KINDS) ? 1 : -1];

static int16_t s16(int v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static void no_coding(st_coding_t *c)
{
    c->carrier_x10 = ST_NO_FIGURE;
    c->trellis = c->nonlinear = c->shaping = c->precoding = c->preemph = ST_NO_FIGURE;
}

static void coding(st_coding_t *o, const v90m_coding *c)
{
    o->carrier_x10 = c->carrier_hz10;
    o->trellis = s16(c->trellis); o->nonlinear = s16(c->nonlinear); o->shaping = s16(c->shaping);
    o->precoding = s16(c->precoding); o->preemph = s16(c->preemph);
}

static void no_snap(st_snap_t *p)
{
    int i;
    memset(p, 0, sizeof *p);
    no_coding(&p->down); no_coding(&p->up);
    p->pwr_red = p->level_x10 = p->snr_x10 = p->rtd_ms = p->near_x10 = p->far_x10 = p->carrier_off_x100 = ST_NO_FIGURE;
    p->clock_x10 = ST_NO_FIGURE;
    for (i = 0; i < ST_TONES; i++) p->tone_x10[i] = ST_NO_FIGURE;
}

void linerep_start(linerep_t *l, st_report_t *r, status_t *s, int tx_level, int v90_level, int down_max)
{
    int i;
    memset(l, 0, sizeof *l);
    memset(r, 0, sizeof *r);
    memset(&s->live, 0, sizeof s->live);
    rating_start(&l->rater, s->rating);
    l->down_max = down_max > 0 ? (uint32_t)down_max : UINT32_MAX;
    no_snap(&r->first); no_snap(&r->last);
    for (i = 0; i < ST_TONES; i++) r->tone_snr_x10[i] = ST_NO_FIGURE;
    l->tx_level = r->tx_level = tx_level;
    l->v90_level = v90_level;
}

static void count(st_range_t *v, int x)
{
    if (x == ST_NO_FIGURE) return;
    if (!v->n || x < v->min) v->min = (int16_t)x;
    if (!v->n || x > v->max) v->max = (int16_t)x;
    v->sum += x;
    v->n++;
}

static void bands(linerep_t *l, st_report_t *r, const uint8_t *rx, const uint8_t *tx)
{
    int i;
    l->rx_n++;
    for (i = 0; i < ST_BANDS; i++) {
        l->rx_sum[i] += rx[i];
        r->rx_avg[i] = (uint8_t)((l->rx_sum[i] + l->rx_n / 2) / l->rx_n);
        if (!r->have_bands || rx[i] < r->rx_lo[i]) r->rx_lo[i] = rx[i];
        if (!r->have_bands || rx[i] > r->rx_hi[i]) r->rx_hi[i] = rx[i];
    }
    memcpy(r->rx_last, rx, sizeof r->rx_last);
    memcpy(r->tx_last, tx, sizeof r->tx_last);
    r->have_bands = 1;
}

/* the oldest n waiting seconds count */
static void release(linerep_t *l, st_report_t *r, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        count(&r->level, l->hold[i].level); count(&r->snr, l->hold[i].snr);
        if (l->hold[i].have) bands(l, r, l->hold[i].rx, l->hold[i].tx);
    }
    l->held -= n;
    memmove(l->hold, l->hold + n, (size_t)l->held * sizeof l->hold[0]);
}

/* what the modem says of the link now, data moving */
static void snapshot(st_report_t *r, const dce_t *d, const dce_status_t *ds)
{
    st_snap_t *p = &r->last;
    v90m_status s;
    v90m_line n;
    int i;
    p->down_bps = (uint32_t)ds->bitrate; p->up_bps = (uint32_t)ds->rx_bitrate;
    p->rtd_ms = ds->rtd > 0 ? s16((ds->rtd + 4) / 8) : ST_NO_FIGURE;
    if (v90m_get_status(d->modem, &s, sizeof s) >= 0) {
        p->down_sym = s16(s.tx_sym_rate); p->up_sym = s16(s.rx_sym_rate);
        p->near_x10 = s.echo.near_loss_db10 >= 0 ? s16(s.echo.near_loss_db10) : ST_NO_FIGURE;
        p->far_x10 = s.echo.far_loss_db10 >= 0 ? s16(s.echo.far_loss_db10) : ST_NO_FIGURE;
    }
    if (v90m_get_line(d->modem, &n, sizeof n) >= 0) {
        coding(&p->down, &n.tx); coding(&p->up, &n.rx);
        p->pwr_red = s16(n.tx_pwr_red);
        p->clock_x10 = n.clock_ppm10;
        p->carrier_off_x100 = s16(n.carrier_hz100);
        if (n.probed)
            for (i = 0; i < ST_TONES; i++) { p->tone_x10[i] = n.probe_dbm10[i]; r->tone_snr_x10[i] = n.probe_snr10[i]; }
    }
}

static void widen(uint32_t *lo, uint32_t *hi, uint32_t v)
{
    if (!v) return;
    if (!*lo || v < *lo) *lo = v;
    if (v > *hi) *hi = v;
}

/* the counts, of a call in progress or ended */
static void counts(st_report_t *r, const dce_t *d, const dce_status_t *ds)
{
    dce_shifts_t k;
    dce_stop_t stop[DCE_STOP_LOG];
    v90m_ec_status v;
    unsigned n, total;
    int i;
    /* a speed can hold for less than a second, so each stop's new one counts too */
    n = dce_stop_log(d, stop, DCE_STOP_LOG, &total);
    while (n--) {
        widen(&r->down_min, &r->down_max, (uint32_t)stop[n].tx_after);
        widen(&r->up_min, &r->up_max, (uint32_t)stop[n].rx_after);
    }
    dce_get_shifts(d, &k);
    for (i = 0; i < ST_SHIFT_KINDS; i++) { r->shift_ours[i] = k.ours[i]; r->shift_far[i] = k.far_[i]; }
    r->shift_unfinished = k.unfinished;
    r->retrain_ours = k.retrain_ours; r->retrain_far = k.retrain_far;
    if (ds->ec_protocol == V90M_EC_PROTO_LAPM) r->protocol = ST_V42_LAPM;
    else if (ds->ec_protocol == V90M_EC_PROTO_MNP) r->protocol = ST_V42_MNP;
    else { r->protocol = ST_V42_OFF; return; }
    v90m_ec_get_status(d->v42, &v);
    r->block_tx = (uint16_t)v.n401_tx; r->block_rx = (uint16_t)v.n401_rx;
    r->window_tx = (uint16_t)v.k_tx; r->window_rx = (uint16_t)v.k_rx;
    r->blocks_tx = (uint32_t)v.tx_i; r->blocks_again = (uint32_t)v.tx_i_retx;
    r->blocks_rx = (uint32_t)v.rx_i; r->blocks_dropped = (uint32_t)v.rx_i_dropped;
    r->rej_tx = (uint32_t)v.tx_rej; r->rej_rx = (uint32_t)v.rx_rej; r->timeouts = (uint32_t)v.t401_expiries;
    r->compressed = ds->agreed_alg != V90M_EC_COMP_NONE;
    r->comp_in = (uint32_t)v.comp_in; r->comp_out = (uint32_t)v.comp_out;
    r->decomp_in = (uint32_t)v.decomp_in; r->decomp_out = (uint32_t)v.decomp_out;
    r->id_len = v90m_ec_get_remote_id(d->v42, r->id, sizeof r->id);
    if (r->id_len < 0) r->id_len = 0;
}

/* the finished measurements to the page's copy, and the next ones begun */
static void levels(linerep_t *l, st_live_t *v, int moving)
{
    v->have_rx = moving && l->rx.done; v->have_tx = moving && l->tx.done;
    if (!moving) {
        v90m_levels_stop(&l->rx); v90m_levels_stop(&l->tx);
        l->rx.done = l->tx.done = 0;
        return;
    }
    memcpy(v->rx, l->rx.lvl, sizeof v->rx);
    memcpy(v->tx, l->tx.lvl, sizeof v->tx);
    v90m_levels_start(&l->rx, LINEREP_WINDOWS);
    v90m_levels_start(&l->tx, LINEREP_WINDOWS);
}

/* the ratings from the report as it now stands */
static void rate(linerep_t *l, const st_report_t *r, uint8_t *rating, st_mod_t modulation)
{
    const st_snap_t *p = &r->last;
    rating_in_t v;
    if (!r->valid) return;
    v.modulation = modulation;
    v.down_bps = p->down_bps; v.up_bps = p->up_bps; v.down_max = l->down_max;
    v.steady = r->steady;
    v.level_x10 = p->level_x10; v.snr_x10 = p->snr_x10; v.near_x10 = p->near_x10; v.far_x10 = p->far_x10;
    v.loss_x10 = report_tone(p, TONE_3000); v.rtd_ms = p->rtd_ms;
    v.blocks = r->blocks_tx + r->blocks_rx; v.blocks_bad = r->blocks_again + r->blocks_dropped;
    v.retrains = r->retrain_ours + r->retrain_far - l->startup_retrains;
    v.shifts_down = r->shift_ours[ST_SHIFT_DOWN] + r->shift_far[ST_SHIFT_DOWN];
    rating_second(&l->rater, rating, &v);
}

void linerep_second(linerep_t *l, st_report_t *r, status_t *s, const dce_t *d, const dce_status_t *ds, int level_x10,
                    st_mod_t modulation)
{
    uint32_t ms = d->modem ? dce_moving_ms(d) : 0;
    int up = ds->state == DCE_NEGOTIATING || ds->state == DCE_ONLINE;
    r->steady = 0;
    levels(l, &s->live, up && ms > 0);
    if (!up) return;
    counts(r, d, ds);
    if (!ms) { rate(l, r, s->rating, modulation); return; }
    if (!r->valid) l->startup_retrains = r->retrain_ours + r->retrain_far;
    r->valid = 1;
    r->tx_most = modulation == ST_MOD_V90 || modulation == ST_MOD_V92;
    r->tx_level = r->tx_most ? l->v90_level : l->tx_level;
    snapshot(r, d, ds);
    widen(&r->down_min, &r->down_max, r->last.down_bps);
    widen(&r->up_min, &r->up_max, r->last.up_bps);
    if (ms >= 2000) {
        r->steady = 1;
        r->last.level_x10 = s16(level_x10);
        r->last.snr_x10 = ds->snr_db10 >= 0 ? s16(ds->snr_db10) : ST_NO_FIGURE;
        if (l->held == LINEREP_HOLD) release(l, r, 1);
        l->hold[l->held].level = r->last.level_x10;
        l->hold[l->held].snr = r->last.snr_x10;
        l->hold[l->held].have = s->live.have_rx && s->live.have_tx;
        memcpy(l->hold[l->held].rx, s->live.rx, sizeof l->hold[0].rx);
        memcpy(l->hold[l->held].tx, s->live.tx, sizeof l->hold[0].tx);
        l->held++;
    } else if (l->held) {
        l->held--;
        release(l, r, l->held);
    }
    if (!r->complete) {
        r->first = r->last;
        r->complete = r->steady && ds->state == DCE_ONLINE;
    }
    rate(l, r, s->rating, modulation);
}

void linerep_end(linerep_t *l, st_report_t *r, status_t *s, const dce_t *d, const dce_status_t *ds)
{
    v90m_levels_stop(&l->rx); v90m_levels_stop(&l->tx);
    l->held = 0;
    memset(&s->live, 0, sizeof s->live);
    rating_start(&l->rater, s->rating);
    r->steady = 0;
    if (r->valid) counts(r, d, ds);
}
