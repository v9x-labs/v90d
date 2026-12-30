/* Callback of PPP users: see callback.h. */
#include <stdio.h>
#include <string.h>
#include "daemon.h"
#include "callback.h"
#include "callsvc.h"
#include "cfg_util.h"

#define USERS 8         /* whose callbacks are counted at a time */

/* a port's callback: nothing; a login where it may still be agreed; agreed, and
 * the first call goes on; the wait; the call; the call is over and its record
 * says how it went */
enum { NONE = 0, OFFERED, LEAVING, WAITING, CALLING, ENDED };
static struct job {
    int       state;
    st_back_t v;                /* what is shown of it when it comes to something */
    uint32_t  delay_ms, due;
} job[CALLSVC_PORTS];
static st_back_t view[CALLSVC_PORTS];
static uint32_t since[CALLSVC_PORTS];   /* loop_ms when view's state began */
static srv_t *line[CALLSVC_PORTS];
static int n_line;
static struct { char user[CFG_NAME_MAX + 1]; int n; uint32_t since; } count[USERS];
static const cfg_t *cf;      /* the settings callsvc.c has */
static void (*log_fn)(int port, const char *text);

void callback_on_log(void (*fn)(int port, const char *text)) { log_fn = fn; }

static void say(int p, const st_back_t *v)
{
    static const char *const src[] = { "line", "RADIUS", "client" };
    char t[600];
    sbuf_t b;
    sb_init(&b, t, sizeof t);
    status_back_words(&b, v, ST_WORDS_LOG);
    if (v->state >= ST_BACK_AGREED && v->state <= ST_BACK_CALLING) { sb_puts(&b, " (source: "); sb_puts(&b, src[v->source]); sb_putc(&b, ')'); }
    if (v->state == ST_BACK_UNUSED || v->state >= ST_BACK_REFUSED) { sb_puts(&b, ", user \""); sb_puts(&b, cfg_safe(v->user, (char[41]){ 0 })); sb_putc(&b, '"'); }
    if (sb_end(&b) > 0 && log_fn) log_fn(p, t);
}

const st_back_t *callback_view(int p)
{
    st_back_t *v = &view[p];
    int32_t left = (int32_t)(job[p].due - loop_ms);
    v->in_s = job[p].state == WAITING && left > 0 ? ((uint32_t)left + 999u) / 1000u : 0;
    v->for_s = (loop_ms - since[p]) / 1000u;
    return v;
}

/* port p's callback is at state now, and that is shown and logged */
static void show(int p, int state, int why)
{
    st_back_t *v = &job[p].v;
    v->state = state; v->why = why; v->at_utc = line[p]->clock;
    view[p] = *v; since[p] = loop_ms;
    if (state != ST_BACK_DONE && why != ST_WHY_NOT_ASKED) say(p, callback_view(p));
}

/* the call on port p ends, or has ended, because of its callback v */
static void ends(int p, const st_back_t *v)
{
    srv_t *s = line[p];
    const uint32_t call = v->state == ST_BACK_FAILED ? v->second : v->first;
    if (s->in_call && call == s->status.calls_total + 1u) {
        s->back_state = (uint8_t)v->state; s->back_why = (uint8_t)v->why; s->back_line = (uint8_t)v->line;
        snprintf(s->back_user, sizeof s->back_user, "%.*s", (int)sizeof s->back_user - 1, v->user);
    } else status_back(&s->status, call, v);
}

static void over(int p, int state, int why) { job[p].state = NONE; show(p, state, why); }

static int count_of(const char *user)
{
    int i;
    for (i = 0; i < USERS; i++)
        if (!strcmp(count[i].user, user) && count[i].n) {
            if (loop_ms - count[i].since < CALLBACK_SPAN_MS) return i;
            count[i].n = 0;
        }
    return -1;
}

static void count_one(const char *user)
{
    int i = count_of(user), k;
    if (i < 0) {
        for (i = 0, k = 1; k < USERS; k++)
            if (count[i].n && (!count[k].n || loop_ms - count[k].since > loop_ms - count[i].since)) i = k;
        snprintf(count[i].user, sizeof count[i].user, "%s", user);
        count[i].n = 0; count[i].since = loop_ms;
    }
    count[i].n++;
}

/* why user cannot be called back on port p now, or ST_WHY_NONE */
static int busy_with(int p, const char *user)
{
    int i = count_of(user), bar = callsvc_bar(p);
    if (bar) return bar;
    if (i >= 0 && count[i].n >= CALLBACK_ROUNDS) return ST_WHY_MANY;
    if (job[p].state > OFFERED) return ST_WHY_LINE;
    for (i = 0; i < n_line; i++) if (job[i].state > OFFERED && !strcmp(job[i].v.user, user)) return ST_WHY_USER;
    return ST_WHY_NONE;
}

/* CFG_BACK_* of a local user, by the name with or without a domain */
static int local(const char *user)
{
    const char *bare = strrchr(user, '\\');
    int i;
    for (i = 0; i < cf->n_users; i++)
        if (!strcmp(cf->users[i].name, user) || (bare && !strcmp(cf->users[i].name, bare + 1))) return cf->users[i].back;
    return CFG_BACK_OFF;
}

/* The digits of given are those of number. Blanks, dashes, dots, brackets and
 * a + before the first digit do not count. */
static int same_number(const char *given, const char *number)
{
    const char *n = number;
    for (; *given; given++) {
        if (strchr(" -.()[]", *given) || (*given == '+' && n == number)) continue;
        if (*given != *n++) return 0;
    }
    return !*n && n > number;
}

static int fits(int p, const char *given, int is_id)
{
    return cf->callback_number != CFG_BACKNUM_MATCH || (!is_id && same_number(given, cf->call_number[p]));
}

static void given_by(st_back_t *v, int source, const char *number)
{
    v->source = source; v->is_id = 0;
    snprintf(v->number, sizeof v->number, "%s", number);
}

/* a login was accepted on s (ppp_config_t.callback_cb) */
static int decide(void *ctx, srv_t *s, const char *user, ppp_callback_t *cb)
{
    int p = s == line[0] ? 0 : 1, want, why, radius;
    struct job *j = &job[p];
    st_back_t v;
    (void)ctx;
    if (j->state == CALLING && j->v.state == ST_BACK_LOGIN) {
        if (!strcmp(j->v.user, user)) return 0;
        show(p, ST_BACK_FAILED, ST_WHY_OTHER_USER); ends(p, &j->v);
        return -1;
    }
    if (j->state == OFFERED) j->state = NONE;
    if (!cf->callback || s->originate) return 0;
    radius = srv_login_how(s) == ST_LOGIN_RADIUS_OK && s->rad_service == 4;
    want = radius ? CFG_BACK_REQUIRED : local(user);
    if (want == CFG_BACK_OFF) return 0;

    memset(&v, 0, sizeof v);
    v.line = p + 1; v.first = s->status.calls_total + 1u; v.asked = s->dce.ppp.pend_cb;
    v.required = want != CFG_BACK_REQUIRED ? 0 : radius ? 2 : 1;
    snprintf(v.user, sizeof v.user, "%s", user);
    snprintf(v.line_number, sizeof v.line_number, "%s", cf->call_number[p]);
    if (radius && (s->rad_back[0] || s->rad_back_id[0])) {
        given_by(&v, ST_BACKSRC_RADIUS, s->rad_back[0] ? s->rad_back : s->rad_back_id);
        v.is_id = !s->rad_back[0];
    }
    why = busy_with(p, user);
    if (!why && v.number[0] && !fits(p, v.number, v.is_id)) why = ST_WHY_NUMBER;
    v.why = why;
    if (j->state) {
        /* the port's own callback goes on, so this one is only logged */
        v.state = ST_BACK_REFUSED;
        if (v.required || v.asked) say(p, &v);
        if (v.required) ends(p, &v);
        return v.required ? -1 : 0;
    }
    j->v = v;
    if (why && v.required) { over(p, ST_BACK_REFUSED, why); ends(p, &j->v); return -1; }
    j->state = OFFERED;
    cb->allow = v.required ? PPP_CB_SET : why ? PPP_CB_NO : PPP_CB_NO | PPP_CB_ANY;
    return 0;
}

/* the client gave number (ppp_config_t.callback_to) */
static int takes(void *ctx, srv_t *s, const char *number)
{
    int p = s == line[0] ? 0 : 1;
    st_back_t *v = &job[p].v;
    (void)ctx;
    if (fits(p, number, 0)) return 1;
    if (v->why != ST_WHY_NUMBER || strcmp(v->number, number)) {
        given_by(v, ST_BACKSRC_CLIENT, number);
        v->state = ST_BACK_REFUSED; v->why = ST_WHY_NUMBER;
        say(p, v);
    }
    return 0;
}

void callback_init(srv_t *const *ports, int n)
{
    int i;
    memset(job, 0, sizeof job); memset(view, 0, sizeof view); memset(count, 0, sizeof count);
    n_line = n < CALLSVC_PORTS ? n : CALLSVC_PORTS;
    for (i = 0; i < n_line; i++) { line[i] = ports[i]; srv_set_callback(line[i], decide, takes, NULL); }
    cf = callsvc_cfg();
}

static int give_up(int p, int why)
{
    if (job[p].state != LEAVING && job[p].state != WAITING) return 0;
    over(p, ST_BACK_GIVEN_UP, why);
    return 1;
}
int callback_cancel(int port) { return give_up(port, ST_WHY_CANCELLED); }

void callback_apply(void)
{
    int i;
    for (i = 0; i < n_line && !cf->callback; i++) give_up(i, ST_WHY_TURNED_OFF);
}

/* a try has come to nothing */
static void again(int p, int why)
{
    if (job[p].v.tries >= ST_BACK_TRIES) { over(p, ST_BACK_GIVEN_UP, why); return; }
    job[p].state = WAITING; job[p].due = loop_ms + CALLBACK_RETRY_MS;
    show(p, ST_BACK_WAITING, why);
}

static void event(void *ctx, uint32_t id, int ev, uint32_t number)
{
    struct job *j = ctx;
    int p = (int)(j - job), bar;
    srv_t *s = line[p];
    (void)id;
    switch (ev) {
    case CALL_RINGING:
        status_link(&s->status, j->v.first, p + 1, number);
        s->link_port = p + 1; s->link_call = j->v.first; s->back_try = j->v.tries;
        snprintf(s->back_user, sizeof s->back_user, "%.*s", (int)sizeof s->back_user - 1, j->v.user);
        j->v.second = number;
        show(p, ST_BACK_CALLING, ST_WHY_NONE);
        break;
    case CALL_ANSWERED: show(p, ST_BACK_LOGIN, ST_WHY_NONE); break;
    case CALL_ENDED: j->state = j->v.state == ST_BACK_LOGIN ? ENDED : NONE; if (j->v.state == ST_BACK_UP) show(p, ST_BACK_DONE, ST_WHY_NONE); break;
    case CALL_FAILED: bar = callsvc_bar(p); over(p, ST_BACK_GIVEN_UP, bar ? bar : ST_WHY_ENDED_HERE); break;
    default: again(p, ev == CALL_BUSY ? ST_WHY_BUSY : ST_WHY_NO_ANSWER); break;
    }
}

/* the login on port p has gone on, or the call is over: whether callback was
 * agreed is known */
static int settled(int p)
{
    const srv_t *s = line[p];
    return !s->in_call || s->dce.ppp.cb.agreed || s->dce.ppp.phase == PPP_PHASE_NETWORK || s->dce.ppp.end_reason == PPP_END_CALLBACK_REFUSED;
}

/* the record of the second call, once it is over */
static const st_call_t *record(int p)
{
    const st_call_t *c = status_call(&line[p]->status, 0);
    return c && c->number == job[p].v.second ? c : NULL;
}

static int line_free(const srv_t *s) { return s->tel.state == TEL_ONHOOK && !s->episode; }

void callback_wait(wake_t *w)
{
    int p;
    for (p = 0; p < n_line; p++) {
        const struct job *j = &job[p];
        if ((j->state == OFFERED && settled(p)) || (j->state == LEAVING && line_free(line[p])) || (j->state == ENDED && record(p)) ||
            (j->state == CALLING && j->v.state == ST_BACK_LOGIN && srv_ip_up(line[p]))) wake_in(w, 0);
        else if (j->state == LEAVING || j->state == WAITING) wake_at(w, j->due);
    }
}

static void agreed(int p)
{
    struct job *j = &job[p];
    srv_t *s = line[p];
    char number[PPP_CB_NUMBER_MAX + 1];
    unsigned d = 0;
    (void)ppp_callback(&s->dce.ppp, number, &d);
    if (d < (unsigned)cf->callback_wait) d = (unsigned)cf->callback_wait;
    if (number[0] && j->v.source == ST_BACKSRC_RADIUS) {
        char t[200], a[41], u[41];
        snprintf(t, sizeof t, "the client \"%s\" gave %s, RADIUS %s", cfg_safe(j->v.user, u), cfg_safe(number, a), cfg_safe(j->v.number, (char[41]){ 0 }));
        if (log_fn) log_fn(p, t);
    } else if (number[0]) given_by(&j->v, ST_BACKSRC_CLIENT, number);
    else if (j->v.source == ST_BACKSRC_CLIENT) given_by(&j->v, ST_BACKSRC_LINE, "");
    j->state = LEAVING; j->delay_ms = d * 1000u; j->due = loop_ms + 120000u;
    count_one(j->v.user);
    show(p, ST_BACK_AGREED, ST_WHY_NONE); ends(p, &j->v);
}

void callback_poll(uint32_t now_ms)
{
    int p;
    (void)now_ms;
    for (p = 0; p < n_line; p++) {
        srv_t *s = line[p];
        struct job *j = &job[p];
        call_req_t q;
        if (j->state == OFFERED && settled(p)) {
            if (!s->in_call) j->state = NONE;
            else if (s->dce.ppp.cb.agreed) agreed(p);
            else if (s->dce.ppp.phase != PPP_PHASE_NETWORK) { over(p, ST_BACK_REFUSED, j->v.why ? j->v.why : ST_WHY_CLIENT); ends(p, &j->v); }
            else if (!j->v.asked) over(p, ST_BACK_UNUSED, ST_WHY_NOT_ASKED);
            else over(p, j->v.why ? ST_BACK_REFUSED : ST_BACK_UNUSED, j->v.why ? j->v.why : ST_WHY_DECLINED);
        }
        if (j->state == CALLING && j->v.state == ST_BACK_LOGIN && srv_ip_up(s)) show(p, ST_BACK_UP, ST_WHY_NONE);
        if (j->state == ENDED && record(p)) {
            const st_call_t *c = record(p);
            const int in = c->login == ST_LOGIN_LOCAL_OK || c->login == ST_LOGIN_RADIUS_OK || c->login == ST_LOGIN_REJECT_LOCAL_OK || c->login == ST_LOGIN_SILENT_LOCAL_OK;
            over(p, ST_BACK_FAILED, c->end == ST_END_OPERATOR ? ST_WHY_ENDED_HERE : c->end == ST_END_LINE_FAULT ? ST_WHY_FAULT : !c->neg.data_reached ? ST_WHY_NO_MODEM : c->login && !in ? ST_WHY_LOGIN : ST_WHY_NO_PPP);
            ends(p, &j->v);
        }
        if (j->state == LEAVING) {
            if (line_free(s)) { j->state = WAITING; j->due = loop_ms + j->delay_ms; show(p, ST_BACK_WAITING, ST_WHY_NONE); }
            else if ((int32_t)(loop_ms - j->due) >= 0) over(p, ST_BACK_GIVEN_UP, ST_WHY_STAYED);
        }
        if (j->state != WAITING || (int32_t)(loop_ms - j->due) < 0) continue;
        j->v.tries++;
        memset(&q, 0, sizeof q);
        q.port = p + 1; q.source = ST_SRC_CALLBACK; q.delay_ms = 1;
        snprintf(q.user, sizeof q.user, "%s", j->v.user);
        j->state = CALLING;
        if (!callsvc_place(&q, event, j)) again(p, callsvc_bar(p) ? callsvc_bar(p) : ST_WHY_BUSY);
    }
}
