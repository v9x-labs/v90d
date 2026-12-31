/* The phone ports as modems on a serial port: a computer on the network
 * connects to a port's TCP port ([line] serial_port, telnet with RFC 2217,
 * off by default) and finds a modem that is called through that phone port.
 * It sees RING, answers with ATA or S0, and has the call's octets, DCD, RI
 * and DTR (dialout.h, comhost.h). srv_set_host says which calls are its.
 * With nobody connected the port works as without this, but for the numbers
 * of [line] serial_numbers, which then ring unanswered.
 * Daemon only. Ours; written for this project. */
#ifndef V90D_SERSVC_H
#define V90D_SERSVC_H
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "wake.h"

void sersvc_init(void);
/* the owner's settings, at start and whenever they change: a port that
 * changes closes the connection it had. A port that is switched on opens with
 * the next sersvc_reserve(), unless it still has its memory. */
void sersvc_apply(const cfg_t *c);
/* While all lines are on hook, after a change: the memory of a fax call
 * (class2_memory) for each port that is on, so that no call has to ask for
 * it. available: KiB. Without it the port's AT+FCLASS=2.0 is an error, and
 * it is asked for again after 30 s. The ports that wait open here, with or
 * without the memory. */
void sersvc_reserve(unsigned long (*available)(void));
/* a line is in use: the log says which ports wait, once */
void sersvc_waits(void);
void sersvc_reserve_wait(wake_t *w);
/* octets of a SRV_LINK_HOST call; ctx: the srv_t */
void sersvc_from_modem(void *ctx, const uint8_t *oct, size_t n);
/* the LAN interface's address may have changed: who may connect is looked at again */
void sersvc_address(void);
/* Every block while a computer has a call, or a call for it rings; with a
 * computer that has none, every second and when it sends something. */
void sersvc_poll(uint32_t now_ms);
void sersvc_wait(wake_t *w);
void sersvc_stop(void);

#endif
