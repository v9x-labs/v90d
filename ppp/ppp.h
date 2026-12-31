/* PPP server (the answering / NAS side of a dial-up link).
 *
 * Implements, from the RFCs: HDLC-like async framing (RFC 1662), LCP
 * (RFC 1661), PAP (RFC 1334) and CHAP-MD5 (RFC 1994) as authenticator,
 * IPCP (RFC 1332) with the DNS options of RFC 1877. We assign the peer its
 * IP address. Van Jacobson TCP/IP header compression (RFC 1144) each way.
 * Packet compression: CCP (RFC 1962) with PPP Deflate (RFC 1979) and MPPC
 * (RFC 2118), each direction negotiated on its own; and encryption, MPPE
 * (RFC 3078), with or without MPPC inside it. See README.md.
 *
 * Portable C99, no floating point, no allocation, no OS calls.
 * All state lives in a caller-provided ppp_t. The library is not
 * reentrant: call it from one thread (or under one lock).
 *
 * Typical use:
 *
 *     static ppp_t ppp;
 *     ppp_config_t cfg;
 *     ppp_config_default(&cfg);
 *     cfg.auth = PPP_AUTH_CHAP | PPP_AUTH_PAP;
 *     cfg.users = table; cfg.n_users = 2;
 *     cfg.our_ip = PPP_IP4(10,0,0,1); cfg.peer_ip = PPP_IP4(10,0,0,2);
 *     cfg.ip_rx = my_ip_input;
 *     ppp_init(&ppp, &cfg);
 *
 *     on carrier:        ppp_lower_up(&ppp);
 *     modem rx data:     ppp_input_bytes(&ppp, buf, n);
 *     modem tx ready:    n = ppp_output_bytes(&ppp, buf, room);
 *     every few ms:      ppp_tick(&ppp, elapsed_ms);
 *     IP packet to peer: ppp_send_ip(&ppp, pkt, len);
 *     phase goes DEAD:   hang up, then ppp_lower_down(&ppp);
 *     carrier lost:      ppp_lower_down(&ppp);
 *
 * Callbacks (ip_rx, phase_cb, secret_cb, pap_cb, check_cb) run inside
 * ppp_input_bytes / ppp_tick / ppp_lower_* / ppp_close. From a callback
 * only ppp_send_ip, ppp_output_bytes and ppp_get_status may be called. */
#ifndef V90D_PPP_H
#define V90D_PPP_H
#include <stddef.h>
#include <stdint.h>
#include "ppp_fsm.h"
#include "ppp_hdlc.h"
#include "ppp_deflate.h"
#include "ppp_mppc.h"
#include "ppp_crypto.h"
#include "ppp_mppe.h"
#include "ppp_vj.h"

/* Transmit buffer size in octets (stuffed wire form). One worst-case IP
 * frame is 2 * (1500 + 6) + 2 = 3014 octets. */
#ifndef PPP_TX_BUF
#define PPP_TX_BUF 8192
#endif
/* Part of the transmit buffer that ppp_send_ip leaves free so control
 * packets (echo replies, terminate) always get through. */
#ifndef PPP_TX_RESERVE
#define PPP_TX_RESERVE 512
#endif
#define PPP_NAME_MAX    63   /* longest peer name / user name kept */
#define PPP_SECRET_MAX  64   /* longest CHAP secret */
#define PPP_MIN_MRU     68   /* smallest peer MRU we accept */

/* IPv4 address as a host-order 32-bit value: 10.0.0.1 is 0x0a000001 */
#define PPP_IP4(a, b, c, d) \
    (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

/* protocol numbers */
#define PPP_PROTO_IP    0x0021
#define PPP_PROTO_MP    0x003d   /* a multilink fragment (RFC 1990) */
#define PPP_PROTO_COMP  0x00fd   /* a compressed datagram (RFC 1962 2.1) */
#define PPP_PROTO_CCP   0x80fd
#define PPP_PROTO_IPCP  0x8021
#define PPP_PROTO_LCP   0xc021
#define PPP_PROTO_PAP   0xc023
#define PPP_PROTO_CHAP  0xc223
#define PPP_PROTO_CBCP  0xc029
#define PPP_PROTO_BACP  0xc02b
#define PPP_PROTO_BAP   0xc02d

/* link phases, RFC 1661 section 3.2 */
typedef enum {
    PPP_PHASE_DEAD = 0,
    PPP_PHASE_ESTABLISH,
    PPP_PHASE_AUTHENTICATE,
    PPP_PHASE_NETWORK,
    PPP_PHASE_TERMINATE
} ppp_phase_t;

/* authentication methods; ppp_config_t.auth is a mask of the allowed ones.
 * 0 means no authentication. With both set CHAP is requested first and PAP
 * is used if the peer Naks CHAP. */
#define PPP_AUTH_NONE  0u
#define PPP_AUTH_PAP   1u
#define PPP_AUTH_CHAP  2u          /* CHAP-MD5 (RFC 1994) */
#define PPP_AUTH_MSCHAPV2 4u       /* MS-CHAPv2 (RFC 2759), for MPPE keys */
#define PPP_AUTH_MSCHAPV1 8u       /* MS-CHAP v1 (RFC 2433), for MPPE keys; offered
                                      first when allowed (Windows 98 needs it) */

/* Why a login failed (ppp_counters_t.auth_why), for the log; the caller is
 * told only "failed". MS-CHAP v1's answer carries the LAN Manager response
 * too, which ignores letter case, so it tells more. */
#define PPP_AUTH_WHY_NONE    0  /* not failed (or no login yet) */
#define PPP_AUTH_WHY_USER    1  /* no such user */
#define PPP_AUTH_WHY_SECRET  2  /* wrong password */
#define PPP_AUTH_WHY_CASE    3  /* MS-CHAP v1: right but for letter case (NT answer
                                   wrong, LAN Manager answer right) */
#define PPP_AUTH_WHY_LM_ONLY 4  /* MS-CHAP v1: the LAN Manager answer alone (the
                                   "use NT" flag clear), refused though right */
#define PPP_AUTH_WHY_FORMAT  5  /* an answer of the wrong length or shape */
const char *ppp_auth_why_name(unsigned why);

/* why the link ended (or is ending) */
typedef enum {
    PPP_END_NONE = 0,
    PPP_END_LOCAL_CLOSE,       /* ppp_close() */
    PPP_END_PEER_TERMINATED,   /* peer sent Terminate-Request */
    PPP_END_LOWER_DOWN,        /* ppp_lower_down() while the link was alive */
    PPP_END_NEGOTIATION,       /* LCP did not converge / no answer */
    PPP_END_AUTH_REFUSED,      /* peer will not do any method we allow */
    PPP_END_AUTH_FAILED,       /* bad credentials */
    PPP_END_AUTH_TIMEOUT,      /* peer never authenticated */
    PPP_END_KEEPALIVE,         /* echo requests went unanswered */
    PPP_END_LOOPBACK,          /* we are hearing ourselves */
    PPP_END_IPCP_FAILED,       /* IPCP did not converge or was closed */
    PPP_END_ENCRYPT_REQUIRED,  /* encryption is required but MPPE was not agreed */
    PPP_END_MPPE_LOST,         /* the peer's MPPE count does not move
                                  (ppp_mppe_rx_late) */
    PPP_END_CALLBACK,          /* callback agreed: we ended the link to call back */
    PPP_END_CALLBACK_REFUSED,  /* the user is to be called back and that was not agreed,
                                  or callback_cb turned the login away */
    PPP_END_LINKS,             /* the client has as many links as its user may have */
    PPP_END_MEMORY             /* no memory for the fragments of a second link */
} ppp_end_t;

/* Callback (RFC 1570 2.3; CBCP). With ppp_config_t.callback the peer's LCP
 * option 13 is taken with operation 0, 3 or 6. After each accepted login
 * callback_cb says what this user may have. Once callback is agreed the link
 * is ended, by the peer after CBCP, else by us (PPP_END_CALLBACK), and the
 * owner reads ppp_callback() and places the call. */
#define PPP_CB_NUMBER_MAX 40    /* octets of a number kept, as it was given */
#define PPP_CB_BY_LOGIN 0      /* operation: the login says where */
#define PPP_CB_E164     3      /* the message is the number */
#define PPP_CB_CBCP     6      /* negotiated by CBCP after the login */
/* allow, what CBCP offers. With ANY or SET a client may answer with either. */
#define PPP_CB_NO   1u         /* to go on without callback */
#define PPP_CB_ANY  2u         /* callback, and the user may give a number */
#define PPP_CB_SET  4u         /* callback, the server knows where */
typedef struct {
    uint8_t allow;             /* PPP_CB_NO and so on; 0: no callback */
    uint8_t agreed;
    uint8_t delay_s;           /* before the call, as the peer asked */
    char    number[PPP_CB_NUMBER_MAX + 1];     /* ppp_callback_text() of the number the peer gave, "" none */
} ppp_callback_t;
/* The n octets at a, up to a NUL: a telephone number as somebody gave it, any
 * octets. One that is too long is cut and ends in ~. */
static inline void ppp_callback_text(char out[PPP_CB_NUMBER_MAX + 1], const uint8_t *a, size_t n)
{
    size_t k = 0;
    for (; n > 0 && *a && k < PPP_CB_NUMBER_MAX; a++, n--) out[k++] = (char)*a;
    if (n > 0 && *a) out[k - 1] = '~';
    out[k] = 0;
}

/* Multilink (RFC 1990). With ppp_config_t.multilink each link offers it, and
 * a second link that logs in as the same user with the same endpoint
 * discriminator joins the first one's bundle: addresses, header compression,
 * compression and encryption are then shared, and packets go out in
 * fragments on both. Whether there is a first link the owner says
 * (other_link). While a bundle has only ever had one link, multilink headers
 * are used only for a packet longer than that link's MRU. */
#define PPP_MP_LINKS   2       /* the most links in a bundle */
#define PPP_DISC_MAX   21      /* an endpoint discriminator: its class and up to 20 octets */
/* How long a fragment is waited for, ms. The other line may stop for a rate
 * renegotiation, as a rule for 0.4 to 2.8 s. Then error control waits about 1 s
 * before it repeats its window of 15 frames with 128 octets, 0.5 s at
 * 31200 bit/s, and a fragment of 1500 octets takes 0.4 s. */
#define PPP_MP_WAIT_MS 5000u
/* The fragments that wait meanwhile, octets: a line of 33600 bit/s brings 4200
 * a second, 21000 in PPP_MP_WAIT_MS, and one packet more. When the octets or
 * the number of fragments run out first, the oldest missing one is given up. */
#define PPP_MP_BUF     24576
#define PPP_MP_FRAGS   128

/* Bandwidth allocation (RFC 2125: BACP and BAP), with ppp_config_t.link_disc.
 * A client that sends LCP option 23, the Link Discriminator, gets ours back
 * and may open BACP. After that it asks before it adds or drops a link:
 * bap_cb is shown each request once and says yes or no. Whether a link may go
 * is decided here, by what was sent lately. */
enum { PPP_BAP_CALL = 1,       /* the client wants to call */
       PPP_BAP_CALLBACK = 3,   /* it wants to be called */
       PPP_BAP_LINK_DROP = 5, PPP_BAP_CALL_STATUS = 7 };
enum { PPP_BAP_ACK = 0,
       PPP_BAP_NAK,            /* not now */
       PPP_BAP_REJ,            /* requests of this kind are not served */
       PPP_BAP_FULL_NAK };     /* not while the bundle has as many links as it has */
#define PPP_BAP_NUMBER_MAX 20  /* digits of a telephone number */
typedef struct {
    uint8_t  type;             /* PPP_BAP_CALL and so on */
    uint8_t  settled;          /* the answer is given already: this is only to tell */
    uint8_t  no_number;        /* the client knows the number to call */
    uint8_t  has_disc;
    uint16_t disc;             /* the link to drop, by the discriminator we gave it */
    uint8_t  status, action;   /* PPP_BAP_CALL_STATUS: 0 the link came up, else a cause of
                                  Q.931 or 255; 1: it tries again */
    const uint8_t *opts; size_t len;       /* for ppp_bap_number() */
} ppp_bap_request_t;
typedef struct {
    uint8_t  code;             /* PPP_BAP_ACK and so on; a Nak before the call of bap_cb */
    uint8_t  unique;           /* how many digits of number, from the right, differ from
                                  the number that the client has called */
    char     number[PPP_BAP_NUMBER_MAX + 1];   /* digits only: where to call */
} ppp_bap_answer_t;
/* The next number at which the client can be called: 1, or 0 at the end; *pos
 * is 0 for the first. unique as in ppp_bap_answer_t; the digits before those
 * may be missing. Of a longer number the last digits. Any octets but NUL. */
int ppp_bap_number(const ppp_bap_request_t *q, size_t *pos, char number[PPP_BAP_NUMBER_MAX + 1],
                   unsigned *unique);

typedef struct {
    const char *name;
    const char *secret;        /* plaintext; needed for CHAP */
} ppp_user_t;

/* A login checked elsewhere first (a RADIUS server, srv/radius.h), without
 * holding up whoever feeds ppp_input_bytes. ppp_config_t.check_cb is shown
 * each login once, as the peer sent it, and answers PPP_CHECK_PENDING (the
 * verdict comes later through ppp_auth_done) or PPP_CHECK_LOCAL (check it
 * against the user table here and now, as without check_cb). While a
 * login is pending, the peer's repeats of it start nothing new: a CHAP
 * Response is dropped, a PAP request only moves the identifier our answer
 * will carry to its own. Nor does the authentication time run out: the
 * owner must answer (srv/radius.c always does, within its tries). */
#define PPP_LOGIN_VAL_MAX 128  /* longest PAP password sent to check_cb (RFC
                                  2865 5.2); a longer one is checked here */
typedef struct {
    unsigned method;           /* PPP_AUTH_*, the one in force */
    uint32_t serial;           /* names this login to ppp_auth_done */
    uint8_t  id;               /* the Identifier of the peer's packet (CHAP's is
                                  the challenge's, which the answer repeats) */
    const uint8_t *user; size_t ulen;      /* the name as the peer sent it */
    const uint8_t *value; size_t vlen;     /* PAP: the password; CHAP: the Value, 16
                                              octets (CHAP-MD5) or 49 (MS-CHAP) */
    const uint8_t *challenge; size_t clen; /* CHAP: our challenge, 8 octets for
                                              MS-CHAP v1, 16 for the others; PAP: none */
} ppp_login_t;
#define PPP_CHECK_LOCAL   0
#define PPP_CHECK_PENDING 1
/* What the check that accepted a login gives for MS-CHAP's answer and keys */
typedef struct {
    uint8_t has_resp;          /* MS-CHAPv2: auth_resp holds the authenticator response */
    uint8_t auth_resp[42];     /* "S=" and 40 hex digits (RFC 2759 section 5) */
    uint8_t has_keys;          /* the MPPE keys below are given */
    uint8_t send[16], recv[16];      /* MS-CHAPv2: the master start keys, ours to
                                        send and to receive with (RFC 2548
                                        MS-MPPE-Send-Key and -Recv-Key) */
    uint8_t lm_key[8], nt_key[16];   /* MS-CHAP v1: the LAN Manager hash's first 8
                                        octets and the NT hash's hash (RFC 2548
                                        MS-CHAP-MPPE-Keys) */
    /* what the check says of this user's encryption, with or without keys */
    uint8_t mppe_required;     /* the link must run MPPE or end, as with
                                  ppp_config_t.encrypt (RFC 2548 2.4.4) */
    uint8_t mppe_lens;         /* the key lengths allowed, PPP_MPPE_LEN_*;
                                  0 = any (RFC 2548 2.4.5) */
} ppp_login_keys_t;
#define PPP_MPPE_LEN_40   1u
#define PPP_MPPE_LEN_56   2u
#define PPP_MPPE_LEN_128  4u
/* the verdicts of ppp_auth_done, and ppp_counters_t.auth_via */
#define PPP_LOGIN_LOCAL     0  /* (auth_via) checked here alone */
#define PPP_LOGIN_ACCEPT    1  /* accepted elsewhere: keys as given. For
                                  MS-CHAPv2 without has_resp it counts as a
                                  reject: the peer would refuse our Success */
#define PPP_LOGIN_REJECT    2  /* refused there: the user table decides */
#define PPP_LOGIN_NO_ANSWER 3  /* no answer from there: the user table decides */

/* packet compression algorithms; ppp_config_t.comp is a mask of the ones
 * allowed. Where the peer offers both, Deflate is used. */
#define PPP_COMP_NONE     0u
#define PPP_COMP_DEFLATE  1u   /* RFC 1979 */
#define PPP_COMP_MPPC     2u   /* RFC 2118 */
#define PPP_COMP_MPPE     4u   /* RFC 3078 encryption; not a cfg.comp bit, a
                                  marker for the data path and status */
/* Octets per millisecond the compressor is given at the most when
 * ppp_config_t.comp_rate is 0. It bounds the processor time compression
 * can take: ppp_send_ip answers PPP_ERR_FULL while the allowance is used
 * up, and never compresses more than one full-size packet between two
 * calls of ppp_tick. */
#ifndef PPP_COMP_RATE
#define PPP_COMP_RATE     40
#endif

typedef struct {
    /* --- authentication --- */
    unsigned auth;             /* PPP_AUTH_* mask, default none */
    const char *hostname;      /* our name in CHAP challenges, default "v90d" */
    /* Static user table, searched when the callbacks below are NULL.
     * The array and its strings must outlive the session. */
    const ppp_user_t *users;
    size_t n_users;
    /* Optional: look up a user's plaintext secret. Copy at most max octets
     * to secret and return the length, or -1 if the user is unknown. */
    int (*secret_cb)(void *ctx, const uint8_t *user, size_t ulen,
                     uint8_t *secret, size_t max);
    /* Optional: check a PAP name/password pair yourself (for example
     * against hashed storage). Return nonzero to accept. When NULL, PAP is
     * checked against secret_cb / the user table. */
    int (*pap_cb)(void *ctx, const uint8_t *user, size_t ulen,
                  const uint8_t *pass, size_t plen);
    /* Optional: check each login elsewhere first (see ppp_login_t). NULL:
     * every login is checked here at once, as before. */
    int (*check_cb)(void *ctx, const ppp_login_t *l);
    /* nonzero: accept an MS-CHAP v1 response that carries only the LM
     * response (Flags octet 0), on the right password. The original Windows
     * 95 Dial-Up Networking sends this. Off by default: the LAN Manager hash
     * ignores letter case and takes only the first 14 octets, so such a login
     * is far weaker than an NT one, and it yields no MPPE keys (a link that
     * requires encryption still ends PPP_END_ENCRYPT_REQUIRED). A client that
     * sends an NT response is checked strictly whatever this is set to. */
    uint8_t  mschap1_lm_ok;

    /* --- addresses (see PPP_IP4) --- */
    uint32_t our_ip;           /* announced in our IPCP request */
    uint32_t peer_ip;          /* assigned to the peer; 0 accepts what it asks */
    uint32_t dns1, dns2;       /* RFC 1877 answers; 0 rejects the option */
    uint32_t wins1, wins2;     /* the same for its NetBIOS name servers (WINS) */

    /* --- link --- */
    uint16_t mru;              /* our MRU, 0 or 1500 = default (not sent) */
    uint16_t mss_max;          /* the largest TCP MSS the caller's own path takes (the
                                  tunnel's MTU less 40); 0 = no cap of its own */    uint32_t accm;             /* control characters the peer must escape
                                  towards us; default 0 (none) */
    uint8_t  no_pfc;           /* nonzero: no Protocol-Field-Compression */
    uint8_t  no_acfc;          /* nonzero: no Address/Control compression */
    uint8_t  no_magic;         /* nonzero: do not request a Magic-Number */
    uint32_t restart_ms;       /* Restart timer, 0 = 3000 */
    uint8_t  max_configure;    /* 0 = 10 */
    uint8_t  max_terminate;    /* 0 = 2 */
    uint8_t  max_failure;      /* 0 = 5 */
    /* --- packet compression (CCP) --- */
    unsigned comp;             /* PPP_COMP_* mask; 0 = CCP is not spoken
                                  (Protocol-Reject). Default: both */
    uint8_t  encrypt;          /* 0 (default): MPPE on request -- a caller
                                  that asks for it in CCP, after an MS-CHAPv2
                                  login, gets it, and then nothing goes in
                                  the clear (with MPPC inside it when the
                                  caller asks for both and comp has it); any
                                  other caller gets the
                                  compression it asks for. Nonzero: MPPE
                                  required (RFC 3078) in CCP, keyed from
                                  MS-CHAPv2 (needs cfg.auth &
                                  PPP_AUTH_MSCHAPV2); with MPPC inside it
                                  as above, never compression alone.
                                  Option 18 then asks for 128-bit keys, or the
                                  strongest of 56 and 40 a peer without them
                                  has (Windows 9x/ME); stateless asked for
                                  first, stateful taken when the peer wants it
                                  (a Windows client on a modem). Default off.
                                  A login checked elsewhere can require MPPE
                                  for its caller alone (ppp_login_keys_t). */
    uint8_t  mppe_off;         /* nonzero: no MPPE, whoever asks */
    uint8_t  mppe_lens;        /* the key lengths allowed, PPP_MPPE_LEN_*;
                                  0 = all three. A client that asks for none
                                  of them counts as one that did not ask */
    uint8_t  comp_no_rx;       /* nonzero: compress what we send only; ask
                                  the peer for nothing */
    uint8_t  deflate_wbits;    /* Deflate window we ask the peer to use
                                  towards us, 8..PPP_DEFLATE_RX_MAX_WBITS
                                  (RFC 1979 allows up to 15, but our
                                  decompressor holds no more);
                                  0 = PPP_DEFLATE_RX_MAX_WBITS */
    uint16_t comp_rate;        /* octets per ms for the compressor,
                                  0 = PPP_COMP_RATE */
    uint32_t comp_reset_ms;    /* wait for the answer to a CCP Reset-Request
                                  before it is repeated, 0 = restart_ms.
                                  The answer queues behind a frame in
                                  transmission at either end: on a slow
                                  line that is longer than a Restart
                                  period, and a repeat that comes after
                                  the peer has reset makes it reset again */
    uint32_t echo_interval_ms; /* LCP echo keepalive period, 0 = off */
    uint8_t  echo_max_fail;    /* unanswered echoes before the peer is
                                  declared dead, 0 = 3 */
    /* Seed for magic numbers and CHAP challenges. The library has no
     * entropy source of its own: give it something unpredictable (for
     * example from /dev/urandom) and/or call ppp_add_entropy(). */
    uint32_t seed;
    /* and more of it, mixed in with the seed at ppp_init (NULL = none):
     * the 32 bits of seed alone can be searched through */
    const uint8_t *entropy; size_t entropy_n;

    /* --- callbacks --- */
    void *ctx;
    /* an IP packet arrived from the peer */
    void (*ip_rx)(void *ctx, const uint8_t *pkt, size_t len);
    /* the phase changed; on PPP_PHASE_DEAD the caller should hang up and
     * then call ppp_lower_down() (not from inside this callback) */
    void (*phase_cb)(void *ctx, ppp_phase_t phase);
    /* Optional, for a per-call log: every control packet (LCP, PAP, CHAP,
     * IPCP, CCP, any protocol from 0x8000 up) received (out 0) or queued to
     * send (out 1), never IP. ms is the time since ppp_init (ppp_tick's
     * sum); pkt the packet from its Code octet, n octets of it (at most
     * PPP_TRACE_MAX); len its whole length. So that no name, password or
     * challenge answer is given, the content comes only with packets known
     * to hold none: the options and callback fields of LCP, IPCP, CCP and
     * CBCP, the magic number of LCP's Echo-Request to Time-Remaining (not
     * the text after it, but for a version: ppp_ident_version), the error
     * number some Terminate-Requests carry,
     * and the header of a packet that a reject repeats. Every other packet
     * or protocol, PAP and CHAP too, gives its 4-octet header alone.
     * Received packets are traced as they arrive, before they are judged
     * (also those discarded in the phase they came in), one in multilink
     * fragments when it is whole, on the first link of its bundle. */
    void (*trace)(void *ctx, int out, uint32_t ms, uint16_t proto,
                  const uint8_t *pkt, size_t n, size_t len);
    /* nonzero: no Van Jacobson TCP/IP header compression (IPCP option 2,
     * RFC 1144), neither asked for nor taken. Default (0): asked for (16
     * slots) and given to a peer that asks for it, each way on its own */
    uint8_t  no_vj;
    /* callback (ppp_callback_t) */
    uint8_t  callback;         /* nonzero: the peer may ask for it */
    /* after each accepted login: fill allow (cb is all 0 before). Returns -1
     * to end the link. NULL: no callback for anybody */
    int (*callback_cb)(void *ctx, const char *user, ppp_callback_t *cb);
    /* nonzero: number, as the peer gave it, is taken. NULL: any is */
    int (*callback_to)(void *ctx, const char *number);
    /* multilink */
    uint8_t  multilink;        /* nonzero: offered and taken. Needs a login */
    uint8_t  disc_n;           /* our endpoint discriminator: its class, then the */
    uint8_t  disc[PPP_DISC_MAX];   /* address; the same on every link. 0: none sent */
    /* after a login on a link that has multilink: another link here, or NULL,
     * and in *max how many links this link's user may have */
    struct ppp *(*other_link)(void *ctx, unsigned *max);
    /* the link that the bundle began with has gone and the one of ctx goes
     * on with it; from: the ctx of the other */
    void (*took_over)(void *ctx, void *from);
    /* Memory for the fragments that wait for others: n octets, or NULL when
     * there are none, and back with mp_put. Taken when a second link joins,
     * or when a client with one link sends a packet in parts, and given back
     * when the session ends. NULL (default): no second link joins. */
    void *(*mp_get)(size_t n);
    void (*mp_put)(void *m);
    /* bandwidth allocation, for a user who may have more than one link */
    uint16_t link_disc;        /* this link's discriminator, unlike the other's; 0: off */
    uint8_t  caller;           /* nonzero: our modem has called */
    /* a request of the client (ppp_bap_request_t): fill *a, unless it is
     * settled. ctx: of the link the bundle began with. NULL: only refusals */
    void (*bap_cb)(void *ctx, const ppp_bap_request_t *q, ppp_bap_answer_t *a);
} ppp_config_t;
#define PPP_TRACE_MAX 64
/* 1: the n octets are an LCP Identification (RFC 1570 1.1) whose text is
 * "MSRASV" with digits and dots, the version of the client's system, and
 * nothing else */
static inline int ppp_ident_version(const uint8_t *pkt, size_t n)
{
    static const uint8_t mark[] = { 'M', 'S', 'R', 'A', 'S', 'V' };
    size_t i;
    if (n < 15 || pkt[0] != 12 || ((size_t)pkt[2] << 8 | pkt[3]) != n) return 0;
    for (i = 8; i < n; i++)
        if (i < 14 ? pkt[i] != mark[i - 8] : (pkt[i] < '0' || pkt[i] > '9') && pkt[i] != '.') return 0;
    return 1;
}

typedef struct {
    uint32_t rx_frames;        /* good frames */
    uint32_t rx_bad_fcs;
    uint32_t rx_runts;
    uint32_t rx_overlong;
    uint32_t rx_aborts;
    uint32_t rx_bad_header;    /* malformed or non-negotiated compression */
    uint32_t rx_discards;      /* valid frames not acceptable in this phase */
    uint32_t rx_unknown_proto; /* answered with Protocol-Reject */
    uint32_t tx_frames;
    uint32_t tx_dropped;       /* control frames lost to a full tx buffer */
    uint16_t peer_mru, our_mru;  /* the MRUs as LCP last agreed them (0: never opened);
                                    kept after the link goes down, for the call's log */
    uint8_t  win98;            /* the caller's first LCP request was Windows 98's
                                  (MS-CHAP v1 offered first) */
    uint8_t  auth_why;         /* why the login failed: PPP_AUTH_WHY_* */
    uint8_t  auth_via;         /* who decided the last login: PPP_LOGIN_LOCAL, or
                                  check_cb's verdict (ACCEPT, or REJECT / NO_ANSWER
                                  and then the user table) */
    uint8_t  auth_result;      /* the last login: 0 none yet, 1 accepted, 2 refused */
    uint8_t  auth_lm;          /* the login was taken from an MS-CHAP v1 LM-only
                                  response (cfg.mschap1_lm_ok): for the log */
    uint32_t echo_tx, echo_rx;          /* LCP echoes: ours sent, and answered */
    uint32_t echo_ms;                   /* what the last answer took */
    uint32_t echo_peer;                 /* the peer's */
    uint32_t tx_again, rx_again;        /* requests sent again without an answer, and the
                                           peer's Configure-Requests that came again */
    uint32_t ip_up_ms;                  /* ppp_init to the first time IP was up, 0 = not yet */

    /* from here on: the bundle's */
    uint32_t rx_ip, tx_ip;
    uint32_t tx_too_big;       /* IP datagrams over the peer's MRU: dropped */
    uint32_t mss_clamped;      /* TCP SYNs (either way) whose MSS was lowered to fit */
    uint16_t mss;              /* the MSS SYNs were last held to (ppp_link_mss) */
    /* packet compression. The algorithms are the last ones agreed in this
     * session (PPP_COMP_*): they stay when CCP or the link goes down, so
     * that the figures can be read after the call. */
    uint8_t  comp_tx, comp_rx;          /* towards / from the peer */
    uint8_t  comp_tx_wbits, comp_rx_wbits;   /* Deflate window, 0 for MPPC */
    uint32_t comp_tx_in;       /* octets of the IP packets given to the compressor */
    uint32_t comp_tx_out;      /* octets sent for them (information fields) */
    uint32_t comp_tx_native;   /* of those packets, sent uncompressed: no gain */
    uint32_t comp_tx_resets;   /* Reset-Requests from the peer */
    uint32_t comp_tx_purged;   /* compressed packets taken back out of the
                                  transmit buffer when one came */
    uint32_t comp_rx_in;       /* octets received while a decompressor was on */
    uint32_t comp_rx_out;      /* octets of the packets they became */
    uint32_t comp_rx_errors;   /* out of step: Reset-Request sent */
    uint32_t comp_rx_dropped;  /* compressed packets discarded for it */
    uint32_t ccp_opens;        /* times CCP reached Opened */
    /* MPPE negotiation, for the log of a call that did not encrypt: the
     * peer's last option 18 request, and its last Nak of ours (each valid
     * when its PPP_MPPE_SEEN_* bit is set in mppe_seen) */
    uint32_t mppe_peer_req, mppe_peer_nak;
    uint8_t  mppe_seen;
    uint8_t  mppe_stateful;    /* MPPE agreed stateful: 1 towards, 2 from the peer */
    uint8_t  mppe_mppc;        /* MPPC inside MPPE agreed: 1 towards, 2 from the peer */
    uint8_t  mppe_keybits;     /* MPPE key length agreed: 40, 56 or 128 (0: none) */
    uint8_t  mppe_again;       /* times CCP opened again under MPPE, which went on with
                                  its key and count (stays at 255) */
    uint8_t  mppe_v1;          /* that MPPE was keyed from MS-CHAP v1: the same key
                                  both ways (RFC 3079), so weak */
    /* Van Jacobson header compression: slots agreed towards / from the peer
     * (0: not in use that way), and the TCP packets each way */
    uint8_t  vj_tx_slots, vj_rx_slots;
    uint32_t vj_tx_comp, vj_tx_uncomp;  /* sent compressed / uncompressed (slot set) */
    uint32_t vj_rx_comp, vj_rx_uncomp;  /* received and rebuilt */
    uint32_t vj_errors;                 /* received and dropped: tossed after a lost
                                           frame, or malformed */
    uint32_t mp_tx, mp_rx;              /* multilink fragments sent, received */
    uint32_t mp_lost;                   /* ... that never came, or too late */
} ppp_counters_t;
#define PPP_MPPE_SEEN_REQ 1u
#define PPP_MPPE_SEEN_NAK 2u

typedef struct {
    ppp_phase_t phase;
    ppp_end_t   end_reason;
    uint8_t     lcp_state;     /* PPP_FSM_* */
    uint8_t     ipcp_state;
    uint8_t     ccp_state;
    uint8_t     comp_tx, comp_rx;   /* PPP_COMP_* in force right now */
    unsigned    auth;          /* method negotiated: PPP_AUTH_* (one bit) */
    int         authenticated;
    char        peer_name[PPP_NAME_MAX + 1];
    int         ip_up;         /* IPCP is Opened: IP may flow */
    uint32_t    our_ip, peer_ip, dns1, dns2;
    uint16_t    our_mru, peer_mru;
    uint32_t    tx_accm, rx_accm;
    uint32_t    our_magic, peer_magic;
    uint8_t     multilink;     /* agreed both ways on this link */
    uint8_t     links;         /* links in its bundle now */
    uint32_t    rx_octets, tx_octets;  /* on this link, framing included */
    ppp_counters_t counters;
} ppp_status_t;

typedef struct ppp ppp_t;

/* Fragments that wait for others */
typedef struct {
    struct { uint32_t seq; uint16_t len; uint8_t flags; } frag[PPP_MP_FRAGS];
    uint8_t  buf[PPP_MP_BUF];  /* their octets, in the order of the numbers */
} ppp_mp_kept_t;

/* Bandwidth allocation's part of a bundle */
typedef struct {
    uint8_t  on;               /* option 23 was agreed both ways on the first link */
    uint32_t favored;          /* our Favored-Peer number; 0: the peer rejected the option */
    /* the last request and its answer, for one that comes again */
    uint8_t  type, id;
    uint8_t  answer_n, answer[8 + PPP_BAP_NUMBER_MAX];     /* 0 octets: none */
    uint32_t age_ms;
    /* a Callback-Request that was accepted, and the indication of how it went */
    uint8_t  call_open, call_id;
    uint8_t  status, status_id;
    uint8_t  tries;            /* transmissions left plus 1, 0 = none is under way */
    uint32_t timer;
    /* octets sent on all links: at the last count, and in the time before it */
    uint32_t sample_ms, mark, sent;
    uint8_t  links;            /* how many there were at that count */
} ppp_bap_t;

/* Multilink's part of a bundle */
typedef struct {
    uint16_t mrru;             /* the longest packet the peer puts together, as agreed on
                                  the first link; 0 = no multilink */
    uint32_t tx_seq;           /* the next number to send */
    uint8_t  tx_on;            /* every packet goes out with multilink headers */
    uint8_t  turn;             /* the link that took the last small packet */
    uint8_t  tx_marked;        /* a fragment was queued on tx_first ... */
    uint32_t tx_mark;          /* ... and is out when its tx_octets gets here */
    ppp_t   *tx_first;         /* the link to send on first when another has joined */
    uint8_t  rx_on;            /* a fragment has come */
    uint8_t  n;                /* fragments kept */
    uint16_t used;             /* octets of them */
    uint32_t next;             /* the first number not passed up or given up */
    uint32_t astray;           /* fragments in a row with a number before it */
    uint32_t wait_ms;          /* time without a packet passed up while some are kept */
    ppp_mp_kept_t *kept;       /* from mp_get; NULL: none taken, and n is 0 */
} ppp_mp_t;

/* What belongs to the client's session and not to the line it came on: the
 * addresses, header compression, packet compression and encryption. */
typedef struct {
    ppp_t       *link;         /* the link whose storage this is. Without multilink
                                  headers its packets go out on it */
    ppp_t       *links[PPP_MP_LINKS];  /* all of its links */
    uint8_t      n_links;
    ppp_config_t cfg;
    ppp_fsm_t    ipcp, ccp;
    ppp_fsm_t    bacp;         /* Initial until the client's first request */
    ppp_bap_t    bap;
    uint8_t      scratch[256];

    /* the MPPE start keys and rules of the login that began the bundle, as
     * in ppp_t */
    uint8_t  mppe_send[16], mppe_recv[16];
    uint8_t  mppe_short_send[8], mppe_short_recv[8];
    uint8_t  mppe_have, mppe_v1, login_mppe, login_lens;

    /* IPCP */
    uint8_t  w_addr, ipcp_closing, addr_naks;
    uint8_t  w_vj;             /* VJ asked for in our next IPCP request */
    uint8_t  pend_vj_slots, pend_vj_cid;   /* the peer's VJ option we Acked (0 slots: none) */
    ppp_vj_t vj;               /* the header compression state, both ways */
    uint8_t  vjbuf[PPP_MAX_MRRU];
    uint8_t  mssbuf[PPP_MAX_MRU];   /* a SYN being clamped (ppp_mss_clamp) */
    uint32_t our_ip, peer_ip, pend_peer_ip;

    /* CCP: what we ask for (our receive direction), one algorithm at a
     * time; what the peer's last acceptable request asked for (our
     * transmit direction); what is in force while Opened */
    uint8_t  cw_opt;           /* option type of our request, 0 = none */
    uint8_t  cw_wbits, cw_tried, cw_naks;
    uint8_t  cpend_opt, cpend_wbits, cchosen;
    uint8_t  tx_alg, rx_alg;   /* PPP_COMP_* */
    uint8_t  cw_mppe, cpend_mppe;  /* our request / the peer's offers MPPE on option 18 */
    uint8_t  cw_mppc, cpend_mppc;  /* ... with MPPC inside it */
    uint8_t  mppc_asked;       /* the peer has shown that it does MPPC inside MPPE */
    uint8_t  mppc_refused;     /* ... and refused it in our request */
    uint8_t  tx_mppc, rx_mppc; /* MPPC runs inside MPPE, towards / from the peer */
    uint8_t  cw_want_h;        /* ask for stateless MPPE (H bit) in our next request */
    uint8_t  cw_mppe_h, cpend_mppe_h;  /* the H bit of our last request / of the
                                  peer's request we accepted */
    uint32_t mppe_key;         /* the MPPE key length bit (S, M or L) we ask for
                                  and accept: 128-bit until the peer shows it
                                  has only shorter ones, then its strongest */
    uint32_t mppe_floor;       /* the strongest key bit of the peer's own
                                  request (0: none yet): no Nak goes below it */
    uint32_t cw_mppe_key, cpend_mppe_key;  /* that bit in our last request / in
                                  the peer's request we accepted */
    uint8_t  mppe_asked;       /* on request: the caller asked for MPPE (with
                                  our keys in hand): it gets MPPE, nothing in
                                  the clear */
    uint8_t  ccp_switch;       /* ... while our request was for compression:
                                  make the next one MPPE */
    uint8_t  mppe_redos;       /* CCP renegotiated for want of MPPE both ways */
    uint32_t ccp_wait_ms;      /* on request: CCP not opened yet, waiting this
                                  much longer for the caller's request */
    uint8_t  ccp_redo;         /* the two directions came up at different key
                                  lengths: negotiate CCP again (not keyed yet) */
    uint8_t  mppe_started;     /* MPPE was keyed once this authentication; a CCP
                                  re-open must not re-key it (RC4 keystream reuse) */
    uint32_t mppe_to, mppe_from;   /* option 18 as agreed then, towards and from
                                  the peer: a CCP re-open must agree the same */
    ppp_mppe_t mppe;           /* the encryption session, keyed at ccp_up */
    uint32_t enc_wait_ms;      /* with encryption required: time in the network
                                  phase without MPPE up; the link ends when it
                                  passes CCP's whole retry span */
    uint16_t tx_seq, rx_seq;   /* Deflate sequence number / MPPC coherency count */
    uint8_t  rx_wait;          /* out of step: waiting for the peer to start afresh */
    uint8_t  rr_id, rr_tries;
    uint32_t rr_timer;
    int32_t  comp_credit;

    ppp_counters_t cnt;        /* the bundle's part of them, from rx_ip on */

    /* compressor (transmit) and decompressor (receive) of the algorithm
     * agreed for each direction, and one packet's worth of work area each */
    union { ppp_deflate_enc_t d; ppp_mppc_enc_t m; } cenc;
    union {
        struct {
            ppp_deflate_dec_t s;
            uint8_t win[PPP_DEFLATE_RX_WSIZE];   /* s.win points here, set when
                                                    CCP comes up */
        } d;
        ppp_mppc_dec_t m;
    } cdec;
    uint8_t  cbuf_tx[PPP_MAX_MRU + 8], cbuf_rx[PPP_MAX_MRRU + 8];
    ppp_mp_t mp;
} ppp_bundle_t;

/* The session object: the link to one client, and the storage of a bundle.
 * Treat the contents as private; it is defined here only so the caller can
 * allocate it statically. It must not be moved after ppp_init. */
struct ppp {
    ppp_bundle_t *b;           /* the bundle this link belongs to: own, below */
    ppp_config_t cfg;
    ppp_phase_t  phase;
    ppp_end_t    end_reason;
    ppp_end_t    pending_close;
    ppp_fsm_t    lcp;
    uint8_t      scratch[256];

    /* LCP: what we request */
    uint8_t  w_mru, w_accm, w_magic, w_pfc, w_acfc;
    uint8_t  w_auth;           /* PPP_AUTH_* being requested */
    uint8_t  auth_tried;
    uint16_t mru;
    uint32_t accm, magic;
    /* LCP: what the peer's last acceptable request asked for */
    uint16_t pend_mru;
    uint32_t pend_accm, pend_magic;
    uint8_t  pend_pfc, pend_acfc;
    uint8_t  loop_count;
    uint32_t lcp_wait_ms;      /* both MS-CHAP versions allowed: our first LCP
                                  request waits this much longer for the
                                  caller's, which says whether it is Windows 98 */
    /* LCP: in force while Opened */
    uint16_t peer_mru;
    uint32_t tx_accm, peer_magic;
    uint8_t  tx_pfc, tx_acfc, rx_pfc, rx_acfc;
    /* multilink: asked for in our request; in the peer's; in force */
    uint16_t w_mrru;           /* our MRRU, 0 = multilink not asked for */
    uint8_t  w_short, w_disc, mrru_naks;
    uint16_t pend_mrru;
    uint8_t  pend_short, pend_disc_n, pend_disc[PPP_DISC_MAX];
    uint8_t  link_disc_seen;   /* a request of the peer in this call had option 23 */
    uint8_t  w_link_disc, pend_link_disc;
    uint8_t  bap;              /* option 23 agreed both ways */
    uint16_t mp_mrru;          /* the peer's MRRU, 0 = no multilink */
    uint8_t  mp_rx;            /* fragments are taken */
    uint8_t  mp_tx_short, mp_rx_short;     /* 12-bit numbers */
    uint8_t  peer_disc_n, peer_disc[PPP_DISC_MAX];
    uint32_t mp_last;          /* the last number received on this link */
    uint8_t  mp_stalled;       /* it was waited for in vain */
    uint32_t mp_hold_ms;       /* it has just joined: nothing is sent on it yet */
    uint32_t mp_ran_ms;        /* what the other link has run of the bundle's time
                                  since this one was ticked */
    uint32_t older_ms;         /* how long its session was up when it joined, 0 = the first link */
    uint32_t line_rate;        /* ppp_set_line() */
    size_t   line_below;
    /* keepalive */
    uint32_t echo_timer;
    uint8_t  echo_pending;
    uint8_t  echo_id, echo_open;   /* our last Echo-Request; 1 while its answer has not come */

    /* authentication */
    uint8_t  auth_proto;       /* PPP_AUTH_* in force */
    uint8_t  auth_done, auth_ok;
    uint8_t  auth_id, auth_tries;
    uint32_t auth_timer;
    uint8_t  challenge[16];
    char     peer_name[PPP_NAME_MAX + 1];
    /* MS-CHAPv2: the authenticator response to send on success, and the MPPE
     * master start keys derived from it (RFC 3079), for CCP to key MPPE */
    uint8_t  mschap2_resp[42];
    uint8_t  mppe_send[16], mppe_recv[16];
    uint8_t  mppe_short_send[8], mppe_short_recv[8];   /* the 40/56-bit start keys */
    uint8_t  mppe_have;
    uint8_t  mppe_v1;          /* those keys came from MS-CHAP v1: the receive key
                                  is the send key (RFC 3079), so both directions
                                  run the same RC4 keystream, which is weak
                                  (Windows 98 has nothing better) */
    uint8_t  login_mppe;       /* this login must encrypt (ppp_login_keys_t) */
    uint8_t  login_lens;       /* the MPPE key lengths it may use, 0 = any */
    /* a login with check_cb (ppp_login_t): its answer is awaited */
    uint8_t  login_wait;
    uint8_t  login_id;         /* the identifier our answer will carry */
    uint32_t login_serial;     /* of the login last handed to check_cb */
    uint8_t  login_ulen, login_vlen;
    uint8_t  login_user[PPP_NAME_MAX];     /* as it came, and kept: peer_name is for the log */
    uint8_t  login_val[PPP_LOGIN_VAL_MAX];

    /* callback */
    ppp_callback_t cb;
    uint8_t  pend_cb;          /* the operation the peer asked for plus 1, 0 = none */
    char     cb_asked[PPP_CB_NUMBER_MAX + 1];
    uint8_t  cb_state, cb_id, cb_tries;
    uint32_t cb_timer;

    uint32_t vj_lost_seen;     /* frames lost on the way in, as last told to VJ */
    size_t   comp_queue;       /* ppp_set_comp_queue() */

    /* nonce generator */
    uint8_t  pool[16];
    uint32_t pool_ctr;
    uint32_t uptime_ms, rx_octets;
    uint32_t tx_octets;        /* given out by ppp_output_bytes */

    ppp_counters_t cnt;
    ppp_hdlc_rx_t  rx;
    size_t   tx_head, tx_tail;
    uint8_t  txbuf[PPP_TX_BUF];

    ppp_bundle_t own;
};

/* Fill cfg with the defaults described above. */
void ppp_config_default(ppp_config_t *cfg);

/* Initialise a session (phase Dead). cfg is copied; the strings, the user
 * table and the callbacks it points to must stay valid. */
void ppp_init(ppp_t *p, const ppp_config_t *cfg);
/* The same for a session every octet of which is already 0 (its owner
 * cleared it ahead of time): ppp_init without its clear of the whole
 * object (about 200 kB). */
void ppp_init_zeroed(ppp_t *p, const ppp_config_t *cfg);

/* Carrier is up: start LCP. Carrier is gone: drop everything, phase Dead.
 * Once a session has ended (phase Dead) all input is ignored until the
 * carrier has cycled through ppp_lower_down() and ppp_lower_up(). */
void ppp_lower_up(ppp_t *p);
void ppp_lower_down(ppp_t *p);

/* Close the link gracefully (Terminate-Request ...). The phase reaches
 * Dead once the peer acknowledges or the retries run out. */
void ppp_close(ppp_t *p);

/* Feed octets received from the modem. */
void ppp_input_bytes(ppp_t *p, const uint8_t *buf, size_t n);

/* Pull up to max octets to transmit to the modem; returns the count.
 * ppp_output_pending() tells how many are waiting. */
size_t ppp_output_bytes(ppp_t *p, uint8_t *buf, size_t max);
size_t ppp_output_pending(const ppp_t *p);

/* On a link that loses frames (no error control underneath), every lost
 * compressed packet costs the ones queued behind it: they were compressed
 * against a history the peer no longer has. This bounds that queue: with
 * more than `octets` waiting in the transmit buffer, ppp_send_ip() answers
 * PPP_ERR_FULL while a compressor is on. 0 = no bound (the default after
 * ppp_init). The owner sets it when it knows what the link is. */
void ppp_set_comp_queue(ppp_t *p, size_t octets);

/* The longest packet the client takes in this session, from the network
 * phase on: with multilink its MRRU, else its MRU. It is the same on each
 * link and does not change when a link joins or drops. An IP packet that is
 * encrypted is PPP_MPPE_OVERHEAD longer, and has PPP_MAX_MRU at most. */
unsigned ppp_session_mru(const ppp_t *p);
/* mss_max of ppp_config_t anew, when the owner knows what the call takes */
void ppp_set_mss_max(ppp_t *p, unsigned mss);

/* 1 when both links agreed on multilink with the same endpoint discriminator:
 * as far as RFC 1990 can tell, one computer on two lines */
int ppp_same_client(const ppp_t *p, const ppp_t *q);
/* whether the login on p gave this name, octet for octet */
int ppp_login_is(const ppp_t *p, const char *name);
/* For multilink: how fast the line sends, and how many octets wait below
 * this library, so that each link is given its part of a packet. */
void ppp_set_line(ppp_t *p, uint32_t bit_s, size_t below);

/* How the call went that a Callback-Request on p's bundle was promised
 * (PPP_BAP_CALLBACK): 0 the link has joined, else a cause of Q.931 or 255. The
 * client is told until it answers. Nothing is done when none was promised. */
void ppp_bap_called(ppp_t *p, unsigned status);
int  ppp_bacp_open(const ppp_t *p);

/* New values for ppp_config_t.restart_ms (0 = 3000) and .comp_reset_ms in
 * the middle of a session, as when the line's rate changes. Nothing else
 * changes: a timer already running counts down what it began with, and
 * takes the new value when it next starts. */
void ppp_set_timers(ppp_t *p, uint32_t restart_ms, uint32_t comp_reset_ms);

/* Queue an IP packet for the peer. Returns 0 on success, PPP_ERR_DOWN if
 * IPCP is not Opened, PPP_ERR_SIZE if it exceeds the peer's MRU,
 * PPP_ERR_FULL if the transmit buffer has no room right now, or (with
 * compression on) the compressor's allowance is used up: try again after
 * the next ppp_tick. With compression on the packet is compressed here. */
#define PPP_ERR_DOWN  (-1)
#define PPP_ERR_SIZE  (-2)
#define PPP_ERR_FULL  (-3)
int ppp_send_ip(ppp_t *p, const uint8_t *pkt, size_t len);

/* TCP MSS clamping. Every caller's IP shares one tunnel whose MTU is our
 * configured MRU, or the caller's where that is smaller; ppp_send_ip refuses
 * a packet over the MRU, and a sender may never see the ICMP that names it.
 * The MSS option of every TCP SYN, either way, is therefore lowered to
 * ppp_link_mss: the smaller MRU of the two ends, less the 4 octets of MPPE
 * or MPPC when one is on, less 40 for the IPv4 and TCP headers.
 * ppp_mss_clamp lowers it in an IPv4 packet in place, fixing the TCP
 * checksum: 1 = changed, 0 = left alone (not a TCP SYN, a fragment, no MSS
 * option, already small enough, malformed). */
int      ppp_mss_clamp(uint8_t *ip, size_t len, unsigned mss);
unsigned ppp_link_mss(const ppp_t *p);

/* Advance time by ms milliseconds (restart timers, keepalive, auth
 * timeout). Call it regularly, e.g. every 10..100 ms. */
void ppp_tick(ppp_t *p, uint32_t ms);

/* The verdict on the login handed to check_cb as serial (PPP_LOGIN_ACCEPT,
 * _REJECT or _NO_ANSWER; k: what came with an accept, NULL for none). A
 * reject or no answer has the user table decide, so a user of ours can
 * always log in. Ignored unless that login is still waiting (the link went
 * down, or a later login took its place). Not from inside a callback. */
void ppp_auth_done(ppp_t *p, uint32_t serial, int verdict, const ppp_login_keys_t *k);
/* the serial of the login waiting for ppp_auth_done, 0 = none */
uint32_t ppp_auth_pending(const ppp_t *p);

/* 1, the number and the delay in seconds when callback was agreed in this
 * session (also after it has ended), else 0 */
int ppp_callback(const ppp_t *p, char number[PPP_CB_NUMBER_MAX + 1], unsigned *delay_s);

/* Mix caller-provided randomness into the nonce generator. */
void ppp_add_entropy(ppp_t *p, const uint8_t *data, size_t n);

/* Snapshot of the session. Counters restart at each ppp_lower_up(). */
void ppp_get_status(const ppp_t *p, ppp_status_t *st);

#endif
