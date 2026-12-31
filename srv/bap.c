/* Second lines that the client asks for: see bap.h. */
#include <stdio.h>
#include <string.h>
#include "daemon.h"
#include "bap.h"
#include "callback.h"
#include "callsvc.h"
#include "cfg_util.h"

enum { NONE = 0, CALLING, ANSWERED, JOINED };

static srv_t *line[CALLSVC_PORTS];
static int n_line;
static struct {
    int      kept;              /* the port waits for the client's second modem */
    uint32_t until;             /* loop_ms */
    /* the server's own call to the port, asked for by the client on the other one */
    int      call;              /* NONE and so on */
    uint32_t id;                /* callsvc_place's */
    uint32_t first;             /* the client's call on the other port */
} port[CALLSVC_PORTS];
static void (*log_fn)(int port, const char *text);

void bap_on_log(void (*fn)(int port, const char *text)) { log_fn = fn; }

/* a request on port p and the answer to it */
static void say(int p, const char *what, const char *answer)
{
    char t[200], u[41];
    snprintf(t, sizeof t, "%s of \"%s\" for line %d: %s", what, cfg_safe(line[p]->dce.ppp.peer_name, u), 2 - p, answer);
    if (log_fn) log_fn(p, t);
}

static void keep(int p, int on)
{
    port[p].kept = on; port[p].until = loop_ms + BAP_KEEP_MS;
    callsvc_keep(p, on);
    line[p]->status.ml_wait = on;
    loop_changed = 1;
}

/* the last n digits of number as the answer's, for a client that has dialled
 * dialed: 1 when port o answers with PPP what it then dials */
static int offer(int o, const char *dialed, const char *number, size_t n, ppp_bap_answer_t *a)
{
    char t[TEL_NUMBER_MAX + 1];
    size_t len = strlen(dialed), k = strlen(number);
    if (!n || n > k || n > len || n > PPP_BAP_NUMBER_MAX || strspn(number + k - n, "0123456789") != n) return 0;
    snprintf(t, sizeof t, "%.*s%s", (int)(len - n), dialed, number + k - n);
    if (!srv_takes_login(line[o], t)) return 0;
    a->unique = (uint8_t)n;
    snprintf(a->number, sizeof a->number, "%s", number + k - n);
    return 1;
}

/* where the client of port p reaches port o: 0 nowhere, 1 at the number it
 * has dialled, 2 at the port's own */
static int number_of(int p, int o, ppp_bap_answer_t *a)
{
    const srv_t *s = line[p];
    const char *own = srv_line_number(line[o]), *d;
    char dialed[TEL_NUMBER_MAX + 1];
    size_t n = 0;
    /* a client that we have called has dialled nothing: the whole number */
    if (s->originate) return offer(o, own, own, strlen(own), a) ? 2 : 0;
    for (d = s->tel.dialed; *d && n < TEL_NUMBER_MAX; d++) if (*d >= '0' && *d <= '9') dialed[n++] = *d;
    dialed[n] = 0;
    return offer(o, dialed, dialed, 1, a) ? 1 : offer(o, dialed, own, strlen(own), a) ? 2 : 0;
}

static int in_use(int o) { return line[o]->tel.state != TEL_ONHOOK || line[o]->episode; }

/* the client wants to dial */
static void call_request(int p, int o, const ppp_bap_request_t *q, ppp_bap_answer_t *a)
{
    char t[80];
    const char *no = NULL;
    int which = 0;
    /* somebody who must be called back cannot come in this way */
    if (callback_required(p)) { a->code = PPP_BAP_REJ; say(p, "Call-Request", "Reject, callback is required"); return; }
    if (in_use(o)) no = "Nak, the line is in use";
    else if (callsvc_called(o)) no = "Nak, the line is being called";
    else if (callback_waits(o)) no = "Nak, the line waits for a callback";
    else if (!(which = number_of(p, o, a)) && !q->no_number) no = "Nak, no number reaches PPP there";
    if (no) { say(p, "Call-Request", no); return; }
    a->code = PPP_BAP_ACK;
    keep(o, 1);
    if (q->no_number) snprintf(t, sizeof t, "Ack, a number of the client's");
    else if (which == 1) snprintf(t, sizeof t, "Ack, the number dialled on line %d", p + 1);
    else snprintf(t, sizeof t, "Ack, number %s", a->number);
    say(p, "Call-Request", t);
}

/* the call to port o has come to this: a status of Call-Status-Indication */
static void told(int o, unsigned status, const char *text)
{
    srv_t *s = line[!o];
    char t[80];
    if (s->in_call && s->status.calls_total + 1u == port[o].first) ppp_bap_called(&s->dce.ppp, status);
    snprintf(t, sizeof t, "second line for the client on line %d: %s", 2 - o, text);
    if (log_fn) log_fn(o, t);
}

static void event(void *ctx, uint32_t id, int ev, uint32_t number)
{
    const int o = ctx == &port[1];
    const int was = port[o].call;
    (void)id; (void)number;
    loop_changed = 1;
    if (ev == CALL_RINGING) {
        /* the call log says whom the call is for */
        char u[41];
        snprintf(line[o]->back_user, sizeof line[o]->back_user, "%.*s", (int)sizeof line[o]->back_user - 1, cfg_safe(line[!o]->dce.ppp.peer_name, u));
        return;
    }
    if (ev == CALL_ANSWERED) { port[o].call = ANSWERED; return; }
    port[o].call = NONE;
    if (was == JOINED) return;
    if (ev == CALL_BUSY) told(o, 17, "busy");               /* Q.931: user busy */
    else if (ev == CALL_NO_ANSWER) told(o, 19, "no answer");    /* no answer from user */
    else told(o, 255, was == ANSWERED ? "answered, but did not join" : "failed");
}

/* the client wants to be called */
static void callback_request(int p, int o, const ppp_bap_request_t *q, ppp_bap_answer_t *a)
{
    static const char what[] = "Callback-Request";
    const char *user = line[p]->dce.ppp.peer_name;
    char number[PPP_BAP_NUMBER_MAX + 1], t[80], n[41];
    size_t pos = 0;
    unsigned unique;
    int given = 0, fits = 0;
    call_req_t r;
    if (callsvc_bar(o)) { a->code = PPP_BAP_REJ; say(p, what, "Reject, the server does not call this line"); return; }
    number[0] = 0;
    while (!fits && ppp_bap_number(q, &pos, number, &unique)) { given = 1; fits = callback_fits(o, number); }
    if (given && !fits) { a->code = PPP_BAP_REJ; say(p, what, "Reject, the number is not the line's"); return; }
    if (port[o].kept) keep(o, 0);
    if (in_use(o)) { say(p, what, "Nak, the line is in use"); return; }
    if (callback_waits(o)) { say(p, what, "Nak, the line waits for a callback"); return; }
    if (callback_many(user)) { say(p, what, "Nak, too many calls"); return; }
    memset(&r, 0, sizeof r);
    r.port = o + 1; r.source = ST_SRC_BAP;
    snprintf(r.user, sizeof r.user, "%s", user);
    port[o].id = callsvc_place(&r, event, &port[o]);
    if (!port[o].id) { say(p, what, "Nak, the line is being called"); return; }
    port[o].call = CALLING; port[o].first = line[p]->status.calls_total + 1u;
    loop_changed = 1;
    callback_count(user);
    a->code = PPP_BAP_ACK;
    snprintf(t, sizeof t, given ? "Ack, at %s" : "Ack", cfg_safe(number, n));
    say(p, what, t);
}

/* a request of the client whose connection began on s (ppp_config_t.bap_cb) */
static void asked(void *ctx, srv_t *s, const ppp_bap_request_t *q, ppp_bap_answer_t *a)
{
    const int p = s == line[0] ? 0 : 1;
    (void)ctx;
    if (q->type == PPP_BAP_CALL_STATUS && q->status && !q->action && port[!p].kept) keep(!p, 0);
    if (q->settled) return;
    if (q->type == PPP_BAP_CALL) call_request(p, !p, q, a);
    else callback_request(p, !p, q, a);
}

void bap_init(srv_t *const *ports, int n)
{
    int i;
    memset(port, 0, sizeof port);
    n_line = n == CALLSVC_PORTS ? n : 0;
    for (i = 0; i < n_line; i++) { line[i] = ports[i]; srv_set_bap(line[i], asked, NULL); }
}

/* nobody is awaited on port p any more */
static int over(int p) { return line[p]->tel.state != TEL_ONHOOK || !line[!p]->in_call; }

static int joined(int o)
{
    const ppp_t *a = &line[o]->dce.ppp, *b = &line[!o]->dce.ppp;
    return line[o]->in_call && line[!o]->in_call && a->b && a->b == b->b;
}
/* the client's first call, which asked for the one to port o, goes on */
static int first_there(int o) { return line[!o]->in_call && line[!o]->status.calls_total + 1u == port[o].first; }
/* the modem that has answered on port o has a connection of its own */
static int apart(int o) { return line[o]->in_call && line[o]->dce.ppp.phase == PPP_PHASE_NETWORK && !joined(o); }

void bap_wait(wake_t *w)
{
    int p;
    for (p = 0; p < n_line; p++) {
        if (port[p].call == CALLING && !first_there(p)) wake_in(w, 0);
        if (port[p].call == ANSWERED && !line[p]->hangup_sent && (joined(p) || apart(p) || !first_there(p))) wake_in(w, 0);
        if (!port[p].kept) continue;
        if (over(p)) wake_in(w, 0);
        else wake_at(w, port[p].until);
    }
}

void bap_poll(uint32_t now_ms)
{
    int p;
    (void)now_ms;
    for (p = 0; p < n_line; p++) {
        if (port[p].call == CALLING && !first_there(p)) (void)callsvc_cancel(port[p].id);
        if (port[p].call != ANSWERED) continue;
        if (joined(p)) { port[p].call = JOINED; told(p, 0, "joined"); }
        else if (apart(p) || !first_there(p)) srv_hangup(line[p]);
    }
    for (p = 0; p < n_line; p++) if (port[p].kept && (over(p) || (int32_t)(loop_ms - port[p].until) >= 0)) keep(p, 0);
}
