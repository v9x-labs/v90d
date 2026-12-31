/* The PPP log: the control packets of each call that is in the call log,
 * kept in memory for the web pages.
 *
 * Kept of a packet: the time, the direction, the protocol, the length and
 * the 4-octet header, and the rest only where it is known to hold no name,
 * password, challenge or text: the options of LCP, IPCP, CCP and BACP, CBCP's
 * callback fields, BAP's but the text of a Reason, the error number that some Terminate-Requests carry,
 * and an Identification that is a version ("MSRASV5.10") and nothing else. When
 * the call has ended, the name of a user whose login was accepted is added.
 * ppplog_add looks at each packet itself, whatever its source left out.
 * LCP's echoes are counted and not kept.
 *
 * Memory comes in blocks of PPPLOG_BLOCK octets as lines come, at most
 * PPPLOG_BLOCKS for a call. Of a call that has more, the lines of the first
 * block and the newest ones stay. When there is no memory for a block, the
 * log of the oldest call that has ended goes, never the newest of a line. */
#ifndef V90D_PPPLOG_H
#define V90D_PPPLOG_H
#include <stddef.h>
#include <stdint.h>
#include "status.h"

#define PPPLOG_PORTS   2
#define PPPLOG_CALLS   (STATUS_MAX_CALLS + 1)   /* of a port: those in the call log, and the one under way */
#define PPPLOG_BLOCK   1024                     /* octets */
#define PPPLOG_BLOCKS  4
#define PPPLOG_TEXT    512                      /* the options of a line fit, with the NUL */
#define PPPLOG_MESSAGE 26                       /* a message's name fits, with the NUL */
/* the most memory it ever takes */
#define PPPLOG_MAX     ((size_t)PPPLOG_PORTS * PPPLOG_CALLS * PPPLOG_BLOCKS * PPPLOG_BLOCK)

/* Which lines: a group of protocols */
enum { PPPLOG_ALL = 0, PPPLOG_LCP, PPPLOG_LOGIN, PPPLOG_CCP, PPPLOG_IPCP, PPPLOG_CBCP, PPPLOG_BAP, PPPLOG_GROUPS };

typedef struct {
    int      out;               /* 1 to the client */
    uint32_t ms;                /* since PPP was started */
    uint16_t proto;
    uint8_t  n;                 /* octets of pkt that are kept */
    uint8_t  gap;               /* 1: lines were lost before this one */
    const uint8_t *pkt;
} ppplog_line_t;
typedef struct {
    unsigned lines;             /* that ppplog_next gives */
    unsigned lost;              /* that went for want of room */
    unsigned echo_out, echo_in; /* Echo-Requests sent, Echo-Replies received */
} ppplog_count_t;

/* a call's figures, kept with its log when it has ended */
typedef struct {
    uint32_t up_ms;             /* from the start of PPP until IP was up, 0 = never */
    uint32_t tx_ip, rx_ip;      /* IP packets to the client and from it */
    uint32_t bad;               /* bad frames received */
    uint32_t resets_client, resets_server;      /* of the compression, by who asked */
} ppplog_sum_t;

/* spare: 1 if there is memory for one more block (NULL: always) */
void ppplog_init(int (*spare)(void));
/* A control packet of call number `call` on port 0 or 1, as ppp_config_t's
 * trace gives it. A number that is new begins a log, and drops the port's
 * log from PPPLOG_CALLS calls before. */
void ppplog_add(int port, uint32_t call, int out, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t n);
/* the counts of that call's log, NULL if there is none */
const ppplog_count_t *ppplog_count(int port, uint32_t call);
/* the next line of a call: 1, or 0 at the end; *at is 0 for the first */
int  ppplog_next(int port, uint32_t call, size_t *at, ppplog_line_t *l);
/* the protocol a line is about: of a Protocol-Reject the one it rejects */
uint16_t ppplog_about(const ppplog_line_t *l);
int  ppplog_group(uint16_t proto);
/* What a line says, plain printable ASCII: the message's name in `message`
 * (PPPLOG_MESSAGE octets), and in buf its options, each "name" or
 * "name=value", with ';' between them; none of <, > and & is in it. What
 * kind of message it is: */
enum { PPPLOG_PLAIN, PPPLOG_GOOD, PPPLOG_NAK, PPPLOG_BAD };
int  ppplog_text(const ppplog_line_t *l, char *message, char *buf, size_t n);
/* call has ended: user is the name of an accepted login, else "" */
void ppplog_end(int port, uint32_t call, const ppplog_sum_t *sum, const char *user);
/* the figures of a call that has ended, NULL without; user gets the name, PPP_NAME_MAX + 1 octets */
const ppplog_sum_t *ppplog_sum(int port, uint32_t call, char *user);
/* What came of an option, from the packets of the call's log. The texts are
 * "" where there is nothing to say, and note may hold the user's name.
 * NOT_USED: one was asked for and then left out, though nobody refused it. */
enum { PPPLOG_GRANTED, PPPLOG_CHANGED, PPPLOG_REFUSED, PPPLOG_NOT_ASKED, PPPLOG_NOT_USED, PPPLOG_NO_ANSWER, PPPLOG_INFO, PPPLOG_OUTCOMES };
typedef struct {
    int  group;                 /* 0 link, 1 login, 2 addresses, 3 compression and encryption, 4 other protocols */
    int  result;                /* PPPLOG_GRANTED and the others */
    int  callback;              /* 1: LCP's callback option */
    char label[32], client[64], server[64];     /* its name, and what each side asked first */
    char note[160];             /* the value, the direction, or who refused and why */
} ppplog_option_t;
/* the next option of a call: 1, or 0 at the end; *at is 0 for the first;
 * other: the number of the line that was joined with this one, 0 = none */
int  ppplog_option(int port, uint32_t call, unsigned *at, const char *user, int other, ppplog_option_t *o);
/* what the client, or the server, said of the MTU it takes (LCP's MRU):
 * 0 one is agreed, 1 it sent none, 2 the one it sent was not agreed */
int  ppplog_mtu(int port, uint32_t call, int by_client);
/* the memory in use, octets */
size_t ppplog_memory(void);

#endif
