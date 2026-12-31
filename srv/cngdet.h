/* What a calling fax machine sends before T.30's procedure begins:
 *   - its calling tone, CNG (T.30, 4.2): 1100 Hz +-38 Hz, 0.5 s on and 3 s
 *     off, each time +-15 %. One burst is enough: the caller stops it when it
 *     hears an answer tone, and may cut the burst under way (V.25, 3.9 and
 *     Figure 1). A burst that ends while our answer tone is on may therefore be
 *     short, from about 100 ms on; any other has to be whole.
 *   - the flags of T.30's preamble (5.3.1) in V.21's channel No. 2.
 * After a calling tone it listens for a data modem's steady tone too: V.25's
 * 1300 Hz, V.21's 980 Hz and V.32's 1800 Hz take the calling tone back.
 *
 * What comes back of our own 2100 Hz is taken out of the comparison. Integer
 * only, 8 kHz, no allocation. */
#ifndef V90D_SRV_CNGDET_H
#define V90D_SRV_CNGDET_H
#include <stdint.h>

enum { CNGDET_TONE = 1, CNGDET_FLAGS = 2 };

typedef struct {
    int      held;                      /* a calling tone was heard, and no data modem since */
    /* the block under way: 80 samples, 10 ms */
    int      n;
    uint8_t  at[5];                     /* each tone's place in the table of a sine */
    int32_t  sum[5][2];                 /* the parts of 1100, 2100, 1000, 1300 and 1800 Hz */
    int64_t  energy;
    int      ours_len;                  /* blocks since our answer tone began, 0: it is off */
    int      data, data_len;            /* the data modem's tone heard last, and for how many blocks */
    /* the burst under way, in blocks */
    int      on, len, miss;
    int32_t  pi, pq;                    /* the 1100 Hz part of the block before */
    int64_t  turn_i, turn_q, power;     /* its turn from block to block, summed; its power */
    int64_t  tone, rest;                /* energy of the tone, and of all but 2100 Hz */
    int64_t  was[2];                    /* all but 2100 Hz in the last two blocks */
    int64_t  before, after;             /* the least of it in a block just before the burst, and since the tone was there last */
    /* flags: V.21's 1650 and 1850 Hz over the last two halves of a bit */
    int      hn, third;                 /* samples of the half under way; which of three it is */
    uint8_t  hat[2];                    /* places in the table, in halves of a step */
    int32_t  hsum[2][2][2];             /* [half][tone][part] */
    int64_t  henergy[2];
    int      bit, run, ones, flags;     /* the bit's value, for how many halves; the ones before the zero; flags in a row */
} cngdet_t;

void cngdet_init(cngdet_t *d);
/* One received sample; ours: our answer tone is on. CNGDET_TONE at the end of
 * a burst of the calling tone, CNGDET_FLAGS at the eighth flag in a row, or 0. */
int  cngdet_tick(cngdet_t *d, int16_t x, int ours);
#endif
