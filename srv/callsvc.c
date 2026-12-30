/* Calls to the ports: see callsvc.h. */
#include <stdio.h>
#include <string.h>
#include "callsvc.h"
#include "cfg_util.h"

enum { FREE = 0, WAITING, RINGING, UP };

static struct {
    srv_t      *s;
    int         can_ring, fault;
    /* the call to this port */
    int         state;
    uint32_t    id, number;
    call_req_t  q;
    call_event_fn fn; void *ctx;
    uint32_t    placed, due;    /* ms; due: the end of the wait asked for */
    int         timed;          /* placed and due are set */
    int         from;           /* the port whose caller dialled it, -1 = none */
    cid_info    who;
} pt[CALLSVC_PORTS];
static int n_pt;
static cfg_t cf;
static uint32_t last_id;
static const char *why = "";
static void (*log_fn)(int port, const char *text);

void callsvc_on_log(void (*fn)(int port, const char *text)) { log_fn = fn; }
const char *callsvc_why(void) { return why; }
const cid_info *callsvc_caller(int port) { return &pt[port == 1].who; }

static void say(int p, const char *text) { if (log_fn) log_fn(p, text); }

/* "202 from serial port, line 1: ringing" */
static void say_call(int p, const char *number, const call_req_t *q, const char *what)
{
    char text[200]; sbuf_t b;
    sb_init(&b, text, sizeof text);
    status_call_words(&b, number, q->source, q->source_line, 0);
    sb_puts(&b, ": "); sb_puts(&b, what);
    if (sb_end(&b) > 0) say(p, text);
}

/* the port (0, 1) that the call to port p is made on or beside, or -1 */
static int caller_of(int p)
{
    const call_req_t *q = &pt[p].q;
    int k = q->source == ST_SRC_LINE || q->source == ST_SRC_SERIAL ? q->source_line - 1 : -1;
    return k >= 0 && k < n_pt && k != p ? k : -1;
}

/* the number shown to the called side */
static const char *shown_of(int p)
{
    const call_req_t *q = &pt[p].q;
    return q->source != ST_SRC_CALLBACK && q->source_line > 0 && q->source_line <= n_pt ? cf.call_number[q->source_line - 1] : cf.call_from;
}

/* the state of both lines says who calls whom */
static void show_call(int p, int role)
{
    const call_req_t *q = &pt[p].q;
    st_dial_t *d = role == ST_DIAL_CALLED ? &pt[p].s->status.dial : NULL;
    int k = caller_of(p);
    if (!d) { if (k < 0 || pt[k].s->status.dial.role) return; d = &pt[k].s->status.dial; }
    memset(d, 0, sizeof *d);
    d->role = role; d->source = q->source; d->source_line = q->source_line;
    d->called = &pt[p].s->status;
    snprintf(d->number, sizeof d->number, "%s", cf.call_number[p]);
    snprintf(d->from, sizeof d->from, "%s", shown_of(p));
}
static void show_over(int p)
{
    int k = caller_of(p);
    memset(&pt[p].s->status.dial, 0, sizeof pt[p].s->status.dial);
    if (k >= 0 && pt[k].s->status.dial.role == ST_DIAL_CALLS) memset(&pt[k].s->status.dial, 0, sizeof pt[k].s->status.dial);
}

void callsvc_init(srv_t *const *ports, int n)
{
    int i;
    memset(pt, 0, sizeof pt);
    n_pt = n < CALLSVC_PORTS ? n : CALLSVC_PORTS;
    for (i = 0; i < n_pt; i++) pt[i].s = ports[i];
    cfg_default(&cf);
}

/* the port's own settings: what it rings with is a line's */
static const cfg_t *line_cfg(int p, cfg_t *view)
{
    cfg_for_port(&cf, p, view);
    return view;
}

/* the other port's callers reach a port only while it can be rung */
static void numbers(void)
{
    int i;
    for (i = 0; i < n_pt && n_pt == 2; i++)
        srv_far_number(pt[i].s, cf.call_on && pt[!i].can_ring ? cf.call_number[!i] : "");
}

const cfg_t *callsvc_cfg(void) { return &cf; }

void callsvc_apply(const cfg_t *c) { cf = *c; numbers(); }

int callsvc_line(int port, int can_ring, int fault)
{
    if (port < 0 || port >= n_pt) return 0;
    if (fault && !pt[port].fault) {
        say(port, "the line driver reports a fault");
        (void)srv_line_fault(pt[port].s);
    }
    pt[port].fault = fault;
    if (can_ring == pt[port].can_ring) return 0;
    pt[port].can_ring = can_ring; numbers();
    return 1;
}

int callsvc_bar(int p)
{
    cfg_t view;
    if (!pt[p].can_ring) return ST_WHY_NO_RING;
    if (!cf.call_on) return ST_WHY_CALLING_OFF;
    if (pt[p].fault) return ST_WHY_FAULT;
    return line_cfg(p, &view)->service == CFG_SERVICE_SATURN ? ST_WHY_SATURN : ST_WHY_NONE;
}

static const char *cannot(int p, int busy_ok)
{
    if (p < 0 || p >= n_pt) return "There is no such line.";
    switch (callsvc_bar(p)) {
    case ST_WHY_NO_RING: return "This server does not ring its phone lines.";
    case ST_WHY_CALLING_OFF: return "Calling is off.";
    case ST_WHY_FAULT: return "The line has a fault.";
    case ST_WHY_SATURN: return "The server does not call a Saturn line.";
    default: break;
    }
    if (pt[p].state) return "The line is being called already.";
    if (!busy_ok && (pt[p].s->tel.state != TEL_ONHOOK || pt[p].s->episode)) return "The line is in use.";
    return NULL;
}
const char *callsvc_cannot(int port) { return cannot(port, 0); }

int callsvc_port_of(const char *number)
{
    int p;
    for (p = 0; p < n_pt; p++)
        if (number[0] && !strcmp(number, cf.call_number[p]) && cf.call_on && pt[p].can_ring && !pt[p].fault) return p;
    return -1;
}

static void event(int p, int ev)
{
    call_event_fn fn = pt[p].fn; void *ctx = pt[p].ctx;
    uint32_t id = pt[p].id, number = pt[p].number;
    static const char *const how[] = { "ringing", "answered", NULL, "busy", "no answer", "not answered" };
    if (how[ev - CALL_RINGING]) say_call(p, cf.call_number[p], &pt[p].q, how[ev - CALL_RINGING]);
    if (ev >= CALL_ENDED) { show_over(p); pt[p].state = FREE; pt[p].fn = NULL; pt[p].from = -1; }
    if (fn) fn(ctx, id, ev, number);
}

static uint32_t place(int p, const call_req_t *q, call_event_fn fn, void *ctx)
{
    pt[p].q = *q; pt[p].fn = fn; pt[p].ctx = ctx; pt[p].from = q->source == ST_SRC_LINE ? q->source_line - 1 : -1;
    pt[p].state = WAITING; pt[p].timed = 0; pt[p].number = 0;
    show_call(p, ST_DIAL_CALLS);
    if (!++last_id) last_id = 1;
    return pt[p].id = last_id;
}

uint32_t callsvc_place(const call_req_t *q, call_event_fn fn, void *ctx)
{
    int p = q->port - 1;
    if (!q->port) {
        for (p = 0; p < n_pt; p++) if (q->number[0] && !strcmp(q->number, cf.call_number[p])) break;
    }
    why = p < n_pt || q->port ? cannot(p, q->delay_ms > 0) : cf.call_on ? "No line has this number." : "Calling is off.";
    if (why) {
        /* a callback says itself why it did not go */
        if (q->source != ST_SRC_CALLBACK) say_call(p < n_pt ? p : 0, q->port && p >= 0 && p < n_pt ? cf.call_number[p] : q->number, q, why);
        return 0;
    }
    why = "";
    return place(p, q, fn, ctx);
}

int callsvc_cancel(uint32_t id)
{
    int p;
    for (p = 0; p < n_pt; p++) {
        if (!id || !pt[p].state || pt[p].id != id) continue;
        if (pt[p].state == WAITING) event(p, CALL_FAILED);
        else (void)srv_operator_hangup(pt[p].s);
        return 1;
    }
    return 0;
}

/* days since 1970 to month and day (the civil calendar) */
static void month_day(uint32_t days, uint8_t *month, uint8_t *day)
{
    uint32_t z = days + 719468u, doe = z % 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u), mp = (5u * doy + 2u) / 153u;
    *day = (uint8_t)(doy - (153u * mp + 2u) / 5u + 1u);
    *month = (uint8_t)(mp < 10u ? mp + 3u : mp - 9u);
}

/* the date and time for a caller ID; left at 0 while the clock is not set */
static void now_of(int p, cid_info *who)
{
    uint32_t t = pt[p].s->clock;
    if (!t) return;
    t += (uint32_t)zone_ahead(t, NULL);
    month_day(t / 86400u, &who->month, &who->day);
    who->hour = (uint8_t)(t / 3600u % 24u); who->minute = (uint8_t)(t / 60u % 60u);
}

void callsvc_own(int port, cid_info *who)
{
    cfg_t view;
    memset(who, 0, sizeof *who);
    if (port < 0 || port >= n_pt) return;
    snprintf(who->number, sizeof who->number, "%s", cf.call_number[port]);
    if (line_cfg(port, &view)->cid_called) snprintf(who->called, sizeof who->called, "%.20s", pt[port].s->tel.dialed);
    now_of(port, who);
}

static void ring(int p)
{
    static const char digit[CFG_CID_DIGITS] = { 0, 'A', 'B', 'C', 'D', '#' };
    ringout_cfg r; cfg_t own; const cfg_t *view = line_cfg(p, &own);
    const char *shown = shown_of(p);
    memset(&r, 0, sizeof r);
    r.eu = cfg_ring_eu(view);
    r.rings = cf.call_rings;
    r.format = cfg_cid(view);
    /* EN 300 659-1: data at -14.5 dBV, each alert tone at -16 dBV; ES 201 235-2
     * 4.2.2: the lower tone of a digit at -11 dBV; into 600 ohms 2.2 dB more in
     * dBm. The peak is root 2 of the RMS. */
    r.data_amp = srv_level_rms(-12) * 181 / 128;
    r.tone_amp = srv_level_rms(-14) * 181 / 128;
    r.digit_amp = srv_level_rms(-9) * 181 / 128;
    r.who.identity = cf.call_identity;
    snprintf(r.who.number, sizeof r.who.number, "%s", shown);
    if (shown == cf.call_from) snprintf(r.who.name, sizeof r.who.name, "%s", cf.call_name);
    if (view->cid_called) snprintf(r.who.called, sizeof r.who.called, "%s", cf.call_number[p]);
    if (view->cid_type && pt[p].from < 0) r.who.from = CID_FROM_DATA;
    r.who.start = digit[view->cid_start]; r.who.stop = digit[view->cid_stop];
    if (view->cid_date) now_of(p, &r.who);
    pt[p].who = r.who;
    pt[p].number = pt[p].s->status.calls_total + 1u;
    if (!srv_ring(pt[p].s, &r, cf.call_number[p], r.format ? shown : "", pt[p].q.source, pt[p].q.source_line)) { event(p, CALL_BUSY); return; }
    pt[p].state = RINGING;
    show_call(p, ST_DIAL_CALLED);
    event(p, CALL_RINGING);
}

/* the caller on the other port hears how it went */
static void tell_caller(int p, tel_far how)
{
    srv_t *a = pt[p].from >= 0 ? pt[pt[p].from].s : NULL;
    if (a && srv_wants_far(a)) a->tel.far = how;
}

size_t callsvc_html(char *buf, size_t cap)
{
    static const char *const how[] = { "Answered", "Busy", "Wrong number", "Not answered in time", "Line dropped", "Session limit", "Idle timeout", "Dialed",
                                       "Hung up here", "No answer", "Joined with the other line" };
    sbuf_t b;
    int p, any = 0;
    sb_init(&b, buf, cap);
    for (p = 0; p < n_pt; p++) any |= pt[p].can_ring;
    sb_puts(&b, "<section><h2>Dial</h2>\n");
    if (!any) sb_puts(&b, "<p class=muted>This server does not ring its phone lines. The settings below have no effect here.</p>\n");
    else if (!cf.call_on) sb_puts(&b, "<p class=muted>Set Calling to On below and save to dial.</p>\n");
    else {
        sb_puts(&b, "<form method=post action=/calling/dial><table>\n<tr><th>Number</th><td><input type=text name=number size=16 maxlength=15 required><small>");
        for (p = 0; p < n_pt; p++) {
            if (p) sb_puts(&b, ", ");
            sb_puts(&b, "line "); sb_u64(&b, (unsigned)p + 1u); sb_puts(&b, ": ");
            sb_puts(&b, cf.call_number[p][0] ? cf.call_number[p] : "no number");
        }
        sb_puts(&b, "</small></td></tr>\n<tr><th>From</th><td><select name=from><option value=0>Server");
        if (cf.call_from[0] || cf.call_name[0]) {
            sb_puts(&b, ": "); sb_puts(&b, cf.call_from);
            if (cf.call_from[0] && cf.call_name[0]) sb_putc(&b, ' ');
            sb_html(&b, cf.call_name, sizeof cf.call_name, 0);
        }
        sb_puts(&b, "</option>");
        for (p = 0; p < n_pt; p++) {
            if (!cf.call_number[p][0]) continue;
            sb_puts(&b, "<option value="); sb_u64(&b, (unsigned)p + 1u); sb_puts(&b, ">Line "); sb_u64(&b, (unsigned)p + 1u);
            sb_puts(&b, ": "); sb_puts(&b, cf.call_number[p]); sb_puts(&b, "</option>");
        }
        sb_puts(&b, "</select><small>the number shown to the called side</small></td></tr>\n<tr><th></th><td><input type=submit value=Dial></td></tr>\n</table></form>\n");
    }
    sb_puts(&b, "</section>\n<section><h2>Lines</h2>\n<table>\n");
    for (p = 0; p < n_pt; p++) {
        const st_call_t *h = status_call(&pt[p].s->status, 0);
        const char *no = any && cf.call_on && !pt[p].state && pt[p].s->tel.state == TEL_ONHOOK ? cannot(p, 0) : NULL;
        sb_puts(&b, "<tr><td>Line "); sb_u64(&b, (unsigned)p + 1u); sb_puts(&b, "</td><td>");
        status_line_words(&b, &pt[p].s->status);
        sb_puts(&b, "</td><td class=muted>");
        if (no) sb_puts(&b, no);
        if (h && h->outgoing) {
            sb_puts(&b, no ? " Last call: " : "Last call: "); sb_puts(&b, (unsigned)h->tel_result < sizeof how / sizeof how[0] ? how[h->tel_result] : "?");
        }
        sb_puts(&b, "</td></tr>\n");
    }
    sb_puts(&b, "</table></section>\n");
    return b.ovf ? 0 : b.len;
}

static int idle(const srv_t *s) { return s->tel.state == TEL_ONHOOK && !s->tel.hook_n && !s->episode; }

void callsvc_poll(uint32_t now_ms)
{
    int p, ringing = 0;
    for (p = 0; p < n_pt; p++) {
        srv_t *s = pt[p].s;
        /* a caller here has dialled the other port */
        if (srv_wants_far(s)) {
            int o = !p;
            if (!pt[o].state && !cannot(o, 0)) {
                call_req_t q;
                memset(&q, 0, sizeof q); q.port = o + 1; q.source = ST_SRC_LINE; q.source_line = p + 1;
                (void)place(o, &q, NULL, NULL);
            } else if (!pt[o].state || pt[o].from != p) s->tel.far = TEL_FAR_BUSY;
        }
    }
    for (p = 0; p < n_pt; p++) ringing |= pt[p].state == RINGING;
    for (p = 0; p < n_pt; p++) {
        srv_t *s = pt[p].s;
        const srv_t *a = pt[p].from >= 0 ? pt[pt[p].from].s : NULL;
        switch (pt[p].state) {
        case WAITING:
            if (!pt[p].timed) { pt[p].timed = 1; pt[p].placed = now_ms; pt[p].due = now_ms + pt[p].q.delay_ms; }
            if (a && !srv_wants_far(a)) { event(p, CALL_FAILED); break; }
            if ((int32_t)(now_ms - pt[p].due) < 0) break;
            if (!pt[p].can_ring || !cf.call_on || pt[p].fault) { tell_caller(p, TEL_FAR_BUSY); event(p, CALL_FAILED); break; }
            if (idle(s) && !ringing) { ring(p); ringing |= pt[p].state == RINGING; break; }
            /* the port is in use, and no wait was asked for or it was long enough */
            if ((!idle(s) && !pt[p].q.delay_ms) || now_ms - pt[p].due >= CALLSVC_WAIT_MS) {
                tell_caller(p, TEL_FAR_BUSY); event(p, CALL_BUSY);
            }
            break;
        case RINGING:
            if (s->tel.state == TEL_RINGOUT) {
                if (pt[p].fault || (a && !srv_wants_far(a))) {
                    (void)tel_end_unanswered(&s->tel);
                    tell_caller(p, TEL_FAR_BUSY); event(p, CALL_FAILED);
                }
                break;
            }
            if (!s->tel.answered_this) {
                tell_caller(p, s->tel.end == TEL_END_NO_ANSWER ? TEL_FAR_SILENT : TEL_FAR_BUSY);
                event(p, s->tel.end == TEL_END_NO_ANSWER ? CALL_NO_ANSWER : CALL_FAILED);
                break;
            }
            pt[p].state = UP;
            if (pt[p].from >= 0) {
                if (srv_wants_far(a) && s->tel.state == TEL_ANSWERED) srv_join(pt[pt[p].from].s, s);
                else { tell_caller(p, TEL_FAR_BUSY); tel_call_ended(&s->tel); }
            }
            event(p, CALL_ANSWERED);
            break;
        case UP:
            if (s->tel.state != TEL_ANSWERED) event(p, CALL_ENDED);
            break;
        default: break;
        }
    }
}

void callsvc_wait(wake_t *w)
{
    int p;
    for (p = 0; p < n_pt; p++) {
        /* a caller here has dialled the other port */
        if (srv_wants_far(pt[p].s)) wake_in(w, 0);
        if (pt[p].state == WAITING || pt[p].state == RINGING) wake_in(w, WAKE_BLOCK_MS);
        else if (pt[p].state == UP && pt[p].s->tel.state != TEL_ANSWERED) wake_in(w, 0);
    }
}
