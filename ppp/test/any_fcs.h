/* A test peer's receiver that takes frames with any FCS and says which one
 * each had. The FCS-32 is computed bit by bit from the polynomial, apart
 * from the library's. */
#ifndef V90D_TEST_ANY_FCS_H
#define V90D_TEST_ANY_FCS_H
#include <stddef.h>
#include <stdint.h>
#include "ppp_hdlc.h"

typedef struct {
    size_t  pos, len;       /* octets so far; of the last frame without its FCS */
    int     escaped;
    uint8_t buf[PPP_HDLC_BUF + 2];
} any_rx_t;

static inline uint32_t bit_fcs32(const uint8_t *p, size_t n)
{
    uint32_t f = 0xffffffffu;
    int i;

    while (n--)
        for (f ^= *p++, i = 0; i < 8; i++)
            f = f & 1 ? f >> 1 ^ 0xedb88320u : f >> 1;
    return f;
}

/* the octets of the FCS that a frame ends with: 4, 2, or 0 when neither fits */
static inline int fcs_kind(const uint8_t *d, size_t n)
{
    return n > 4 && bit_fcs32(d, n) == 0xdebb20e3u ? 4 : n > 2 && ppp_fcs16(PPP_FCS_INIT, d, n) == PPP_FCS_GOOD ? 2 : 0;
}

/* feed one octet: the kind of FCS of the frame that it ends, else -1 */
static inline int any_rx_byte(any_rx_t *r, uint8_t c)
{
    if (c == PPP_FLAG) {
        size_t n = r->pos;
        int kind = fcs_kind(r->buf, n);

        r->pos = 0;
        r->escaped = 0;
        r->len = n - (size_t)kind;
        return n ? kind : -1;
    }
    if (c == PPP_ESCAPE) { r->escaped = 1; return -1; }
    if (r->pos < sizeof r->buf) r->buf[r->pos++] = r->escaped ? c ^ 0x20 : c;
    r->escaped = 0;
    return -1;
}
#endif
