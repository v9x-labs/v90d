/* Shared by the files of the PPP session (ppp.c and ppp_*.c for LCP,
 * authentication, IPCP, CCP and the data path); not part of the API,
 * which is ppp.h. */
#ifndef V90D_PPP_INT_H
#define V90D_PPP_INT_H
#include "ppp.h"
#include "ppp_md5.h"

/* LCP configuration options (RFC 1661 section 6) */
#define LCP_OPT_MRU      1
#define LCP_OPT_ACCM     2
#define LCP_OPT_AUTH     3
#define LCP_OPT_MAGIC    5
#define LCP_OPT_PFC      7
#define LCP_OPT_ACFC     8
#define LCP_OPT_FCS      9   /* FCS-Alternatives (RFC 1570 2.1), and its bits: */
#define FCS_NULL         1u
#define FCS_16           2u
#define FCS_32           4u
#define LCP_OPT_PAD      10  /* Self-Describing-Padding (RFC 1570 2.2) */
#define LCP_OPT_COMPOUND 15  /* Compound-Frames (RFC 1570 2.4) */
#define LCP_OPT_MRRU     17  /* Multilink's MRU (RFC 1990 5.1.1) */
#define LCP_OPT_SHORT    18  /* 12-bit sequence numbers (RFC 1990 5.1.2) */
#define LCP_OPT_DISC     19  /* Endpoint Discriminator (RFC 1990 5.1.3) */
/* LCP codes beyond the common seven (RFC 1661 section 5) */
#define LCP_PROTO_REJ    8
#define LCP_ECHO_REQ     9
#define LCP_ECHO_REP     10
#define LCP_DISCARD_REQ  11
#define LCP_IDENT        12  /* Identification (RFC 1570 1.1) */
#define LCP_TIME_LEFT    13  /* Time-Remaining (RFC 1570 1.2) */
/* IPCP options (RFC 1332 section 3, RFC 1877 section 1) */
#define IPCP_OPT_ADDRS   1   /* IP-Addresses, both in one (RFC 1172 5.1) */
#define IPCP_OPT_COMP    2   /* IP-Compression-Protocol (RFC 1332 3.2) */
#define IPCP_OPT_ADDR    3
#define IPCP_OPT_DNS1    129
#define IPCP_OPT_DNS2    131
#define IPCP_OPT_WINS1   130
#define IPCP_OPT_WINS2   132
/* PAP codes (RFC 1334 2.2) and CHAP codes (RFC 1994 section 4) */
#define PAP_REQUEST      1
#define PAP_ACK          2
#define PAP_NAK          3
#define CHAP_CHALLENGE   1
#define CHAP_RESPONSE    2
#define CHAP_SUCCESS     3
#define CHAP_FAILURE     4
#define CHAP_ALG_MD5     5
#define CHAP_ALG_MSCHAP1 0x80   /* MS-CHAP v1 (RFC 2433) */
#define CHAP_ALG_MSCHAP2 0x81

/* CCP codes beyond the common seven (RFC 1962 section 3) and the options
 * we know (RFC 1962 section 4, RFC 2118 section 2, RFC 1979 section 3, RFC
 * 1977 section 3; 24 is the number PPP Deflate had in its draft, still
 * offered by pppd) */
#define CCP_RESET_REQ    14
#define CCP_RESET_ACK    15
#define CCP_OPT_MPPC     18
#define CCP_OPT_BSD      21
#define CCP_OPT_DEFLATE_DRAFT 24
#define CCP_OPT_DEFLATE  26
#define DEFLATE_METHOD   8   /* RFC 1979 section 3 */
#define MPPC_BIT         1u  /* RFC 2118 section 2 */
#define BSD_VERSION      0x20u   /* RFC 1977 section 3: version 1 in the upper three
                                    bits, the code size in the others */
/* RFC 3078 MPPE bits in the same option 18. We offer and accept one key
 * length, in either mode: 128-bit, or for a peer that has only shorter
 * keys the strongest of 56 and 40 it has (Windows 9x/ME without the
 * 128-bit upgrade: 40). We ask for stateless (what pppd does) and go
 * stateful when the peer Naks toward it or asks for it -- a Windows client
 * on a modem link does stateful only (issue #6). */
#define MPPE_BIT_S       0x00000040u  /* 128-bit session keys */
#define MPPE_BIT_M       0x00000080u  /* 56-bit */
#define MPPE_BIT_L       0x00000020u  /* 40-bit */
#define MPPE_KEYS        (MPPE_BIT_S | MPPE_BIT_M | MPPE_BIT_L)
#define MPPE_BIT_H       0x01000000u  /* stateless */
#define RESET_TRIES      3   /* Reset-Requests before CCP is negotiated anew */
#define CW_NAK_LIMIT     3   /* Naks of one of our options before we drop it */

#define LOOP_LIMIT       5   /* own magic seen this often: looped back */

static inline uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(((unsigned)p[0] << 8) | p[1]);
}

/* With the peer's FCS-Alternatives in opts (0: none), the control and login
 * packets towards it have the 32-bit FCS: it does not take the 16-bit one. */
static inline int fcs_is_32(unsigned opts)
{
    return (opts & (FCS_16 | FCS_32)) == FCS_32;
}

/* octets that the FCS field may have on this link beyond the usual two */
static inline size_t fcs_more(const ppp_t *p)
{
    return fcs_is_32(p->tx_fcs) ? 2 : 0;
}

/* encryption required: by the settings, or by this login */
static inline int login_must_encrypt(const ppp_t *p)
{
    return p->cfg.encrypt || p->login_mppe;
}

/* the three CHAP variants: MD5, MS-CHAP v1, MS-CHAPv2 */
static inline int is_chap(unsigned a)
{
    return a == PPP_AUTH_CHAP || a == PPP_AUTH_MSCHAPV1 || a == PPP_AUTH_MSCHAPV2;
}

static inline uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static inline void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* Verdict on one option of the peer's request. For PPP_CONF_NAK the value
 * we would accept is written to sugg (at most 8 octets) and *slen. */
typedef int (*judge_fn)(ppp_fsm_t *f, uint8_t type, const uint8_t *val, size_t vlen,
                        uint8_t *sugg, size_t *slen);

/* ppp.c */
void nonce(ppp_t *p, uint8_t *out, size_t n);
uint32_t new_magic(ppp_t *p, uint32_t avoid);
void set_phase(ppp_t *p, ppp_phase_t ph);
void set_end(ppp_t *p, ppp_end_t why);
void request_close(ppp_t *p, ppp_end_t why);
void run_pending(ppp_t *p);
int tx_frame(ppp_t *p, uint16_t proto,
             const uint8_t *h, size_t hn,
             const uint8_t *a, size_t an,
             const uint8_t *b, size_t bn, size_t reserve);
void tx_cp(ppp_t *p, uint16_t proto, uint8_t code, uint8_t id,
           const uint8_t *a, size_t an, const uint8_t *b, size_t bn);
void tx_purge_compressed(ppp_t *p);
void tx_cp_next(ppp_t *p, uint16_t proto, uint8_t code, uint8_t id);
void fsm_send(ppp_fsm_t *f, uint8_t code, uint8_t id,
              const uint8_t *a, size_t an, const uint8_t *b, size_t bn);
int negotiate(ppp_fsm_t *f, judge_fn judge,
              const uint8_t *opts, size_t len,
              uint8_t *out, size_t max, size_t *outlen);
void ncp_send(ppp_fsm_t *f, uint8_t code, uint8_t id,
              const uint8_t *a, size_t an, const uint8_t *b, size_t bn);
void network_start(ppp_t *p);
void bundle_init(ppp_t *p);
void bundle_input(ppp_t *p, uint16_t proto, const uint8_t *info, size_t n);
/* a received control packet, for cfg.trace */
void trace_rx(ppp_t *p, uint16_t proto, const uint8_t *info, size_t n);
void network_stop(ppp_bundle_t *b);
void bundle_forget(ppp_bundle_t *b);
void protocol_reject(ppp_t *p, uint16_t proto,
                     const uint8_t *info, size_t n);

/* ppp_mp.c */
void mp_input(ppp_t *p, const uint8_t *d, size_t n);
void mp_tick(ppp_bundle_t *b, uint32_t ms);
uint32_t mp_time(ppp_t *p, uint32_t ms);
void mp_end(ppp_bundle_t *b);         /* the session is over: its memory goes back */
int mp_room(const ppp_bundle_t *b, size_t n);
int bundle_frame(ppp_bundle_t *b, uint16_t proto, const uint8_t *h, size_t hn,
                 const uint8_t *a, size_t an, size_t reserve);
unsigned bundle_mru(const ppp_bundle_t *b);
int bundle_cuts(const ppp_bundle_t *b, size_t n);
int bundle_join(ppp_t *p);
int bundle_leave(ppp_t *p);
void bundle_close(ppp_bundle_t *b, ppp_end_t why);

/* ppp_lcp.c */
int is_win98_lcp(const uint8_t *o, size_t len);
void lcp_release(ppp_t *p);
extern const ppp_fsm_ops_t lcp_ops;
void keepalive_tick(ppp_t *p, uint32_t ms);

/* ppp_auth.c */
void auth_start(ppp_t *p);
void auth_tick(ppp_t *p, uint32_t ms);
void pap_input(ppp_t *p, const uint8_t *pkt, size_t n);
void chap_input(ppp_t *p, const uint8_t *pkt, size_t n);

/* ppp_ipcp.c */
extern const ppp_fsm_ops_t ipcp_ops;

/* ppp_ccp.c */
int ccp_wanted(const ppp_bundle_t *b);
int mppe_need(const ppp_bundle_t *b);
uint32_t mppe_first(const ppp_bundle_t *b);
int mppe_hold(const ppp_bundle_t *b);
uint32_t mppe_allowed(unsigned lens, unsigned login_lens);
unsigned cw_bit(unsigned opt);
void ccp_renegotiate(ppp_bundle_t *b);
void comp_rx_error(ppp_bundle_t *b);
void comp_reset_again(ppp_bundle_t *b);
void mppe_rx_error(ppp_bundle_t *b);
void encrypt_tick(ppp_bundle_t *b, uint32_t ms);
void ccp_tick(ppp_bundle_t *b, uint32_t ms);
extern const ppp_fsm_ops_t ccp_ops;
void ccp_start(ppp_bundle_t *b);
int ccp_repeated(ppp_bundle_t *b, const uint8_t *info, size_t n);
int ccp_ended(const ppp_bundle_t *b, const uint8_t *info, size_t n);
void ccp_prescan(ppp_bundle_t *b, const uint8_t *info, size_t n);

/* ppp_data.c */
void net_input(ppp_bundle_t *b, uint16_t proto, const uint8_t *info, size_t n, int encrypted);
void comp_input(ppp_bundle_t *b, const uint8_t *info, size_t n);

#endif
