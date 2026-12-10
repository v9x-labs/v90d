/* STUB, replaced by libv90modem 0.8.11: delete this file, spec_stub.c and
 * the one line in dce.h that includes it when fw/setup.sh pins 0.8.11.
 *
 * The start-up spectrogram helper (v90m_spec_*) as agreed with the
 * libv90modem session on 2026-12-09, for v90d to build and test against
 * before the library has it. The real declarations come in v90modem.h;
 * this one declares nothing once that header defines V90M_SPEC_BANDS, so a
 * pin bump alone already builds against the real helper.
 *
 * What the real helper does and this one does not: it is fed from the
 * modem's own tick (both directions, from the answer or the dial) and
 * freezes itself at data mode, at hangup or after 20 s. Here
 * v90m_spec_attach only remembers the pair, and nothing is fed unless a
 * test calls v90m_spec_stub_feed; a daemon built with the stub keeps
 * empty pictures (n = 0).
 *
 * The file format v90m_spec_write writes (V9SP, version 1, little-endian):
 *   0-3   "V9SP"
 *   4     version, 1
 *   5     bands, 64 (band b is b * 62.5 to (b + 1) * 62.5 Hz)
 *   6     slices a second, 50
 *   7     0
 *   8-9   n, the slices filled (at most 1000)
 *   10-13 start_ms: ms since the answer (or the dial) of the first sample
 *   14-   n * bands level bytes, slice after slice; L means -100 + L / 2
 *         dBm0 (0..200), 255 none. Slice i is at start_ms + i * 20 ms. */
#ifndef V90D_DCE_SPEC_STUB_H
#define V90D_DCE_SPEC_STUB_H
#ifndef V90M_SPEC_BANDS
#define V90D_SPEC_STUB 1            /* spec_stub.c compiles only with this */
#include <stddef.h>
#include <stdint.h>
#include "v90modem.h"

#define V90M_SPEC_BANDS  64
#define V90M_SPEC_RATE   50
#define V90M_SPEC_SECS   20
#define V90M_SPEC_SLICES 1000

typedef struct {
    uint16_t n;                 /* slices filled */
    uint32_t start_ms;
    uint8_t  lvl[V90M_SPEC_SLICES][V90M_SPEC_BANDS];
    /* the stub's own */
    int      frozen;
    unsigned fill;              /* samples in pcm[] */
    int16_t  pcm[8000 / V90M_SPEC_RATE];
} v90m_spec_t;

void   v90m_spec_init(v90m_spec_t *s);
/* n samples (8 kHz, the 16-bit scale of the G.711 tables); nothing once
 * frozen or full */
void   v90m_spec_put(v90m_spec_t *s, const int16_t *pcm, unsigned n);
void   v90m_spec_freeze(v90m_spec_t *s);
/* rx: what the modem hears, tx: what it sends. Either may be NULL; both
 * NULL detaches. 0, or -1 (m NULL, or the stub's table is full). */
int    v90m_spec_attach(v90m_t *m, v90m_spec_t *rx, v90m_spec_t *tx);
/* the V9SP block of s into buf: its length, or 0 when len is too small */
size_t v90m_spec_write(const v90m_spec_t *s, uint8_t *buf, size_t len);

/* stub only, for the tests: what the real helper's tick would feed, n
 * samples each way, into the pair attached to m (no-op when none is) */
void   v90m_spec_stub_feed(const v90m_t *m, const int16_t *rx, const int16_t *tx, unsigned n);
#endif
#endif
