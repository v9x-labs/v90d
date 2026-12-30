/* The text of the PPP pages and of the PPP log: one formatter, and the names
 * that they and the system log use. */
#ifndef V90D_PPPTEXT_H
#define V90D_PPPTEXT_H
#include <stdint.h>
#include "sbuf.h"

/* what opens the cells of the table being written, the first after its name */
extern const char *const *ppp_cells;

/* fmt with these in it (numbers of at most 32 bits):
 *   ^  a new row, its name follows; | its next cell; ~ its end
 *   %s text of our own          %h text from outside, NUL-terminated, for HTML
 *   %u a number                 %x the same, 8 hex digits
 *   %i an IPv4 address          %f tenths, "2.1"
 *   %m milliseconds as seconds, "0.212"
 *   %t a time of day, UTC       %d a duration, "04:10" or "01:04:10" */
void ppp_put(sbuf_t *b, const char *fmt, ...);

/* a control protocol's name, or its number in buf */
const char *ppp_proto_name(uint16_t proto, char buf[8]);
/* a packet's name by its code, NULL if it has none */
const char *ppp_code_name(uint16_t proto, uint8_t code);
enum { PPP_PROTO_SPAP = 0xc027, PPP_PROTO_EAP = 0xc227 };

/* the bits of option 18, MPPC and MPPE (RFC 3078 section 2.1) */
#define OPT18_STATELESS 0x01000000u
#define OPT18_128  0x40u
#define OPT18_56   0x80u
#define OPT18_40   0x20u
#define OPT18_KEYS (OPT18_128 | OPT18_56 | OPT18_40)
#define OPT18_MPPC 0x01u

#endif
