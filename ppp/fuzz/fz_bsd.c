/* Fuzz target: BSD Compress (RFC 1977), the receiver's dictionary as
 * ppp_ccp.c and ppp_data.c drive it. The input: one octet with the code size
 * (9 to 16 bits), then records of [flags][length, 2 octets big-endian]
 * [octets]: flags bit 0 a reset before the packet, bit 1 a packet in its
 * native form, which only goes into the dictionary. Test side only. */
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include "ppp_bsd.h"
#include "ppp_hdlc.h"

static ppp_bsd_t D;
static volatile unsigned sink;

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    static uint8_t out[PPP_MAX_MRU + 8];
    uint16_t *tab;
    int bits;

    if (!n) return 0;
    bits = PPP_BSD_MIN_BITS + (d[0] & 7);
    /* tables of exactly the size, so that a step outside them is seen */
    tab = malloc(PPP_BSD_TAB(bits) * sizeof *tab);
    if (!tab) return 0;
    ppp_bsd_init(&D, tab, bits);
    d++; n--;
    while (n >= 3) {
        unsigned flags = d[0];
        size_t len = (size_t)d[1] << 8 | d[2];
        int r, i;
        d += 3; n -= 3;
        if (len > n) len = n;
        if (flags & 1) ppp_bsd_reset(&D, tab);
        if (flags & 2) {
            if (ppp_bsd_compress(&D, tab, d, len, NULL, 0, NULL, 0)) abort();
        } else {
            r = ppp_bsd_decompress(&D, tab, d, len, out, sizeof out);
            if (r > (int)sizeof out) abort();
            for (i = 0; i < r; i++) sink += out[i];
        }
        if (D.top >= 1u << bits || D.width > bits) abort();
        d += len; n -= len;
    }
    free(tab);
    return 0;
}
