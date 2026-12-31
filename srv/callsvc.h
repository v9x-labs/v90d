/* Calls the box places to its own ports ([calling]): it rings a port and
 * serves the modem that answers, or joins a caller on one port to the other
 * port, whose number they dialled. One port is rung at a time, a second call
 * waits for it. Used by the Calling page, the dialling callers, and whoever
 * else wants a port called: callsvc_place, with the outcome told as events.
 *
 * Works on the ports it is given and has no clock, file or socket of its
 * own. */
#ifndef V90D_CALLSVC_H
#define V90D_CALLSVC_H
#include "srv.h"
#include "wake.h"

#define CALLSVC_PORTS 2
#define CALLSVC_WAIT_MS 60000u  /* the longest wait for the port, or for the other one's ringing */

typedef struct {
    int      port;              /* 1 or 2; 0: number says which */
    char     number[TEL_NUMBER_MAX + 1];
    char     user[CFG_NAME_MAX + 1];    /* a callback: whom it is for */
    int      source;            /* ST_SRC_*: who calls */
    int      source_line;       /* ST_SRC_LINE, ST_SRC_SERIAL: its line, 1 or 2; ST_SRC_SERVER:
                                   the line whose number is shown, 0 = the server's own */
    uint32_t delay_ms;          /* before the port is rung; it may be in use until then */
} call_req_t;

/* Events of a call: any of the first two, then one of the others, the last */
enum { CALL_RINGING = 1, CALL_ANSWERED, CALL_ENDED, CALL_BUSY, CALL_NO_ANSWER, CALL_FAILED };
/* number: the call's in the port's history (st_call_t), 0 before it rings */
typedef void (*call_event_fn)(void *ctx, uint32_t id, int event, uint32_t number);

void     callsvc_init(srv_t *const *ports, int n);
/* the settings in force */
void     callsvc_apply(const cfg_t *c);
const cfg_t *callsvc_cfg(void);
/* what the line's driver says of port (0, 1): it can ring, it has a fault,
 * which ends the port's call.
 * 1 = whether it can ring has changed, and with it the numbers that are answered */
int      callsvc_line(int port, int can_ring, int fault);
/* Ring a port: every call that the server makes or passes on is one of these,
 * a number called from a source. The number of the source is the caller ID.
 * The call's id, or 0 and callsvc_why(). fn may be NULL. */
uint32_t callsvc_place(const call_req_t *q, call_event_fn fn, void *ctx);
const char *callsvc_why(void);
/* Give up a call that is not answered yet, or hang it up: its last event
 * follows. 1, or 0 when there is none with this id. */
int      callsvc_cancel(uint32_t id);
/* every block while a port is called */
void     callsvc_poll(uint32_t now_ms);
void     callsvc_wait(wake_t *w);
/* The port (0, 1) that number reaches and that can be rung at all, or -1 */
int      callsvc_port_of(const char *number);
/* Can port (0, 1) be rung at all, when it is free: ST_WHY_NONE, or why not
 * (ST_WHY_CALLING_OFF, _NO_RING, _FAULT, _SATURN) */
int      callsvc_bar(int port);
/* May port (0, 1) be rung now: NULL, or why not */
const char *callsvc_cannot(int port);
/* Port (0, 1) waits for a modem that is about to dial there: it is not rung
 * while on is 1 */
void     callsvc_keep(int port, int on);
/* A call to port (0, 1) is under way */
int      callsvc_called(int port);
/* The caller ID of the call that port (0, 1) is being called with, or was
 * last. */
const cid_info *callsvc_caller(int port);
/* The caller ID of a call that the telephone or modem on port (0, 1) makes:
 * the port's own number and the time. For the serial port's RING. */
void     callsvc_own(int port, cid_info *who);
/* the Calling page's Dial form and list of the lines
 * (settings_set_calling): the length written, 0 when cap is too small */
size_t   callsvc_html(char *buf, size_t cap);
/* lines for the daemon's log */
void     callsvc_on_log(void (*fn)(int port, const char *text));

#endif
