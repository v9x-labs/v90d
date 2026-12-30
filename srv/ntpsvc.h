/* The network time: ntpd as a child of the daemon, for as long as
 * the daemon runs, and what it prints read for the Status page.
 *
 * The box has no battery clock. ntpd sets the clock once after a start, in
 * one step, and then keeps it right by making it run a little faster or
 * slower. Its servers are the ones DHCP named (fw/udhcpc.script leaves them
 * in NTPSVC_DHCP), else the two of the settings; without any it is not
 * started, and the page says so.
 *
 * ntpd is started when the local network has an address. The servers are
 * looked up again when that address or the settings change, and every
 * NTPSVC_AGAIN_S; ntpd is then started again when
 *   - the servers are others;
 *   - it has ended;
 *   - it has not sent a question yet: it could not resolve a server's name
 *     and would wait for minutes to try again.
 * It ends with the daemon (JOB_WITH_US).
 *
 * The main loop waits for its output, for the local network's address and for
 * the time of the next look (ntpsvc_wait); with the network time off for
 * nothing.
 *
 * The states:
 *   Unsynchronized  no server answers
 *   Synchronizing   one does, but ntpd has not taken an answer to correct the
 *                   clock with since it started or since it set the clock
 *   Synchronized    it has: the clock is within 1 s of that server's (ntpd
 *                   sets a clock that is further off), and the offset says
 *                   how near. ntpd corrects the offset from the first such
 *                   answer on and the clock's speed only after 11 of them, about
 *                   7 minutes; the details show that as FREQHOLD
 *
 * Every figure is shown as ntpd or the kernel gave it. */
#ifndef V90D_SRV_NTPSVC_H
#define V90D_SRV_NTPSVC_H

#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "sbuf.h"
#include "wake.h"

#ifndef NTPSVC_DHCP
#define NTPSVC_DHCP    "/tmp/ntp.servers"       /* the addresses, with blanks between */
#endif
#define NTPSVC_SCRIPT  "/etc/ntp.script"        /* ntpd's -S: prints the event */
#define NTPSVC_SERVERS 4                        /* at most asked */
#define NTPSVC_AGAIN_S 30

void ntpsvc_apply(const cfg_t *c);
/* 0: off in the settings, and there is nothing to call */
int  ntpsvc_on(void);
/* what ntpd prints into, -1 = it is not running; it changes with every start */
int  ntpsvc_fd(void);
/* lan: the local network's address, 0 = none yet; lan_if: its interface,
 * where time queries are answered when the settings want it. Whenever the
 * address may have changed */
void ntpsvc_address(uint32_t lan, const char *lan_if);
void ntpsvc_poll(uint32_t now_ms);
void ntpsvc_wait(wake_t *w);
void ntpsvc_stop(void);
/* the value of the Status page's row "Time": the date and time, the state,
 * a link to the details */
void ntpsvc_item(sbuf_t *b);
/* the details as text (/ntp.txt), into buf[cap], with a NUL: its length */
int  ntpsvc_text(void *ctx, char *buf, size_t cap);

#endif
