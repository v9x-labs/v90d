/* The daemon's RADIUS client (issue #36): every PPP login of a port goes
 * to the server of [radius] first (srv/radius.h), without holding up the
 * line; the server's verdict, or the lack of one, goes back to the port's
 * PPP (srv_login_done), which then has the user list decide unless the
 * server accepted. Each decision is a line in the daemon's log ("login
 * "alice" (PAP): RADIUS rejected, local list accepted") and the call's own
 * log (status.h, ST_LOGIN_*). An EAP login is a request for each of the
 * client's packets; the server alone decides it.
 *
 * What an accept says of the call is kept: Session-Timeout and Idle-Timeout
 * end it, Port-Limit counts the user's calls on all ports, and a
 * Framed-IP-Address has to be the one the port hands out, since the tunnel,
 * its route and the address translation are set up for that one alone.
 *
 * With [radius] accounting on, each call whose client logged in is a session
 * of the RADIUS server's accounting (RFC 2866) from the moment its IP is up:
 * a start, interim records, a stop. Nothing in a call waits for them.
 * Daemon only, driven from its loop. */
#ifndef V90D_RADSVC_H
#define V90D_RADSVC_H
#include <stdint.h>
#include "srv.h"
#include "wake.h"

/* port (0 or 1)'s logins go through here from its next call on */
void radsvc_attach(srv_t *s, int port);
/* [radius] as in force now (started, changed, stopped; logins in flight
 * when the server changes are left to the user list at once) */
void radsvc_apply(const cfg_t *c);
/* the box's LAN address for NAS-IP-Address, 0 = not known (not sent) */
void radsvc_set_nas(uint32_t lan_addr);
/* what came from the server, what is due again, what is over */
void radsvc_poll(uint32_t now_ms);
void radsvc_wait(wake_t *w);
/* at the end */
void radsvc_stop(void);

#endif
