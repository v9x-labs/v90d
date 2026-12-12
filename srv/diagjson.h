/* The diagnostics that go with a start-up recording (diagcap.h): one JSON
 * object about the recording's call, made by the daemon when the call is
 * over and its modem object is still as the call left it.
 *
 * What it holds: the call's own log as the Call Log page exports it
 * (cfg/status.h, status_call_json_private: every member but the number the
 * caller dialed); every figure libv90modem gives about the call, each
 * versioned struct read by its size (a member the library did not fill is
 * null); the call's decisions; how the modem was set up, so that the
 * recording can be replayed as it was made; and the recording's own facts
 * (format, samples, where and why it stopped).
 *
 * What it never holds: a phone number (the port's, the one dialed), a PPP
 * or SIP user name or password, the RADIUS secret, the upload token. Ours. */
#ifndef V90D_SRV_DIAGJSON_H
#define V90D_SRV_DIAGJSON_H
#include <stddef.h>
#include "srv.h"

#define DIAGJSON_MAX 32768      /* the largest the object gets, with its NUL */

/* The object for port `port` (1 or 2) of server *s, whose last call made
 * recording *r. Returns its length, or -1 if it did not fit in cap. */
int diagjson_build(const srv_t *s, int port, const diagcap_t *r, char *buf, size_t cap);

#endif
