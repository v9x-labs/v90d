/* STUB, replaced by libv90modem 0.8.11 (see spec_stub.h): delete with it.
 *
 * Naive on purpose, for the tests only: each 20 ms slice (160 samples) is
 * Hann-windowed and taken at the centre of each 62.5 Hz band by a direct
 * DFT. No libm: the few cosines and logarithms are worked out here. */
#include <string.h>
#include "spec_stub.h"

#ifdef V90D_SPEC_STUB              /* not once v90modem.h has the real helper */

#define SLICE   (8000 / V90M_SPEC_RATE)
#define PAIRS   8                   /* modems attached at a time */
#define RMS0    15770.0             /* the 0 dBm0 sine's RMS on the 16-bit scale */
#define PI      3.14159265358979323846

static struct { const v90m_t *m; v90m_spec_t *rx, *tx; } pairs[PAIRS];

/* cos and sin of x in [0, 2 pi) by their series, after halving x until it is small */
static void cos_sin(double x, double *c, double *s)
{
    double cc = 1, ss = 0, t, x2;
    int k, h = 0;
    while (x > 0.25) { x /= 2; h++; }
    x2 = x * x;
    for (k = 9, cc = 1, ss = 1; k >= 1; k--) {
        cc = 1 - x2 / ((2 * k - 1) * (2 * k)) * cc;
        ss = 1 - x2 / ((2 * k) * (2 * k + 1)) * ss;
    }
    ss *= x;
    while (h--) { t = 2 * ss * cc; cc = cc * cc - ss * ss; ss = t; }
    *c = cc; *s = ss;
}

/* 10 log10(x) for x > 0 */
static double db(double x)
{
    double e = 0, y, y2, sum = 0, term;
    int k;
    while (x >= 2) { x /= 2; e++; }
    while (x < 1) { x *= 2; e--; }
    y = (x - 1) / (x + 1); y2 = y * y; term = y;
    for (k = 1; k < 40; k += 2) { sum += term / k; term *= y2; }
    return 10.0 * (e * 0.69314718055994531 + 2 * sum) / 2.30258509299404568;
}

static void slice(v90m_spec_t *s)
{
    double w[SLICE];
    int b, k;
    for (k = 0; k < SLICE; k++) {
        double c, sn;
        cos_sin(2 * PI * k / SLICE, &c, &sn);
        w[k] = (0.5 - 0.5 * c) * s->pcm[k];
    }
    for (b = 0; b < V90M_SPEC_BANDS; b++) {
        double step_c, step_s, c = 1, sn = 0, re = 0, im = 0, p, lv;
        cos_sin(2 * PI * (b + 0.5) * 62.5 / 8000.0, &step_c, &step_s);
        for (k = 0; k < SLICE; k++) {
            double t;
            re += w[k] * c; im -= w[k] * sn;
            t = c * step_c - sn * step_s; sn = sn * step_c + c * step_s; c = t;
        }
        p = (re * re + im * im) * 16.0 / ((double)SLICE * SLICE) / 2.0;   /* (4 |X| / N)^2 / 2 */
        lv = p > 0 ? 2.0 * (db(p / (RMS0 * RMS0)) + 100.0) : 0;
        s->lvl[s->n][b] = (uint8_t)(lv <= 0 ? 0 : lv >= 200 ? 200 : (int)(lv + 0.5));
    }
    s->n++;
    s->fill = 0;
}

void v90m_spec_init(v90m_spec_t *s)
{
    memset(s, 0, sizeof *s);
    memset(s->lvl, 255, sizeof s->lvl);
}

void v90m_spec_put(v90m_spec_t *s, const int16_t *pcm, unsigned n)
{
    while (n-- && !s->frozen && s->n < V90M_SPEC_SLICES) {
        s->pcm[s->fill++] = *pcm++;
        if (s->fill == SLICE) slice(s);
    }
}

void v90m_spec_freeze(v90m_spec_t *s) { s->frozen = 1; }

int v90m_spec_attach(v90m_t *m, v90m_spec_t *rx, v90m_spec_t *tx)
{
    int i, free_at = -1;
    if (!m) return -1;
    for (i = 0; i < PAIRS; i++) {
        if (pairs[i].m == m) break;
        if (!pairs[i].m && free_at < 0) free_at = i;
    }
    if (i == PAIRS) {
        if (!rx && !tx) return 0;
        if (free_at < 0) return -1;
        i = free_at;
    }
    pairs[i].m = rx || tx ? m : NULL;
    pairs[i].rx = rx; pairs[i].tx = tx;
    return 0;
}

static void put_u16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

size_t v90m_spec_write(const v90m_spec_t *s, uint8_t *buf, size_t len)
{
    size_t body = (size_t)s->n * V90M_SPEC_BANDS;
    if (len < 14 + body) return 0;
    memcpy(buf, "V9SP", 4);
    buf[4] = 1; buf[5] = V90M_SPEC_BANDS; buf[6] = V90M_SPEC_RATE; buf[7] = 0;
    put_u16(buf + 8, s->n);
    put_u16(buf + 10, (unsigned)(s->start_ms & 0xffffu));
    put_u16(buf + 12, (unsigned)(s->start_ms >> 16));
    memcpy(buf + 14, s->lvl, body);
    return 14 + body;
}

void v90m_spec_stub_feed(const v90m_t *m, const int16_t *rx, const int16_t *tx, unsigned n)
{
    int i;
    for (i = 0; i < PAIRS; i++) {
        if (!m || pairs[i].m != m) continue;
        if (pairs[i].rx && rx) v90m_spec_put(pairs[i].rx, rx, n);
        if (pairs[i].tx && tx) v90m_spec_put(pairs[i].tx, tx, n);
    }
}

#else
typedef int v90d_spec_stub_unused;  /* (ISO C wants something in a file) */
#endif
