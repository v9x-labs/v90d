#ifndef V90D_SRV_LINSAMPLE_H
#define V90D_SRV_LINSAMPLE_H
#include <stdint.h>

/* A linear sample as the codec gives it, put on the modem's scale (the
 * 16-bit scale of the G.711 tables, 0 dBm0 = 15770 RMS). Measured on the
 * unit (HARDWARE.md, "Linear PCM and the gain knobs"): the Si3217x hands
 * out the same signal 10.9 dB lower in linear format than its compander
 * would encode it, a factor of 2/7 in amplitude. Times 7/2, rounded away
 * from zero, limited to +/-32767. line_read2 applies it, and the second
 * processor core to samples it gets without the daemon. */
static inline int16_t line_lin_sample(int16_t codec)
{
    int32_t v = codec, a = v < 0 ? -v : v;
    a = (a * 7 + 1) / 2;
    if (a > 32767) a = 32767;
    return (int16_t)(v < 0 ? -a : a);
}

#endif
