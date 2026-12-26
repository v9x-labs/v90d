/* The line report of the call in progress (cfg/status.h, st_report_t), taken
 * from its modem once a second, and the live levels of the page's graph.
 *
 * Least, average and greatest of the received level and of the SNR count the
 * seconds in which data moved from their beginning to their end, but not the
 * first second after a start, a retrain or a change of speed. The newest
 * LINEREP_HOLD seconds wait: they count once data has gone on past them. When
 * data comes back after a stop they count but for the last one, which may
 * hold the silence that begins a retrain; when the call ends all of them are
 * dropped, since they may hold the end of the caller's signal.
 *
 * The levels of both signals are measured once a second in data mode; the
 * call keeps the newest set and the range of the received one, which wait and
 * are dropped in the same way. */
#ifndef V90D_LINEREP_H
#define V90D_LINEREP_H
#include <stdint.h>
#include "status.h"
#include "rating.h"
#include "dce.h"

/* The modem gives up on a far signal that has gone after 2.5 s. */
#define LINEREP_HOLD   3
#define LINEREP_WINDOWS 4      /* of 32 ms, a measurement of the levels */

typedef struct {
    struct { int16_t level, snr; uint8_t have, rx[ST_BANDS], tx[ST_BANDS]; } hold[LINEREP_HOLD];
    int           held;
    v90m_levels_t rx, tx;
    uint32_t      rx_sum[ST_BANDS], rx_n;  /* the counted seconds' levels, for the average */
    int           tx_level, v90_level; /* the port's settings, dBm0 */
    uint32_t      down_max;            /* the port's highest speed towards the caller, bit/s */
    uint32_t      startup_retrains;    /* before data first moved: not rated */
    rater_t       rater;
} linerep_t;

/* a call begins; tx_level and v90_level (dBm0) and down_max (bit/s) are the
 * port's settings. s is where the ratings and the live levels go. */
void linerep_start(linerep_t *l, st_report_t *r, status_t *s, int tx_level, int v90_level, int down_max);
/* a second of the call has passed: level_x10 is its received level in 0.1
 * dBm0, or ST_NO_FIGURE; modulation the call's */
void linerep_second(linerep_t *l, st_report_t *r, status_t *s, const dce_t *d, const dce_status_t *ds, int level_x10,
                    st_mod_t modulation);
/* the call has ended: the counts as they stand now */
void linerep_end(linerep_t *l, st_report_t *r, status_t *s, const dce_t *d, const dce_status_t *ds);
/* a sample of the call: received, and the codeword sent. The sent signal is
 * measured after the received one, so that at most one window ends in a
 * sample. */
static inline void linerep_sample(linerep_t *l, int16_t rx, uint8_t tx, int alaw)
{
    if (l->rx.left) v90m_levels_put(&l->rx, &rx, 1);
    else if (l->tx.left) {
        int16_t x = v90m_g711_decode(alaw, tx);
        v90m_levels_put(&l->tx, &x, 1);
    }
}

#endif
