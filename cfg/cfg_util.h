/* v90d/cfg - small helpers that the configuration loader, the settings form
 * and the HTTP server share. Internal header.
 *
 * The functions are static inline, so a program that includes this header
 * links nothing more for them. The value names are in config.c. */
#ifndef V90D_CFG_UTIL_H
#define V90D_CFG_UTIL_H

#include <stddef.h>
#include "config.h"
#include "sbuf.h"

/* value names of the config file; the index is the stored value */
extern const char *const cfg_n_onoff[2];
extern const char *const cfg_n_lan[2];          /* lan_dhcp */
extern const char *const cfg_n_auth[2];         /* CFG_AUTH_* */
extern const char *const cfg_n_mppe[3];         /* CFG_MPPE_* */
extern const char *const cfg_n_tones[2];        /* CFG_TONES_* */
extern const char *const cfg_n_cadence[CFG_CADENCES];
extern const char *const cfg_n_ring_hz[2];      /* ring_25hz */
extern const char *const cfg_n_cid[CFG_CID_FORMATS + 1];     /* the last: CFG_CID_REGION */
extern const char *const cfg_n_identity[3];
extern const char *const cfg_n_service[CFG_SERVICE_COUNT];
extern const char *const cfg_n_ntp[3];          /* CFG_NTP_* */

/* an entry of a list of addresses, and all of it with ", " between them (config.c) */
void cfg_put_net(sbuf_t *s, const cfg_net_t *n);
void cfg_put_nets(sbuf_t *s, const cfg_net_t nets[CFG_NETS_MAX]);
/* a list of numbers and patterns (CFG_NUMS_MAX entries) likewise, safe in HTML */
void cfg_put_numbers(sbuf_t *s, const char (*nums)[CFG_SVC_NUMBER_MAX + 1]);
/* CFG_ALSO_MAX of them */
void cfg_put_also(sbuf_t *s, const char (*nums)[CFG_SVC_NUMBER_MAX + 1]);

static inline int cfg_is_blank(char ch) { return ch == ' ' || ch == '\t'; }

/* the value of a hex digit, -1 if ch is none */
static inline int cfg_hexval(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

/* a name or value for a message: at most 40 octets, anything unprintable
 * as '?' */
static inline const char *cfg_safe(const char *z, char out[41])
{
    size_t i;
    for (i = 0; i < 40 && z[i]; i++)
        out[i] = (z[i] >= 0x20 && z[i] < 0x7f) ? z[i] : '?';
    out[i] = '\0';
    return out;
}

/* 0 if a[0..n) and b[0..n) are the same, else nonzero. Every octet is
 * looked at, so the time does not tell where they differ: callers lay
 * both sides out in buffers of one fixed size. */
static inline unsigned cfg_ct_diff(const void *a, const void *b, size_t n)
{
    const unsigned char *x = a, *y = b;
    unsigned diff = 0;
    size_t i;
    for (i = 0; i < n; i++) diff |= (unsigned)(x[i] ^ y[i]);
    return diff;
}

#endif
