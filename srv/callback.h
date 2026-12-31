/* Callback of PPP users: a client logs in, callback is agreed (ppp.h,
 * ppp_callback_t), the first call ends, and the server calls the line
 * (callsvc.h). On the second call the same user must log in again.
 *
 * Who is called back: [ppp] callback = on, and
 *   a local user with callback=optional, when the client asks for it, or with
 *   callback=required, always; or
 *   RADIUS (RFC 2865 5.6): Service-Type 4, Callback Framed, always.
 *   Service-Types 3, 9 and 11 (callback to a login or a prompt) count as a
 *   reject (radsvc.c), and so does 4 while callback is off.
 * An optional callback that is not possible is not offered, and the client goes
 * on. A user who must be called back and cannot be is refused.
 *
 * A number from RADIUS (Callback-Number, Callback-Id) or from the client is
 * only shown, and the line is the one of the first call. With callback_number =
 * match the number must be one of that line ([calling]: port1_number,
 * port1_also). With line, on a box with two, the line whose number it is is
 * called; without a number it is the one of the first call.
 *
 * Limits: one callback under way per user, per line of the first call and per
 * line that is called, ST_BACK_TRIES tries
 * 30 s apart while the line is in use or nobody answers, 5 callbacks of a user
 * in 10 minutes. */
#ifndef V90D_CALLBACK_H
#define V90D_CALLBACK_H
#include "srv.h"
#include "wake.h"

#define CALLBACK_RETRY_MS  30000u
#define CALLBACK_ROUNDS    5        /* of a user in CALLBACK_SPAN_MS */
#define CALLBACK_SPAN_MS   600000u

/* The last callback of a client on port (0, 1), with its times as of now. The
 * line that is called is the view's line. */
const st_back_t *callback_view(int port);
/* What line port (0, 1) has to do with a callback: it is called or waits for
 * that, or its call has agreed on one; NULL = nothing */
const st_back_t *callback_on(int port);
/* No callback to line port any more, when it has not begun to ring: 1, or 0
 * when there is none */
int  callback_cancel(int port);

/* A callback that calls port (0, 1) is agreed and not over */
int  callback_waits(int port);
/* CALLBACK_ROUNDS calls to user in CALLBACK_SPAN_MS have been counted; one more */
int  callback_many(const char *user);
void callback_count(const char *user);
/* callback_number lets the client be called on port (0, 1) at number, of
 * which the first digits may be missing. With match and with line it has to
 * be one of that line's */
int  callback_fits(int port, const char *number);
/* The user whose login port (0, 1) has accepted must be called back */
int  callback_required(int port);

/* after callsvc_init, with the same ports */
void callback_init(srv_t *const *ports, int n);
/* after callsvc_apply, whose settings it goes by */
void callback_apply(void);
/* before callsvc_poll */
void callback_poll(uint32_t now_ms);
void callback_wait(wake_t *w);
/* lines for the daemon's log */
void callback_on_log(void (*fn)(int port, const char *text));

#endif
