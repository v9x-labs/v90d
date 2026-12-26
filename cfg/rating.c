/* The ratings of the line values. See rating.h. */
#include <string.h>
#include "rating.h"
#include "report.h"

typedef char rating_same[(int)RT_COUNT == ST_RATINGS ? 1 : -1];

const char *const rating_name[RATE_POOR + 1] = { "", "good", "fair", "poor" };

#define ANY (-1)
/* `cell` is the row of the page (report.h) that has the value. The limits
 * good and fair are the last figures that still are; what is beyond fair is
 * poor. `up` is 1 where a higher figure is better. Without a unit, `words`
 * has the three limits. */
static const struct {
    int8_t cell, up;
    uint16_t good, fair;
    const char *unit, *text, *words;
} row[RT_COUNT] = {
    [RT_LINE]     = { ANY, 0, 0, 0, NULL,
        "Follows the worst of downstream speed, noise, line response, block errors, retrains and speed drops.",
        "all of them good|at least one fair|at least one poor" },
    [RT_DOWN]     = { RC_DOWN, 1, 40000, 0, " bit/s",
        "Noise on the line or a second conversion to analogue on the way lowers it.", NULL },
    [RT_RTD]      = { RC_RTD, 0, 50, 300, " ms",
        "Time for a signal to reach the other modem and come back. Long delays make typing and games feel slow.", NULL },
    /* below 0 dBm0; louder than 9 below is fair */
    [RT_LEVEL]    = { RC_LEVEL, 0, 25, 35, NULL, "How loud the caller arrives. Closer to 0 is louder.",
        "-9 to -25 dBm0|-25 to -35, or louder than -9|under -35 dBm0" },
    [RT_SNR]      = { RC_SNR, 1, 34, 25, " dB",
        "How far the signal stands above the noise. Higher is better, and it decides the speed. "
        "When it is low, check the cable, the plugs and other phones on the line.", NULL },
    /* the near echo; the far one's limits are FAR_GOOD and FAR_FAIR */
    [RT_ECHO]     = { RC_ECHO, 1, 12, 6, NULL,
        "How much weaker our own signal is when it comes back. Higher is better. Modems cancel echo, so it matters only on weak lines.",
        "near 12, far 30 dB and up|near 6, far 20 dB and up|below that" },
    [RT_RESP]     = { RC_RESP, 0, 5, 8, " dB down",
        "How much weaker 3000 Hz arrives than the strongest tone. Above 3400 Hz phone ports filter, which is not rated.", NULL },
    [RT_BLOCKS]   = { RC_BLOCKS, 0, 1, 5, " %", "Share of blocks sent again or dropped in the last minute.", NULL },
    [RT_RETRAINS] = { RC_RETRAINS, 0, 0, 1, NULL, "The modems stopped the data and measured the line again. Those before data began do not count.",
        "none|1 in 10 minutes|more" },
    [RT_SHIFTS]   = { RC_SHIFTS, 0, 0, 2, NULL, "Changes of speed during the call. Only shifts down count.",
        "none down|1 or 2 down in 10 minutes|more" },
};
#define LOUD     9
#define FAR_GOOD 30
#define FAR_FAIR 20

const char *rating_key(int which) { return which == RT_LINE ? "line" : report_key[row[which].cell]; }
const char *rating_label(int which) { return which == RT_LINE ? "Line" : report_label[row[which].cell]; }

/* the modulations whose speed towards the caller is sent as PCM codewords */
static int pcm(st_mod_t m) { return m == ST_MOD_V90 || m == ST_MOD_V92 || m == ST_MOD_X2 || m == ST_MOD_K56FLEX; }

/* The limits of the SNR, dB; 0 when it is not rated. V.34, and the V.34
 * upstream of V.90, x2 and K56flex, take the speed from the SNR, so the SNR
 * itself is rated. V.22bis has a fixed speed: there it is rated by the margin
 * over what the speed needs, 6 dB for good and 3 for fair. */
static int snr_limits(st_mod_t m, uint32_t up_bps, int *good, int *fair)
{
    int need = up_bps > 1200 ? 20 : 13;
    *good = row[RT_SNR].good; *fair = row[RT_SNR].fair;
    if (m == ST_MOD_V34 || (pcm(m) && m != ST_MOD_V92)) return 1;
    if (m != ST_MOD_V22BIS && m != ST_MOD_V22 && m != ST_MOD_BELL212A) return 0;
    *good = need + 6; *fair = need + 3;
    return 1;
}

/* v in tenths of the limits' unit */
static int rate(int v, int good, int fair, int up)
{
    if (up) return v >= 10 * good ? RATE_GOOD : v >= 10 * fair ? RATE_FAIR : RATE_POOR;
    return v <= 10 * good ? RATE_GOOD : v <= 10 * fair ? RATE_FAIR : RATE_POOR;
}
static int by_row(int which, int v) { return rate(v, row[which].good, row[which].fair, row[which].up); }

/* the average of one ring's figures; ST_NO_FIGURE with fewer than five */
static int average(const rater_t *t, int ring)
{
    int i, n = 0, sum = 0;
    for (i = 0; i < t->n; i++)
        if (t->ring[ring][i] != ST_NO_FIGURE) { sum += t->ring[ring][i]; n++; }
    return n < 5 ? ST_NO_FIGURE : (sum + (sum < 0 ? -n : n) / 2) / n;
}

/* events of a call this long against the most in ten minutes, a shorter call
 * counting as ten minutes */
static int by_count(int which, uint32_t events, uint32_t seconds)
{
    uint32_t s = seconds > 600 ? seconds : 600;
    if (!events) return RATE_GOOD;
    return (uint64_t)events * 600u <= (uint64_t)row[which].fair * s ? RATE_FAIR : RATE_POOR;
}

static void rate_all(const rater_t *t, const rating_in_t *v, uint8_t *r)
{
    int a, b, good, fair;
    /* the ring's oldest entry; 0 in the first minute */
    int oldest = (int)(t->seconds / 10 % RATING_TENS);
    uint32_t blocks = v->blocks - t->past[oldest], bad = v->blocks_bad - t->past_bad[oldest];
    memset(r, RATE_NONE, RT_COUNT);
    /* a port set to less than the limit says nothing of the line */
    if (pcm(v->modulation) && v->down_bps && v->down_max >= row[RT_DOWN].good)
        r[RT_DOWN] = v->down_bps >= row[RT_DOWN].good ? RATE_GOOD : RATE_FAIR;
    if (v->rtd_ms != ST_NO_FIGURE) r[RT_RTD] = (uint8_t)by_row(RT_RTD, 10 * v->rtd_ms);
    a = average(t, 0);
    if (a != ST_NO_FIGURE) r[RT_LEVEL] = (uint8_t)(a > -10 * LOUD ? RATE_FAIR : by_row(RT_LEVEL, -a));
    a = average(t, 1);
    if (a != ST_NO_FIGURE && snr_limits(v->modulation, v->up_bps, &good, &fair)) r[RT_SNR] = (uint8_t)rate(a, good, fair, 1);
    a = average(t, 2); b = average(t, 3);
    if (a != ST_NO_FIGURE) r[RT_ECHO] = (uint8_t)by_row(RT_ECHO, a);
    if (b != ST_NO_FIGURE && (b = rate(b, FAR_GOOD, FAR_FAIR, 1)) > r[RT_ECHO]) r[RT_ECHO] = (uint8_t)b;
    if (v->loss_x10 != ST_NO_FIGURE) r[RT_RESP] = (uint8_t)by_row(RT_RESP, -v->loss_x10);
    if (blocks >= 100)
        r[RT_BLOCKS] = (uint64_t)bad * 100u <= (uint64_t)row[RT_BLOCKS].good * blocks ? RATE_GOOD
                     : (uint64_t)bad * 100u <= (uint64_t)row[RT_BLOCKS].fair * blocks ? RATE_FAIR : RATE_POOR;
    if (t->seconds >= 10) {
        r[RT_RETRAINS] = (uint8_t)by_count(RT_RETRAINS, v->retrains, t->seconds);
        r[RT_SHIFTS] = (uint8_t)by_count(RT_SHIFTS, v->shifts_down, t->seconds);
    }
}

/* the values the line's rating follows, in the order they are named */
static const uint8_t counted[] = { RT_SNR, RT_RESP, RT_BLOCKS, RT_RETRAINS, RT_SHIFTS, RT_DOWN };

int rating_worst(const uint8_t *rating)
{
    size_t i;
    int w = -1;
    for (i = 0; i < sizeof counted; i++) {
        int r = rating[counted[i]];
        if ((r == RATE_FAIR || r == RATE_POOR) && (w < 0 || r > rating[w])) w = counted[i];
    }
    return w;
}

void rating_start(rater_t *t, uint8_t *rating)
{
    memset(t, 0, sizeof *t);
    memset(rating, RATE_NONE, RT_COUNT);
}

void rating_second(rater_t *t, uint8_t *rating, const rating_in_t *v)
{
    uint8_t now[RT_COUNT];
    size_t k;
    int i;
    t->seconds++;
    if (v->steady) {
        t->ring[0][t->at] = (int16_t)v->level_x10; t->ring[1][t->at] = (int16_t)v->snr_x10;
        t->ring[2][t->at] = (int16_t)v->near_x10; t->ring[3][t->at] = (int16_t)v->far_x10;
        t->at = (uint8_t)((t->at + 1) % RATING_AVERAGE);
        if (t->n < RATING_AVERAGE) t->n++;
    }
    rate_all(t, v, now);
    if (t->seconds % 10 == 9) {
        i = (int)(t->seconds / 10 % RATING_TENS);
        t->past[i] = v->blocks; t->past_bad[i] = v->blocks_bad;
    }
    for (i = RT_LINE + 1; i < RT_COUNT; i++) {
        t->held[i] = now[i] == rating[i] ? 0 : now[i] == t->next[i] ? (uint8_t)(t->held[i] + 1) : 1;
        t->next[i] = now[i];
        if (t->held[i] >= 5 || rating[i] == RATE_NONE) { rating[i] = now[i]; t->held[i] = 0; }
    }
    rating[RT_LINE] = RATE_NONE;
    for (k = 0; k < sizeof counted; k++)
        if (rating[counted[k]] > rating[RT_LINE]) rating[RT_LINE] = rating[counted[k]];
}

void rating_limits(sbuf_t *b, int which, st_mod_t modulation, uint32_t up_bps)
{
    const char *unit = row[which].unit;
    int good = row[which].good, fair = row[which].fair;
    if (!unit) { sb_puts(b, row[which].words); return; }
    if (which == RT_SNR) (void)snr_limits(modulation, up_bps, &good, &fair);
    if (row[which].up) {
        sb_i32(b, good); sb_puts(b, unit); sb_puts(b, " and up|");
        if (!fair) { sb_puts(b, "less|"); return; }
        sb_i32(b, fair); sb_puts(b, " to "); sb_i32(b, good); sb_puts(b, unit);
        sb_puts(b, "|under "); sb_i32(b, fair); sb_puts(b, unit);
    } else {
        sb_puts(b, "up to "); sb_i32(b, good); sb_puts(b, unit); sb_putc(b, '|');
        sb_i32(b, good); sb_puts(b, " to "); sb_i32(b, fair); sb_puts(b, unit);
        sb_puts(b, "|over "); sb_i32(b, fair); sb_puts(b, unit);
    }
}

void rating_text(sbuf_t *b, int which, st_mod_t modulation, uint32_t up_bps)
{
    sb_puts(b, row[which].text); sb_putc(b, '|');
    rating_limits(b, which, modulation, up_bps);
}
