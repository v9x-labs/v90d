/* BSD Compress (RFC 1977): the LZW compression of Unix compress(1), one
 * PPP packet at a time, with a dictionary that is kept from packet to
 * packet.
 *
 * Written from RFC 1977. Sender and receiver hold the same dictionary and
 * the same counts, so one state and one set of tables serve either
 * direction. The sequence number, the choice between the compressed and
 * the native form and the CCP negotiation live in ppp_data.c and
 * ppp_ccp.c.
 *
 * What a "packet" is here (RFC 1977 2.1): the PPP Protocol field, in its
 * one-octet form where the number allows it, followed by the Information
 * field.
 *
 * Portable C99, integer only, no allocation, no OS calls. */
#ifndef V90D_PPP_BSD_H
#define V90D_PPP_BSD_H
#include <stddef.h>
#include <stdint.h>

/* Code sizes (RFC 1977 section 3: 9 to 16 bits). The size agreed for a
 * direction is used exactly, by both ends. */
#define PPP_BSD_MIN_BITS   9
#define PPP_BSD_MAX_BITS   16
/* the largest code size we send with: its tables fit in the memory that
 * ppp_t has for the Deflate compressor */
#define PPP_BSD_TX_BITS    14
/* the code size we ask the peer to send with: its tables fit in the memory
 * that ppp_t has for the MPPC history */
#define PPP_BSD_RX_BITS    10

/* 16-bit words of tables for codes of the given size: for each code its
 * prefix, the next code in its hash list and its last octet, and one list
 * head for each hash value */
#define PPP_BSD_TAB(bits)  ((size_t)7 << ((bits) - 1))

typedef struct {
    uint8_t  bits;          /* the code size agreed: codes are below 1 << bits */
    uint8_t  width;         /* bits of the next code */
    uint16_t top;           /* the newest code in the dictionary */
    uint32_t in, out;       /* octets before and after compression, aged */
    uint32_t check;         /* the ratio is looked at when `in` gets here */
    uint32_t ratio;         /* at the last look, 256 = 1 to 1 */
    uint32_t clears;        /* times the ratio had the dictionary cleared */
} ppp_bsd_t;

/* An empty dictionary for codes of `bits` bits; tab: PPP_BSD_TAB(bits)
 * words, the same ones in every call. */
void ppp_bsd_init(ppp_bsd_t *s, uint16_t *tab, int bits);
/* Clear the dictionary (Reset-Request or Reset-Ack, RFC 1977 section 2). */
void ppp_bsd_reset(ppp_bsd_t *s, uint16_t *tab);

/* Compress one packet, a[0..an) followed by b[0..bn), at least one octet.
 * Returns the number of octets written to out, or 0 if the result would be
 * longer than max: the packet then goes out in its native form. The
 * dictionary takes the packet in either case (RFC 1977 section 2, "Data
 * Expansion"). With max 0 nothing is written: this is also what the
 * receiver does with a packet that arrives in its native form. */
size_t ppp_bsd_compress(ppp_bsd_t *s, uint16_t *tab,
                        const uint8_t *a, size_t an, const uint8_t *b, size_t bn,
                        uint8_t *out, size_t max);

/* Decompress one packet (the data after the sequence number). Returns the
 * length written to out, or -1 if the data is not valid or does not fit in
 * max; the caller then has to resynchronise (Reset-Request). */
int ppp_bsd_decompress(ppp_bsd_t *s, uint16_t *tab, const uint8_t *in, size_t n,
                       uint8_t *out, size_t max);

#endif
