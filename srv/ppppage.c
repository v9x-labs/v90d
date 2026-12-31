/* The PPP pages: see ppppage.h. */
#include <string.h>
#include "ppppage.h"
#include "callback.h"
#include "httpd.h"
#include "page.h"
#include "ppp_mppe.h"
#include "ppplog.h"
#include "ppptext.h"

#define put   ppp_put

static const srv_t *S[2];
static int n_ports;

void ppppage_init(const srv_t *const *ports, int n)
{
    int i;
    n_ports = n > 2 ? 2 : n;
    for (i = 0; i < n_ports; i++) S[i] = ports[i];
}

/* ---- the counters ---- */

/* 1: compressed to the client, or with rx from it; MPPC also runs inside MPPE */
static int comp_used(const ppp_counters_t *k, int rx)
{
    const int alg = rx ? k->comp_rx : k->comp_tx;
    return alg == PPP_COMP_DEFLATE || alg == PPP_COMP_MPPC || (alg == PPP_COMP_MPPE && (k->mppe_mppc & (rx ? 2 : 1)));
}
/* plain octets of IP, and the octets they took on the line */
static void ratio(sbuf_t *b, int used, const char *fmt, uint32_t plain, uint32_t line)
{
    if (!used || !plain || !line) sb_puts(b, "None");
    else put(b, fmt, plain, line, (uint32_t)(((uint64_t)plain * 10 + line / 2) / line));
}

static uint32_t bad_frames(const ppp_counters_t *k) { return k->rx_bad_fcs + k->rx_aborts + k->rx_runts + k->rx_overlong + k->rx_bad_header; }

static void counters(sbuf_t *b, const ppp_counters_t *k)
{
    static const char *const cells[] = { "</th><td data-l=\"To client\">", "</td><td class=g data-l=\"From client\">" };
    static const char *const bad_name[] = { "checksum", "broken off", "too short", "too long", "bad header" };
    const uint32_t bad[] = { k->rx_bad_fcs, k->rx_aborts, k->rx_runts, k->rx_overlong, k->rx_bad_header };
    const char *sep = ": ";
    int i;

    ppp_cells = cells;
    put(b, "<table class=ft><tr class=h><th>Counter</th><th>To client</th><th class=g>From client</th></tr>\n^IP packets|%u|%u~^Compression|", k->tx_ip, k->rx_ip);
    ratio(b, comp_used(k, 0), "%u octets sent as %u, %f to 1", k->comp_tx_in, k->comp_tx_out); put(b, "|");
    ratio(b, comp_used(k, 1), "%u octets received as %u, %f to 1", k->comp_rx_out, k->comp_rx_in);
    put(b, k->vj_tx_slots ? "~^VJ header|%u of %u TCP packets|" : "~^VJ header|None|", k->vj_tx_comp, k->vj_tx_comp + k->vj_tx_uncomp);
    put(b, k->vj_rx_slots ? "%u of %u TCP packets, %u dropped~" : "None~", k->vj_rx_comp, k->vj_rx_comp + k->vj_rx_uncomp, k->vj_errors);
    put(b, k->mss ? "^Largest TCP segment|%u octets|%u octets~" : "^Largest TCP segment|&mdash;|&mdash;~", k->mss, k->mss);
    put(b, "^Bad frames|Counted by the client|%u", bad_frames(k));
    for (i = 0; i < 5; i++) if (bad[i]) { put(b, "%s%s %u", sep, bad_name[i], bad[i]); sep = ", "; }
    put(b, "~^Resets after a loss|%u asked by the client|%u asked by the server~^Packets dropped until in step|%u|%u~^Requests sent again|%u|%u~"
        "^Echo|%u sent, %u answered", k->comp_tx_resets, k->comp_rx_errors, k->comp_tx_purged, k->comp_rx_dropped, k->tx_again, k->rx_again, k->echo_tx, k->echo_rx);
    if (k->echo_rx) put(b, ", last after %u ms", k->echo_ms);
    put(b, "|%u~</table>", k->echo_peer);
}

/* ---- the status page ---- */

/* the beginning of a link to a log, with room for more in its address */
static void log_ref(sbuf_t *b, const char *file, int p, uint32_t call) { put(b, "<a href=\"/ppp/%s?port=%u&amp;call=%u", file, p + 1, call); }
/* "Line 1, call 12", a link while its log is kept */
static void call_name(sbuf_t *b, int p, uint32_t call)
{
    const int link = ppplog_count(p, call) != NULL;
    if (link) { log_ref(b, "log", p, call); sb_puts(b, "\">"); }
    put(b, link ? "Line %u, call %u</a>" : "Line %u, call %u", p + 1, call);
}
static int under_way(int p, uint32_t call) { return S[p]->in_call && call == S[p]->status.calls_total + 1u; }
static const st_call_t *call_of(int p, uint32_t number)
{
    const st_call_t *c;
    unsigned i;
    for (i = 0; (c = status_call(&S[p]->status, i)) != NULL; i++) if (c->number == number) return c;
    return NULL;
}

/* the figures of a call, under way or ended, and its user; 0 when there are none */
static int figures(int p, uint32_t call, ppplog_sum_t *f, char user[PPP_NAME_MAX + 1])
{
    const ppp_t *ppp = &S[p]->dce.ppp;
    const ppplog_sum_t *kept = ppplog_sum(p, call, user);
    ppp_status_t st;
    memset(f, 0, sizeof *f);
    if (kept) { *f = *kept; return 1; }
    if (call != S[p]->status.calls_total + !!S[p]->in_call || !ppp->b) return 0;
    ppp_get_status(ppp, &st);
    f->up_ms = st.counters.ip_up_ms;
    f->tx_ip = st.counters.tx_ip; f->rx_ip = st.counters.rx_ip; f->bad = bad_frames(&st.counters);
    f->resets_client = st.counters.comp_tx_resets; f->resets_server = st.counters.comp_rx_errors;
    if (ppp->cnt.auth_result == 1) strcpy(user, ppp->peer_name);
    return 1;
}

void ppppage_ended(int p)
{
    const uint32_t call = S[p]->status.calls_total;
    char user[PPP_NAME_MAX + 1];
    ppplog_sum_t f;
    if (ppplog_count(p, call) && figures(p, call, &f, user)) ppplog_end(p, call, &f, user);
}

/* blanks up to `width` from where the line began, one at least */
static void column(sbuf_t *b, size_t from, size_t width) { do sb_putc(b, ' '); while (b->len < from + width); }

static const char *const outcome_name[PPPLOG_OUTCOMES] = { "Granted", "Changed", "Refused", "Not asked", "Not used", "No answer", "Info" };
static const char *const outcome_class[PPPLOG_OUTCOMES] = { "ack", "nak", "rej", "no", "no", "nak", "no" };

/* ---- callback in the log of a call ---- */

/* a call's part in a callback, from the call log or, under way, from its line */
typedef struct {
    int      second;            /* 1: the call back to the client, 0: the one before it, or no callback */
    int      state, why, line;  /* ST_BACK_*, ST_WHY_* of st_call_t */
    int      port;              /* of the other call */
    uint32_t other;             /* and its number, 0 = none */
    const char *user;
} back_t;

static back_t back_of(int p, uint32_t call)
{
    const srv_t *s = S[p];
    const st_call_t *c = call_of(p, call);
    if (call == s->status.calls_total + 1u) return (back_t){ s->back_try > 0, s->back_state, s->back_why, s->back_line, s->link_port - 1, s->link_call, s->back_user };
    if (c) return (back_t){ c->back_try > 0, c->back_state, c->back_why, c->back_line, c->link_port - 1, c->link_call, c->back_user };
    return (back_t){ 0, 0, 0, 0, 0, 0, "" };
}
/* its user's name; user is the one who logged in. The record has the beginning of a long name */
static const char *back_name(const back_t *k, const char *user) { return strncmp(user, k->user, STATUS_DIALED_MAX) ? k->user : user; }

/* the state and its reason, "callback given up: cancelled here" */
static void back_says(sbuf_t *b, int state, int why, int line, const char *user)
{
    st_back_t v;
    memset(&v, 0, sizeof v);
    v.state = state; v.why = why; v.line = line; v.tries = ST_BACK_TRIES;
    strncpy(v.user, user, sizeof v.user - 1);
    status_back_words(b, &v, ST_WORDS_LOG);
}

/* the number in a CBCP packet's first option, after the delay and the kind of address, "" without */
static const char *cbcp_number(const ppplog_line_t *l, char out[PPP_CB_NUMBER_MAX + 1])
{
    const size_t end = l->n > 5 && 4u + l->pkt[5] < l->n ? 4u + l->pkt[5] : l->n;
    out[0] = 0;
    if (end > 8) ppp_callback_text(out, l->pkt + 8, end - 8);
    return out;
}

/* "calls 202, the line's number" of the first call; nothing when the number is not known any more */
static void back_number(sbuf_t *b, int p, uint32_t call, const back_t *k)
{
    static const char *const src[] = { "the line's number", "RADIUS", "the client's number" };
    const st_back_t *v = callback_view(p);
    const st_call_t *to = k->other ? call_of(k->port, k->other) : NULL;
    const char *number = to ? to->dialed : "";
    char given[PPP_CB_NUMBER_MAX + 1];
    int from = ST_BACKSRC_LINE;
    ppplog_line_t l;
    size_t at = 0;

    if (k->state != ST_BACK_AGREED && k->state != ST_BACK_GIVEN_UP) return;
    if (v->state && v->first == call) {
        number = v->number[0] ? v->number : v->line_number;
        if (v->number[0]) from = v->source;
    } else while (ppplog_next(p, call, &at, &l))
        if (l.out && l.proto == PPP_PROTO_CBCP && l.n > 5 && l.pkt[0] == 3 && cbcp_number(&l, given)[0]) { number = given; from = ST_BACKSRC_CLIENT; }
    if (!number[0]) return;
    sb_puts(b, number == v->number && v->is_id ? "calls ID " : "calls ");
    for (; *number; number++) sb_putc(b, *number >= 0x20 && *number <= 0x7e ? *number : '?');
    if (k->line && k->line != p + 1) put(b, " on line %u", (unsigned)k->line);
    put(b, ", %s", src[from]);
}

/* the other call of k: "call 10", or "line 2, call 10" when it is not on line p; a link in a page while its log is kept */
static void call_link(sbuf_t *b, int p, const back_t *k, int text)
{
    const int link = !text && ppplog_count(k->port, k->other);
    if (link) { log_ref(b, "log", k->port, k->other); sb_puts(b, "\">"); }
    if (k->port != p) put(b, "line %u, ", k->port + 1);
    put(b, link ? "call %u</a>" : "call %u", k->other);
}

/* 1: CBCP ended with "no callback" */
static int chose_none(int p, uint32_t call)
{
    ppplog_line_t l;
    size_t at = 0;
    int none = 0;
    while (ppplog_next(p, call, &at, &l)) if (l.out && l.proto == PPP_PROTO_CBCP && l.n > 4 && l.pkt[0] == 3) none = l.pkt[4] == 1;
    return none;
}

/* 1: the server called on line p */
static int placed(int p, uint32_t call)
{
    const st_call_t *c = call_of(p, call);
    return c ? c->outgoing : under_way(p, call) && S[p]->originate;
}

/* the option as ppplog_option gives it, and of callback what came of it */
static int next_option(int p, uint32_t call, unsigned *at, const char *user, int other, const back_t *k, ppplog_option_t *o)
{
    sbuf_t b;
    if (!ppplog_option(p, call, at, user, other, o)) return 0;
    if (!o->callback) return 1;
    if (!k->second && !k->state) {
        if (chose_none(p, call)) strcpy(o->note, "no callback");
        else if (o->result == PPPLOG_REFUSED && placed(p, call)) strcpy(o->note, "by server: the server called");
        return 1;
    }
    sb_init(&b, o->note, sizeof o->note);
    if (k->second) {
        if (o->result == PPPLOG_REFUSED) sb_puts(&b, "by server");
        else o->result = PPPLOG_INFO;
    } else if (k->state == ST_BACK_AGREED || k->state == ST_BACK_GIVEN_UP) {
        if (o->result != PPPLOG_GRANTED && o->result != PPPLOG_CHANGED) o->result = PPPLOG_INFO;    /* the server requires it */
        back_number(&b, p, call, k);
        if (k->state == ST_BACK_GIVEN_UP) { if (b.len) sb_puts(&b, "; "); back_says(&b, k->state, k->why, k->line, k->user); }
    } else {
        if (k->state != ST_BACK_UNUSED) o->result = PPPLOG_REFUSED;     /* else the client went on without one */
        back_says(&b, k->state, k->why, k->line, k->user);
    }
    sb_end(&b);
    return 1;
}

/* 1: the callback was picked up, whatever ended it */
static int picked_up(const st_call_t *c) { return c->tel_result == ST_TEL_ANSWERED || c->tel_result == ST_TEL_DROPPED || c->tel_result == ST_TEL_SESSION_LIMIT || c->tel_result == ST_TEL_IDLE; }

/* behind the note of the callback option: the other call, and how it went */
static void other_call(sbuf_t *b, int p, const back_t *k, const char *sep, int text)
{
    const st_call_t *c = k->other ? call_of(k->port, k->other) : NULL;
    char t[120];
    sbuf_t w;
    if (!k->other) return;
    if (k->second) { put(b, "%scallback agreed in ", sep); call_link(b, p, k, text); return; }
    if (under_way(k->port, k->other) || (c && picked_up(c))) {
        put(b, "%scalled back in ", sep); call_link(b, p, k, text);
        if (!c || c->back_state != ST_BACK_FAILED) return;
        sb_init(&w, t, sizeof t); back_says(&w, c->back_state, c->back_why, c->back_line, c->back_user); sb_end(&w);
        put(b, text ? "; %s" : "; %h", t);
    } else if (c && c->tel_result == ST_TEL_NO_ANSWER && k->state != ST_BACK_GIVEN_UP) {
        put(b, "%sno answer in ", sep); call_link(b, p, k, text); put(b, ", try %u of %u", (unsigned)c->back_try, ST_BACK_TRIES);
    }
}

/* the table of what both sides asked and what came of it, from the packets of a call that has a log */
static void option_table(sbuf_t *b, int p, uint32_t call, const char *user, int text)
{
    static const char *const group[] = { "Link (LCP)", "Login", "Addresses (IPCP)", "Compression and encryption (CCP)", "Other protocols" };
    unsigned count[PPPLOG_OUTCOMES] = { 0 }, at = 0;
    const back_t back = back_of(p, call);
    ppplog_option_t o;
    const char *sep = "";
    const st_call_t *c = call_of(p, call);
    /* the line that is or was joined with this one */
    const int other = c ? c->ml_line : S[p]->with_call && call == S[p]->status.calls_total + 1u ? 2 - p : 0;
    int i, last = -1;

    while (next_option(p, call, &at, user, other, &back, &o)) count[o.result]++;
    if (!text) sb_puts(b, "<div class=plbar>");
    for (i = 0; i < PPPLOG_INFO; i++) {
        if (!count[i]) continue;
        if (text) put(b, "%s%u %s", sep, count[i], outcome_name[i]);
        else put(b, "<span class=\"b %s\">%u %s</span>", outcome_class[i], count[i], outcome_name[i]);
        sep = ", ";
    }
    sb_puts(b, text ? "\n\nOption                  Client asked            Server asked            Result\n"
                    : "</div><table class=po><tr class=h><th>Option</th><th>Client asked</th><th>Server asked</th><th>Result</th></tr>\n");
    for (at = 0; next_option(p, call, &at, user, other, &back, &o); ) {
        const size_t from = b->len + (o.group != last && text ? strlen(group[o.group]) + 2u : 0u);
        if (o.group != last) put(b, text ? "\n%s\n" : "<tr class=g><td colspan=4>%s~", group[o.group]);
        last = o.group;
        if (text) {
            sb_puts(b, o.label); column(b, from, 24);
            sb_puts(b, o.client[0] ? o.client : "-"); column(b, from, 48);
            sb_puts(b, o.server[0] ? o.server : "-"); column(b, from, 72);
            put(b, o.note[0] ? "%s, %s" : "%s", outcome_name[o.result], o.note);
            if (o.callback) other_call(b, p, &back, o.note[0] ? "; " : ", ", 1);
            sb_putc(b, '\n');
        } else {
            put(b, "<tr><th>%s</th><td>", o.label);
            put(b, o.client[0] ? "<b>%h</b></td><td>" : "&ndash;%h</td><td>", o.client);
            put(b, o.server[0] ? "<b>%h</b></td><td>" : "&ndash;%h</td><td>", o.server);
            put(b, "<span class=\"b %s\">%s</span> %h", outcome_class[o.result], outcome_name[o.result], o.note);
            if (o.callback) other_call(b, p, &back, o.note[0] ? "; " : "", 0);
            put(b, "~");
        }
    }
    if (!text) sb_puts(b, "</table>");
    if (ppplog_count(p, call)->lost) sb_puts(b, text ? "Messages were lost for want of memory: values may be missing.\n" : "<p class=muted>Messages were lost for want of memory: values may be missing.</p>");
}

/* the figures of a call as pairs, two to a row */
static void totals(sbuf_t *b, int p, uint32_t call, const ppplog_sum_t *f, int text)
{
    static const char *const cells[] = { "</th><td>", "</td><th>", "</th><td>" };
    const st_call_t *c = call_of(p, call);
    ppp_cells = cells;
    if (!text) sb_puts(b, "<table class=pr><tr class=g><td colspan=4>Traffic and end</td></tr>");
    put(b, text ? "IP packets to client    %u\nIP packets from client  %u\nBad frames              %u\nResets after a loss     %u by client, %u by server\n"
                : "^IP packets to client|%u|IP packets from client|%u~^Bad frames|%u|Resets after a loss|%u by client, %u by server~",
        f->tx_ip, f->rx_ip, f->bad, f->resets_client, f->resets_server);
    if (c) {
        put(b, text ? "Duration                %d\nEnd                     " : "^Duration|%d|End|", c->duration_s);
        /* these pages call the caller the client */
        if (c->end == ST_END_CALLER_HANGUP && !c->outgoing && c->tel_result == ST_TEL_ANSWERED) sb_puts(b, "client hung up");
        else status_outcome(b, c);
        put(b, text ? "\n" : "~");
    }
    sb_puts(b, text ? "\n" : "</table>\n");
}

/* octets, and their part of sum */
static void part(sbuf_t *b, uint32_t v, uint64_t sum) { put(b, "|%u (%u %s)", v, (uint32_t)(sum ? ((uint64_t)v * 100u + sum / 2) / sum : 0), "%"); }
/* the seconds since the IP of the port's call came up */
static uint32_t up_for(const srv_t *s, const ppp_status_t *st) { return (s->dce.ppp.uptime_ms - st->counters.ip_up_ms) / 1000u; }

/* the two lines of port p's connection */
static void links(sbuf_t *b, int p)
{
    static const char *const cells[] = { "</th><td data-l=State>", "</td><td data-l=Speed>", "</td><td class=g data-l=\"Octets to client\">",
                                         "</td><td data-l=\"From client\">", "</td><td class=g data-l=\"Bad frames\">" };
    ppp_status_t st[2];
    int have[2], i;
    uint64_t tx = 0, rx = 0;

    for (i = 0; i < 2; i++) {
        const srv_t *s = S[i];
        /* the figures stay with a call that is over until the line's next one */
        have[i] = !s->dce_clean && s->dce.ppp.b && s->status.calls_total + !!s->in_call == (i == p ? s->status.calls_total + 1u : S[p]->with_call);
        if (!have[i]) continue;
        ppp_get_status(&s->dce.ppp, &st[i]);
        tx += st[i].tx_octets; rx += st[i].rx_octets;
    }
    ppp_cells = cells;
    sb_puts(b, "<section><h2>Links</h2><table class=ft><tr class=h><th>Link</th><th>State</th><th>Speed (bit/s)</th>"
               "<th class=g>Octets to client</th><th>From client</th><th class=g>Bad frames</th></tr>\n");
    for (i = 0; i < 2; i++) {
        const srv_t *s = S[i];
        const st_call_t *c = call_of(i, S[p]->with_call);
        put(b, "^Line %u|", i + 1);
        if (have[i] && s->in_call) {
            sb_puts(b, "<i class=led></i>");
            if (s->clock) put(b, "Since %t UTC", s->clock - up_for(s, &st[i]));
            put(b, "|%u / %u", s->status.down_bps, s->status.up_bps);
        } else if (c) {
            put(b, "Ended %t UTC", c->start_time + c->duration_s);
            put(b, c->end == ST_END_CALLER_HANGUP ? ": the client hung up|%u / %u" : "|%u / %u", c->down_bps, c->up_bps);
        } else put(b, "Ended|&mdash;");
        if (have[i]) { part(b, st[i].tx_octets, tx); part(b, st[i].rx_octets, rx); put(b, "|%u~", bad_frames(&st[i].counters)); }
        else put(b, "|&mdash;|&mdash;|&mdash;~");
    }
    sb_puts(b, "</table></section>\n");
}

/* st: of the PPP in the call in progress, NULL without */
static void session(sbuf_t *b, int p, const ppp_status_t *st)
{
    const srv_t *s = S[p];
    const status_t *t = &s->status;
    static const char *const cells[] = { "</th><td>" };
    const uint32_t with = st ? s->with_call : 0;

    ppp_cells = cells;
    put(b, with ? "<section><h2>Lines 1 and 2 &middot; Session</h2><table>\n^State|" : "<section><h2>Line %u &middot; Session</h2><table>\n^State|", p + 1);
    if (!st) {
        put(b, s->in_call ? "No PPP in this call~</table></section>\n" : "No call~</table></section>\n");
        return;
    }
    if (st->ip_up) {
        uint32_t d = up_for(s, st) + s->dce.ppp.older_ms / 1000u;
        sb_puts(b, "<i class=led></i>Connected ");
        if (s->clock) put(b, "since %t UTC, ", s->clock - d);
        put(b, "for %d", d);
    } else sb_puts(b, st->phase == PPP_PHASE_ESTABLISH ? "Agreeing on the link" : st->phase == PPP_PHASE_AUTHENTICATE ? "Login" :
                      st->phase == PPP_PHASE_NETWORK ? "Agreeing on addresses" : "Ending");
    put(b, "~^User|");
    if (st->peer_name[0]) {
        const int how = srv_login_how(s);
        put(b, how != ST_LOGIN_NONE ? "%h, %s" : "%h", st->peer_name, status_login_text(how));
        if (with) sb_puts(b, " on each link");
    } else sb_puts(b, s->dce.ppp.cfg.auth ? "&mdash;" : "No login needed");
    if (with) {
        const int both = st->links > 1;
        put(b, "~^Links|%u of 2 allowed~^Speed together|%u / %u bit/s", st->links,
            t->down_bps + (both ? S[!p]->status.down_bps : 0), t->up_bps + (both ? S[!p]->status.up_bps : 0));
        put(b, "~^Fragments lost|%u of %u from the client", st->counters.mp_lost, st->counters.mp_rx + st->counters.mp_lost);
    }
    put(b, "~^Modem|");
    if (t->modulation != ST_MOD_NONE)
        put(b, "%s, %u / %u bit/s, %s &middot; ", status_mod_name(t->modulation, t->down_bps), t->down_bps, t->up_bps,
            t->v42 == ST_V42_LAPM ? "V.42" : t->v42 == ST_V42_MNP ? "MNP" : "no error control");
    put(b, "<a href=/%s>Line %u</a>~^Exchange|", p ? "port2" : "", p + 1);
    put(b, st->counters.ip_up_ms ? "Up %f s after PPP started" : "Not up yet", (st->counters.ip_up_ms + 50u) / 100u);
    if (ppplog_count(p, t->calls_total + 1u)) { sb_puts(b, " &middot; "); log_ref(b, "log", p, t->calls_total + 1u); sb_puts(b, "\">PPP log</a>"); }
    if (with && ppplog_count(!p, with)) { sb_puts(b, " &middot; "); log_ref(b, "log", !p, with); put(b, "\">line %u</a>", !p + 1); }
    put(b, "~</table></section>\n");
}

/* the last callback of a client on this line */
static void callback_section(sbuf_t *b, int p)
{
    static const char *const src[] = { "Line", "RADIUS", "Client" }, *const by[] = { "", "Users", "RADIUS" };
    static const char *const cells[] = { "</th><td>" };
    const st_back_t *v = callback_view(p);
    const st_call_t *c;
    const char *number = v->number[0] ? v->number : v->line_number;
    int st = v->state;

    if (st == ST_BACK_NONE) return;
    ppp_cells = cells;
    sb_puts(b, "<section id=callback><h2>Callback<a href=\"/ppp#callback\">Settings</a></h2><table>\n");
    put(b, st == ST_BACK_UP ? "^State|<i class=led></i>" : st >= ST_BACK_REFUSED ? "^State|<span class=fail>" : "^State|");
    status_back_words(b, v, ST_WORDS_PAGE);
    if (st >= ST_BACK_REFUSED) sb_puts(b, "</span>");
    if (st == ST_BACK_CALLING) put(b, ", for %d", v->for_s);
    else if (v->at_utc && st != ST_BACK_WAITING && st != ST_BACK_AGREED) put(b, " &middot; %t", v->at_utc);
    put(b, "~^User|%h~^Client asked for|%s~", v->user, !v->asked ? "No callback" : v->asked == PPP_CB_CBCP + 1 ? "Callback (CBCP)" : "Callback");
    if (number[0]) put(b, v->is_id && v->number[0] ? "^Number|ID %h~^Source|%s~" : "^Number|%h~^Source|%s~", number, src[v->source]);
    put(b, v->required ? "^Callback|Required~^Required by|%s~" : "^Callback|Optional~", by[v->required]);
    put(b, "^First call|");
    call_name(b, p, v->first);
    c = call_of(p, v->first);
    if (under_way(p, v->first)) sb_puts(b, ", under way");
    else if (c && c->start_time) put(b, ", ended %t", c->start_time + c->duration_s);
    if (v->second) { put(b, "~^Called back|"); call_name(b, v->line - 1, v->second); }
    if (v->tries) put(b, "~^Try|%u of %u", v->tries, ST_BACK_TRIES);
    put(b, "~</table></section>\n");
}

/* the newest call of the call log that had PPP, 0 without */
static uint32_t last_call(int p)
{
    const st_call_t *c;
    unsigned i;
    for (i = 0; (c = status_call(&S[p]->status, i)) != NULL; i++) if (ppplog_count(p, c->number)) return c->number;
    return 0;
}
/* the last call, on the status page while no PPP runs */
static void last_section(sbuf_t *b, int p, uint32_t call)
{
    const st_call_t *c = call_of(p, call);
    const uint32_t end = c->start_time + c->duration_s;
    char user[PPP_NAME_MAX + 1];
    ppplog_sum_t f;
    const int have = figures(p, call, &f, user);

    put(b, call == S[p]->status.calls_total ? "<section><h2><span>Last call" : "<section><h2><span>Last call with PPP");
    if (c->start_time) {
        sb_puts(b, ", ended ");
        if (S[p]->clock / 86400u == end / 86400u) put(b, "%t UTC", end); else sb_time(b, end, ' ', " UTC");
    }
    if (user[0]) put(b, ", %h", user);
    if (f.up_ms) put(b, ", up after %f s", (f.up_ms + 50u) / 100u);
    sb_puts(b, "</span>"); log_ref(b, "log", p, call); sb_puts(b, "\">All messages</a></h2>");
    option_table(b, p, call, user, 0);
    if (have) totals(b, p, call, &f, 0);
    sb_puts(b, "</section>\n");
}

#define HELP_STATUS \
    "<p><b>Server and client</b><br>The server is this device, the client the computer that connects.</p>" \
    "<p><b>Granted, Changed, Refused</b><br>Agreed as asked, agreed with another value, or not agreed. The words are explained on the page of all messages.</p>" \
    "<p><b>Past calls</b><br>The last call stays here, earlier ones are in the <a href=/calls>Call Log</a>. A restart empties both.</p>" \
    "<p>Change what the server allows under <a href=/ppp>Internet / PPP</a>. The next call uses it.</p>"

static int status_page(int p, char *buf, size_t cap)
{
    const srv_t *s = S[p];
    const ppp_t *ppp = &s->dce.ppp;
    const int with = s->in_call && (ppp->phase != PPP_PHASE_DEAD || ppp->cnt.our_mru);     /* PPP runs or has run in the call */
    const uint32_t call = with ? s->status.calls_total + 1u : last_call(p);
    const ppplog_count_t *kept = ppplog_count(p, call);
    ppp_status_t st;
    sbuf_t b;

    if (with) ppp_get_status(ppp, &st);
    sb_init(&b, buf, cap);
    page_top(&b, "PPP", "<noscript><meta http-equiv=\"refresh\" content=\"5\"></noscript>\n", PAGE_TAB_PPPSTATUS, NULL);
    /* the script reads the page every 5 s; with another data-call it loads it anew */
    put(&b, "<div id=statusDetails data-call=\"%u", s->status.calls_total + 1u);
    if (with) put(&b, "-%u-%u", ppp->phase, kept ? kept->lines : 0u);
    if (with && s->with_call) put(&b, "-%u-%u", s->with_call, st.links);
    sb_puts(&b, "\"><div class=head><h1>PPP</h1><span class=muted>Every 5 seconds &nbsp; | &nbsp; <a href=\"\">Refresh</a></span></div>");
    page_help(&b, HELP_STATUS);
    if (callback_view(p)->state != ST_BACK_NONE)
        put(&b, "<p><b>Callback</b><br>The client logs in and hangs up, then the server calls. That call is a call of its own and needs the same login again. "
                "The server tries %u times, 30 seconds apart.</p>", ST_BACK_TRIES);
    if (with && s->with_call)
        sb_puts(&b, "<p><b>One connection, two lines</b><br>Both modems carry parts of the same packets. Login, address, compression and encryption are shared.</p>"
                    "<p><b>When a line ends</b><br>The connection goes on with the other one.</p>");
    sb_puts(&b, PAGE_HELP_END);
    if (n_ports > 1)
        sb_puts(&b, p ? "<div class=tabs><a href=/ppp/status>Line 1</a><a class=sel>Line 2</a></div><br>"
                      : "<div class=tabs><a class=sel>Line 1</a><a href=/ppp/status2>Line 2</a></div><br>");
    session(&b, p, with ? &st : NULL);
    callback_section(&b, p);
    sb_puts(&b, PAGE_RAIL_END);
    if (with) {
        if (s->with_call) links(&b, p);
        sb_puts(&b, "<section><h2>Options"); if (kept) { log_ref(&b, "log", p, call); sb_puts(&b, "\">All messages</a>"); }
        sb_puts(&b, "</h2>");
        if (kept) option_table(&b, p, call, ppp->cnt.auth_result == 1 ? ppp->peer_name : "", 0);
        else sb_puts(&b, "<p class=muted>No messages are kept of this call: too little memory.</p>");
        sb_puts(&b, "</section>\n<section><h2>Counters</h2>"); counters(&b, &st.counters); sb_puts(&b, "</section>\n");
    } else if (kept) last_section(&b, p, call);
    sb_puts(&b, "</div>" PAGE_END);
    return sb_end(&b);
}

/* ---- the log ---- */

/* the line, the call, its user, when it began and how soon IP was up */
static void head_of(sbuf_t *b, int p, uint32_t call, const char *user, uint32_t up_ms, int text)
{
    const st_call_t *c = call_of(p, call);
    const uint32_t at = c ? c->start_time : under_way(p, call) ? S[p]->call_start : 0;
    const back_t back = back_of(p, call);
    put(b, "Line %u, call %u", p + 1, call);
    if (back.second && back.user[0]) put(b, text ? ", callback to %s" : ", callback to %h", back_name(&back, user));
    else if (user[0]) put(b, text ? ", %s" : ", %h", user);
    if (at) { sb_puts(b, ", "); sb_time(b, at, ' ', " UTC"); }
    if (up_ms) put(b, ", up after %f s", (up_ms + 50u) / 100u);
}
/* the nearest call before or after this one on the line that has a log, 0 without */
static uint32_t neighbour(int p, uint32_t call, int step)
{
    int i;
    for (i = 1; i < PPPLOG_CALLS; i++) {
        call += (uint32_t)step;
        if (!call) return 0;
        if (ppplog_count(p, call)) return call;
    }
    return 0;
}

/* the options of a line, with commas: "name value", in the page with the value in bold */
static void put_options(sbuf_t *b, const char *z, int text)
{
    int value = 0;
    for (; *z; z++) {
        if (*z == ';') { sb_puts(b, value && !text ? "</b>, " : ", "); value = 0; }
        else if (*z == '=' && !value) { sb_puts(b, text ? " " : " <b>"); value = 1; }
        else if (*z == '(' && value && !text) { sb_puts(b, "</b>("); value = 0; }     /* a remark after the value */
        else sb_putc(b, *z);
    }
    if (value && !text) sb_puts(b, "</b>");
}
enum { COL_CLIENT = 10, COL_SERVER = 46 };      /* where the file's columns begin */

/* the heading over the lines of a protocol */
static void heading(sbuf_t *b, uint16_t proto, int text)
{
    static const char *const what[PPPLOG_GROUPS] = { "", ", link", ", login", ", compression", ", addresses", ", callback", ", second line" };
    char pr[8];
    put(b, text ? "\n%s%s\n" : "<tr class=g><td colspan=3>%s%s~", ppp_proto_name(proto, pr), what[ppplog_group(proto)]);
}
/* after LCP: the MTU of a side that has none agreed */
static void default_mtu(sbuf_t *b, int p, uint32_t call, int text)
{
    static const char *const why[2][3] = { { "", "MTU not sent: <b>1500</b> by default", "MTU not agreed: <b>1500</b> by default" },
                                           { "", "MTU not sent: 1500 by default", "MTU not agreed: 1500 by default" } };
    const int c = ppplog_mtu(p, call, 1), s = ppplog_mtu(p, call, 0);
    const size_t from = b->len;
    if (!c && !s) return;
    if (!text) { put(b, "<tr class=d><td></td><td>%s</td><td>%s~", why[0][c], why[0][s]); return; }
    column(b, from, COL_CLIENT);
    sb_puts(b, why[1][c]);
    if (s) { column(b, from, COL_SERVER); sb_puts(b, why[1][s]); }
    sb_putc(b, '\n');
}

/* below a CBCP Ack without a number: the one that is called */
static void acked_number(sbuf_t *b, int p, uint32_t call, const ppplog_line_t *l, int text)
{
    const back_t back = back_of(p, call);
    const size_t from = b->len;
    char t[PPP_CB_NUMBER_MAX + 40], number[PPP_CB_NUMBER_MAX + 1];
    sbuf_t w;
    if (!l->out || l->proto != PPP_PROTO_CBCP || l->n < 6 || l->pkt[0] != 3 || l->pkt[4] == 1 || cbcp_number(l, number)[0]) return;
    sb_init(&w, t, sizeof t); back_number(&w, p, call, &back); sb_end(&w);
    if (!t[0]) return;
    if (!text) { put(b, "<tr class=d><td></td><td></td><td>%h~", t); return; }
    column(b, from, COL_SERVER); put(b, "%s\n", t);
}

#define HELP_LOG \
    "<details class=adv><summary>What the words mean</summary><section><div class=\"help cols\">" \
    "<p><b>LCP</b> sets up the link<br><b>PAP, CHAP, MS-CHAP</b> login<br><b>CBCP</b> callback<br><b>IPCP</b> addresses, DNS, WINS<br><b>BACP, BAP</b> the client adds or drops a line<br><b>CCP</b> compression and encryption</p>" \
    "<p><b>Request</b> wants these settings<br><b>Ack</b> agrees to all<br><b>Nak</b> knows the option, wants this value instead<br><b>Reject</b> leave the option out</p>" \
    "<p><b>MTU</b> (MRU) largest packet its sender takes, 1500 unless asked otherwise<br><b>ACCM</b> control characters that are escaped, 0 = none<br>" \
    "<b>Auth</b> login method<br><b>Magic</b> random number that shows a looped line<br><b>PFC</b> protocol field 1 octet instead of 2<br>" \
    "<b>ACFC</b> address and control fields left out</p>" \
    "<p><b>VJ</b> TCP/IP header compression, number of connections<br><b>MRRU</b> largest packet its sender puts together from the parts on all lines, may differ each way<br><b>Endpoint</b> which device it is, for multilink<br><b>Link number</b> names the line for BAP<br>" \
    "<b>Deflate, MPPC</b> data compression<br><b>MPPE</b> encryption, key in bits</p>" \
    "<p><b>Short sequence</b> shorter numbers of the multilink packets<br><b>LQR</b> reports of the link's quality</p>" \
    "<p>Passwords, challenges and keys are never kept. The Call Log keeps the last calls and their messages in memory: a restart empties it.</p></div></section></details>\n"

/* the log as a page, or with text set as the file */
static int log_page(int p, uint32_t call, int group, int text, char *buf, size_t cap)
{
    static const char *const tab[PPPLOG_GROUPS] = { "All", "LCP", "Login", "CCP", "IPCP", "CBCP", "BAP" };
    static const char *const kind[] = { "", " class=ack", " class=nak", " class=rej" };     /* by PPPLOG_PLAIN and the others */
    /* room for the longest line with its tags, a heading, and the page's end */
    const size_t room = text ? PPPLOG_TEXT + 400u : 2u * PPPLOG_TEXT + 1000u + sizeof HELP_LOG + sizeof PAGE_END;
    char user[PPP_NAME_MAX + 1];
    char line[PPPLOG_TEXT], message[PPPLOG_MESSAGE];
    const ppplog_count_t *n = ppplog_count(p, call);
    size_t at = 0;
    ppplog_line_t l;
    sbuf_t b;
    unsigned shown = 0;
    uint16_t about, last = 0;
    ppplog_sum_t sum;
    int i, have, told = 0, full = 0, lcp = 0;         /* lcp: 1 in the first LCP, 2 after it */

    if (!n) return STATUS_NO_CALL;
    have = figures(p, call, &sum, user);
    sb_init(&b, buf, cap);
    if (text) {
        sb_puts(&b, "PPP log, "); head_of(&b, p, call, user, sum.up_ms, 1); sb_puts(&b, "\n\n");
        option_table(&b, p, call, user, 1);
        sb_putc(&b, '\n');
        if (have) totals(&b, p, call, &sum, 1);
        i = (int)b.len;
        put(&b, "       s"); column(&b, (size_t)i, COL_CLIENT); sb_puts(&b, "Client"); column(&b, (size_t)i, COL_SERVER); sb_puts(&b, "Server\n");
    } else {
        page_top(&b, "PPP log", "", PAGE_TAB_PPPSTATUS, NULL);
        put(&b, "<div class=head><h1>PPP Log</h1><span>");
        for (i = -1; i < 2; i += 2) {
            const uint32_t to = neighbour(p, call, i);
            if (to) { log_ref(&b, "log", p, to); put(&b, i < 0 ? "\">&lsaquo; Call %u</a> &nbsp; " : "\">Call %u &rsaquo;</a> &nbsp; ", to); }
        }
        put(&b, "<a href=\"%s\">PPP status</a></span></div><section><h2><span>", p ? "/ppp/status2" : "/ppp/status");
        head_of(&b, p, call, user, sum.up_ms, 0);
        sb_puts(&b, "</span>"); log_ref(&b, "log.txt", p, call);
        put(&b, "\" download=\"ppp-line%u-call%u.txt\">Download</a></h2>\n", p + 1, call);
        option_table(&b, p, call, user, 0);
        if (have) totals(&b, p, call, &sum, 0);
        put(&b, group ? "</section>\n<details class=adv open><summary>All messages (%u)</summary><section><div class=plbar><div class=tabs>"
                      : "</section>\n<details class=adv><summary>All messages (%u)</summary><section><div class=plbar><div class=tabs>", n->lines);
        for (i = 0; i < PPPLOG_GROUPS; i++) {
            log_ref(&b, "log", p, call);
            put(&b, i == group ? "&amp;group=%u#messages\" class=sel>%s</a>" : "&amp;group=%u#messages\">%s</a>", i, tab[i]);
        }
        sb_puts(&b, "</div></div><table class=pl id=messages><tr class=h><th>s</th><th>Client</th><th>Server</th></tr>\n");
    }
    while (ppplog_next(p, call, &at, &l)) {
        size_t from;
        if (b.len + room > cap) { full = 1; break; }
        if (l.gap) { put(&b, text ? "Lines lost here: %u\n" : "<tr class=d><td></td><td colspan=2>Lines lost here: %u~", n->lost); told = 1; }
        about = ppplog_about(&l);
        if (lcp < 2 && l.n >= 4) {
            const int before = lcp;
            lcp = about == PPP_PROTO_LCP ? 1 : 2;
            if (before == 1 && lcp == 2 && (group == PPPLOG_ALL || group == PPPLOG_LCP)) default_mtu(&b, p, call, text);
        }
        if (group != PPPLOG_ALL && ppplog_group(about) != group) continue;
        if (about != last) heading(&b, about, text);
        last = about;
        i = ppplog_text(&l, message, line, sizeof line);
        from = b.len;
        if (text) {
            uint32_t s;
            for (s = 1000; s > 1 && l.ms / 1000u < s; s /= 10) sb_putc(&b, ' ');
            put(&b, "%m", l.ms);
            column(&b, from, l.out ? COL_SERVER : COL_CLIENT);
            sb_puts(&b, message);
            if (line[0]) column(&b, from, (l.out ? COL_SERVER : COL_CLIENT) + 11);
        } else put(&b, l.out ? "<tr><td>%m</td><td></td><td><b%s>%s</b> " : "<tr><td>%m</td><td><b%s>%s</b> ", l.ms, kind[i], message);
        put_options(&b, line, text);
        put(&b, text ? "\n" : l.out ? "~" : "</td><td>~");
        acked_number(&b, p, call, &l, text);
        shown++;
    }
    sb_puts(&b, text ? "\n" : "</table><p class=muted>");
    if (full) sb_puts(&b, text ? "The rest has no room here.\n" : "The page is full: the rest is in the download. ");
    else if (n->lost && !told) put(&b, text ? "Lines lost here: %u\n" : "Lines lost here: %u. ", n->lost);
    if (!text) { put(&b, shown == n->lines ? "%u" : "%u of %u", shown, n->lines); sb_puts(&b, " messages. "); }
    put(&b, text ? "Echo requests: %u sent, %u answered\n" : "Echo requests: %u sent, %u answered.</p></section></details>\n", n->echo_out, n->echo_in);
    if (!text) sb_puts(&b, HELP_LOG PAGE_END);
    return sb_end(&b);
}

int ppppage_render(void *ctx, int what, int port, uint32_t call, int group, char *buf, size_t cap)
{
    (void)ctx;
    if (port < 1 || port > n_ports || group < 0 || group >= PPPLOG_GROUPS) return STATUS_NO_CALL;
    if (what == HTTPD_PPP_STATUS) return status_page(port - 1, buf, cap);
    return log_page(port - 1, call, what == HTTPD_PPP_TEXT ? PPPLOG_ALL : group, what == HTTPD_PPP_TEXT, buf, cap);
}
