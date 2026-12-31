/* The calling tone by blocks of 10 ms: 1100 and 2100 Hz are 11 and 21 periods
 * of it, so each is zero in the other's sum, as are 1000, 1300 and 1800 Hz. A
 * block has the tone when most of what is not 2100 Hz is 1100 Hz. How far the
 * tone turns from one block to the next, over the whole burst, is its
 * frequency: 3.6 degrees for each hertz above 1100.
 *
 * The flags by halves of a bit of 300 bit/s, 13.3 samples: which of V.21's two
 * frequencies the last two of them have. A flag, 01111110, is a one for 12
 * halves and a zero for 4 when flags follow each other. */
#include <string.h>
#include "cngdet.h"

#define BLOCK      80
#define FLOOR      (40 * 126 * 126)     /* a block's energy at -45 dBm0 */
#define PART_NUM   7                    /* the tone's part of the energy: 7/20 */
#define PART_DEN   20
#define MISS_MAX   3                    /* blocks without the tone within a burst: a reversal of our answer tone */
/* in blocks: 425 to 575 ms, and what the blocks' edges add */
#define ON_MIN     41
#define ON_MAX     60
#define CUT_MIN    10                   /* a burst that our answer tone cut short */
#define DATA_MIN   20                   /* a data modem's tone, 200 ms */
#define FLAGS_MIN  8                    /* 213 ms of T.30's preamble of 850 ms or more */

enum { CNG, ANS, DATA };
static const uint8_t hundreds[5] = { 11, 21, 10, 13, 18 };      /* hertz of the sums */

/* one period of a sine in 80 steps, 1.0 = 32767 */
static const int16_t sine[BLOCK] = {
         0,   2571,   5126,   7649,  10126,  12539,  14876,  17121,  19260,  21280,
     23170,  24916,  26509,  27938,  29196,  30273,  31163,  31862,  32364,  32666,
     32767,  32666,  32364,  31862,  31163,  30273,  29196,  27938,  26509,  24916,
     23170,  21280,  19260,  17121,  14876,  12539,  10126,   7649,   5126,   2571,
         0,  -2571,  -5126,  -7649, -10126, -12539, -14876, -17121, -19260, -21280,
    -23170, -24916, -26509, -27938, -29196, -30273, -31163, -31862, -32364, -32666,
    -32767, -32666, -32364, -31862, -31163, -30273, -29196, -27938, -26509, -24916,
    -23170, -21280, -19260, -17121, -14876, -12539, -10126,  -7649,  -5126,  -2571
};

void cngdet_init(cngdet_t *d) { memset(d, 0, sizeof *d); }

static int64_t mag(int64_t v) { return v < 0 ? -v : v; }

/* the sums are the product over 4096: 80 samples of 16 bits fit */
static void mix(int32_t s[2], int32_t x, int at)
{
    s[0] += x * sine[at] >> 12;
    s[1] += x * sine[at < BLOCK / 4 ? at + 3 * BLOCK / 4 : at - BLOCK / 4] >> 12;
}

/* the burst's turn is steady and that of 1100 +-45 Hz */
static int steady(const cngdet_t *d)
{
    int64_t a = d->turn_i, b = d->turn_q, p = d->power;
    while (p >= 1 << 14) { a /= 2; b /= 2; p /= 2; }
    if (16 * (a * a + b * b) < 9 * p * p) return 0;             /* three quarters of it turn alike */
    /* A tone off 1100 Hz is seen in part: 0.6 of its power at 38 Hz, and about
     * 0.772 + 0.228 cos(turn) at any turn. 0.7 of all that was heard, but
     * for 2100 Hz, has to be the tone: two tones of one level are not it. */
    if (1000 * d->tone * p < 7 * d->rest / 10 * (772 * p + 228 * a)) return 0;
    /* 45 Hz are 162 degrees, 18 short of a half turn: tan 18 is 0.325 */
    return a >= 0 || 1000 * mag(b) >= 325 * -a;
}

/* A burst is over, miss blocks ago. A right one is between silences: V.21 data
 * whose bits alternate is near 1100 Hz too, but its carrier goes on. */
static int burst_over(cngdet_t *d)
{
    d->on = 0;
    if (4 * (d->before > d->after ? d->before : d->after) * d->len > d->rest) return 0;
    if (d->len < (d->ours_len > d->miss ? CUT_MIN : ON_MIN) || d->len > ON_MAX || !steady(d)) return 0;
    d->held = 1; d->data_len = 0;
    return CNGDET_TONE;
}

static int block(cngdet_t *d)
{
    /* half the block times the amplitude; squared and over 40, its energy */
    int32_t i = d->sum[CNG][0] >> 3, q = d->sum[CNG][1] >> 3;
    int64_t e[5], rest = d->energy;
    int k, there;
    for (k = 0; k < 5; k++) { int64_t a = d->sum[k][0] >> 3, b = d->sum[k][1] >> 3; e[k] = (a * a + b * b) / 40; }
    rest -= e[ANS];
    if (d->held) {
        for (k = DATA; k < 5 && (e[k] < FLOOR || 2 * e[k] < rest); k++) ;
        d->data_len = k == 5 ? 0 : k == d->data ? d->data_len + 1 : 1;
        d->data = k;
        if (d->data_len >= DATA_MIN) d->held = 0;
    }
    there = e[CNG] >= FLOOR && e[CNG] * PART_DEN >= rest * PART_NUM;
    rest /= BLOCK;
    if (!there) {
        if (!d->miss || rest < d->after) d->after = rest;
        d->was[0] = d->was[1]; d->was[1] = rest;
        return d->on && ++d->miss > MISS_MAX ? burst_over(d) : 0;
    }
    if (!d->on) {
        d->on = 1; d->len = d->miss = 0; d->turn_i = d->turn_q = d->power = d->tone = d->rest = 0;
        d->before = d->was[0] < d->was[1] ? d->was[0] : d->was[1];
    }
    d->tone += e[CNG] / BLOCK; d->rest += rest;
    if (d->len && !d->miss) {
        d->turn_i += (int64_t)i * d->pi + (int64_t)q * d->pq;
        d->turn_q += (int64_t)q * d->pi - (int64_t)i * d->pq;
        d->power += ((int64_t)i * i + (int64_t)q * q + (int64_t)d->pi * d->pi + (int64_t)d->pq * d->pq) / 2;
    }
    if (d->len <= ON_MAX) d->len += d->miss + 1;
    d->miss = 0;
    d->pi = i; d->pq = q;
    return 0;
}

/* a half of a bit is over; the eighth flag in a row */
static int half_bit(cngdet_t *d)
{
    int64_t p[2], e = d->henergy[0] + d->henergy[1];
    int k, bit, was = d->flags;
    for (k = 0; k < 2; k++) {
        int64_t i = (d->hsum[0][k][0] + d->hsum[1][k][0]) >> 3, q = (d->hsum[0][k][1] + d->hsum[1][k][1]) >> 3;
        p[k] = (i * i + q * q) / 13;                    /* the energy of 26 samples of it */
    }
    memcpy(d->hsum[0], d->hsum[1], sizeof d->hsum[0]); memset(d->hsum[1], 0, sizeof d->hsum[1]);
    d->henergy[0] = d->henergy[1]; d->henergy[1] = 0;
    bit = p[0] > p[1];
    if (e < FLOOR / 3 || 2 * p[!bit] < e) { d->run = d->ones = d->flags = 0; return 0; }
    if (bit == d->bit) { d->run++; return 0; }
    if (bit) {                                          /* the zeros are over */
        int whole = d->ones + d->run;
        d->flags = d->run >= 2 && d->run <= 6 && whole >= 15 && whole <= 17 ? d->flags + 1 : 0;
    } else d->ones = d->run;
    d->bit = bit; d->run = 1;
    return d->flags == FLAGS_MIN && was < FLAGS_MIN ? CNGDET_FLAGS : 0;
}

int cngdet_tick(cngdet_t *d, int16_t x, int ours)
{
    static const uint8_t halves[3] = { 13, 14, 13 };
    int k, hit = 0;
    for (k = 0; k < (d->held ? 5 : DATA); k++) {
        mix(d->sum[k], x, d->at[k]);
        d->at[k] = (uint8_t)(d->at[k] + hundreds[k] < BLOCK ? d->at[k] + hundreds[k] : d->at[k] + hundreds[k] - BLOCK);
    }
    for (k = 0; k < 2; k++) {
        int next = d->hat[k] + 33 + 4 * k;
        mix(d->hsum[1][k], x, d->hat[k] / 2);
        d->hat[k] = (uint8_t)(next < 2 * BLOCK ? next : next - 2 * BLOCK);
    }
    d->energy += (int32_t)x * x; d->henergy[1] += (int32_t)x * x;
    if (++d->hn == halves[d->third]) { hit = half_bit(d); d->hn = 0; d->third = d->third == 2 ? 0 : d->third + 1; }
    if (++d->n < BLOCK) return hit;
    d->ours_len = !ours ? 0 : d->ours_len < ON_MAX ? d->ours_len + 1 : ON_MAX;
    hit |= block(d);
    memset(d->sum, 0, sizeof d->sum); memset(d->at, 0, sizeof d->at);
    d->n = 0; d->energy = 0;
    return hit;
}
