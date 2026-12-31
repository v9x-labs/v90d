/* A RADIUS client for the PPP logins (issue #36): an Access-Request (RFC
 * 2865) for each login a port's PPP hands over (ppp.h, check_cb), over UDP
 * to one server, its answer read in the daemon's loop and handed back.
 *
 *   PAP          User-Password, hidden as RFC 2865 5.2 has it
 *   CHAP-MD5     CHAP-Password and CHAP-Challenge (RFC 2865 5.3, 5.40)
 *   MS-CHAP v1   Microsoft's MS-CHAP-Challenge and MS-CHAP-Response (RFC
 *                2548); an accept may bring MS-CHAP-MPPE-Keys
 *   MS-CHAPv2    MS-CHAP-Challenge and MS-CHAP2-Response; an accept must
 *                bring MS-CHAP2-Success (the authenticator response for the
 *                caller), and may bring MS-MPPE-Send-Key and -Recv-Key
 *   EAP          the caller's EAP packets as EAP-Message (RFC 3579), a request
 *                for each; the server's come back in Access-Challenges, with
 *                a State for the next request, until it accepts or rejects.
 *                An accept may bring the same two keys
 *
 * An accept of any login may bring MS-MPPE-Encryption-Policy and -Types (RFC
 * 2548 2.4.4 and 2.4.5): whether this user's link must be encrypted, and the
 * key lengths allowed. PAP and CHAP-MD5 make no keys, so with encryption
 * required such a login does not get in.
 *
 * Every request carries a Message-Authenticator (RFC 3579 3.2, HMAC-MD5),
 * first, as servers since the BlastRADIUS fixes want it; and NAS-Identifier
 * "v90d", NAS-IP-Address when the box knows its address, NAS-Port (the
 * telephone port), NAS-Port-Type Async, Service-Type Framed-User,
 * Framed-Protocol PPP and, when known, Called-Station-Id (the number
 * dialled). A reply counts only when its identifier, length, attributes,
 * Message-Authenticator (checked first; one is required unless the owner
 * turned that off for an old server: BlastRADIUS, CVE-2024-3596),
 * Response Authenticator and code are all
 * right; anything else is dropped as if it never came, and a reply that
 * never comes is sent again until the tries run out.
 *
 * An accept may also limit the call (Session-Timeout, Idle-Timeout,
 * Port-Limit), name the client's address (Framed-IP-Address), and bring what
 * the accounting needs (Class, User-Name, Acct-Interim-Interval).
 *
 * Accounting (RFC 2866, 2869) is a client of its own, radius_acct_t: a
 * record when a session starts, at intervals while it lasts, and when it
 * stops, each sent again until the RADIUS server answers it or the tries run
 * out.
 *
 * The packet work is pure C99 (radius_build, radius_reply and the hiding
 * helpers, for the tests); the client (radius_t) owns one UDP socket
 * connected to the server, a request per port at a time, and is driven from
 * the daemon's loop (radius_poll). Nothing blocks, nothing is allocated.
 * Written for this project from the RFCs. */
#ifndef V90D_RADIUS_H
#define V90D_RADIUS_H
#include <stddef.h>
#include <stdint.h>
#include "ppp.h"
#include "wake.h"

#define RADIUS_CALL_CHECK 256u  /* Service-Type Call-Check for a dialed route */
#define RADIUS_PORT        1812
#define RADIUS_MAX         4096  /* the longest packet (RFC 2865 section 3) */
#define RADIUS_REQ_MAX     512   /* the longest request we build, but for EAP */
#define RADIUS_EAP_REQ_MAX 2304  /* the longest with an EAP packet of 1500 octets in 6
                                    attributes, State and User-Name of 253, and the rest */
#define RADIUS_STATE_MAX   253   /* the longest State (RFC 2865 5.24) */
#define RADIUS_EAP_MTU     1344  /* the most we give as Framed-MTU: 1500 octets of Ethernet less
                                    28 of IP and UDP, and 128 for the other attributes */
#define RADIUS_ACCT_PORT   1813
#define RADIUS_CLASS_MAX   512   /* octets of Class attributes kept, headers included */
#define RADIUS_ACCT_MAX    1024  /* the longest Accounting-Request we build */
#define RADIUS_ACCT_SLOTS  8     /* accounting records waiting for their answers */
#define RADIUS_ACCT_TRIES  10    /* times a record is sent */
#define RADIUS_ACCT_WAIT   60000u    /* the wait between two tries doubles up to this (ms) */
#define RADIUS_SLOTS       4     /* requests in flight: a port has one at a time */
#define RADIUS_SECRET_MAX  64
#define RADIUS_PW_MAX      128   /* the longest User-Password (RFC 2865 5.2) */

/* codes */
#define RADIUS_ACCESS_REQUEST   1
#define RADIUS_ACCESS_ACCEPT    2
#define RADIUS_ACCESS_REJECT    3
#define RADIUS_ACCESS_CHALLENGE 11
#define RADIUS_ACCOUNTING_REQUEST  4
#define RADIUS_ACCOUNTING_RESPONSE 5

/* what a request says besides the login */
typedef struct {
    const ppp_login_t *login;
    uint32_t    nas_ip;          /* NAS-IP-Address, host order; 0 = not sent */
    unsigned    nas_port;        /* NAS-Port: the telephone port, 1 or 2 */
    const char *called;          /* Called-Station-Id; NULL or "" = not sent */
    const uint8_t *state; size_t state_n;    /* EAP: the State of the last Access-Challenge; 0 = none */
    uint8_t    *room;            /* EAP: RADIUS_EAP_REQ_MAX octets of the owner's, where radius_ask
                                    keeps the request until it is answered, given up or cancelled */
} radius_req_t;

/* The verdict on a login (the same numbers as ppp_auth_done's) */
#define RADIUS_ACCEPT     PPP_LOGIN_ACCEPT
#define RADIUS_REJECT     PPP_LOGIN_REJECT
#define RADIUS_NO_ANSWER  PPP_LOGIN_NO_ANSWER
#define RADIUS_CHALLENGE  4      /* EAP: no verdict yet, eap is for the caller */
typedef struct {
    uint32_t lns;                /* RFC 2868, one authenticated IPv4 L2TP target */
    int      bad_tunnel;
    char     password[RADIUS_SECRET_MAX + 1];
    int      verdict;            /* RADIUS_* */
    int      code;               /* the reply's code, 0 when none came */
    int      service;            /* with an accept: its Service-Type (RFC 2865 5.6),
                                    0 = none, -1 = above 255 or malformed */
    int      no_success;         /* an MS-CHAPv2 Access-Accept without a usable
                                    MS-CHAP2-Success: counted as a reject */
    int      tries;              /* requests sent for this login */
    /* EAP: the EAP packet of any reply, its pieces joined (0: none, or longer
     * than any PPP frame), and the State of a challenge */
    uint8_t  eap[PPP_MAX_MRU]; size_t eap_n;
    uint8_t  state[RADIUS_STATE_MAX]; size_t state_n;
    /* with an accept: what the RADIUS server says of the call */
    int      malformed;          /* the type of an attribute below whose length is wrong, 0 = none */
    uint32_t session_s, idle_s;  /* Session-Timeout, Idle-Timeout: seconds, 0 = none. In a challenge
                                    Session-Timeout is the client's time to answer it (RFC 3579 2.3) */
    int      has_ports; uint32_t ports;  /* Port-Limit */
    int      has_ip; uint32_t ip;        /* Framed-IP-Address, host order */
    uint32_t interim_s;          /* Acct-Interim-Interval: seconds, 0 = none */
    uint8_t  user[253]; size_t ulen;     /* User-Name, for the accounting; ulen 0 = none */
    uint8_t  cls[RADIUS_CLASS_MAX]; size_t clen;   /* the Class attributes as they came, one after the other */
    int      class_lost;         /* more Class than cls holds: the rest is left out */
    ppp_login_keys_t keys;       /* with an accept; its eap_code and eap_id with a reject too */
} radius_result_t;

/* ---- the packets (pure) ---- */

/* The Access-Request for q with identifier ident and Request
 * Authenticator ra (16 unpredictable octets) into out. Its length, or 0 if
 * it does not fit cap or the login cannot be sent (a password longer than
 * RADIUS_PW_MAX, a CHAP Value of the wrong length, an unknown method). */
size_t radius_build(uint8_t *out, size_t cap, uint8_t ident, const uint8_t ra[16],
                    const uint8_t *secret, size_t sl, const radius_req_t *q);
/* The reply pkt[0..n) to the request req (its identifier and Request
 * Authenticator) of a login by method (PPP_AUTH_*) whose CHAP Identifier
 * was chap_id: 0 and *r filled, or -1 when it is to be dropped (too short,
 * a length or an attribute out of bounds, another identifier, a code that
 * is no answer, a wrong Response Authenticator or Message-Authenticator,
 * or none of the latter with require_ma: the BlastRADIUS defence). For EAP
 * a Message-Authenticator is required whatever require_ma says (RFC 3579
 * 3.2). An Access-Challenge is one for EAP only; for another login it counts
 * as a reject: we have no way to put it to the caller (RFC 2865 4.4). */
int radius_reply(const uint8_t *pkt, size_t n, const uint8_t *req,
                 const uint8_t *secret, size_t sl, unsigned method, uint8_t chap_id,
                 int require_ma, radius_result_t *r);

/* An accounting record (Acct-Status-Type, RFC 2866 5.1) */
#define RADIUS_START   1
#define RADIUS_STOP    2
#define RADIUS_INTERIM 3
/* Acct-Terminate-Cause (RFC 2866 5.10) */
#define RADIUS_CAUSE_USER_REQUEST  1
#define RADIUS_CAUSE_LOST_CARRIER  2
#define RADIUS_CAUSE_LOST_SERVICE  3
#define RADIUS_CAUSE_IDLE          4
#define RADIUS_CAUSE_SESSION       5
#define RADIUS_CAUSE_ADMIN_RESET   6
#define RADIUS_CAUSE_ADMIN_REBOOT  7
#define RADIUS_CAUSE_PORT_ERROR    8
#define RADIUS_CAUSE_NAS_REQUEST   10
#define RADIUS_CAUSE_UNAVAILABLE   15
typedef struct {
    int         status;          /* RADIUS_START, _STOP or _INTERIM */
    const char *id;              /* Acct-Session-Id */
    const uint8_t *user; size_t ulen;
    int         remote;          /* Acct-Authentic: 1 = the RADIUS server let the user in, 0 = the local list */
    uint32_t    nas_ip;          /* as in radius_req_t */
    unsigned    nas_port;
    const char *called;
    uint32_t    client_ip;       /* Framed-IP-Address, host order */
    const uint8_t *cls; size_t clen;     /* the accept's Class attributes, as in radius_result_t */
    uint32_t    time;            /* Event-Timestamp: UTC seconds, 0 = not known (not sent) */
    /* not in a start */
    uint32_t    seconds;         /* Acct-Session-Time */
    uint64_t    in_octets, out_octets, in_packets, out_packets;    /* in: from the client */
    int         cause;           /* in a stop: RADIUS_CAUSE_* */
    const char *multi;           /* Acct-Multi-Session-Id, the same for all links of a connection; NULL: no multilink */
    unsigned    links;           /* Acct-Link-Count: how many links it has had so far */
} radius_record_t;
/* The Accounting-Request for q into out, its length, or 0 if it does not fit. */
size_t radius_acct_build(uint8_t *out, size_t cap, uint8_t ident,
                         const uint8_t *secret, size_t sl, const radius_record_t *q);
/* 0 when pkt[0..n) is the Accounting-Response to the request req, else -1 */
int radius_acct_reply(const uint8_t *pkt, size_t n, const uint8_t *req,
                      const uint8_t *secret, size_t sl);

/* HMAC-MD5 (RFC 2104), for the Message-Authenticator */
void radius_hmac_md5(const uint8_t *key, size_t kl, const uint8_t *d, size_t n, uint8_t out[16]);
/* RFC 2865 5.2: in[0..n) hidden with the secret and Request Authenticator
 * ra, zero-padded to a multiple of 16 (at least 16); the length, 0 if n is
 * over RADIUS_PW_MAX. radius_unhide undoes it in place of the same length
 * (a multiple of 16), as for RFC 2548's MS-CHAP-MPPE-Keys: -1 if n is not. */
size_t radius_hide(const uint8_t *in, size_t n, const uint8_t *secret, size_t sl,
                   const uint8_t ra[16], uint8_t *out);
int    radius_unhide(const uint8_t *in, size_t n, const uint8_t *secret, size_t sl,
                     const uint8_t ra[16], uint8_t *out);
/* RFC 2548 2.4.2 (MS-MPPE-Send-Key, -Recv-Key): the salt (2 octets, the
 * high bit set), then the key's length octet, the key and zero padding,
 * hidden with the secret, ra and the salt. radius_salt_hide gives the
 * attribute's string (its length, 0 if the key is over 240 octets);
 * radius_salt_unhide the key into key[0..cap) (its length, or -1 when the
 * string is malformed or the key would not fit). */
size_t radius_salt_hide(const uint8_t *key, size_t kl, const uint8_t *secret, size_t sl,
                        const uint8_t ra[16], uint16_t salt, uint8_t *out);
int    radius_salt_unhide(const uint8_t *in, size_t n, const uint8_t *secret, size_t sl,
                          const uint8_t ra[16], uint8_t *key, size_t cap);

/* ---- the client ---- */

/* the answer to a request of owner (radius_ask), or none in time */
typedef void (*radius_done_fn)(void *ctx, int owner, const radius_result_t *r);

typedef struct {
    int      used, owner, tries;
    uint32_t due;                /* when it is sent again or given up (ms) */
    unsigned method;
    uint8_t  chap_id;
    size_t   n;
    uint8_t *pkt; size_t cap;    /* the request: own, or the room of an EAP login */
    uint8_t  own[RADIUS_REQ_MAX];
} radius_slot_t;

typedef struct {
    int      fd;                 /* -1: off */
    uint32_t addr; uint16_t port;
    uint8_t  secret[RADIUS_SECRET_MAX]; size_t slen;
    uint32_t timeout_ms; int tries;
    int      require_ma;         /* a reply without a Message-Authenticator is dropped */
    uint8_t  next_id;
    radius_slot_t slot[RADIUS_SLOTS];
    radius_done_fn done; void *ctx;
    /* since radius_init: requests sent (resent ones too), replies taken,
     * datagrams dropped (late, forged, malformed) */
    uint32_t sent, taken, dropped;
} radius_t;

void radius_init(radius_t *r, radius_done_fn done, void *ctx);
/* The server (host-order address, UDP port), shared secret, the wait for an
 * answer and how many times a request is sent. A socket connected to the
 * server is opened, so that only its datagrams are read. Requests in flight
 * end at once as unanswered. 0, or -1 with errno when no socket could be
 * had (the client is then off: every radius_ask fails). require_ma: drop
 * a reply that has no Message-Authenticator (keep it on; off only for an
 * old server that cannot send one). */
int  radius_set(radius_t *r, uint32_t addr, uint16_t port, const uint8_t *secret, size_t sl,
                uint32_t timeout_ms, int tries, int require_ma);
/* Off: the socket closed, requests in flight end as unanswered. */
void radius_close(radius_t *r);
/* Send the login of q for owner (a port: its request in flight, if any, is
 * forgotten); ra is its Request Authenticator. 0, or -1 when it cannot be
 * sent at all (off, a login radius_build refuses, EAP without room): the caller decides then. */
int  radius_ask(radius_t *r, int owner, const radius_req_t *q, const uint8_t ra[16], uint32_t now_ms);
/* forget owner's request in flight, if any, without an answer */
void radius_cancel(radius_t *r, int owner);
/* Read what came, resend what is due, give up on what has had its tries.
 * Called as radius_wait says. */
void radius_poll(radius_t *r, uint32_t now_ms);
void radius_wait(const radius_t *r, wake_t *w);

/* ---- the accounting client ---- */

/* what became of a session's record: answered, or given up after its tries
 * (tries 0: it was never sent, more records were waiting than fit) */
typedef void (*radius_acct_fn)(void *ctx, uint32_t session, int status, int answered, int tries);

typedef struct {
    int      used, status, tries;
    uint32_t session, order;     /* whose it is; records are sent in the order they were given */
    uint32_t due, wait;          /* when it is sent again (ms), the wait that led there */
    size_t   n;
    uint8_t  pkt[RADIUS_ACCT_MAX];
} radius_acct_slot_t;

typedef struct {
    int      fd;                 /* -1: off */
    uint32_t addr; uint16_t port;
    uint8_t  secret[RADIUS_SECRET_MAX]; size_t slen;
    uint32_t timeout_ms;
    uint8_t  next_id;
    uint32_t next_order;
    radius_acct_slot_t slot[RADIUS_ACCT_SLOTS];
    radius_acct_fn done; void *ctx;
} radius_acct_t;

void radius_acct_init(radius_acct_t *a, radius_acct_fn done, void *ctx);
/* As radius_set. A change of the server or its secret forgets the records
 * still waiting, without a call of done. timeout_ms is the first wait. */
int  radius_acct_set(radius_acct_t *a, uint32_t addr, uint16_t port, const uint8_t *secret, size_t sl,
                     uint32_t timeout_ms);
void radius_acct_close(radius_acct_t *a);
/* Send q for a session. A session's records go out one after the other, each
 * once the one before it is done with; an interim record still waiting gives
 * way to the new one, which has newer totals (RFC 2869 2.1). With every slot
 * taken the oldest record is given up. -1 when off or q does not fit. */
int  radius_acct_send(radius_acct_t *a, uint32_t session, const radius_record_t *q, uint32_t now_ms);
/* 1 while a record of that session is waiting */
int  radius_acct_waiting(const radius_acct_t *a, uint32_t session);
/* As radius_poll. */
void radius_acct_poll(radius_acct_t *a, uint32_t now_ms);
void radius_acct_wait(const radius_acct_t *a, wake_t *w);
/* Before the program ends: every record that has not been sent yet goes out once. */
void radius_acct_flush(radius_acct_t *a, uint32_t now_ms);

#endif
