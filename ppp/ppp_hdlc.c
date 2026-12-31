/* RFC 1662 HDLC-like async framing. See ppp_hdlc.h. */
#include "ppp_hdlc.h"

/* FCS-16, polynomial x^16 + x^12 + x^5 + 1, least significant bit first
 * (reflected constant 0x8408: bits 15, 10 and 3), an octet at a time and
 * without a table. Of the eight one-bit shifts the i-th feeds back the bit
 * y_i = x_i ^ y_(i-4), x the octet ^ the low half of the FCS (the tap at
 * bit 3 is four shifts from coming out itself), so y = x ^ (x << 4) in
 * eight bits; and after the shifts still to come it stands at the bits
 * 8 + i, 3 + i and i - 4. Shifts and exclusive ors only: on the ARM926 as
 * fast as a table of 256 entries, which would hold 512 octets of its
 * 16 KB data cache. test_hdlc.c checks it against the bit by bit form. */
static inline uint32_t fcs_octet(uint32_t fcs, uint8_t b)
{
    uint32_t y = (b ^ fcs) & 0xffu;

    y = (y ^ (y << 4)) & 0xffu;
    return (fcs >> 8) ^ (y << 8) ^ (y << 3) ^ (y >> 4);     /* 16 bits still */
}

uint16_t ppp_fcs16(uint16_t fcs, const uint8_t *p, size_t n)
{
    uint32_t f = fcs;

    while (n--)
        f = fcs_octet(f, *p++);
    return (uint16_t)f;
}

/* FCS-32, polynomial 0x04c11db7, least significant bit first (reflected
 * constant 0xedb88320), four bits at a time */
uint32_t ppp_fcs32(uint32_t fcs, const uint8_t *p, size_t n)
{
    static const uint32_t t[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c
    };

    while (n--) {
        fcs ^= *p++;
        fcs = (fcs >> 4) ^ t[fcs & 15];
        fcs = (fcs >> 4) ^ t[fcs & 15];
    }
    return fcs;
}

/* flag or escape */
static inline int is_special(uint8_t b)
{
    return (unsigned)b - PPP_ESCAPE <= PPP_FLAG - PPP_ESCAPE;
}

static inline int is_mapped(uint8_t b, uint32_t accm)
{
    return b < 0x20 && ((accm >> b) & 1u);
}

static void tx_put(ppp_hdlc_tx_t *tx, uint8_t c)
{
    if (tx->n < tx->max)
        tx->out[tx->n] = c;
    tx->n++;                       /* keeps counting past max: size probe */
}

/* octets into the frame, stuffed, and into the FCS, in one pass */
static void tx_stuff(ppp_hdlc_tx_t *tx, const uint8_t *p, size_t n)
{
    const uint8_t *end = p + n;
    uint8_t *out = tx->out;
    uint32_t accm = tx->accm, fcs = tx->fcs;
    size_t k = tx->n, max = tx->max;

    while (p < end) {
        uint8_t c = *p++;

        fcs = fcs_octet(fcs, c);
        if (is_special(c) || is_mapped(c, accm)) {
            if (k < max)
                out[k] = PPP_ESCAPE;
            k++;
            c ^= 0x20;
        }
        if (k < max)
            out[k] = c;
        k++;
    }
    tx->n = k;
    tx->fcs = (uint16_t)fcs;
}

void ppp_hdlc_tx_begin(ppp_hdlc_tx_t *tx, uint8_t *out, size_t max,
                       uint32_t accm, int open_flag)
{
    tx->out = out;
    tx->max = out ? max : 0;
    tx->n = 0;
    tx->accm = accm;
    tx->fcs = PPP_FCS_INIT;
    if (open_flag)
        tx_put(tx, PPP_FLAG);
}

void ppp_hdlc_tx_add(ppp_hdlc_tx_t *tx, const uint8_t *p, size_t n)
{
    if (n)
        tx_stuff(tx, p, n);
}

/* finish the frame; returns the size it has (or would have had) */
static size_t tx_finish(ppp_hdlc_tx_t *tx)
{
    uint16_t fcs = (uint16_t)(tx->fcs ^ 0xffff);
    uint8_t tail[2];

    tail[0] = (uint8_t)(fcs & 0xff);   /* least significant octet first */
    tail[1] = (uint8_t)(fcs >> 8);
    tx_stuff(tx, tail, 2);
    tx_put(tx, PPP_FLAG);
    return tx->n;
}

size_t ppp_hdlc_tx_end(ppp_hdlc_tx_t *tx)
{
    size_t n = tx_finish(tx);
    return n <= tx->max ? n : 0;
}

size_t ppp_hdlc_tx_end_with(ppp_hdlc_tx_t *tx, const uint8_t *fcs, size_t n)
{
    ppp_hdlc_tx_add(tx, fcs, n);
    tx_put(tx, PPP_FLAG);
    return tx->n <= tx->max ? tx->n : 0;
}

size_t ppp_hdlc_encoded_size(const uint8_t *a, size_t alen,
                             const uint8_t *b, size_t blen,
                             uint32_t accm, int open_flag)
{
    ppp_hdlc_tx_t tx;

    ppp_hdlc_tx_begin(&tx, NULL, 0, accm, open_flag);
    ppp_hdlc_tx_add(&tx, a, alen);
    ppp_hdlc_tx_add(&tx, b, blen);
    return tx_finish(&tx);
}

size_t ppp_hdlc_encode(uint8_t *out, size_t max,
                       const uint8_t *a, size_t alen,
                       const uint8_t *b, size_t blen,
                       uint32_t accm, int open_flag)
{
    ppp_hdlc_tx_t tx;

    ppp_hdlc_tx_begin(&tx, out, max, accm, open_flag);
    ppp_hdlc_tx_add(&tx, a, alen);
    ppp_hdlc_tx_add(&tx, b, blen);
    return ppp_hdlc_tx_end(&tx);
}

void ppp_hdlc_rx_init(ppp_hdlc_rx_t *rx, size_t max_frame)
{
    if (max_frame > PPP_HDLC_BUF)
        max_frame = PPP_HDLC_BUF;
    rx->rx_accm = 0xffffffffu;
    rx->max_frame = (uint16_t)max_frame;
    rx->len = 0;
    rx->frames_ok = rx->bad_fcs = rx->runts = rx->overlong = rx->aborts = 0;
    rx->pos = 0;
    rx->fcs = PPP_FCS_INIT;
    rx->hunting = 1;
    rx->escaped = 0;
    rx->dropping = 0;
}

static void rx_restart(ppp_hdlc_rx_t *rx)
{
    rx->pos = 0;
    rx->fcs = PPP_FCS_INIT;
    rx->escaped = 0;
    rx->dropping = 0;
}

int ppp_hdlc_rx_byte(ppp_hdlc_rx_t *rx, uint8_t c)
{
    if (c == PPP_FLAG) {
        int good = 0;

        if (rx->hunting) {
            rx->hunting = 0;
        } else if (rx->escaped) {
            /* escape then flag: the sender aborted this frame */
            rx->aborts++;
        } else if (rx->dropping) {
            /* already counted when the limit was crossed */
        } else if (rx->pos == 0) {
            /* consecutive flags: inter-frame fill */
        } else if (rx->pos < 4) {
            rx->runts++;
        } else if (rx->fcs != PPP_FCS_GOOD) {
            rx->bad_fcs++;
        } else {
            rx->frames_ok++;
            rx->len = (uint16_t)(rx->pos - 2);
            good = 1;
        }
        rx_restart(rx);
        return good;
    }
    if (rx->hunting)
        return 0;
    /* RFC 1662 4.2: mapped control characters are removed first; they may
     * have been inserted by intervening equipment */
    if (is_mapped(c, rx->rx_accm))
        return 0;
    if (c == PPP_ESCAPE) {
        rx->escaped = 1;
        return 0;
    }
    if (rx->escaped) {
        rx->escaped = 0;
        c ^= 0x20;
    }
    if (rx->dropping)
        return 0;
    if (rx->pos >= rx->max_frame) {
        rx->dropping = 1;
        rx->overlong++;
        return 0;
    }
    rx->buf[rx->pos++] = c;
    rx->fcs = (uint16_t)fcs_octet(rx->fcs, c);
    return 0;
}

size_t ppp_hdlc_rx(ppp_hdlc_rx_t *rx, const uint8_t *in, size_t n, int *good)
{
    const uint8_t *p = in, *end = in + n;

    *good = 0;
    while (p < end) {
        if (!(rx->hunting | rx->escaped | rx->dropping)) {
            /* the plain octets of a frame, all that ppp_hdlc_rx_byte()
             * would only store */
            uint8_t *o = rx->buf + rx->pos;
            size_t room = (size_t)(rx->max_frame - rx->pos);
            const uint8_t *stop = (size_t)(end - p) > room ? p + room : end;
            uint32_t accm = rx->rx_accm, fcs = rx->fcs;

            for (; p < stop; p++) {
                uint8_t c = *p;

                if (is_special(c) || is_mapped(c, accm))
                    break;
                fcs = fcs_octet(fcs, c);
                *o++ = c;
            }
            rx->fcs = (uint16_t)fcs;
            rx->pos = (uint16_t)(o - rx->buf);
            if (p == end)
                break;
        }
        if (ppp_hdlc_rx_byte(rx, *p++)) {
            *good = 1;
            break;
        }
    }
    return (size_t)(p - in);
}

int ppp_hdlc_parse(const uint8_t *f, size_t len, int acfc_ok, int pfc_ok,
                   uint16_t *proto, size_t *off)
{
    size_t i = 0;

    if (len >= 2 && f[0] == 0xff && f[1] == 0x03)
        i = 2;                     /* All-Stations address, UI control */
    else if (!acfc_ok)
        return -1;
    if (i >= len)
        return -1;
    if (f[i] & 1) {
        /* a one-octet protocol: only values below 0x100, only with PFC */
        if (!pfc_ok)
            return -1;
        *proto = f[i];
        i += 1;
    } else {
        /* two octets: the first even, the second odd (RFC 1661 section 2) */
        if (i + 1 >= len || !(f[i + 1] & 1))
            return -1;
        *proto = (uint16_t)((f[i] << 8) | f[i + 1]);
        i += 2;
    }
    *off = i;
    return 0;
}
