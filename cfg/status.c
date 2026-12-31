/* v90d/cfg - status struct helpers and its HTML and JSON renderers.
 * See status.h. Everything goes through the bounded builder in sbuf.h. */
#include <string.h>
#include "status.h"
#include "report.h"
#include "rating.h"
#include "zone.h"
#include "cfg_util.h"
#include "page.h"

int page_fxo_tab;           /* page.h */
int page_calling_tab = 1;   /* page.h */
void (*page_side)(sbuf_t *b); /* page.h; status_side */
const char *page_model;     /* page.h; status_model */
int page_theme;             /* page.h; httpd.c, from the theme cookie */
char page_mark[9];          /* page.h; httpd_init */

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* names: machine form for JSON, display form for HTML */
static const char *const line_names[]  = { "idle", "ringing", "negotiating", "connected", "hanging up", "rung", "joined",
                                           "dial tone", "dialling", "busy", "wrong number", "no number" };
static const char *const mod_json[]    = { "none", "v90", "v34", "v32bis", "v22bis", "v22", "v21", "v92", "bell103", "bell212a", "x2", "k56flex", "v23", "hst", "vfc", "v32terbo", "v32", "fax" };
static const char *const mod_html[]    = { "none", "V.90", "V.34", "V.32bis", "V.22bis", "V.22", "V.21", "V.92", "Bell 103", "Bell 212A", "x2", "K56flex", "V.23", "HST", "V.FC", "V.32terbo", "V.32", "Fax" };
typedef char mod_names_whole[COUNT(mod_json) == ST_MOD_COUNT && COUNT(mod_html) == ST_MOD_COUNT ? 1 : -1];
static const char *const v42_json[]    = { "off", "detect", "lapm", "async", "mnp" };
static const char *const v42_html[]    = { "off", "detecting", "LAPM", "async fallback", "MNP" };
static const char *const ppp_names[]   = { "dead", "establish", "authenticate", "network",
                                           "running", "terminate" };
static const char *const end_json[]    = { "none", "caller_hangup", "carrier_lost", "train_failed",
                                           "auth_failed", "ppp_closed", "echo_timeout", "local",
                                           "error", "retrain_failed", "operator_hangup",
                                           "encryption_required", "line_fault" };
#define HUNG_UP_HERE "hung up from the web page"
static const char *const end_html[]    = { "-", "caller hung up", "carrier lost", "negotiation failed",
                                           "authentication failed", "closed by peer",
                                           "echo timeout", "cleared locally", "error", "retrain failed",
                                           HUNG_UP_HERE, "encryption required, not agreed", "line fault" };
static const char *const tel_json[]    = { "answered", "busy", "wrong_number", "abandoned",
                                           "dropped", "session_limit", "idle", "dialed", "operator", "no_answer", "joined" };
static const char *const tel_html[]    = { "answered", "busy", "wrong number", "hung up, aborted",
                                           "line dropped", "session limit", "idle timeout", "dialed",
                                           HUNG_UP_HERE, "no answer", "joined to the other line" };
typedef char end_names_whole[COUNT(end_json) == ST_END_LINE_FAULT + 1 && COUNT(end_html) == ST_END_LINE_FAULT + 1 ? 1 : -1];
typedef char tel_names_whole[COUNT(tel_json) == ST_TEL_JOINED + 1 && COUNT(tel_html) == ST_TEL_JOINED + 1 ? 1 : -1];

static const char *const login_text[ST_LOGIN_COUNT] = {
    "none", "local list accepted", "local list rejected", "RADIUS accepted",
    "RADIUS rejected, local list accepted", "RADIUS rejected, local list rejected",
    "RADIUS did not answer, local list accepted", "RADIUS did not answer, local list rejected" };
static const char *const login_json[ST_LOGIN_COUNT] = {
    "none", "local_accept", "local_reject", "radius_accept", "radius_reject_local_accept",
    "radius_reject_local_reject", "radius_silent_local_accept", "radius_silent_local_reject" };

static const char *name_of(const char *const *names, int count, long v)
{
    return (v >= 0 && v < count) ? names[v] : "unknown";
}

const char *status_mod_name(int modulation, uint32_t bps)
{
    if (modulation == ST_MOD_V32BIS && bps > 14400) return "V.32terbo";
    return name_of(mod_html, COUNT(mod_html), (long)modulation);
}

void status_init(status_t *s)
{
    memset(s, 0, sizeof *s);
}

void status_add_call(status_t *s, const st_call_t *call)
{
    s->call_next %= STATUS_MAX_CALLS;
    if (s->n_calls > STATUS_MAX_CALLS) s->n_calls = STATUS_MAX_CALLS;
    s->calls[s->call_next] = *call;
    s->calls[s->call_next].number = s->calls_total + 1u;
    s->call_next = (s->call_next + 1u) % STATUS_MAX_CALLS;
    if (s->n_calls < STATUS_MAX_CALLS) s->n_calls++;
    s->calls_total++;
}

void status_link(status_t *s, uint32_t number, int port, uint32_t call)
{
    unsigned i;
    for (i = 0; i < STATUS_MAX_CALLS && i < s->n_calls; i++)
        if (number && s->calls[i].number == number) { s->calls[i].link_port = port; s->calls[i].link_call = call; }
}

void status_back(status_t *s, uint32_t number, const st_back_t *v)
{
    unsigned i;
    for (i = 0; i < STATUS_MAX_CALLS && i < s->n_calls; i++)
        if (number && s->calls[i].number == number) { s->calls[i].back_state = (uint8_t)v->state; s->calls[i].back_why = (uint8_t)v->why; s->calls[i].back_line = (uint8_t)v->line; }
}

static unsigned kept(const status_t *s)
{
    return s->n_calls > STATUS_MAX_CALLS ? STATUS_MAX_CALLS : s->n_calls;
}

const st_call_t *status_call(const status_t *s, unsigned i)
{
    if (i >= kept(s)) return NULL;
    return &s->calls[(s->call_next % STATUS_MAX_CALLS + STATUS_MAX_CALLS - 1u - i) % STATUS_MAX_CALLS];
}

/* ---- pieces --------------------------------------------------------------- */

/* H:MM:SS */
static void put_hms(sbuf_t *b, uint32_t sec, int pad_hours)
{
    if (pad_hours) sb_pad(b, sec / 3600u, 2); else sb_u64(b, sec / 3600u);
    sb_putc(b, ':'); sb_pad(b, sec / 60u % 60u, 2);
    sb_putc(b, ':'); sb_pad(b, sec % 60u, 2);
}

/* The same as a JSON string with its quotes. Besides what JSON demands,
 * < > & are written as \u escapes so the text stays inert if somebody
 * pastes it into a page, and 8-bit octets become \u00HH (the name is an
 * octet string, not known to be UTF-8). */
static void json_text(sbuf_t *b, const char *z, size_t max)
{
    size_t i;
    sb_putc(b, '"');
    for (i = 0; i < max && z[i]; i++) {
        unsigned ch = (unsigned char)z[i];
        if (ch == '"' || ch == '\\') { sb_putc(b, '\\'); sb_putc(b, (char)ch); }
        else if (ch < 0x20 || ch > 0x7e || ch == '<' || ch == '>' || ch == '&') {
            sb_puts(b, "\\u00"); sb_hex2(b, ch);
        }
        else sb_putc(b, (char)ch);
    }
    sb_putc(b, '"');
}

/* ---- JSON ----------------------------------------------------------------- */

static void j_key(sbuf_t *b, const char *k)
{
    sb_putc(b, '"'); sb_puts(b, k); sb_puts(b, "\":");
}

static void j_num(sbuf_t *b, const char *k, uint64_t v, const char *tail)
{
    j_key(b, k); sb_u64(b, v); sb_puts(b, tail);
}

static void j_str(sbuf_t *b, const char *k, const char *v, const char *tail)
{
    j_key(b, k); sb_putc(b, '"'); sb_puts(b, v); sb_putc(b, '"'); sb_puts(b, tail);
}

static void link_json(sbuf_t *b, const st_link_t *l)
{
    static const char *const alg[] = { "none", "v42bis", "v44", "mnp5" };
    j_str(b, "error_control", name_of(v42_json, COUNT(v42_json), l->protocol), ",");
    j_str(b, "modem_compression", name_of(alg, COUNT(alg), l->algorithm), ",");
    j_num(b, "dictionary_tx", l->dict_tx, ",");
    j_num(b, "dictionary_rx", l->dict_rx, ",");
    j_num(b, "max_string", l->max_string, ",");
    j_num(b, "retransmits", l->retransmits, ",");
    j_num(b, "rate_changes", l->rate_changes, ",");
}

static void modem_comp(sbuf_t *b, const st_link_t *l)
{
    if (l->algorithm == ST_MODEM_V42BIS) {
        sb_puts(b, "V.42bis ("); sb_u64(b, l->dict_tx); sb_puts(b, " codewords, max string ");
        sb_u64(b, l->max_string); sb_puts(b, " bytes)");
    } else if (l->algorithm == ST_MODEM_V44) {
        sb_puts(b, "V.44 (TX/RX codewords "); sb_u64(b, l->dict_tx);
        sb_putc(b, '/'); sb_u64(b, l->dict_rx); sb_putc(b, ')');
    } else sb_puts(b, l->algorithm == ST_MODEM_MNP5 ? "MNP 5" : "off");
}

static void j_ip(sbuf_t *b, const char *k, uint32_t a, const char *tail)
{
    j_key(b, k);
    if (a) { sb_putc(b, '"'); sb_ip(b, a); sb_putc(b, '"'); }
    else sb_puts(b, "null");
    sb_puts(b, tail);
}

static const char *const comp_json[] = { "none", "deflate", "mppc", "unknown", "mppe", "mppc_mppe" };

/* the ratings the call has, by the key of each value, and under "limit" the
 * value that holds the line's rating down */
static int back_end(sbuf_t *b, const st_call_t *c, int how);
static void ratings_json(sbuf_t *b, const status_t *s)
{
    int i, n = 0, w = rating_worst(s->rating);
    sb_putc(b, '{');
    for (i = 0; i < RT_COUNT; i++) {
        if (s->rating[i] == RATE_NONE || s->rating[i] > RATE_POOR) continue;
        if (n++) sb_putc(b, ',');
        j_key(b, rating_key(i)); sb_putc(b, '"'); sb_puts(b, rating_name[s->rating[i]]); sb_putc(b, '"');
    }
    if (w >= 0) { sb_puts(b, ",\"limit\":\""); sb_puts(b, rating_key(w)); sb_putc(b, '"'); }
    sb_putc(b, '}');
}

static const char *const ser_modes[] = { "Commands", "Answering", "Online", "Online, commands", "Hanging up", "Calling" };

static void serial_json(sbuf_t *b, const st_serial_t *p)
{
    static const char *const st[] = { "off", "closed", "listening", "connected" };
    int i, on = p->state == ST_SER_CONNECTED;
    j_key(b, "serial"); sb_putc(b, '{');
    j_str(b, "state", name_of(st, COUNT(st), (long)p->state), ",");
    j_num(b, "tcp_port", (uint64_t)p->tcp_port, ",");
    j_key(b, "allowed"); sb_putc(b, '[');
    for (i = 0; i < CFG_NETS_MAX && p->allow[i].mask; i++) {
        sb_puts(b, i ? ",\"" : "\""); cfg_put_net(b, &p->allow[i]); sb_putc(b, '"');
    }
    sb_puts(b, "],");
    j_key(b, "host"); if (on) { sb_putc(b, '"'); sb_ip(b, p->host); sb_putc(b, '"'); } else sb_puts(b, "null");
    if (on) {
        sb_putc(b, ',');
        j_num(b, "connected_s", p->since_s, ",");
        j_str(b, "modem", name_of(ser_modes, COUNT(ser_modes), (long)p->mode), ",");
        j_num(b, "baud", p->baud, ","); j_num(b, "data_bits", (uint64_t)p->data_bits, ",");
        j_num(b, "parity", (uint64_t)p->parity, ","); j_num(b, "stop", (uint64_t)p->stop, ",");
        j_num(b, "dtr", (uint64_t)p->dtr, ","); j_num(b, "rts", (uint64_t)p->rts, ",");
        j_num(b, "dcd", (uint64_t)p->dcd, ","); j_num(b, "ri", (uint64_t)p->ri, ",");
        j_num(b, "octets_from", p->from_host, ","); j_num(b, "octets_to", p->to_host, "");
    }
    sb_puts(b, "},");
}

static const st_back_t *(*callbacks)(const status_t *s);
void status_callbacks(const st_back_t *(*of)(const status_t *s)) { callbacks = of; }

/* the callback that line s waits for or is in the call of; NULL while another
 * call has the line */
static const st_back_t *back_now(const status_t *s)
{
    const st_back_t *v = callbacks ? callbacks(s) : NULL;
    if (!v || v->state < ST_BACK_AGREED || v->state > ST_BACK_UP) return NULL;
    if (v->state == ST_BACK_WAITING) return s->line == ST_LINE_IDLE && s->dial.role != ST_DIAL_CALLS ? v : NULL;
    if (s->line == ST_LINE_IDLE || s->line == ST_LINE_HANGUP) return NULL;
    return (v->state == ST_BACK_AGREED ? v->first : v->second) == s->calls_total + 1u ? v : NULL;
}
int status_back_waits(const status_t *s) { const st_back_t *v = back_now(s); return v && v->state == ST_BACK_WAITING; }

static void back_json(sbuf_t *b, const status_t *s)
{
    static const char *const state[] = { "", "agreed", "waiting", "calling", "login", "connected" }, *const src[] = { "line", "radius", "client" };
    const st_back_t *v = back_now(s);
    char t[600];
    sbuf_t w;
    j_key(b, "callback");
    if (!v) { sb_puts(b, "null,"); return; }
    sb_init(&w, t, sizeof t); status_back_words(&w, v, ST_WORDS_LOG); if (sb_end(&w) < 0) t[0] = 0;
    sb_putc(b, '{');
    j_str(b, "state", name_of(state, COUNT(state), v->state), ",");
    j_key(b, "text"); json_text(b, t, sizeof t); sb_putc(b, ',');
    j_str(b, "source", name_of(src, COUNT(src), v->source), ",");
    j_key(b, "required"); sb_puts(b, v->required ? "true," : "false,");
    j_num(b, "tries", (uint64_t)v->tries, ",");
    j_num(b, "in_s", v->in_s, "},");
}

int status_render_json(const status_t *s, char *buf, size_t cap)
{
    sbuf_t b;
    unsigned i, n = kept(s);

    sb_init(&b, buf, cap);
    sb_putc(&b, '{');
    j_num(&b, "uptime_s", s->uptime_s, ",");
    {
        static const char *const t[] = { "\"internet\",", "\"archive\",", "\"dreamcast\",", "\"saturn\",", "\"webtv\"," };
        j_key(&b, "service"); sb_puts(&b, s->service >= 1 && s->service <= 4 ? t[s->service] : t[0]);
    }
    j_key(&b, "v92"); sb_puts(&b, s->v92 ? "true," : "false,");
    j_key(&b, "ppp_compression"); sb_puts(&b, s->ppp_compression ? "true," : "false,");
    j_key(&b, "ppp_encryption"); sb_puts(&b, s->ppp_encryption ? "true," : "false,");
    j_key(&b, "startup_recording"); sb_puts(&b, s->startup_rec ? "true," : "false,");
    link_json(&b, &s->link);
    serial_json(&b, &s->serial);
    j_str(&b, "line", name_of(line_names, COUNT(line_names), (long)s->line), ",");
    j_key(&b, "can_hang_up"); sb_puts(&b, s->can_hang_up ? "true," : "false,");
    j_str(&b, "modulation", name_of(mod_json, COUNT(mod_json), (long)s->modulation), ",");
    j_num(&b, "down_bps", s->down_bps, ",");
    j_num(&b, "up_bps", s->up_bps, ",");
    j_num(&b, "rtd_ms", s->rtd_ms, ",");
    j_key(&b, "rx_level_dbm0"); sb_fix1(&b, s->rx_level_x10); sb_putc(&b, ',');
    j_key(&b, "snr_db"); sb_fix1(&b, s->snr_x10); sb_putc(&b, ',');
    /* (libv90modem 0.8.14) the start-up step while a caller without V.8 trains */
    j_key(&b, "step");
    if (s->step) {
        sb_putc(&b, '"'); sb_puts(&b, name_of(mod_json, COUNT(mod_json), (long)s->step));
        sb_puts(&b, "\",\"step_ms\":"); sb_i32(&b, s->step_ms); sb_putc(&b, ',');
    } else sb_puts(&b, "null,\"step_ms\":null,");
    /* (libv90modem 0.8.15) a retrain under way, and this call's count */
    j_key(&b, "retraining"); sb_puts(&b, s->retraining ? "true," : "false,");
    j_num(&b, "retrains", s->retrains, ",");
    j_str(&b, "v42",name_of(v42_json, COUNT(v42_json), (long)s->v42), ",");
    j_key(&b, "compression"); sb_puts(&b, s->compression ? "true," : "false,");

    j_key(&b, "ppp"); sb_putc(&b, '{');
    j_str(&b, "phase", name_of(ppp_names, COUNT(ppp_names), (long)s->ppp), ",");
    j_key(&b, "peer_name"); json_text(&b, s->peer_name, sizeof s->peer_name); sb_putc(&b, ',');
    j_ip(&b, "peer_ip", s->peer_ip, ",");
    j_ip(&b, "local_ip", s->local_ip, ",");
    j_str(&b, "comp_tx", name_of(comp_json, COUNT(comp_json), (long)s->ppp_comp_tx), ",");
    j_str(&b, "comp_rx", name_of(comp_json, COUNT(comp_json), (long)s->ppp_comp_rx), ",");
    j_num(&b, "comp_tx_in", s->comp_tx_in, ",");
    j_num(&b, "comp_tx_out", s->comp_tx_out, ",");
    j_num(&b, "comp_rx_in", s->comp_rx_in, ",");
    j_num(&b, "comp_rx_out", s->comp_rx_out, ",");
    j_key(&b, "mppe_weak"); sb_puts(&b, s->ppp_mppe_weak ? "true}," : "false},");
    j_key(&b, "multilink");
    if (s->ml_lines) {
        sb_puts(&b, s->ml_lines == 3 ? "{\"lines\":[1,2]," : s->ml_lines == 2 ? "{\"lines\":[2]," : "{\"lines\":[1],");
        j_num(&b, "down_bps", s->ml_down_bps, ",");
        j_num(&b, "up_bps", s->ml_up_bps, "},");
    } else sb_puts(&b, "null,");

    back_json(&b, s);

    j_key(&b, "counters"); sb_putc(&b, '{');
    j_num(&b, "rx_octets", s->rx_octets, ",");
    j_num(&b, "tx_octets", s->tx_octets, ",");
    j_num(&b, "rx_packets", s->rx_packets, ",");
    j_num(&b, "tx_packets", s->tx_packets, ",");
    j_num(&b, "rx_errors", s->rx_errors, ",");
    j_num(&b, "tx_errors", s->tx_errors, "},");

    j_key(&b, "report"); report_json(&b, &s->report, 1); sb_putc(&b, ',');
    j_key(&b, "rating"); if (s->report.valid) ratings_json(&b, s); else sb_puts(&b, "null"); sb_putc(&b, ',');
    j_num(&b, "calls_total", s->calls_total, ",");
    j_key(&b, "calls"); sb_putc(&b, '[');
    for (i = 0; i < n; i++) {
        const st_call_t *c = status_call(s, i);
        if (i) sb_putc(&b, ',');
        sb_putc(&b, '{');
        j_num(&b, "number", c->number, ",");
        j_key(&b, "log"); sb_puts(&b, c->neg.valid ? "true," : "false,");
        j_key(&b, "start");
        if (c->start_time) { sb_putc(&b, '"'); sb_time(&b, c->start_time, 'T', "Z\","); }
        else sb_puts(&b, "null,");
        j_num(&b, "start_unix", c->start_time, ",");
        j_num(&b, "duration_s", c->duration_s, ",");
        j_key(&b, "dialed"); json_text(&b, c->dialed, sizeof c->dialed); sb_putc(&b, ',');
        j_str(&b, "tel_result", name_of(tel_json, COUNT(tel_json), (long)c->tel_result), ",");
        j_str(&b, "modulation", name_of(mod_json, COUNT(mod_json), (long)c->modulation), ",");
        j_num(&b, "down_bps", c->down_bps, ",");
        j_num(&b, "up_bps", c->up_bps, ",");
        j_str(&b, "end", name_of(end_json, COUNT(end_json), (long)c->end), ",");
        /* (libv90modem 0.8.15) retrains begun; null: no modem ran */
        j_key(&b, "retrains");
        if (c->neg.valid) sb_u64(&b, c->neg.retrains); else sb_puts(&b, "null");
        if (c->ml_line) { sb_puts(&b, ",\"multilink_line\":"); sb_u64(&b, (unsigned)c->ml_line); }
        /* a call the box placed, and the caller's number it sent */
        if (c->outgoing) { sb_puts(&b, ",\"outgoing\":true,\"from\":"); json_text(&b, c->from, sizeof c->from); }
        if (c->source > 0 && c->source < ST_SRC_COUNT) {
            static const char *const src[ST_SRC_COUNT] = { "", "line", "serial", "server", "callback", "multilink" };
            sb_puts(&b, ",\"source\":\""); sb_puts(&b, src[c->source]);
            sb_puts(&b, "\",\"source_line\":"); sb_i32(&b, c->source_line);
        }
        if (c->link_call) { sb_puts(&b, ",\"callback\":{\"port\":"); sb_u64(&b, (unsigned)c->link_port); sb_puts(&b, ",\"call\":"); sb_u64(&b, c->link_call); sb_putc(&b, '}'); }
        if (c->back_state) {
            char t[200];
            sbuf_t w;
            sb_init(&w, t, sizeof t);
            if (back_end(&w, c, ST_WORDS_LOG) && sb_end(&w) > 0) { sb_puts(&b, ",\"callback_end\":"); json_text(&b, t, sizeof t); }
        }
        sb_putc(&b, '}');
    }
    sb_puts(&b, "]}\n");
    return sb_end(&b);
}

/* ---- HTML ----------------------------------------------------------------- */

static void h_open(sbuf_t *b, const char *label)
{
    sb_puts(b, "<tr><th>"); sb_puts(b, label); sb_puts(b, "</th><td>");
}

static void h_close(sbuf_t *b) { sb_puts(b, "</td></tr>\n"); }

static void h_str(sbuf_t *b, const char *label, const char *v)
{
    h_open(b, label); sb_puts(b, v); h_close(b);
}

static void h_num(sbuf_t *b, const char *label, uint64_t v, const char *unit)
{
    h_open(b, label); sb_u64(b, v); sb_puts(b, unit); h_close(b);
}

/* One direction of PPP compression: the algorithm and, once something has
 * gone through it, what it made of it (plain octets, the octets on the
 * link, and the ratio cut to one decimal). */
static void h_comp(sbuf_t *b, const char *label, int alg, uint64_t plain, uint64_t packed, const char *verb,
                   const status_t *s)
{
    h_open(b, label);
    if (alg == ST_COMP_MPPE || alg == ST_COMP_MPPC_MPPE) {
        /* MPPE encrypts, it does not compress: alone it has no ratio to show.
         * Keyed from MS-CHAP v1 it is weak (the same key both ways): say so */
        sb_puts(b, alg == ST_COMP_MPPE ? "MPPE" : "MPPC and MPPE");
        if (s->ppp_mppe_bits) { sb_putc(b, ' '); sb_u64(b, (uint64_t)s->ppp_mppe_bits); sb_puts(b, "-bit"); }
        sb_puts(b, s->ppp_mppe_weak ? " (weak: MS-CHAPv1 keys)" : " (encrypted)");
    } else if (alg != ST_COMP_DEFLATE && alg != ST_COMP_MPPC) {
        sb_puts(b, "no");
    } else {
        sb_puts(b, alg == ST_COMP_DEFLATE ? "Deflate" : "MPPC");
    }
    if ((alg == ST_COMP_DEFLATE || alg == ST_COMP_MPPC || alg == ST_COMP_MPPC_MPPE) && plain && packed) {
        uint64_t r = plain / packed >= 1000u ? 9999u : plain * 10u / packed;
        sb_puts(b, ": "); sb_u64(b, plain); sb_puts(b, " octets "); sb_puts(b, verb);
        sb_puts(b, " as "); sb_u64(b, packed);
        sb_puts(b, " ("); sb_fix1(b, (int32_t)r); sb_puts(b, " to 1)");
    }
    h_close(b);
}

static void h_ip(sbuf_t *b, const char *label, uint32_t a)
{
    h_open(b, label);
    if (a) sb_ip(b, a); else sb_putc(b, '-');
    h_close(b);
}


static int render(const status_t *s, const status_t *const *ports, int sel, char *buf, size_t cap);

/* how a call ended: the far end of a call we placed is no caller */
static const char *end_text(const st_call_t *c, int json)
{
    if (c->outgoing && c->end == ST_END_CALLER_HANGUP) return json ? "far_end_hangup" : "far end hung up";
    return json ? name_of(end_json, COUNT(end_json), (long)c->end) : name_of(end_html, COUNT(end_html), (long)c->end);
}

/* a port as the page of calls names it: 1, 2, or the dial-out modem's line */
static void put_port(sbuf_t *b, int port)
{
    if (port == STATUS_PORT_FXO) sb_puts(b, "FXO"); else sb_u64(b, (uint64_t)port);
}

static int (*fax_kept)(uint32_t id);
void status_faxes(int (*f)(uint32_t id)) { fax_kept = f; }
static int (*ppp_kept)(int port, uint32_t number);
void status_ppp_logs(int (*f)(int port, uint32_t number)) { ppp_kept = f; }
static void (*time_item)(sbuf_t *b);
void status_time(void (*f)(sbuf_t *b)) { time_item = f; }

static int has_log(const st_call_t *c)
{
    return c->neg.valid || (c->fax && fax_kept && fax_kept(c->fax));
}

static void log_link(sbuf_t *b, const st_call_t *c, int port)
{
    if (!c->neg.valid) {
        sb_puts(b, "<a href=\"/fax/log?id="); sb_u64(b, c->fax); sb_puts(b, "\" data-pop>");
        return;
    }
    sb_puts(b, "<a href=\"/calls/log?port="); sb_u64(b, (uint64_t)port);
    sb_puts(b, "&amp;call="); sb_u64(b, c->number); sb_puts(b, "\" data-pop>");
}

/* z of any octets, those that cannot be printed as \xNN */
static void put_octets(sbuf_t *b, const char *z, int html)
{
    if (html) { sb_html(b, z, (size_t)-1, 0); return; }
    for (; *z; z++) {
        if (*z >= 0x20 && *z <= 0x7e) sb_putc(b, *z);
        else { sb_puts(b, "\\x"); sb_hex2(b, (unsigned char)*z); }
    }
}

/* why there is no callback, or no more tries; %l: the line, %u: the user */
static const char *const back_why[ST_WHY_COUNT] = {
    [ST_WHY_NONE] = "", [ST_WHY_NOT_ASKED] = "the client did not ask", [ST_WHY_DECLINED] = "the client declined",
    [ST_WHY_CALLING_OFF] = "Calling is off", [ST_WHY_NO_RING] = "line %l cannot ring", [ST_WHY_FAULT] = "line fault",
    [ST_WHY_SATURN] = "line %l is a Saturn line", [ST_WHY_USER] = "already one for %u", [ST_WHY_LINE] = "already one on line %l",
    [ST_WHY_MANY] = "5 in ten minutes reached", [ST_WHY_NUMBER] = "", [ST_WHY_CLIENT] = "the client did not agree to it",
    [ST_WHY_BUSY] = "line in use", [ST_WHY_NO_ANSWER] = "no answer", [ST_WHY_STAYED] = "the client did not hang up",
    [ST_WHY_TURNED_OFF] = "callback was turned off", [ST_WHY_CANCELLED] = "cancelled here", [ST_WHY_ENDED_HERE] = "call ended here",
    [ST_WHY_OTHER_USER] = "another user logged in", [ST_WHY_LOGIN] = "login refused",
    [ST_WHY_NO_MODEM] = "no connection with a modem", [ST_WHY_NO_PPP] = "PPP did not come up"
};

static void put_why(sbuf_t *b, const st_back_t *v, int html)
{
    const char *z = name_of(back_why, ST_WHY_COUNT, v->why);
    if (v->why == ST_WHY_NUMBER) {
        if (!v->number[0]) z = v->line ? "not the number of line %l" : "not the number of a line";
        else if (v->line && !v->line_number[0]) z = "line %l has no number";
        else {
            if (v->is_id) sb_puts(b, "ID ");
            put_octets(b, v->number, html);
            if (!v->line) { sb_puts(b, " is not the number of a line"); return; }
            sb_puts(b, " is not the number of line "); sb_i32(b, v->line);
            sb_puts(b, " ("); put_octets(b, v->line_number, html); sb_putc(b, ')');
            return;
        }
    }
    for (; *z; z++) {
        if (*z != '%') { sb_putc(b, *z); continue; }
        if (*++z == 'l') sb_i32(b, v->line); else put_octets(b, v->user, html);
    }
}

void status_back_words(sbuf_t *b, const st_back_t *v, int how)
{
    static const char *const text[ST_BACK_COUNT] = {
        "", "Callback agreed, ", "Waiting to call back ", "Calling back ", "Called back ", "Connected, called back ", "Called back ",
        "No callback: ", "Callback refused: ", "Callback given up: ", "Callback failed: "
    };
    const char *z = name_of(text, ST_BACK_COUNT, v->state);
    const char *number = v->number[0] ? v->number : v->line_number;
    const int html = how != ST_WORDS_LOG, st = v->state;
    if (!st) return;
    if (how >= ST_WORDS_ENDED) sb_putc(b, (char)(*z++ | 0x20));
    sb_puts(b, z);
    if (st >= ST_BACK_UNUSED) {
        put_why(b, v, html);
        if (st == ST_BACK_GIVEN_UP && v->why == ST_WHY_NO_ANSWER) { sb_puts(b, " after "); sb_i32(b, v->tries); sb_puts(b, " tries"); }
        if (st == ST_BACK_GIVEN_UP && v->why == ST_WHY_BUSY) { sb_puts(b, ", "); sb_i32(b, v->tries); sb_puts(b, " tries"); }
        return;
    }
    if (!html) sb_putc(b, '"');
    put_octets(b, v->user, html);
    if (!html) sb_putc(b, '"');
    if (number[0]) { sb_puts(b, v->is_id && v->number[0] ? " at ID " : " at "); put_octets(b, number, html); }
    sb_puts(b, " on line "); sb_i32(b, v->line);
    if (st == ST_BACK_LOGIN) sb_puts(b, ", logging in");
    if ((st == ST_BACK_WAITING && v->tries > 0) || (st == ST_BACK_CALLING && v->tries > 1)) {
        sb_puts(b, ", try "); sb_i32(b, v->tries + (st == ST_BACK_WAITING)); sb_puts(b, " of "); sb_i32(b, ST_BACK_TRIES);
    }
    if (st == ST_BACK_WAITING) { sb_puts(b, v->tries > 0 ? " in " : ", in "); sb_u64(b, v->in_s); sb_puts(b, " s"); }
    if (st == ST_BACK_WAITING && v->why && how != ST_WORDS_BRIEF) { sb_puts(b, " ("); put_why(b, v, html); sb_putc(b, ')'); }
}

/* what a callback had to do with the end of call c; 0 = nothing */
static int back_end(sbuf_t *b, const st_call_t *c, int how)
{
    st_back_t v;
    if (!c->back_state || c->back_state == ST_BACK_UNUSED || c->tel_result != ST_TEL_ANSWERED) return 0;
    if (c->back_state == ST_BACK_AGREED || c->back_state == ST_BACK_GIVEN_UP) { sb_puts(b, "callback agreed"); return 1; }
    memset(&v, 0, sizeof v);
    v.state = c->back_state; v.why = c->back_why; v.line = c->back_line;
    memcpy(v.user, c->back_user, sizeof c->back_user); v.user[sizeof c->back_user - 1] = 0;
    status_back_words(b, &v, how);
    return 1;
}

void status_outcome(sbuf_t *b, const st_call_t *c)
{
    if (!c) sb_puts(b, "&mdash;");
    else if (c->end == ST_END_LINE_FAULT && c->tel_result == ST_TEL_ABANDONED) sb_puts(b, end_text(c, 0));
    else if ((c->tel_result != ST_TEL_ANSWERED && !c->outgoing) || c->tel_result >= ST_TEL_NO_ANSWER) {
        sb_puts(b, name_of(tel_html, COUNT(tel_html), (long)c->tel_result));
        if (c->tel_result == ST_TEL_NO_ANSWER && c->back_try > 0) { sb_puts(b, ", try "); sb_i32(b, c->back_try); sb_puts(b, " of 3"); }
    } else if (back_end(b, c, ST_WORDS_ENDED)) return;
    else if (c->end == ST_END_TRAIN_FAILED) sb_puts(b, "<span class=fail>Negotiation failed</span>");
    else sb_puts(b, end_text(c, 0));
}

static void length_text(sbuf_t *b, uint32_t sec)
{
    if (sec >= 3600u) put_hms(b, sec, 0);
    else { sb_pad(b, sec / 60u, 2); sb_putc(b, ':'); sb_pad(b, sec % 60u, 2); }
}

/* "down / up" in bit/s; a fax is received only, so it has no downstream rate */
static void rates_text(sbuf_t *b, const st_call_t *c)
{
    if (c->modulation == ST_MOD_FAX) sb_puts(b, "&mdash;"); else sb_u64(b, c->down_bps);
    sb_puts(b, " / "); sb_u64(b, c->up_bps);
}

/* the mode with the rates below it */
static void put_mode(sbuf_t *b, const st_call_t *c)
{
    sb_puts(b, status_mod_name(c->modulation, c->down_bps));
    if (c->down_bps || c->up_bps) { sb_puts(b, "<br><small>"); rates_text(b, c); sb_puts(b, "</small>"); }
}

/* a number or name of at most STATUS_DIALED_MAX + 1 octets */
static void put_word(sbuf_t *b, const char *z, int html)
{
    unsigned i;
    if (html) { sb_html(b, z, STATUS_DIALED_MAX + 1, 0); return; }
    for (i = 0; i <= STATUS_DIALED_MAX && z[i]; i++) sb_putc(b, z[i] >= 0x20 && z[i] <= 0x7e ? z[i] : '?');
}

static const char *const src_text[] = { "", "line ", "serial port, line ", "server", "server, callback", "server, multilink" };
typedef char src_text_whole[COUNT(src_text) == ST_SRC_COUNT ? 1 : -1];

void status_call_words(sbuf_t *b, const char *number, int source, int line, int html)
{
    if (number[0]) { put_word(b, number, html); if (source) sb_putc(b, ' '); }
    if (!source) return;
    sb_puts(b, "from "); sb_puts(b, name_of(src_text, COUNT(src_text), (long)source));
    if (source == ST_SRC_LINE || source == ST_SRC_SERIAL) sb_i32(b, line);
    else if (source == ST_SRC_SERVER && line > 0) { sb_puts(b, ", as line "); sb_i32(b, line); }
}

void status_call_who(sbuf_t *b, const st_call_t *c, int port, int html)
{
    int source = c->source, line = c->source_line;
    if (!source && port != STATUS_PORT_FXO && !c->outgoing) { source = ST_SRC_LINE; line = port; }
    if (!source && !c->dialed[0]) sb_putc(b, '-');
    status_call_words(b, c->dialed, source, line, html);
    if ((source == ST_SRC_CALLBACK || source == ST_SRC_BAP) && c->back_user[0]) { sb_puts(b, " to "); put_word(b, c->back_user, html); }
    if (html && c->ml_line) { sb_puts(b, "<br><small>Multilink with line "); sb_u64(b, (unsigned)c->ml_line); sb_puts(b, "</small>"); }
}

static void put_call(sbuf_t *b, const st_call_t *c, int port)
{
    sb_puts(b, "<tr><td>");
    if (c->start_time) sb_local(b, c->start_time, ' ', 0); else sb_putc(b, '-');
    sb_puts(b, "</td><td>"); put_port(b, port);
    sb_puts(b, "</td><td>"); status_call_who(b, c, port, 1);
    sb_puts(b, "</td><td title=\"");
    if (c->from[0]) { sb_puts(b, "Number sent: "); sb_html(b, c->from, sizeof c->from, 0); sb_puts(b, ", "); }
    sb_puts(b, name_of(tel_html, COUNT(tel_html), (long)c->tel_result));
    sb_puts(b, ", "); rates_text(b, c);
    sb_puts(b, " bit/s\">"); put_mode(b, c);
    sb_puts(b, "</td><td>"); length_text(b, c->duration_s);
    sb_puts(b, "</td><td>"); status_outcome(b, c);
    sb_puts(b, "</td><td></td><td>");
    if (has_log(c)) { log_link(b, c, port); sb_puts(b, "Log</a>"); }
    else sb_putc(b, '-');
    if (port != STATUS_PORT_FXO && ppp_kept && ppp_kept(port, c->number)) {
        sb_puts(b, " &middot; <a href=\"/ppp/log?port="); sb_u64(b, (uint64_t)port);
        sb_puts(b, "&amp;call="); sb_u64(b, c->number); sb_puts(b, "\">PPP</a>");
    }
    sb_puts(b, "</td></tr>\n");
}

/* p= and q= of the BBS page's address. q keeps letters (in lower case)
 * and digits only, 32 of them, so it can go into the page as it is. */
static void bbs_query(const char *query, size_t n, char q[33], int *page)
{
    size_t i = 0, k = 0;
    q[0] = 0; *page = 1;
    while (query && i < n) {
        size_t v = i, e;
        while (v < n && query[v] != '=' && query[v] != '&') v++;
        e = v;
        while (e < n && query[e] != '&') e++;
        if (v - i == 1 && query[i] == 'p' && v < e) {
            long p = 0; size_t j;
            for (j = v + 1; j < e && query[j] >= '0' && query[j] <= '9' && p < 100000; j++) p = p * 10 + (query[j] - '0');
            *page = j == e && p >= 1 && p < 100000 ? (int)p : 1;
        } else if (v - i == 1 && query[i] == 'q' && v < e) {
            size_t j;
            for (k = 0, j = v + 1; j < e && k < 32; j++) {
                char ch = query[j];
                if (ch == '%') { j += 2; continue; }            /* an escaped octet is no letter or digit we keep */
                if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
                if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) q[k++] = ch;
            }
            q[k] = 0;
        }
        i = e + 1;
    }
}
static void bbs_link(sbuf_t *b, int page, const char *q, const char *text)
{
    sb_puts(b, "<a href=\"/bbs?p="); sb_i32(b, (int32_t)page);
    if (q[0]) { sb_puts(b, "&amp;q="); sb_puts(b, q); }
    sb_puts(b, "\">"); if (text) sb_puts(b, text); else sb_i32(b, (int32_t)page); sb_puts(b, "</a>");
}
/* the way through the pages: First, Previous, the pages around this one
 * (and the first and the last, with an ellipsis for a gap), Next, Last.
 * pages 0: how many is not known (a page past the end). */
#define BBS_NAV_ROOM 1400               /* the most this writes, with the longest search */
static void bbs_pages(sbuf_t *b, int page, int pages, const char *q)
{
    int p, lo = page - 2, hi = page + 2;
    if (pages <= 1 && page <= 1 && !q[0]) return;
    sb_puts(b, "<p class=\"sw pg\">");
    if (page > 1) { bbs_link(b, 1, q, "&laquo; First"); sb_puts(b, " "); bbs_link(b, page - 1 < pages || !pages ? page - 1 : pages, q, "&lsaquo; Previous"); sb_puts(b, " "); }
    if (pages >= 1 && page <= pages) {
        if (lo < 1) lo = 1;
        if (hi > pages) hi = pages;
        if (lo > 1) { bbs_link(b, 1, q, NULL); sb_puts(b, lo > 2 ? " <span>&hellip;</span> " : " "); }
        for (p = lo; p <= hi; p++) {
            if (p == page) { sb_puts(b, "<b>"); sb_i32(b, (int32_t)p); sb_puts(b, "</b>"); }
            else bbs_link(b, p, q, NULL);
            sb_puts(b, " ");
        }
        if (hi < pages) { sb_puts(b, hi < pages - 1 ? "<span>&hellip;</span> " : ""); bbs_link(b, pages, q, NULL); sb_puts(b, " "); }
        if (page < pages) { bbs_link(b, page + 1, q, "Next &rsaquo;"); sb_puts(b, " "); bbs_link(b, pages, q, "Last &raquo;"); sb_puts(b, " "); }
    }
    if (q[0]) sb_puts(b, "<a href=\"/bbs\">All boards</a>");
    sb_puts(b, "</p>\n");
}

int status_render_bbs(status_bbs_rows rows, void *ctx, const char *query, size_t qlen, char *buf, size_t cap)
{
    sbuf_t b; int shown = 0, left = 0, page, pages = 0; char q[33];
    static const char tail_room[] = "</table></div>\n"
                                    "<p>The boards are those of the <a href=\"https://www.telnetbbsguide.com\">Telnet BBS Guide</a>; the box fetches its list from <a href=\"https://netstalgia.online\">Netstalgia</a> once a day.</p></section>\n" PAGE_END;

    bbs_query(query, qlen, q, &page);
    sb_init(&b, buf, cap);
    page_top(&b, "bbs", "", PAGE_TAB_BBS, NULL);
    sb_puts(&b, "<div class=head><h1>BBS Directory</h1></div><section><h2>Bulletin boards</h2>\n"
                "<p>Every board has a telephone number of its own: <a href=/services#board>227</a> (BBS on the keys of a telephone) and seven digits, "
                "the board's name on the same keys. Dial it from a terminal program on any phone port of the box, whatever the port's service, "
                "and the box joins the call to that board: <a href=/services#board>227 835 3422</a> is Telehack.</p>\n"
                "<p><a href=/services#bbs>1 800 227 3425</a> (1 800 BBS DIAL) is the operator: the box asks <code>BBS:</code>. "
                "Type a board's name or number as the table gives it, or <code>?</code> and part of a name to search.</p>\n"
                "<p>Both numbers work with or without a 1 in front. The modem connects without PPP, the box reaches the board over telnet, "
                "and when the board logs you off the line is dropped.</p>\n"
                "<p>Set the terminal program to 8 data bits, no parity, 1 stop bit and ANSI. "
                "The port's own number is still the dial-up connection.</p>\n");
    if (rows && !b.ovf && b.cap - b.len > sizeof tail_room + 600) {
        size_t at; int skip = (page - 1) * STATUS_BBS_PAGE;
        sb_puts(&b, "<form method=\"get\" action=\"/bbs\"><p><input type=\"text\" name=\"q\" size=\"24\" maxlength=\"32\" value=\"");
        sb_puts(&b, q);
        sb_puts(&b, "\"> <input type=\"submit\" value=\"Search\"> <small>part of a name or of a number</small></p></form>\n<p>");
        at = b.len;
        sb_puts(&b, "Boards 0000000 to 0000000 of 0000000</p>\n"
                    "<div class=\"x\"><table>\n<tr><th>Board</th><th>Name at the prompt</th><th>Number</th></tr>\n");
        if (!b.ovf) {
            size_t rows_at = b.len, n = b.cap - b.len > sizeof tail_room + BBS_NAV_ROOM
                ? rows(ctx, q, skip, STATUS_BBS_PAGE, b.p + b.len, b.cap - b.len - sizeof tail_room - BBS_NAV_ROOM, &shown, &left) : 0;
            /* the count line in front, now that it is known */
            sbuf_t c; char line[80]; size_t ln;
            sb_init(&c, line, sizeof line);
            if (shown) { sb_puts(&c, "Boards "); sb_i32(&c, (int32_t)(skip + 1)); sb_puts(&c, " to "); sb_i32(&c, (int32_t)(skip + shown));
                         sb_puts(&c, " of "); sb_i32(&c, (int32_t)(skip + shown + left));
                         pages = (skip + shown + left + STATUS_BBS_PAGE - 1) / STATUS_BBS_PAGE; }
            else if (left < 0) sb_puts(&c, "The boards are shown while no call is in progress: try again in a moment.");
            else sb_puts(&c, q[0] ? "No board answers that search." : "No boards here.");
            sb_puts(&c, "</p>\n");
            ln = c.len;
            {   /* put the real line where the placeholder is and close the gap */
                static const char rest[] = "<div class=\"x\"><table>\n<tr><th>Board</th><th>Name at the prompt</th><th>Number</th></tr>\n";
                size_t rl = sizeof rest - 1;
                memmove(b.p + at + ln + rl, b.p + rows_at, n);
                memcpy(b.p + at, line, ln); memcpy(b.p + at + ln, rest, rl);
                b.len = at + ln + rl + n;
            }
        }
        if (!shown) sb_puts(&b, "<tr><td colspan=\"3\">none</td></tr>\n");
        sb_puts(&b, "</table></div>\n");
        bbs_pages(&b, page, pages, q);
        sb_puts(&b, "<p>The boards are those of the <a href=\"https://www.telnetbbsguide.com\">Telnet BBS Guide</a>; the box fetches its list from <a href=\"https://netstalgia.online\">Netstalgia</a> once a day.</p>");
    } else sb_puts(&b, "<p>The list of boards is not there.</p>");
    sb_puts(&b, "</section>\n" PAGE_END);
    return b.ovf ? -1 : (int)b.len;
}

#define CALLS_HEAD "<noscript><meta http-equiv=\"refresh\" content=\"15\"></noscript>\n"

int status_render_calls(const status_t *const ports[STATUS_PORTS], char *buf, size_t cap)
{
    sbuf_t b;
    unsigned at[STATUS_PORTS] = { 0 }, have[STATUS_PORTS], rows;
    int p;

    for (p = 0; p < STATUS_PORTS; p++) have[p] = ports[p] ? kept(ports[p]) : 0;
    sb_init(&b, buf, cap);
    page_top(&b, "calls", CALLS_HEAD, PAGE_TAB_CALLS, NULL);
    sb_puts(&b, "<div class=head><h1>Call Log</h1><a href=/diagnostics>Diagnostics settings</a></div>"
                "<section id=\"calls\"><h2>Call History<small>Newest first</small></h2>\n<div class=x><table class=history>\n"
                "<tr><th>Start (");
    sb_puts(&b, zone_word());
    sb_puts(&b, ")</th><th>Line</th><th>Call</th><th>Mode</th><th>Length</th><th>Ended</th>"
                "<th>Start-up picture</th><th>Details</th></tr>\n");
    /* each port's calls are newest first already: take the newest head
     * (the lower port when two began in the same second) */
    for (rows = 0; rows < STATUS_HISTORY; rows++) {
        int q = -1;
        for (p = 0; p < STATUS_PORTS; p++)
            if (at[p] < have[p] && (q < 0 || status_call(ports[p], at[p])->start_time >
                                             status_call(ports[q], at[q])->start_time)) q = p;
        if (q < 0) break;
        put_call(&b, status_call(ports[q], at[q]), q + 1);
        at[q]++;
    }
    if (rows == 0) sb_puts(&b, "<tr><td colspan=8>none yet</td></tr>\n");
    sb_puts(&b, "</table></div></section><div class=bottom>The latest four start-up pictures per port are kept in memory. Select a picture to enlarge it."
                "<a href=/syslog>System log</a></div>" PAGE_END);
    return sb_end(&b);
}

/* ---- the negotiation log of one call --------------------------------------- */

static const char *known(const char *name) { return name ? name : "unknown"; }

/* the names of what was offered, fastest first */
static void offered_list(sbuf_t *b, uint32_t offered, int json)
{
    static const st_mod_t order[] = { ST_MOD_V92, ST_MOD_V90, ST_MOD_X2, ST_MOD_K56FLEX, ST_MOD_V34, ST_MOD_VFC,
                                      ST_MOD_V32TERBO, ST_MOD_V32BIS, ST_MOD_HST, ST_MOD_V32, ST_MOD_V22BIS, ST_MOD_V22, ST_MOD_BELL212A, ST_MOD_V23, ST_MOD_V21, ST_MOD_BELL103 };
    int i, n = 0;
    for (i = 0; i < COUNT(order); i++) {
        if (!(offered & (1u << order[i]))) continue;
        if (n++) sb_puts(b, json ? "," : ", ");
        if (json) sb_putc(b, '"');
        sb_puts(b, json ? mod_json[order[i]] : mod_html[order[i]]);
        if (json) sb_putc(b, '"');
    }
    if (!n && !json) sb_puts(b, "nothing");
}

/* V.8's modes (Table 4/V.8) and PCM modem availability */
typedef struct { uint32_t bit; const char *text, *key; } v8_name_t;
static const v8_name_t v8_modes[] = {
    { ST_V8_V34, "V.34", "v34" }, { ST_V8_V34HD, "V.34 half-duplex", "v34hd" }, { ST_V8_V32, "V.32bis", "v32" },
    { ST_V8_V22, "V.22bis", "v22" }, { ST_V8_V17, "V.17", "v17" }, { ST_V8_V29, "V.29", "v29" },
    { ST_V8_V27TER, "V.27ter", "v27ter" }, { ST_V8_V26TER, "V.26ter", "v26ter" }, { ST_V8_V26BIS, "V.26bis", "v26bis" },
    { ST_V8_V23, "V.23", "v23" }, { ST_V8_V23HD, "V.23 half-duplex", "v23hd" }, { ST_V8_V21, "V.21", "v21" }
};
static const v8_name_t v8_pcm[] = {
    { ST_V8_PCM_ANALOG, "PCM (Analog)", "analog" }, { ST_V8_PCM_DIGITAL, "PCM (Digital)", "digital" },
    { ST_V8_PCM_V91, "V.91", "v91" }
};
/* why the modem is on a modulation: in the summary, in a line, in JSON */
static const char *const basis_text[] = { "", "our fallback, nothing heard from the caller",
                                          "the caller's signal heard", "chosen by V.8",
                                          "V.92 Quick Connect" };
static const char *const basis_text_out[] = { "", "our fallback, nothing heard from the far end",
                                              "the far end's signal heard", "chosen by V.8",
                                              "V.92 Quick Connect" };
static const char *const basis_tag[]  = { "", "fallback", "heard", "V.8", "QC" };
static const char *const basis_json[] = { "none", "trying", "heard", "v8", "qc" };

/* the names of the bits set; returns how many */
static int v8_list(sbuf_t *b, const v8_name_t *t, int n, uint32_t bits, int json)
{
    int i, k = 0;
    for (i = 0; i < n; i++) {
        if (!(bits & t[i].bit)) continue;
        if (k++) sb_puts(b, json ? "," : ", ");
        if (json) { sb_putc(b, '"'); sb_puts(b, t[i].key); sb_putc(b, '"'); }
        else sb_puts(b, t[i].text);
    }
    return k;
}

static void v8_menu(sbuf_t *b, uint32_t modes, uint32_t pcm, int json)
{
    if (json) {
        sb_puts(b, "{\"modes\":["); v8_list(b, v8_modes, COUNT(v8_modes), modes, 1);
        sb_puts(b, "],\"pcm\":["); v8_list(b, v8_pcm, COUNT(v8_pcm), pcm, 1);
        sb_puts(b, "]}");
        return;
    }
    if (!v8_list(b, v8_modes, COUNT(v8_modes), modes, 0)) sb_puts(b, "none");
    if (pcm) { sb_puts(b, "; "); v8_list(b, v8_pcm, COUNT(v8_pcm), pcm, 0); }
}

/* seconds with one fraction digit */
static void put_seconds(sbuf_t *b, uint32_t ms)
{
    sb_u64(b, ms / 1000u); sb_putc(b, '.'); sb_putc(b, (char)('0' + (int)(ms / 100u % 10u)));
}

/* v in hex, digits wide, after "0x" */
static void put_hex(sbuf_t *b, uint64_t v, int digits)
{
    static const char hx[] = "0123456789abcdef";
    int i;
    sb_puts(b, "0x");
    for (i = digits - 1; i >= 0; i--) sb_putc(b, hx[(v >> (4 * i)) & 15u]);
}

/* the V.FC start-up block of a call's log: what our receiver made of the
 * caller's training 1 and sequence 2 (st_vfc_start_t) */
static void vfc_text(sbuf_t *b, const st_vfc_start_t *v)
{
    sb_puts(b, "\nV.FC start-up (as our receiver saw it): error "); sb_puts(b, v->error ? v->error : "none");
    sb_puts(b, "\n  Caller: switch at symbol ");
    if (v->rx_sw >= 0) sb_i32(b, v->rx_sw); else sb_puts(b, "none heard");
    sb_puts(b, ", R ");
    if (v->r_far) put_hex(b, (uint32_t)v->r_far & 0xffffu, 4); else sb_puts(b, "none");
    sb_puts(b, ", C0 ");
    if (v->c0) { put_hex(b, v->c0, 7); sb_puts(b, v->c0_webtv ? " (the WebTV's)" : " (not the WebTV's)"); }
    else sb_puts(b, "none");
    sb_puts(b, ", WebTV mark ");
    if (v->webtv) { sb_puts(b, "yes ("); put_hex(b, v->cx, 7); sb_putc(b, ')'); } else sb_puts(b, "no");
    /* (0.8.12) its S over our echo and its E */
    sb_puts(b, "\n  Caller: S ");
    if (v->s_ms >= 0) { sb_puts(b, "heard at "); sb_i32(b, v->s_ms); sb_puts(b, " ms"); } else sb_puts(b, "not heard");
    if (v->s_dbm10 != ST_VFC_NO_DB) { sb_puts(b, ", "); sb_fix1(b, v->s_dbm10); sb_puts(b, " dBm0"); }
    sb_puts(b, " (our echo residue ");
    if (v->res_dbm10 != ST_VFC_NO_DB) sb_fix1(b, v->res_dbm10); else sb_puts(b, "none");
    sb_puts(b, "); E ");
    if (v->e_after_sw >= 0) { sb_i32(b, v->e_after_sw); sb_puts(b, " symbols after its switch"); } else sb_puts(b, "none");
    /* (0.8.13) the caller's message records, as the library needs them
     * from a member's WebTV: one line to copy; and a late S, locks dropped */
    sb_puts(b, "\n  Caller records");
    if (v->have_rec) {
        int i;
        sb_puts(b, " ("); sb_i32(b, v->n_rec); sb_puts(b, "):");
        for (i = 0; i < v->n_rec; i++) { sb_putc(b, ' '); put_hex(b, v->rec[i], v->rec[i] > 0xffffffu ? 8 : 6); }
        if (!v->n_rec) sb_puts(b, " none");
        sb_puts(b, "; S late "); sb_puts(b, v->s_late ? "yes" : "no");
        sb_puts(b, ", S drops "); sb_i32(b, v->s_drops);
        if (v->drop_bad) { sb_puts(b, " (bad "); sb_i32(b, v->drop_bad); sb_putc(b, ')'); }
    } else sb_puts(b, ": none; S late none, S drops none");
    /* (0.8.16) the caller's clock; no line from a library without it */
    if (v->have_clock) {
        sb_puts(b, "\n  Caller clock: ");
        if (!v->r_ours) sb_puts(b, "not measured (our sequence 2 not begun)");
        else {
            if (v->clock_ppm > 0) sb_putc(b, '+');
            sb_i32(b, v->clock_ppm);
            sb_puts(b, " ppm");
            if (v->rockwell) sb_puts(b, " (Rockwell family: our sequence 2 and data at its clock)");
            else if (v->clock_ppm >= ST_VFC_RW_PPM_MIN && v->clock_ppm <= ST_VFC_RW_PPM_MAX)
                sb_puts(b, " (a Rockwell's, but ours sent at our clock: the WebTV adaptations off)");
            else if (v->clock_ppm > -ST_VFC_RW_PPM_MIN && v->clock_ppm < ST_VFC_RW_PPM_MIN) sb_puts(b, " (Courier family)");
            else sb_puts(b, " (neither family's: ours sent at our clock)");
        }
    }
    sb_puts(b, "\n  Us: switch at its symbol ");
    if (v->t1_sw) sb_i32(b, v->t1_sw); else sb_puts(b, "not reached");
    sb_puts(b, ", R ");
    if (v->r_ours) put_hex(b, (uint32_t)v->r_ours & 0xffffu, 4); else sb_puts(b, "none");
    sb_puts(b, ", line estimate ");
    if (v->line_db10 >= 0) { sb_fix1(b, v->line_db10); sb_puts(b, " dB"); } else sb_puts(b, "none");
    if (v->have_repeat && v->n_rec == 6) {
        sb_puts(b, "\n  Ones after record 6: "); sb_i32(b, v->post_ones);
        sb_puts(b, ", R repeated "); sb_puts(b, v->r_repeated ? "yes" : "no");
    }
    sb_puts(b, "\n  Known symbols missed: "); sb_i32(b, v->known_bad);
    sb_puts(b, "; last bits: ");
    if (v->win_bits) {
        put_hex(b, v->win, 16); sb_puts(b, " ("); sb_i32(b, v->win_bits); sb_puts(b, " decoded, newest first)");
    } else sb_puts(b, "none decoded");
    sb_putc(b, '\n');
}

/* the same as JSON: an object, or null for a call that was not V.FC's */
static void j_int_or_null(sbuf_t *b, const char *k, int v, int none, const char *tail)
{
    j_key(b, k);
    if (v == none) sb_puts(b, "null"); else sb_i32(b, v);
    sb_puts(b, tail);
}
static void vfc_json(sbuf_t *b, const st_vfc_start_t *v)
{
    j_key(b, "vfc_start");
    if (!v->valid) { sb_puts(b, "null,"); return; }
    sb_putc(b, '{');
    j_str(b, "error", v->error ? v->error : "none", ",");
    j_int_or_null(b, "rx_sw", v->rx_sw, -1, ",");
    j_int_or_null(b, "r_far", v->r_far, 0, ",");
    j_int_or_null(b, "r_ours", v->r_ours, 0, ",");
    j_int_or_null(b, "line_db10", v->line_db10, -1, ",");
    j_key(b, "known_bad"); sb_i32(b, v->known_bad); sb_putc(b, ',');
    j_int_or_null(b, "t1_sw", v->t1_sw, 0, ",");
    j_key(b, "webtv"); sb_puts(b, v->webtv ? "true," : "false,");
    j_key(b, "c0_webtv"); sb_puts(b, v->c0_webtv ? "true," : "false,");
    j_num(b, "c0", v->c0, ",");
    j_num(b, "cx", v->cx, ",");
    j_key(b, "win"); sb_putc(b, '"'); put_hex(b, v->win, 16); sb_puts(b, "\",");
    j_num(b, "win_bits", (uint64_t)v->win_bits, ",");
    j_int_or_null(b, "s_ms", v->s_ms, -1, ",");
    j_int_or_null(b, "s_dbm10", v->s_dbm10, ST_VFC_NO_DB, ",");
    j_int_or_null(b, "res_dbm10", v->res_dbm10, ST_VFC_NO_DB, ",");
    j_int_or_null(b, "e_after_sw", v->e_after_sw, -1, ",");
    /* (0.8.13) null each when the library did not fill them */
    j_key(b, "s_late"); sb_puts(b, !v->have_rec ? "null," : v->s_late ? "true," : "false,");
    j_int_or_null(b, "s_drops", v->have_rec ? v->s_drops : -1, -1, ",");
    j_int_or_null(b, "drop_bad", v->have_rec ? v->drop_bad : 0, 0, ",");
    j_int_or_null(b, "n_rec", v->have_rec ? v->n_rec : -1, -1, ",");
    j_key(b, "rec");
    if (v->have_rec) {
        int i;
        sb_putc(b, '[');
        for (i = 0; i < v->n_rec; i++) {
            if (i) sb_putc(b, ',');
            sb_putc(b, '"'); put_hex(b, v->rec[i], v->rec[i] > 0xffffffu ? 8 : 6); sb_putc(b, '"');
        }
        sb_puts(b, "],");
    } else sb_puts(b, "null,");
    j_int_or_null(b, "post_ones", v->have_repeat ? v->post_ones : -1, -1, ",");
    j_key(b, "r_repeated"); sb_puts(b, !v->have_repeat ? "null," : v->r_repeated ? "true," : "false,");
    /* (0.8.16) null each from a library without them; clock_ppm null too
     * before our sequence 2 began */
    j_key(b, "clock_ppm");
    if (v->have_clock && v->r_ours) sb_i32(b, v->clock_ppm); else sb_puts(b, "null");
    sb_putc(b, ',');
    j_key(b, "rockwell"); sb_puts(b, !v->have_clock ? "null}," : v->rockwell ? "true}," : "false},");
}

/* the timeline's line for V.92's upstream given up (decision v92_no_rate) */
static void no_rate_text(sbuf_t *b, const st_neg_t *g)
{
    sb_puts(b, "  "); put_seconds(b, g->no_rate.at_ms);
    sb_puts(b, "  decision v92_no_rate, "); sb_puts(b, known(g->no_rate.action));
    sb_puts(b, ": no V.92 upload rate the caller allows fits our design; V.90 from here");
    if (g->no_rate.n > 1) { sb_puts(b, " ("); sb_u64(b, g->no_rate.n); sb_puts(b, " times)"); }
    /* (0.8.14) the (first) record's own: its ms, modulation, rates and SNR */
    sb_puts(b, "; record: "); sb_u64(b, g->no_rate.ms); sb_puts(b, " ms, ");
    sb_puts(b, g->no_rate.modulation ? g->no_rate.modulation : "none");
    sb_puts(b, ", down "); sb_i32(b, g->no_rate.tx_bps);
    sb_puts(b, ", up "); sb_i32(b, g->no_rate.rx_bps);
    sb_puts(b, " bit/s, SNR ");
    if (g->no_rate.snr_db10 != ST_NO_FIGURE) { sb_fix1(b, g->no_rate.snr_db10); sb_puts(b, " dB"); } else sb_puts(b, "none");
    sb_putc(b, '\n');
}

/* (0.8.14) answering a caller without V.8: the start-up step begun last */
static void step_log_text(sbuf_t *b, const st_neg_t *g)
{
    sb_puts(b, "\nLast step without V.8: ");
    if (!g->step.name) { sb_puts(b, "none"); return; }
    sb_puts(b, g->step.name); sb_puts(b, ", ");
    sb_i32(b, g->step.ms); sb_puts(b, g->step.ms >= 65535 ? " ms or more" : " ms");
    sb_puts(b, " after our answer tone");
    if (g->step.ans_ms >= 0) { sb_puts(b, " (which began "); sb_i32(b, g->step.ans_ms); sb_puts(b, " ms into the call)"); }
}

/* a figure of hundredths and tenths, as the system log writes them */
static void put_frac(sbuf_t *b, uint32_t ms, int hundredths)
{
    unsigned f = hundredths ? (unsigned)(ms % 1000u / 10u) : (unsigned)(ms % 1000u / 100u);
    sb_u64(b, ms / 1000u); sb_putc(b, '.');
    if (hundredths) sb_putc(b, (char)('0' + f / 10u));
    sb_putc(b, (char)('0' + f % 10u));
}

/* a V.32 family stop's modulation before or after it, "" where it says
 * nothing (st_stop_t.mod_before) */
static void stop_mod(sbuf_t *b, unsigned m)
{
    if (m == ST_MOD_NONE || m >= COUNT(mod_html)) return;
    sb_puts(b, mod_html[m]); sb_putc(b, ' ');
}

/* (libv90modem 0.8.15) the timeline's line for a stop of the data, worded
 * as the system log's: "data stopped 0.12 s, 8.4 s after PPP came up: a
 * retrain begun by the caller, 28800/28800 -> 28800/28800 bit/s" */
static void stop_text(sbuf_t *b, const st_stop_t *k)
{
    sb_puts(b, "  "); put_seconds(b, k->at_ms);
    sb_puts(b, "  data stopped");
    if (!k->open) { sb_putc(b, ' '); put_frac(b, k->dur_ms, 1); sb_puts(b, " s"); }
    if (k->since_ip_ms >= 0) {
        sb_puts(b, ", "); put_frac(b, (uint32_t)k->since_ip_ms, 0); sb_puts(b, " s after PPP came up");
    }
    sb_puts(b, k->retrain ? ": a retrain" : ": a rate renegotiation");
    sb_puts(b, k->whose ? k->whose : "");
    sb_puts(b, ", ");
    stop_mod(b, k->mod_before);
    sb_u64(b, k->tx_before); sb_putc(b, '/'); sb_u64(b, k->rx_before);
    if (k->open) {
        sb_puts(b, " bit/s; data never moved again: the call ended ");
        put_frac(b, k->dur_ms, 1); sb_puts(b, " s later");
    } else {
        sb_puts(b, " -> "); stop_mod(b, k->mod_after);
        sb_u64(b, k->tx_after); sb_putc(b, '/'); sb_u64(b, k->rx_after); sb_puts(b, " bit/s");
    }
    sb_putc(b, '\n');
}

static void stops_json(sbuf_t *b, const st_neg_t *g)
{
    unsigned i;
    j_num(b, "retrains", g->retrains, ",");
    j_num(b, "stops_total", g->n_stops, ",");
    j_key(b, "stops"); sb_putc(b, '[');
    for (i = 0; i < g->kept_stops && i < STATUS_STOPS; i++) {
        const st_stop_t *k = &g->stops[i];
        if (i) sb_putc(b, ',');
        sb_putc(b, '{');
        j_num(b, "at_ms", k->at_ms, ",");
        j_num(b, "dur_ms", k->dur_ms, ",");
        j_int_or_null(b, "since_ip_ms", k->since_ip_ms, -1, ",");
        j_str(b, "kind", k->retrain ? "retrain" : "renegotiation", ",");
        j_key(b, "cause");
        if (k->cause) { sb_putc(b, '"'); sb_puts(b, k->cause); sb_puts(b, "\","); } else sb_puts(b, "null,");
        j_key(b, "mod_before");
        if (k->mod_before && k->mod_before < COUNT(mod_json)) { sb_putc(b, '"'); sb_puts(b, mod_json[k->mod_before]); sb_puts(b, "\","); }
        else sb_puts(b, "null,");
        j_num(b, "tx_before", k->tx_before, ",");
        j_num(b, "rx_before", k->rx_before, ",");
        j_key(b, "open"); sb_puts(b, k->open ? "true," : "false,");
        j_key(b, "mod_after");
        if (!k->open && k->mod_after && k->mod_after < COUNT(mod_json)) { sb_putc(b, '"'); sb_puts(b, mod_json[k->mod_after]); sb_puts(b, "\","); }
        else sb_puts(b, "null,");
        j_int_or_null(b, "tx_after", k->open ? -1 : k->tx_after, -1, ",");
        j_int_or_null(b, "rx_after", k->open ? -1 : k->rx_after, -1, "}");
    }
    sb_puts(b, "],");
}

static void call_log_text(sbuf_t *b, const st_call_t *c, int port)
{
    const st_neg_t *g = &c->neg;
    unsigned i, n = g->n_events > STATUS_NEG_EVENTS ? STATUS_NEG_EVENTS : g->n_events;
    unsigned ks = g->kept_stops > STATUS_STOPS ? STATUS_STOPS : g->kept_stops;
    int said;
    if (port == STATUS_PORT_FXO) sb_puts(b, "Dial-out modem (FXO)");
    else { sb_puts(b, "Port "); sb_u64(b, (uint64_t)port); }
    sb_puts(b, ", call "); sb_u64(b, c->number);
    if (c->start_time) { sb_puts(b, ", "); sb_local(b, c->start_time, ' ', 1); }
    sb_puts(b, "\nCall: "); status_call_who(b, c, port, 0);
    if (c->from[0]) {
        sb_puts(b, "\nCaller's number sent: ");
        for (i = 0; i < sizeof c->from && c->from[i]; i++) sb_putc(b, c->from[i] >= 0x20 && c->from[i] <= 0x7e ? c->from[i] : '?');
    }
    if (c->link_call) {
        sb_puts(b, c->outgoing ? "\nCallback of: port " : "\nCalled back: port "); sb_u64(b, (unsigned)c->link_port);
        sb_puts(b, ", call "); sb_u64(b, c->link_call);
    }
    if (c->ml_line) { sb_puts(b, "\nMultilink with line "); sb_u64(b, (unsigned)c->ml_line); }
    sb_puts(b, "\nResult: "); sb_puts(b, name_of(tel_html, COUNT(tel_html), (long)c->tel_result));
    sb_puts(b, "\nEnded: "); if (!back_end(b, c, ST_WORDS_LOG)) sb_puts(b, end_text(c, 0));
    sb_puts(b, " after "); put_hms(b, c->duration_s, 0);
    sb_puts(b, "\nLogin: "); sb_puts(b, status_login_text(c->login));
    sb_puts(b, "\n\nOffered: "); offered_list(b, g->offered, 0);
    if (c->outgoing) {          /* we called: the CM was ours, the JM the far end's */
        sb_puts(b, "\nV.8 used: "); sb_puts(b, g->used_v8 ? "yes" : "no");
        if (g->far_menu) {      /* (the library tells the menus once the JM has come) */
            sb_puts(b, "\nOur V.8 menu (CM): "); v8_menu(b, g->cm_modes, g->cm_pcm, 0);
            sb_puts(b, "\nThe far end's joint menu (JM): "); v8_menu(b, g->jm_modes, g->jm_pcm, 0);
        } else sb_puts(b, "\nThe far end's joint menu (JM): none came back");
    } else {
        sb_puts(b, "\nCaller used V.8: "); sb_puts(b, g->used_v8 ? "yes" : "no");
        sb_puts(b, "\nCaller's V.8 menu (CM): ");
        if (g->far_menu) {
            v8_menu(b, g->cm_modes, g->cm_pcm, 0);
            sb_puts(b, "\nOur joint menu (JM): "); v8_menu(b, g->jm_modes, g->jm_pcm, 0);
        } else sb_puts(b, g->quick_connect ? "none (V.92 Quick Connect)" : "not received");
    }
    sb_puts(b, "\nFurthest stage: "); sb_puts(b, known(g->stage));
    sb_puts(b, "\nModulation chosen: "); sb_puts(b, known(g->modulation));
    sb_puts(b, "\nLast on: ");
    if (g->basis > ST_BASIS_NONE && g->basis < COUNT(basis_text)) {
        sb_puts(b, known(g->trying)); sb_puts(b, " (");
        sb_puts(b, (c->outgoing ? basis_text_out : basis_text)[g->basis]); sb_putc(b, ')');
    } else sb_puts(b, "nothing");
    if (!c->outgoing) step_log_text(b, g);
    sb_puts(b, "\nData mode reached: "); sb_puts(b, g->data_reached ? "yes" : "no");
    if (g->link.protocol || g->link.rate_changes || g->link.retransmits) {
        sb_puts(b, "\nError control: "); sb_puts(b, name_of(v42_html, COUNT(v42_html), g->link.protocol));
        sb_puts(b, "\nModem compression: "); modem_comp(b, &g->link);
        sb_puts(b, "\nRetransmits: "); sb_u64(b, g->link.retransmits);
        sb_puts(b, "\nRate changes: "); sb_u64(b, g->link.rate_changes);
    }
    sb_puts(b, "\nModem error: "); sb_puts(b, known(g->error));
    /* (libv90modem 0.8.15) retrains begun, either end's */
    sb_puts(b, "\nRetrains: "); sb_u64(b, g->retrains);
    report_connect_text(b, &c->report);
    report_end_text(b, &c->report);
    sb_puts(b, c->outgoing ? "\n\nTimeline (seconds after the modem started, once dialed, up to data mode"
                           : "\n\nTimeline (seconds after the answer, up to data mode");
    sb_puts(b, ks ? ", then the data's stops)\n" : ")\n");
    for (i = 0, said = !g->no_rate.n; i < n; i++) {
        const st_neg_event_t *e = &g->events[i];
        if (!said && g->no_rate.at_ms < e->at_ms) { no_rate_text(b, g); said = 1; }
        if (g->dropped && i == n - 1u) { sb_puts(b, "  ... "); sb_u64(b, g->dropped); sb_puts(b, " changes not kept\n"); }
        sb_puts(b, "  "); put_seconds(b, e->at_ms);
        sb_puts(b, "  stage "); sb_puts(b, known(e->stage));
        sb_puts(b, ", modulation "); sb_puts(b, known(e->modulation));
        sb_puts(b, ", V.8 "); sb_puts(b, e->used_v8 ? "yes" : "no");
        if (e->basis > ST_BASIS_NONE && e->basis < COUNT(basis_tag)) {
            sb_puts(b, ", on "); sb_puts(b, known(e->trying));
            sb_puts(b, " ("); sb_puts(b, basis_tag[e->basis]); sb_putc(b, ')');
        }
        sb_putc(b, '\n');
    }
    /* the stops come after data mode; a decision of data mode's in its place */
    if (ks && g->n_stops > ks) {
        sb_puts(b, "  ... "); sb_u64(b, g->n_stops - ks); sb_puts(b, g->n_stops - ks > 1u ? " earlier stops" : " earlier stop");
        sb_puts(b, " of the data not kept\n");
    }
    for (i = 0; i < ks; i++) {
        if (!said && g->no_rate.at_ms < g->stops[i].at_ms) { no_rate_text(b, g); said = 1; }
        stop_text(b, &g->stops[i]);
    }
    if (!said) no_rate_text(b, g);
    if (!n) sb_puts(b, "  nothing: the call ended before the modem ran\n");
    if (g->vfc.valid) vfc_text(b, &g->vfc);
}

/* one set of levels as hexadecimal digits, two a band */
static void levels_json(sbuf_t *b, const char *k, const uint8_t *lvl)
{
    int i;
    sb_putc(b, ','); j_key(b, k); sb_putc(b, '"');
    for (i = 0; i < ST_BANDS; i++) sb_hex2(b, lvl[i]);
    sb_putc(b, '"');
}

static void call_log_json(sbuf_t *b, const st_call_t *c, int port, int private_)
{
    const st_neg_t *g = &c->neg;
    unsigned i, n = g->n_events > STATUS_NEG_EVENTS ? STATUS_NEG_EVENTS : g->n_events;
    sb_putc(b, '{');
    j_num(b, "port", (uint64_t)port, ",");
    j_num(b, "number", c->number, ",");
    j_key(b, "outgoing"); sb_puts(b, c->outgoing ? "true," : "false,");
    j_num(b, "start_unix", c->start_time, ",");
    link_json(b, &g->link);
    j_key(b, "report"); report_json(b, &c->report, !private_); sb_putc(b, ',');
    if (c->report.have_bands && !private_) {
        j_key(b, "spectrum"); sb_puts(b, "{\"bands\":64");
        levels_json(b, "rx", c->report.rx_last); levels_json(b, "rx_min", c->report.rx_lo);
        levels_json(b, "rx_max", c->report.rx_hi); levels_json(b, "rx_avg", c->report.rx_avg); levels_json(b, "tx", c->report.tx_last);
        sb_puts(b, "},");
    }
    j_num(b, "duration_s", c->duration_s, ",");
    if (!private_) { j_key(b, "dialed"); json_text(b, c->dialed, sizeof c->dialed); sb_putc(b, ','); }
    j_str(b, "tel_result", name_of(tel_json, COUNT(tel_json), (long)c->tel_result), ",");
    j_str(b, "end", end_text(c, 1), ",");
    j_str(b, "login", name_of(login_json, COUNT(login_json), (long)c->login), ",");
    j_key(b, "offered"); sb_putc(b, '['); offered_list(b, g->offered, 1); sb_puts(b, "],");
    j_key(b, "used_v8"); sb_puts(b, g->used_v8 ? "true," : "false,");
    j_key(b, "quick_connect"); sb_puts(b, g->quick_connect ? "true," : "false,");
    j_key(b, "v8_menu");
    if (g->far_menu) {
        sb_puts(b, "{\"cm\":"); v8_menu(b, g->cm_modes, g->cm_pcm, 1);
        sb_puts(b, ",\"jm\":"); v8_menu(b, g->jm_modes, g->jm_pcm, 1);
        sb_puts(b, "},");
    } else sb_puts(b, "null,");
    j_str(b, "stage", known(g->stage), ",");
    j_str(b, "modulation", known(g->modulation), ",");
    j_str(b, "trying", known(g->trying), ",");
    j_str(b, "basis", name_of(basis_json, COUNT(basis_json), (long)g->basis), ",");
    j_key(b, "data_reached"); sb_puts(b, g->data_reached ? "true," : "false,");
    j_str(b, "error", known(g->error), ",");
    /* (0.8.14) the step begun last answering a caller without V.8; null none */
    j_key(b, "step");
    if (g->step.name) {
        sb_putc(b, '{');
        j_str(b, "name", g->step.name, ",");
        j_int_or_null(b, "step_ms", g->step.ms, -1, ",");
        j_int_or_null(b, "ans_ms", g->step.ans_ms, -1, "},");
    } else sb_puts(b, "null,");
    vfc_json(b, &g->vfc);
    stops_json(b, g);           /* (libv90modem 0.8.15) */
    j_num(b, "events_dropped", g->dropped, ",");
    j_key(b, "events"); sb_putc(b, '[');
    for (i = 0; i < n; i++) {
        const st_neg_event_t *e = &g->events[i];
        if (i) sb_putc(b, ',');
        sb_putc(b, '{');
        j_num(b, "at_ms", e->at_ms, ",");
        j_str(b, "stage", known(e->stage), ",");
        j_str(b, "modulation", known(e->modulation), ",");
        j_key(b, "used_v8"); sb_puts(b, e->used_v8 ? "true," : "false,");
        j_str(b, "trying", known(e->trying), ",");
        j_str(b, "basis", name_of(basis_json, COUNT(basis_json), (long)e->basis), "}");
    }
    /* the decisions the log keeps: V.92's upstream given up */
    sb_puts(b, "],\"decisions\":[");
    if (g->no_rate.n) {
        sb_putc(b, '{');
        j_num(b, "at_ms", g->no_rate.at_ms, ",");
        j_str(b, "rule", "v92_no_rate", ",");
        j_str(b, "action", known(g->no_rate.action), ",");
        j_num(b, "count", g->no_rate.n, ",");
        /* (0.8.14) the first record's own figures */
        j_num(b, "ms", g->no_rate.ms, ",");
        j_key(b, "modulation");
        if (g->no_rate.modulation) { sb_putc(b, '"'); sb_puts(b, g->no_rate.modulation); sb_puts(b, "\","); }
        else sb_puts(b, "null,");
        j_key(b, "tx_bps"); sb_i32(b, g->no_rate.tx_bps); sb_putc(b, ',');
        j_key(b, "rx_bps"); sb_i32(b, g->no_rate.rx_bps); sb_putc(b, ',');
        j_int_or_null(b, "snr_db10", g->no_rate.snr_db10, ST_NO_FIGURE, "}");
    }
    sb_puts(b, private_ ? "]}" : "]}\n");
}

int status_call_json_private(const st_call_t *c, int port, char *buf, size_t cap)
{
    sbuf_t b;
    sb_init(&b, buf, cap);
    call_log_json(&b, c, port, 1);
    return sb_end(&b);
}

const char *status_login_text(int login)
{
    return name_of(login_text, COUNT(login_text), (long)login);
}

int status_render_call_log(const status_t *const ports[STATUS_PORTS], int port, uint32_t number, int json,
                           char *buf, size_t cap)
{
    const st_call_t *c = NULL;
    sbuf_t b;
    unsigned i;
    if (port >= 1 && port <= STATUS_PORTS && ports[port - 1])
        for (i = 0; (c = status_call(ports[port - 1], i)) != NULL && c->number != number; i++) { }
    if (!c || !c->neg.valid) return STATUS_NO_CALL;
    sb_init(&b, buf, cap);
    if (json) call_log_json(&b, c, port, 0); else call_log_text(&b, c, port);
    return sb_end(&b);
}

int status_render_html(const status_t *s, char *buf, size_t cap)
{
    return render(s, NULL, 0, buf, cap);
}

int status_render_ports(const status_t *const ports[2], int sel, char *buf, size_t cap)
{
    sel = sel == 1;
    return render(ports[sel], ports, sel, buf, cap);
}

/* (libv90modem 0.8.14) the start-up step a caller without V.8 is on, and
 * since when: "V.21, 13.0 s after our answer tone" */
static void step_text(sbuf_t *b, const status_t *s)
{
    sb_puts(b, name_of(mod_html, COUNT(mod_html), (long)s->step));
    sb_puts(b, ", "); put_seconds(b, s->step_ms < 0 ? 0u : (uint32_t)s->step_ms);
    sb_puts(b, " s after our answer tone");
}

static const char *service_name(const status_t *s)
{
    static const char *const svc[] = { "Internet", "Archive (Protoweb)", "Dreamcast", "Saturn", "WebTV" };
    return (unsigned)s->service < COUNT(svc) ? svc[s->service] : svc[0];
}

static void line_state(sbuf_t *b, const status_t *s, int how)
{
    static const char *const states[] = { "On hook", "Calling", "Training", "Connected", "Hanging up", "Ringing", "Joined to the other line",
                                         "Dial tone", "Dialling", "Busy tone", "Wrong number", "No number dialled" };
    const st_dial_t *d = &s->dial;
    const int calls = d->role == ST_DIAL_CALLS;
    const st_line_t line = calls ? d->called->line : s->line;
    const st_back_t *v = back_now(s);
    if (v) {
        if (line == ST_LINE_IDLE || line == ST_LINE_CONNECTED) sb_puts(b, "<i class=led></i>");
        status_back_words(b, v, how);
        return;
    }
    if (calls || d->role == ST_DIAL_CALLED) {
        const int up = line == ST_LINE_CONNECTED || line == ST_LINE_JOINED;
        if (up) sb_puts(b, "<i class=led></i>");
        if (!calls && line == ST_LINE_RUNG) {
            sb_puts(b, "Ringing, call "); status_call_words(b, "", d->source, d->source_line, 1);
            if (d->from[0]) { sb_puts(b, " ("); put_word(b, d->from, 1); sb_putc(b, ')'); }
            return;
        }
        sb_puts(b, up ? "Connected, " : calls ? "Calling " : name_of(states, COUNT(states), (long)line));
        if (!up && !calls) sb_puts(b, ", ");
        status_call_words(b, d->number, d->source, d->source_line, 1);
        return;
    }
    if (line == ST_LINE_IDLE || line == ST_LINE_CONNECTED) sb_puts(b, "<i class=led></i>");
    sb_puts(b, name_of(states, COUNT(states), (long)line));
    if (line == ST_LINE_IDLE && s->ml_wait) sb_puts(b, ", kept for multilink");
}

/* the part of a line in a connection that has or had both lines */
static void multilink_text(sbuf_t *b, const status_t *s, int second)
{
    if (!s->ml_lines) return;
    if (s->line == ST_LINE_CONNECTED && s->modulation) {
        sb_puts(b, ", "); sb_puts(b, status_mod_name(s->modulation, s->down_bps));
        sb_putc(b, ' '); sb_u64(b, s->down_bps); sb_puts(b, " / "); sb_u64(b, s->up_bps);
    }
    sb_puts(b, second ? "<small><a href=/ppp/status2>Multilink: " : "<small><a href=/ppp/status>Multilink: ");
    sb_puts(b, s->ml_lines == 3 ? "lines 1 and 2, " : "1 of 2 lines, ");
    sb_u64(b, s->ml_down_bps); sb_puts(b, " / "); sb_u64(b, s->ml_up_bps);
    sb_puts(b, s->ml_lines == 3 ? " together</a></small>" : "</a></small>");
}

void status_line_words(sbuf_t *b, const status_t *s) { line_state(b, s, ST_WORDS_BRIEF); }

static void line_row(sbuf_t *b, const status_t *s, int second)
{
    const status_t *at = s;
    int port = second + 1;
    sb_puts(b, second ? "<tr><td><a href=/port2#statusDetails>Line 2</a>" : "<tr><td><a href=/#statusDetails>Line 1</a>");
    sb_puts(b, "</td><td>");
    /* the call that a computer on this line's serial port makes is on the
     * line it calls, and is ended there */
    if (!s->can_hang_up && s->dial.role == ST_DIAL_CALLS && s->dial.called->can_hang_up) { at = s->dial.called; port = !second + 1; }
    if (at->can_hang_up || status_back_waits(s)) {
        /* floats right of the state, so it comes first; posts (httpd.c,
         * POST /hangup) once /ui.js has asked, or at once without it; the
         * call's number, so that a later call on the line is not the one ended.
         * A callback that waits is cancelled the same way, before it is a call */
        const char n = second ? '2' : '1', *what = at->can_hang_up ? "Hang up" : "Cancel the callback on";
        sb_puts(b, "<form class=hup method=post action=/hangup><input type=hidden name=port value="); sb_putc(b, (char)('0' + port));
        sb_puts(b, "><input type=hidden name=call value="); sb_u64(b, (uint64_t)at->calls_total + 1u);
        sb_puts(b, at->can_hang_up ? "><input type=submit value=\"Hang up\" title=\"" : "><input type=submit value=Cancel title=\"");
        sb_puts(b, what); sb_puts(b, " Line "); sb_putc(b, n);
        sb_puts(b, "\" aria-label=\""); sb_puts(b, what); sb_puts(b, " Line "); sb_putc(b, n); sb_puts(b, "\"></form>");
    }
    line_state(b, s, ST_WORDS_BRIEF);
    multilink_text(b, s, second);
    sb_puts(b, "</td><td>"); sb_puts(b, service_name(s));
    sb_puts(b, "</td><td>"); sb_u64(b, s->calls_total);
    sb_puts(b, "</td><td>"); status_outcome(b, status_call(s, 0));
    sb_puts(b, "</td></tr>");
}

/* the last calls of the box, both lines together, newest first */
#define RECENT_CALLS 5
static void recent(sbuf_t *b, const status_t *const *ports, const status_t *s)
{
    const status_t *p[2];
    unsigned at[2] = { 0, 0 }, have[2], rows;
    p[0] = ports ? ports[0] : s; p[1] = ports ? ports[1] : NULL;
    have[0] = kept(p[0]); have[1] = p[1] ? kept(p[1]) : 0;
    sb_puts(b, "<section><h2>Recent Calls<a href=\"/calls\">Full log</a></h2>\n<div class=x><table class=rates>\n"
               "<tr><th>Time (");
    sb_puts(b, zone_word());
    sb_puts(b, ")</th><th>Line</th><th>Call</th><th>Mode, Rx / Tx (bit/s)</th><th>Length</th><th>Ended</th></tr>\n");
    for (rows = 0; rows < RECENT_CALLS && (at[0] < have[0] || at[1] < have[1]); rows++) {
        const st_call_t *c;
        int k, log;
        if (at[0] >= have[0]) k = 1;
        else if (at[1] >= have[1]) k = 0;
        else k = status_call(p[1], at[1])->start_time > status_call(p[0], at[0])->start_time;
        c = status_call(p[k], at[k]++);
        sb_puts(b, "<tr><td>");
        log = has_log(c);
        if (log) log_link(b, c, k + 1);
        if (c->start_time) {
            uint32_t sod = c->start_time % 86400u;
            sb_pad(b, sod / 3600u, 2); sb_putc(b, ':'); sb_pad(b, sod / 60u % 60u, 2);
            sb_putc(b, ':'); sb_pad(b, sod % 60u, 2);
        } else sb_putc(b, '-');
        if (log) sb_puts(b, "</a>");
        sb_puts(b, "</td><td>"); sb_u64(b, (uint64_t)(k + 1));
        sb_puts(b, "</td><td>"); status_call_who(b, c, k + 1, 1);
        sb_puts(b, "</td><td>"); put_mode(b, c);
        sb_puts(b, "</td><td>"); length_text(b, c->duration_s);
        sb_puts(b, "</td><td>"); status_outcome(b, c);
        sb_puts(b, "</td></tr>\n");
    }
    if (rows == 0) sb_puts(b, "<tr><td colspan=\"6\">none yet</td></tr>\n");
    sb_puts(b, "</table></div></section>\n");
}

/* The top of every page's left column (page.h, page_side): the box's lamps
 * and its lines at a glance, from the lines status_side was given. */
static const status_t *side_p[2];
static void lamp(sbuf_t *b, const char *cls, const char *name)
{
    sb_puts(b, "<span><i"); if (cls) { sb_puts(b, " class=\""); sb_puts(b, cls); sb_putc(b, '"'); }
    sb_puts(b, "></i>"); sb_puts(b, name); sb_puts(b, "</span>");
}
static void glance(sbuf_t *b, const status_t *s, const char *name)
{
    static const char *const state[] = { "On hook", "Calling", "Training", "Connected", "Hanging up", "Ringing", "Joined",
                                        "Dial tone", "Dialling", "Busy tone", "Wrong number", "No number" };
    st_line_t line = s->line;
    if (s->dial.role == ST_DIAL_CALLS) {
        const st_line_t far = s->dial.called->line;
        line = far == ST_LINE_CONNECTED || far == ST_LINE_JOINED ? far : ST_LINE_RINGING;
    }
    sb_puts(b, "<div class=\"sl\"><span>"); sb_puts(b, name); sb_puts(b, "</span><span>");
    if (s->modulation && s->line == ST_LINE_CONNECTED) {
        sb_puts(b, "<strong>"); sb_fix1(b, (int32_t)((s->modulation == ST_MOD_FAX ? s->up_bps : s->down_bps) / 100u)); sb_puts(b, "k</strong> ");
        sb_puts(b, name_of(mod_html, COUNT(mod_html), (long)s->modulation));
    } else if (status_back_waits(s)) sb_puts(b, "Waiting");
    else sb_puts(b, state[(unsigned)line < COUNT(state) ? (unsigned)line : 0u]);
    sb_puts(b, "</span></div>");
}
static void side(sbuf_t *b)
{
    const status_t *s = side_p[0];
    int i, n = side_p[1] ? 2 : 1;
    sb_puts(b, "<div class=lampbox role=\"img\" aria-label=\"The box's lamps\"><div class=label>");
    sb_puts(b, page_model ? page_model : "v90d");
    sb_puts(b, " FRONT PANEL</div><div class=lights>");
    lamp(b, "on", "PWR"); lamp(b, "on", "LAN");
    for (i = 0; i < n; i++)
        lamp(b, side_p[i]->line == ST_LINE_IDLE ? NULL : "on", i ? "PH 2" : n == 2 ? "PH 1" : "PHONE");
    sb_puts(b, "</div></div><div class=label>At a glance</div><div class=meter>");
    for (i = 0; i < n; i++) glance(b, side_p[i], n == 1 ? "Line" : i ? "Line 2" : "Line 1");
    sb_puts(b, "<div class=\"sl\"><span>Calls</span><span>");
    sb_u64(b, (uint64_t)s->calls_total + (n == 2 ? side_p[1]->calls_total : 0u));
    sb_puts(b, "</span></div><div class=\"sl\"><span>Up time</span><span>");
    if (s->uptime_s >= 86400u) { sb_u64(b, s->uptime_s / 86400u); sb_puts(b, "d "); }
    put_hms(b, s->uptime_s % 86400u, 1);
    sb_puts(b, "</span></div></div>");
}

void status_side(const status_t *port1, const status_t *port2)
{
    side_p[0] = port1; side_p[1] = port1 ? port2 : NULL;
    page_side = port1 ? side : NULL;
}
void status_model(const char *model) { page_model = model; }
int page_auto_reports, page_full_recording;
static const char *diag_ports, *diag_upload;
void status_diag(const char *ports, const char *upload) { diag_ports = ports; diag_upload = upload; }
/* The place of a rating's dot, r-KEY. /ui.js fills it with the button and its
 * popup from the label and the texts, and shows it once the value is rated. */
static void dot(sbuf_t *b, const status_t *s, int which)
{
    if (s->line != ST_LINE_CONNECTED) return;
    sb_puts(b, "<span class=dw hidden id=r-"); sb_puts(b, rating_key(which));
    sb_puts(b, " data-l=\""); sb_puts(b, rating_label(which));
    sb_puts(b, "\" data-t=\""); rating_text(b, which, s->modulation, s->up_bps); sb_puts(b, "\"></span>");
}

/* a row whose value /ui.js writes anew every second: the value in v-KEY, its
 * least and greatest in m-KEY; the row is hidden while there is no value */
static void cell_row(sbuf_t *b, const status_t *s, int cell)
{
    char t[REPORT_CELL_MAX];
    int i;
    report_cell(s, cell, t, sizeof t);
    sb_puts(b, t[0] ? "<tr><th>" : "<tr hidden><th>"); sb_puts(b, report_label[cell]);
    sb_puts(b, "</th><td><span id=v-"); sb_puts(b, report_key[cell]); sb_putc(b, '>');
    sb_html(b, t, sizeof t, 0);
    sb_puts(b, "</span>");
    for (i = RT_LINE + 1; i < RT_COUNT; i++) if (rating_key(i) == report_key[cell]) dot(b, s, i);
    if (cell == RC_LEVEL || cell == RC_SNR) {
        report_cell_range(s, cell, t, sizeof t);
        sb_puts(b, "<span class=mm id=m-"); sb_puts(b, report_key[cell]); sb_putc(b, '>');
        sb_puts(b, t); sb_puts(b, "</span>");
    }
    h_close(b);
}

/* one probing's figure for each tone, 0.1 dB; null for a tone without one */
static void tones_json(sbuf_t *b, const char *k, const st_snap_t *p, const int16_t *snr)
{
    int i;
    sb_putc(b, ','); j_key(b, k); sb_putc(b, '[');
    for (i = 0; i < ST_TONES; i++) {
        int v = snr ? snr[i] : report_tone(p, i);
        if (i) sb_putc(b, ',');
        if (v == ST_NO_FIGURE) sb_puts(b, "null"); else sb_i32(b, v);
    }
    sb_putc(b, ']');
}

int status_render_live(const status_t *s, int tx, char *buf, size_t cap)
{
    const st_report_t *r = &s->report;
    char t[REPORT_CELL_MAX];
    sbuf_t b;
    int i;
    sb_init(&b, buf, cap);
    /* the call's number and the line's state: the page is read again when
     * either is no longer the one it shows */
    sb_puts(&b, "{\"call\":"); sb_u64(&b, (uint64_t)s->calls_total + 1u);
    sb_puts(&b, ",\"line\":"); sb_i32(&b, (int32_t)s->line);
    sb_puts(&b, ",\"v\":{");
    for (i = 0; i < RC_COUNT; i++) {
        report_cell(s, i, t, sizeof t);
        if (i) sb_putc(&b, ',');
        j_key(&b, report_key[i]); json_text(&b, t, sizeof t);
    }
    sb_puts(&b, "},\"m\":{");
    for (i = RC_LEVEL; i <= RC_SNR; i++) {
        report_cell_range(s, i, t, sizeof t);
        if (i > RC_LEVEL) sb_putc(&b, ',');
        j_key(&b, report_key[i]); json_text(&b, t, sizeof t);
    }
    /* the ratings; the SNR's limits, which follow the speed in V.22bis */
    sb_puts(&b, "},\"r\":"); ratings_json(&b, s);
    sb_puts(&b, ",\"l\":\""); rating_limits(&b, RT_SNR, s->modulation, s->up_bps); sb_putc(&b, '"');
    if (r->valid) {
        for (i = 0; i < ST_TONES && r->last.tone_x10[i] == ST_NO_FIGURE; i++) { }
        if (i < ST_TONES) {
            tones_json(&b, "resp", &r->last, NULL);
            if (tx) tones_json(&b, "snr", &r->last, r->tone_snr_x10);
        }
        if (s->live.have_rx) levels_json(&b, "rx", s->live.rx);
        if (tx && s->live.have_tx) levels_json(&b, "tx", s->live.tx);
    }
    sb_puts(&b, "}\n");
    return sb_end(&b);
}

int status_render_connect(const status_t *s, int port, char *buf, size_t cap)
{
    sbuf_t b;
    if (!s->report.valid || !s->report.complete) return STATUS_NO_CALL;
    sb_init(&b, buf, cap);
    sb_puts(&b, "Port "); sb_u64(&b, (uint64_t)port); sb_puts(&b, ", call "); sb_u64(&b, (uint64_t)s->calls_total + 1u);
    sb_puts(&b, ", in progress");
    report_connect_text(&b, &s->report);
    sb_putc(&b, '\n');
    return sb_end(&b);
}

/* a row of lights, as on the front panel, that say their state without colour too */
static void signals(sbuf_t *b, const char *const *name, const int *on, int n)
{
    int i;
    sb_puts(b, "<div class=lights>");
    for (i = 0; i < n; i++) {
        const char *s = on[i] ? " on" : " off";
        sb_puts(b, "<span role=img title=\""); sb_puts(b, name[i]); sb_puts(b, s);
        sb_puts(b, "\" aria-label=\""); sb_puts(b, name[i]); sb_puts(b, s);
        sb_puts(b, on[i] ? "\"><i class=on></i>" : "\"><i></i>"); sb_puts(b, name[i]); sb_puts(b, "</span>");
    }
    sb_puts(b, "</div>");
}

/* one line of the page: a list that is longer gives its first entry and how
 * many more there are, and all of it as the title */
static void allowed(sbuf_t *b, const cfg_net_t nets[CFG_NETS_MAX])
{
    char t[CFG_NETS_TEXT];
    sbuf_t l;
    int n = 0;
    while (n < CFG_NETS_MAX && nets[n].mask) n++;
    if (!n) { sb_puts(b, "Any on your network"); return; }
    sb_init(&l, t, sizeof t);
    cfg_put_nets(&l, nets);
    if (sb_end(&l) <= 30) { sb_puts(b, t); return; }
    sb_puts(b, "<span title=\""); sb_puts(b, t); sb_puts(b, "\">");
    cfg_put_net(b, &nets[0]); sb_puts(b, " and "); sb_i32(b, n - 1); sb_puts(b, " more</span>");
}

/* the same rows whether a computer is connected or not */
static void serial_section(sbuf_t *b, const status_t *s, int sel)
{
    static const char *const from[] = { "DTR", "RTS" }, *const to[] = { "DSR", "CTS", "DCD", "RI" };
    const st_serial_t *p = &s->serial;
    int on = p->state == ST_SER_CONNECTED;
    const int in[] = { on && p->dtr, on && p->rts }, out[] = { on, on, on && p->dcd, on && p->ri };
    if (p->state == ST_SER_OFF) return;
    sb_puts(b, sel ? "<section><h2>Line 2 &middot; Serial port<a href=/line2#serial>Settings</a></h2><table>\n" : "<section><h2>Line 1 &middot; Serial port<a href=/line#serial>Settings</a></h2><table>\n");
    h_open(b, "State");
    if (p->state != ST_SER_CLOSED) sb_puts(b, "<i class=led></i>");
    sb_puts(b, on ? "Connected on TCP port " : p->state == ST_SER_CLOSED ? "Cannot open TCP port " : "Waiting on TCP port ");
    sb_u64(b, (uint64_t)p->tcp_port); h_close(b);
    h_open(b, "Connected from");
    if (on) { sb_ip(b, p->host); sb_puts(b, ", for "); put_hms(b, p->since_s, 1); } else sb_puts(b, "Nobody");
    h_close(b);
    h_open(b, "Allowed IPs"); allowed(b, p->allow); h_close(b);
    h_open(b, "Modem"); sb_puts(b, on ? name_of(ser_modes, COUNT(ser_modes), (long)p->mode) : "&mdash;"); h_close(b);
    h_open(b, "Port settings");
    if (on) {
        static const char *const stop[] = { "1", "2", "1.5" };
        sb_u64(b, p->baud); sb_putc(b, ' '); sb_u64(b, (uint64_t)p->data_bits);
        sb_putc(b, "NOEMS"[p->parity >= 1 && p->parity <= 5 ? p->parity - 1 : 0]);
        sb_puts(b, stop[p->stop >= 1 && p->stop <= 3 ? p->stop - 1 : 0]);
    } else sb_puts(b, "&mdash;");
    h_close(b);
    h_open(b, "Signals from computer"); signals(b, from, in, 2); h_close(b);
    h_open(b, "Signals to computer"); signals(b, to, out, 4); h_close(b);
    h_num(b, "Octets from computer", on ? p->from_host : 0, "");
    h_num(b, "Octets to computer", on ? p->to_host : 0, "");
    sb_puts(b, "</table></section>\n");
}

/* the page about line *s; ports: both lines of a two-port box, or NULL.
 * Laid out as a router's status page: each line in a box of its own with
 * its state in the title bar, the last calls of the box, the box itself
 * and a word of help; then everything else about line *s (the ports'
 * switch picks which). */
static int render(const status_t *s, const status_t *const *ports, int sel, char *buf, size_t cap)
{
    sbuf_t b;
    int i;

    sb_init(&b, buf, cap);
    page_top(&b, "status", "<noscript><meta http-equiv=\"refresh\" content=\"5\"></noscript>\n", 0, NULL);
    sb_puts(&b, "<div class=head><h1>Line Status</h1><span class=muted>Every 5 seconds &nbsp; | &nbsp; <a href=\"\">Refresh</a></span></div>");
    page_help(&b, "<p><b>Line details</b><br>Select a line to see its connection, PPP session and counters.</p>");
    sb_puts(&b, sel ? "<p><a href=#statusDetails>View Line 2 details</a></p>" : "<p><a href=#statusDetails>View Line 1 details</a></p>");
    sb_puts(&b, "<p><b>Rx / Tx rate</b><br>Speed toward the caller and from the caller in bits per second.</p>"
                "<p><b>Negotiation failed</b><br>The call ended before data mode. Select a call time for its log and start-up picture.</p>"
                "<p><b>Recording</b><br>Automatic reporting is optional. <a href=/diagnostics>Manage diagnostics</a></p>" PAGE_HELP_END
                "<section><h2>Telephone Lines</h2><div class=x><table class=\"list tl\"><tr><th>Line</th><th>State</th><th>Service</th><th>Calls</th><th>Last result</th></tr>");
    line_row(&b, ports ? ports[0] : s, 0);
    if (ports) line_row(&b, ports[1], 1);
    sb_puts(&b, "</table></div></section>");
    recent(&b, ports, s);
    sb_puts(&b, "<section><h2>System<a href=/system>System settings</a></h2>\n<table>\n");
    h_str(&b, "Firmware", "<a href=/firmware>" V90D_VERSION "</a>");
    if (page_model) {
        h_open(&b, "Model");
        if (!strncmp(page_model, "HT", 2)) sb_puts(&b, "Grandstream ");
        sb_puts(&b, page_model); h_close(&b);
    }
    h_open(&b, "Up time");
    sb_u64(&b, s->uptime_s / 86400u); sb_puts(&b, (s->uptime_s / 86400u) == 1u ? " day, " : " days, ");
    put_hms(&b, s->uptime_s % 86400u, 1);
    h_close(&b);
    if (time_item) { h_open(&b, "Time"); time_item(&b); h_close(&b); }
    /* the start-up recorder (srv/diagcap.h): on which lines, and what came
     * of sending the last recording */
    h_open(&b, page_full_recording ? "Full call recording" : "Start-up recording");
    if (diag_ports && diag_ports[0]) {
        sb_html(&b, diag_ports, 32, 0);
        sb_puts(&b, " &middot; In memory");
    } else sb_puts(&b, page_full_recording ? "Unavailable" : "Off");
    h_close(&b);
    h_open(&b, "Automatic reports");
    sb_puts(&b, page_auto_reports ? "On for failed calls" : "Off");
    sb_puts(&b, " &nbsp;&middot;&nbsp; <a href=/diagnostics>Diagnostics</a>"); h_close(&b);
    h_open(&b, "Last upload"); sb_html(&b, diag_upload ? diag_upload : "None", STATUS_DIAG_UPLOAD_MAX, 0); h_close(&b);
    sb_puts(&b, "</table></section>" PAGE_RAIL_END "<div id=statusDetails data-call="); sb_u64(&b, (uint64_t)s->calls_total + 1u);
    if (s->line == ST_LINE_CONNECTED) sb_puts(&b, sel ? " data-live=2" : " data-live=1");
    sb_puts(&b, "><div class=head><div class=tabs>");
    if (ports)
        sb_puts(&b, sel ? "<a href=/#statusDetails>Line 1</a><a class=sel>Line 2</a>" : "<a class=sel>Line 1</a><a href=/port2#statusDetails>Line 2</a>");
    sb_puts(&b, "</div><span class=muted>"); line_state(&b, s, ST_WORDS_PAGE);
    sb_puts(&b, " &middot; "); sb_puts(&b, service_name(s));
    sb_puts(&b, "</span></div><div class=\"two statusgrid\"><div><section><h2>");
    sb_puts(&b, sel ? "Line 2 &middot; Connection<span>" : "Line 1 &middot; Connection<span>");
    if (s->report.valid && s->report.complete)
        sb_puts(&b, sel ? "<a href=\"/live.txt?port=2\" data-pop>Connect report</a> &nbsp;&middot;&nbsp; " : "<a href=\"/live.txt?port=1\" data-pop>Connect report</a> &nbsp;&middot;&nbsp; ");
    sb_puts(&b, sel ? "<a href=/line2>Line settings</a></span>" : "<a href=/line>Line settings</a></span>");
    sb_puts(&b, "</h2><table>");
    h_open(&b, "State");
    /* the rating's dot stands in the lamp's place */
    if (s->line == ST_LINE_CONNECTED) { if (back_now(s)) status_back_words(&b, back_now(s), ST_WORDS_PAGE); else sb_puts(&b, "Connected"); dot(&b, s, RT_LINE); sb_puts(&b, "<span class=mm id=cause></span>"); }
    else line_state(&b, s, ST_WORDS_PAGE);
    h_close(&b);
    h_str(&b, "Modulation", name_of(mod_html, COUNT(mod_html), (long)s->modulation));
    h_open(&b, "Start-up step");
    if (s->step) step_text(&b, s); else sb_puts(&b, "none");
    h_close(&b);
    /* (libv90modem 0.8.15) a retrain under way, and this call's count */
    h_str(&b, "Retraining", s->retraining ? "yes: data stopped" : "no");
    for (i = RC_DOWN; i <= RC_RESP; i++) cell_row(&b, s, i);
    h_str(&b, "Error control", name_of(v42_html, COUNT(v42_html), (long)s->v42));
    h_open(&b, "Modem compression"); modem_comp(&b, &s->link); h_close(&b);
    h_num(&b, "Retransmits", s->link.retransmits, "");
    for (i = RC_BLOCKS; i < RC_COUNT; i++) cell_row(&b, s, i);
    sb_puts(&b, "</table></section>");
    /* /ui.js draws it and shows it once the line has something to draw */
    if (s->line == ST_LINE_CONNECTED) {
        sb_puts(&b, "<section id=spectrum hidden><h2>"); sb_puts(&b, sel ? "Line 2" : "Line 1");
        sb_puts(&b, " &middot; Spectrum<button type=button class=enlarge>Enlarge</button></h2>"
                    "<canvas width=460 height=150 role=img aria-label=\"The received signal now and the line's response, by frequency\"></canvas>"
                    "<p class=lgd><span><i style=\"background:#6cc5ea\"></i>Modem's signal now</span>"
                    "<span><i style=\"background:#ffb43a\"></i>Line response, last measured</span></p></section>");
    }
    {
        const st_call_t *last = status_call(s, 0);
        sb_puts(&b, sel ? "<section><h2>Line 2 &middot; Last call</h2><table>" : "<section><h2>Line 1 &middot; Last call</h2><table>");
        h_open(&b, "Last connection");
        if (!last) sb_puts(&b, "None");
        else if (!last->modulation) sb_puts(&b, "No data mode");
        else {
            sb_puts(&b, status_mod_name(last->modulation, last->down_bps));
            sb_puts(&b, ", "); rates_text(&b, last); sb_puts(&b, " bit/s");
        }
        h_close(&b);
        h_open(&b, "Last duration"); if (last) length_text(&b, last->duration_s); else sb_puts(&b, "&mdash;"); h_close(&b);
        h_open(&b, "Last modem error");
        if (last && last->neg.valid == 1 && last->neg.error && last->neg.error[0]) sb_html(&b, last->neg.error, 80, 0);
        else sb_puts(&b, "&mdash;");
        h_close(&b);
    }
    sb_puts(&b, "</table></section>");
    sb_puts(&b, "</div><div><section><h2>PPP<a href=/users>Users</a></h2>\n<table>\n");
    h_str(&b, "Phase", name_of(ppp_names, COUNT(ppp_names), (long)s->ppp));
    h_open(&b, "Peer name"); sb_html(&b, s->peer_name, sizeof s->peer_name, 0); h_close(&b);
    h_ip(&b, "Peer address", s->peer_ip);
    h_ip(&b, "Local address", s->local_ip);
    h_comp(&b, "Compressed to caller", s->ppp_comp_tx, s->comp_tx_in, s->comp_tx_out, "sent", s);
    h_comp(&b, "Compressed from caller", s->ppp_comp_rx, s->comp_rx_out, s->comp_rx_in, "received", s);
    h_str(&b, "V.92", s->v92 ? "on" : "off");
    h_str(&b, "PPP compression", s->ppp_compression ? "on" : "off");
    h_str(&b, "PPP encryption", s->ppp_encryption ? "MPPE on request" : "Off");
    sb_puts(&b, "</table></section>\n");

    sb_puts(&b, "<section><h2>Counters</h2>\n<table>\n");
    h_num(&b, "Octets received", s->rx_octets, "");
    h_num(&b, "Octets sent", s->tx_octets, "");
    h_num(&b, "Packets received", s->rx_packets, "");
    h_num(&b, "Packets sent", s->tx_packets, "");
    h_num(&b, "Receive errors", s->rx_errors, "");
    h_num(&b, "Transmit errors", s->tx_errors, "");
    sb_puts(&b, "</table></section>\n");
    serial_section(&b, s, sel);
    sb_puts(&b, "</div>\n");

    sb_puts(&b, "</div></div>");
    sb_puts(&b, PAGE_END);
    return sb_end(&b);
}
