/* Ringing with caller ID: see ringout.h. The times before the first ring are
 * those of EN 300 659-1 6.1.2, the time after it that of 6.1.1. */
#include <string.h>
#include "ringout.h"

#define MS(x)       ((int32_t)(x) * 8)
#define ANSWER_MS   200         /* the loop closed this long is an answer */
#define AFTER_MS    700         /* end of the first ring to data: 500 to 2000 ms */
#define BEFORE_MS   300         /* data to first ring: 200 to 500 ms */
#define PULSE_MS    250         /* the ring pulse: 200 to 300 ms */
#define PULSE_GAP   650         /* it to the data: 500 to 800 ms */
#define TONE_GAP    100         /* alert tone to data: 45 to 500 ms */
#define REVERSED_MS 150         /* reversal to alert tone: at least 100 ms */
#define RESUME_MS   1000        /* a loop opened again to the next ring */
#define PLAIN_MS    500         /* idle line to digits that nothing comes before */
#define LINE_MS     300         /* reversal to digits: Sweden at least 200 ms */
/* NTT's technical reference for the telephone service, 4.2.4 */
#define NTT_RING    500         /* the signal for the telephone: ringing this long, pauses as long */
#define NTT_WAIT    6000        /* for the telephone to close the loop, then it rings without data */
#define NTT_CLOSED  100         /* the loop closed this long is a telephone that waits for data */
#define NTT_GAP     300         /* then to the data: 100 to 3000 ms */
#define NTT_OPEN    300         /* the loop open this long: the data has arrived */
#define NTT_END     7000        /* the end of the data to the open loop */

enum { QUIET, RING, INFO, ALERT };
typedef struct { uint8_t what, line; int16_t ms; } step_t;
#define R RINGOUT_REVERSED
#define H RINGOUT_ONHOOK
/* before the first ring; ends with ms 0 */
static const step_t pulse[] = { { RING, 0, PULSE_MS }, { QUIET, H, PULSE_GAP }, { INFO, H, 1 }, { QUIET, 0, BEFORE_MS }, { 0, 0, 0 } };
static const step_t alert[] = { { QUIET, H, 100 }, { ALERT, H, 1 }, { QUIET, H, TONE_GAP }, { INFO, H, 1 }, { QUIET, 0, BEFORE_MS }, { 0, 0, 0 } };
static const step_t reversal[] = { { QUIET, R | H, REVERSED_MS }, { ALERT, R | H, 1 }, { QUIET, R | H, TONE_GAP }, { INFO, R | H, 1 },
                                   { QUIET, 0, BEFORE_MS }, { 0, 0, 0 } };
static const step_t line[] = { { QUIET, R | H, LINE_MS }, { INFO, R | H, 1 }, { QUIET, 0, BEFORE_MS }, { 0, 0, 0 } };
static const step_t plain[] = { { QUIET, H, PLAIN_MS }, { INFO, H, 1 }, { QUIET, 0, BEFORE_MS }, { 0, 0, 0 } };
#undef R
#undef H
/* NULL: after the first ring, or a way of its own (CID_NTT) */
static const step_t *const before[CID_FORMATS] = {
    [CID_ETSI_PULSE] = pulse, [CID_ETSI_TONE] = alert, [CID_ETSI_REVERSAL] = reversal, [CID_DTMF] = line, [CID_BT] = reversal,
    [CID_DTMF_TONE] = alert, [CID_DTMF_REVERSAL_TONE] = reversal, [CID_DTMF_PULSE] = pulse, [CID_DENMARK] = plain,
    [CID_DENMARK_REVERSAL] = line, [CID_SWEDEN] = line, [CID_BRAZIL] = plain,
};

static void signal(ringout_t *r, int what)
{
    if (what == ALERT) cid_tx_alert(&r->tx, r->cfg.tone_amp);
    else cid_tx_info(&r->tx, r->cfg.format, &r->cfg.who, r->cfg.data_amp, r->cfg.digit_amp);
}

void ringout_start(ringout_t *r, const ringout_cfg *cfg)
{
    memset(r, 0, sizeof *r);
    r->cfg = *cfg;
    if (r->cfg.rings < 1) r->cfg.rings = 1;
    if (r->cfg.rings > RINGOUT_RINGS_MAX) r->cfg.rings = RINGOUT_RINGS_MAX;
    r->said = cfg->format <= CID_OFF || cfg->format >= CID_FORMATS;
    r->state = RINGOUT_RINGING;
}

/* the caller ID before the first ring: 1 while it lasts */
static int prelude(ringout_t *r, int16_t *out)
{
    const step_t *s;
    if (r->said || !(s = before[r->cfg.format])) return 0;
    for (s += r->step; s->ms; s++, r->step++, r->left = 0) {
        if (s->what == QUIET || s->what == RING) {
            if (r->left >= MS(s->ms)) continue;
            r->left++;
            r->line = s->what == RING ? RINGOUT_RING : s->line;
            return 1;
        }
        if (!r->left) { signal(r, s->what); r->left = 1; }
        if (cid_tx_tick(&r->tx, out)) { r->line = s->line; return 1; }
    }
    r->said = 1; r->left = 0;
    return 0;
}

/* NTT: the line reversed and short rings until the telephone closes the loop,
 * the data, and the loop open again. 1 while it lasts. */
static int ntt(ringout_t *r, int closed, int16_t *out)
{
    if (!r->step) {
        if (closed) {
            if (++r->off_hook < MS(NTT_CLOSED)) return 1;
            r->step = 1; r->left = r->off_hook = 0;
            signal(r, INFO);
            return 1;
        }
        r->off_hook = 0;
        if (r->left < MS(NTT_WAIT)) {
            /* silent for the last second: the ringing that follows is not taken for a short one */
            if (r->left < MS(NTT_WAIT - 1000) && r->left / MS(NTT_RING) & 1) r->line |= RINGOUT_RING;
            r->left++;
            return 1;
        }
    } else {
        if (r->left < MS(NTT_GAP) || !cid_tx_tick(&r->tx, out)) r->left++;
        r->off_hook = closed ? 0 : r->off_hook + 1;
        if (r->off_hook < MS(NTT_OPEN)) {
            if (r->left >= MS(NTT_GAP + NTT_END)) { r->state = RINGOUT_NO_ANSWER; r->line = 0; }
            return 1;
        }
        *out = 0;
    }
    r->said = 1; r->left = r->off_hook = 0;
    return 0;
}

int16_t ringout_tick(ringout_t *r, int closed)
{
    int32_t on = MS(r->cfg.eu ? 1000 : 2000), period = on + MS(4000);
    int16_t out = 0;
    r->line = 0;
    if (r->state != RINGOUT_RINGING) return 0;
    if (r->cfg.format == CID_NTT) {
        /* reversed until the answer */
        r->line = RINGOUT_REVERSED;
        if (!r->said && ntt(r, closed, &out)) return out;
    }
    if (closed) {
        if (!r->off_hook) {
            /* the line falls silent; if it opens again the next ring comes soon */
            r->said = 1;
            r->left = period - MS(RESUME_MS);
        }
        if (++r->off_hook >= MS(ANSWER_MS)) { r->state = RINGOUT_ANSWERED; r->line = 0; }
        return 0;
    }
    r->off_hook = 0;
    if (prelude(r, &out)) return out;
    if (r->left >= period) r->left = 0;
    if (r->left == 0) r->rung++;
    if (r->left < on) r->line |= RINGOUT_RING;
    else if (r->rung >= r->cfg.rings && r->said) { r->state = RINGOUT_NO_ANSWER; r->line = 0; return 0; }
    else if (!r->said) {
        int32_t at = r->left - on;
        r->line = RINGOUT_ONHOOK;
        if (at == MS(AFTER_MS)) signal(r, INFO);
        if (at >= MS(AFTER_MS) && !cid_tx_tick(&r->tx, &out)) { r->said = 1; r->line = 0; }
    }
    r->left++;
    return out;
}
