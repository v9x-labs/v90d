/* A computer on the network with a modem of the box as if on a serial port:
 * the TCP side of the dial-out modem (dialsvc.h) and of the phone ports
 * (sersvc.h). A listener is on the Ethernet only, so that a dial-up caller
 * of the box cannot reach it. One computer at a time; what it does not read
 * is kept in a queue and then dropped, and no call here ever waits.
 * Daemon only. Ours; written for this project. */
#ifndef V90D_COMHOST_H
#define V90D_COMHOST_H
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "dialout.h"
#include "rfc2217.h"
#include "wake.h"

/* a TCP port that the owner may turn on and off */
typedef struct {
    int      fd;                /* -1: not listening */
    uint16_t port;              /* 0: off */
    uint32_t retry_ms;          /* not before this, when it could not be opened */
    int      filtered;          /* only the IPs in nets are answered */
    cfg_net_t nets[CFG_NETS_MAX];   /* none: nobody */
} comport_t;

/* the port as the settings have it; name is for the log. 1: it changed */
int  comport_set(comport_t *p, int port, const char *name);
/* who may connect: the list or, when it is empty, the subnet the LAN interface
 * has now. The kernel ignores a SYN from any other IP. Call it before
 * comport_set, and when the list or the interface's address changes. A port
 * without this call takes any IP. */
void comport_allow(comport_t *p, const cfg_net_t allow[CFG_NETS_MAX], const char *name);
/* a computer that connected (its socket), or -1. Opens a listener that
 * could not be opened before (the LAN may come up later), every 10 s. */
int  comport_accept(comport_t *p, uint32_t now_ms, const char *name);
/* when comport_accept has something to do */
void comport_wait(const comport_t *p, wake_t *w);
void comport_close(comport_t *p);

/* the computer and its modem */
typedef struct {
    int         fd;             /* -1: nobody */
    int         raw;            /* the octets as they are; 0: telnet with RFC 2217 */
    int         lost;           /* the queue was full, and has not been empty since */
    int         tell_lost;      /* the computer is still to be told */
    int         cut;            /* q begins inside a telnet command: the state of skip() */
    uint32_t    peer;           /* the computer's address, host order */
    uint64_t    from_host, to_host;     /* data octets of this connection */
    dialout_t  *modem;
    const char *name;           /* for the log */
    rfc2217_t   t;
    uint8_t    *q;              /* to the computer, already escaped */
    size_t      n, cap;
} comhost_t;

void comhost_init(comhost_t *h, dialout_t *modem, const char *name, uint8_t *q, size_t cap);
/* 1: this IP (host order) may connect: it is in the list or, when the list is
 * empty, in the subnet the LAN interface has now */
int  comhost_allows(const cfg_net_t allow[CFG_NETS_MAX], uint32_t ip);
/* take the socket; one that comes while another is there, or while the last
 * call has not ended yet, is told so and closed; one whose address the list
 * does not allow (comhost_allows; NULL: any) is closed without a word */
void comhost_take(comhost_t *h, int fd, int raw, const cfg_net_t *allow);
/* the modem's octets for the computer (dialout_out_fn; ctx: the comhost_t) */
void comhost_out(void *ctx, const uint8_t *oct, size_t n);
/* every block: what came, the control lines, what waits */
void comhost_poll(comhost_t *h);
/* with a modem that has no call: when comhost_poll has something to do; with
 * a call it is every block */
void comhost_wait(const comhost_t *h, wake_t *w);
/* the connection closed from our side or theirs: the modem hangs up */
void comhost_drop(comhost_t *h, const char *why);

#endif
