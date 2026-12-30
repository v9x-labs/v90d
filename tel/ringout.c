/* Ringing with caller ID: see ringout.h. The caller ID goes out after the
 * first ring at the time of EN 300 659-1 6.1.1. */
#include <string.h>
#include "ringout.h"

#define MS(x)       ((int32_t)(x) * 8)
#define ANSWER_MS   200         /* the loop closed this long is an answer */
#define AFTER_MS    700         /* end of the first ring to data: 500 to 2000 ms */
#define RESUME_MS   1000        /* a loop opened again to the next ring */

static void signal(ringout_t *r)
{
    uint8_t m[CID_MSG_MAX];
    cid_tx_data(&r->tx, r->cfg.format, m, cid_message(m, sizeof m, r->cfg.format, &r->cfg.who), r->cfg.data_amp);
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

int16_t ringout_tick(ringout_t *r, int closed)
{
    int32_t on = MS(r->cfg.eu ? 1000 : 2000), period = on + MS(4000);
    int16_t out = 0;
    r->line = 0;
    if (r->state != RINGOUT_RINGING) return 0;
    if (closed) {
        if (!r->off_hook) {
            /* the line falls silent; if it opens again the next ring comes soon */
            r->said = 1;
            r->left = period - MS(RESUME_MS);
        }
        if (++r->off_hook >= MS(ANSWER_MS)) r->state = RINGOUT_ANSWERED;
        return 0;
    }
    r->off_hook = 0;
    if (r->left >= period) r->left = 0;
    if (r->left == 0) r->rung++;
    if (r->left < on) r->line = RINGOUT_RING;
    else if (r->rung >= r->cfg.rings && r->said) { r->state = RINGOUT_NO_ANSWER; return 0; }
    else if (!r->said) {
        int32_t at = r->left - on;
        r->line = RINGOUT_ONHOOK;
        if (at == MS(AFTER_MS)) signal(r);
        if (at >= MS(AFTER_MS) && !cid_tx_tick(&r->tx, &out)) { r->said = 1; r->line = 0; }
    }
    r->left++;
    return out;
}
