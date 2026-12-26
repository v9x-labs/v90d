/* The line report in words. See report.h. */
#include <string.h>
#include "report.h"

#define HAVE(v) ((v) != ST_NO_FIGURE)

const char *const report_key[RC_COUNT] = { "down", "up", "rtd", "level", "snr", "txl", "echo", "resp", "blocks", "berr",
                                           "retr", "shift", "id" };
const char *const report_label[RC_COUNT] = { "Downstream", "Upstream", "Round-trip delay", "Receive level", "Receive SNR",
                                             "Transmit level", "Echo loss", "Line response", "Blocks", "Block errors",
                                             "Retrains", "Speed shifts", "Remote ID" };

static void pair(sbuf_t *b, uint32_t x, uint32_t y) { sb_u64(b, x); sb_putc(b, '/'); sb_u64(b, y); }

static void fix(sbuf_t *b, const char *before, int32_t x10, const char *after)
{
    sb_puts(b, before); sb_fix1(b, x10); sb_puts(b, after);
}

/* tenths of a hertz, rounded to whole ones */
static uint32_t hz(int32_t x10) { return (uint32_t)(x10 + 5) / 10u; }

int status_average(const st_range_t *v)
{
    int32_t n = (int32_t)v->n, h = n / 2;
    return (int)((v->sum < 0 ? v->sum - h : v->sum + h) / n);
}

int report_tone(const st_snap_t *p, int tone)
{
    int i, top = ST_NO_FIGURE;
    for (i = 0; i < ST_TONES; i++) if (p->tone_x10[i] > top) top = p->tone_x10[i];
    return HAVE(p->tone_x10[tone]) ? p->tone_x10[tone] - top : ST_NO_FIGURE;
}

/* Manufacturer IDs whose sender is known, and who made it. The source is one
 * third-party modem manual (README.md, "The line report"), so a name says who
 * made the modem and at most its family. With `more` set, any text may follow
 * the tag. */
static const struct { const char *tag, *name; int more; } known_id[] = {
    { "HST",          "U.S. Robotics",         0 },
    { "USR",          "U.S. Robotics",         0 },
    { "USR:ID_SDL",   "U.S. Robotics",         0 },
    { "USR:ID_SDL ",  "U.S. Robotics",         1 },
    { "ZyXEL",        "ZyXEL U-1496",          0 },
    { "Ztest",        "ZyXEL U-1496",          0 },
    { "Flash",        "ZyXEL V.34",            0 },
    { "IDC",          "IDC 2814 or later",     0 },
    { "CODEX",        "Motorola Codex",        0 },
    { "GVC",          "GVC",                   0 },
    { "SOFTART",      "TaiNet or GVC",         0 },
    { "TELiNDUS",     "Telindus Aster 4",      0 },
    { "DIGICOM",      "Digicom or UMC",        0 },
    { "OMR",          "Omron V.32bis",         0 },
    { "CIS",          "Aiwa V.34",             0 },
    { "ANALYTIC-TS",  "AnCom ST",              0 },
    { "HTS",          "HT-Systems",            0 },
    { "HTS:",         "HT-Systems",            1 },
};

const char *report_id_name(const st_report_t *r)
{
    size_t i, k;
    for (i = 0; i < sizeof known_id / sizeof known_id[0]; i++) {
        k = strlen(known_id[i].tag);
        if (((size_t)r->id_len == k || (known_id[i].more && (size_t)r->id_len > k)) && !memcmp(r->id, known_id[i].tag, k))
            return known_id[i].name;
    }
    return NULL;
}

/* the ID, and in brackets who made the modem when that is known */
static void id_text(sbuf_t *b, const st_report_t *r)
{
    const char *name = report_id_name(r);
    report_id(b, r);
    if (name) { sb_puts(b, " ("); sb_puts(b, name); sb_putc(b, ')'); }
}

void report_id(sbuf_t *b, const st_report_t *r)
{
    int i, n = r->id_len < ST_REMOTE_ID_MAX ? r->id_len : ST_REMOTE_ID_MAX;
    for (i = 0; i < n; i++) {
        if (r->id[i] >= 0x20 && r->id[i] <= 0x7e) sb_putc(b, (char)r->id[i]);
        else { sb_puts(b, "<0x"); sb_hex2(b, r->id[i]); sb_putc(b, '>'); }
    }
    if (r->id_len > n) sb_puts(b, "...");
}

/* ---- the call log -------------------------------------------------------- */

static void symbols_text(sbuf_t *b, const st_snap_t *p)
{
    int d = HAVE(p->down.carrier_x10), u = HAVE(p->up.carrier_x10);
    if (!p->down_sym && !p->up_sym) return;
    sb_puts(b, "\n  Symbol rate "); pair(b, (uint32_t)p->down_sym, (uint32_t)p->up_sym);
    if (d && u) { sb_puts(b, ", carrier "); pair(b, hz(p->down.carrier_x10), hz(p->up.carrier_x10)); sb_puts(b, " Hz"); }
    else if (d || u) {
        sb_puts(b, d ? ", carrier of the sent signal " : ", carrier of the received signal ");
        sb_u64(b, hz(d ? p->down.carrier_x10 : p->up.carrier_x10)); sb_puts(b, " Hz");
    }
}

static void coding_text(sbuf_t *b, const char *whose, const st_coding_t *c, int pwr_red)
{
    if (!HAVE(c->trellis)) return;
    sb_puts(b, whose); sb_i32(b, c->trellis); sb_puts(b, " states");
    if (HAVE(c->nonlinear)) sb_puts(b, c->nonlinear ? ", nonlinear on" : ", nonlinear off");
    if (HAVE(c->shaping)) sb_puts(b, c->shaping ? ", shaping expanded" : ", shaping minimum");
    if (HAVE(c->precoding)) sb_puts(b, c->precoding ? ", precoding on" : ", precoding off");
    if (HAVE(c->preemph)) { sb_puts(b, ", pre-emphasis "); sb_i32(b, c->preemph); }
    if (HAVE(pwr_red) && pwr_red > 0) { sb_puts(b, ", power reduced "); sb_i32(b, pwr_red); sb_puts(b, " dB"); }
}

static void codings_text(sbuf_t *b, const st_snap_t *p)
{
    coding_text(b, "\n  Sent signal: trellis ", &p->down, p->pwr_red);
    coding_text(b, "\n  Received signal: trellis ", &p->up, ST_NO_FIGURE);
}

static void echo_text(sbuf_t *b, const st_snap_t *p)
{
    if (HAVE(p->near_x10)) fix(b, "near ", p->near_x10, " dB");
    if (HAVE(p->far_x10)) fix(b, HAVE(p->near_x10) ? ", far " : "far ", p->far_x10, " dB");
}

/* The tones against the strongest: neighbours within half a decibel of it as
 * one range, every other tone by itself. Lines are broken near 70 columns. */
static void response_text(sbuf_t *b, const char *title, const st_snap_t *p)
{
    int i, j, last, n = 0;
    size_t line;
    for (i = 0; i < ST_TONES; i++) n += HAVE(p->tone_x10[i]) ? 1 : 0;
    if (!n) return;
    line = b->len + 1;
    sb_puts(b, title);
    for (i = 0, n = 0; i < ST_TONES; i++) {
        int v = report_tone(p, i);
        if (!HAVE(v)) continue;
        if (n++) sb_putc(b, ',');
        if (b->len - line > 60) { sb_puts(b, "\n   "); line = b->len - 3; }
        sb_putc(b, ' ');
        for (last = i, j = i; j < ST_TONES; j++) {
            int w = report_tone(p, j);
            if (!HAVE(w)) continue;
            if (w < -5) break;
            last = j;
        }
        sb_i32(b, 150 * (i + 1));
        if (last > i) { sb_putc(b, '-'); sb_i32(b, 150 * (last + 1)); sb_puts(b, " Hz flat"); i = last; }
        else { sb_putc(b, ' '); sb_fix1(b, v); }
    }
}

static void either(sbuf_t *b, unsigned tx, unsigned rx) { if (tx == rx) sb_u64(b, tx); else pair(b, tx, rx); }

/* V.90 and V.92 choose their power within a limit; the others send at the setting */
static void sent_level(sbuf_t *b, const st_report_t *r)
{
    if (r->tx_most) sb_puts(b, "up to ");
    sb_i32(b, r->tx_level); sb_puts(b, r->tx_most ? " dBm0" : " dBm0 (setting)");
}

static int has_blocks(const st_report_t *r) { return r->protocol == ST_V42_LAPM || r->protocol == ST_V42_MNP; }

void report_connect_text(sbuf_t *b, const st_report_t *r)
{
    const st_snap_t *p = &r->first;
    if (!r->valid) return;
    sb_puts(b, "\n\nLink at connect\n  Speed: "); pair(b, p->down_bps, p->up_bps); sb_puts(b, " bit/s");
    symbols_text(b, p);
    codings_text(b, p);
    sb_puts(b, "\n  Level: ");
    if (HAVE(p->level_x10)) fix(b, "received ", p->level_x10, " dBm0, ");
    sb_puts(b, "sent "); sent_level(b, r);
    if (HAVE(p->snr_x10)) fix(b, "\n  SNR ", p->snr_x10, " dB");
    if (HAVE(p->rtd_ms)) { sb_puts(b, HAVE(p->snr_x10) ? ", round trip " : "\n  Round trip "); sb_i32(b, p->rtd_ms); sb_puts(b, " ms"); }
    sb_puts(b, "\n  Error control: ");
    sb_puts(b, r->protocol == ST_V42_LAPM ? "LAPM" : r->protocol == ST_V42_MNP ? "MNP" : "none");
    if (r->protocol == ST_V42_LAPM && r->block_tx && r->window_tx) {
        sb_puts(b, ", "); either(b, r->block_tx, r->block_rx);
        sb_puts(b, "-byte blocks, window "); either(b, r->window_tx, r->window_rx);
    }
    if (HAVE(p->near_x10) || HAVE(p->far_x10)) { sb_puts(b, "\n  Echo loss: "); echo_text(b, p); }
    response_text(b, "\n  Response (dB):", p);
    if (r->id_len > 0) { sb_puts(b, "\n  Remote ID: "); id_text(b, r); }
}

static void range_text(sbuf_t *b, const char *title, const st_range_t *v, const char *unit)
{
    if (!v->n) return;
    fix(b, title, v->min, ", average "); sb_fix1(b, status_average(v)); fix(b, ", max ", v->max, unit);
}

static uint32_t shifts(const uint32_t *k) { return k[ST_SHIFT_UP] + k[ST_SHIFT_DOWN] + k[ST_SHIFT_SAME]; }

static void shift_kinds(sbuf_t *b, const uint32_t *k)
{
    sb_u64(b, k[ST_SHIFT_UP]); sb_puts(b, " up, "); sb_u64(b, k[ST_SHIFT_DOWN]); sb_puts(b, " down, ");
    sb_u64(b, k[ST_SHIFT_SAME]); sb_puts(b, " same speed");
}

static void shifts_text(sbuf_t *b, const st_report_t *r)
{
    uint32_t ours = shifts(r->shift_ours), far_ = shifts(r->shift_far);
    sb_u64(b, ours + r->shift_unfinished); sb_puts(b, " requested");
    if (ours || r->shift_unfinished) {
        sb_puts(b, " ("); shift_kinds(b, r->shift_ours);
        if (r->shift_unfinished) { sb_puts(b, ", "); sb_u64(b, r->shift_unfinished); sb_puts(b, " not completed"); }
        sb_putc(b, ')');
    }
    sb_puts(b, "; "); sb_u64(b, far_); sb_puts(b, " granted");
    if (far_) { sb_puts(b, " ("); shift_kinds(b, r->shift_far); sb_putc(b, ')'); }
}

static void retrains_text(sbuf_t *b, const st_report_t *r)
{
    sb_u64(b, r->retrain_ours); sb_puts(b, " requested, "); sb_u64(b, r->retrain_far); sb_puts(b, " granted");
}

static void blocks_text(sbuf_t *b, const st_report_t *r)
{
    sb_u64(b, r->blocks_tx); sb_puts(b, " sent, "); sb_u64(b, r->blocks_again); sb_puts(b, " again; ");
    sb_u64(b, r->blocks_rx); sb_puts(b, " received, "); sb_u64(b, r->blocks_dropped); sb_puts(b, " dropped");
}

static void block_errors_text(sbuf_t *b, const st_report_t *r)
{
    sb_puts(b, "REJ "); sb_u64(b, r->rej_tx); sb_puts(b, " sent, "); sb_u64(b, r->rej_rx);
    sb_puts(b, " received; "); sb_u64(b, r->timeouts); sb_puts(b, " timeouts");
}

static int same_coding(const st_coding_t *x, const st_coding_t *y)
{
    return x->trellis == y->trellis && x->nonlinear == y->nonlinear && x->shaping == y->shaping
        && x->precoding == y->precoding && x->preemph == y->preemph;
}

/* 1 when a tone stands half a decibel or more elsewhere in y than in x */
static int other_response(const st_snap_t *x, const st_snap_t *y)
{
    int i;
    for (i = 0; i < ST_TONES; i++) {
        int d = report_tone(y, i) - report_tone(x, i);
        if (d >= 5 || d <= -5) return 1;
    }
    return 0;
}

void report_end_text(sbuf_t *b, const st_report_t *r)
{
    const st_snap_t *f = &r->first, *p = &r->last;
    if (!r->valid) return;
    sb_puts(b, "\n\nLink at the end\n  Speed: "); pair(b, p->down_bps, p->up_bps);
    sb_puts(b, ", lowest "); pair(b, r->down_min, r->up_min);
    sb_puts(b, ", highest "); pair(b, r->down_max, r->up_max); sb_puts(b, " bit/s");
    range_text(b, "\n  Level: min ", &r->level, " dBm0");
    range_text(b, "\n  SNR: min ", &r->snr, " dB");
    if (HAVE(p->clock_x10)) fix(b, "\n  Timing offset ", p->clock_x10, " ppm");
    if (HAVE(p->carrier_off_x100)) {
        int v = p->carrier_off_x100;
        sb_puts(b, HAVE(p->clock_x10) ? ", carrier offset " : "\n  Carrier offset ");
        fix(b, "", (v < 0 ? v - 5 : v + 5) / 10, " Hz");
    }
    sb_puts(b, "\n  Retrains: "); retrains_text(b, r);
    sb_puts(b, "\n  Speed shifts: "); shifts_text(b, r);
    if (has_blocks(r)) {
        sb_puts(b, "\n  Blocks: "); blocks_text(b, r);
        sb_puts(b, "\n  Block errors: "); block_errors_text(b, r);
    }
    if (r->compressed) {
        sb_puts(b, "\n  Compression: sent "); sb_u64(b, r->comp_in); sb_puts(b, " -> "); sb_u64(b, r->comp_out);
        sb_puts(b, ", received "); sb_u64(b, r->decomp_in); sb_puts(b, " -> "); sb_u64(b, r->decomp_out); sb_puts(b, " bytes");
    }
    /* what a retrain or a change of rate altered */
    if (p->down_sym != f->down_sym || p->up_sym != f->up_sym || p->down.carrier_x10 != f->down.carrier_x10
        || p->up.carrier_x10 != f->up.carrier_x10) symbols_text(b, p);
    if (!same_coding(&p->down, &f->down) || p->pwr_red != f->pwr_red || !same_coding(&p->up, &f->up)) codings_text(b, p);
    if (HAVE(p->rtd_ms) && p->rtd_ms != f->rtd_ms) { sb_puts(b, "\n  Round trip "); sb_i32(b, p->rtd_ms); sb_puts(b, " ms"); }
    if (other_response(f, p)) response_text(b, "\n  Response measured again (dB):", p);
}

/* ---- JSON ----------------------------------------------------------------- */

static void key(sbuf_t *b, const char *k) { sb_putc(b, '"'); sb_puts(b, k); sb_puts(b, "\":"); }
static void num(sbuf_t *b, const char *k, uint64_t v) { key(b, k); sb_u64(b, v); sb_putc(b, ','); }
static void whole(sbuf_t *b, const char *k, int32_t v)
{
    key(b, k);
    if (HAVE(v)) sb_i32(b, v); else sb_puts(b, "null");
    sb_putc(b, ',');
}
static void tenths(sbuf_t *b, const char *k, int32_t v)
{
    key(b, k);
    if (HAVE(v)) sb_fix1(b, v); else sb_puts(b, "null");
    sb_putc(b, ',');
}
/* the last comma of an object or array gives way to its end */
static void shut(sbuf_t *b, const char *end)
{
    if (!b->ovf && b->len && b->p[b->len - 1] == ',') b->len--;
    sb_puts(b, end);
}

static void coding_json(sbuf_t *b, const char *k, const st_coding_t *c)
{
    key(b, k);
    if (!HAVE(c->trellis)) { sb_puts(b, "null,"); return; }
    sb_putc(b, '{');
    tenths(b, "carrier_hz", c->carrier_x10);
    whole(b, "trellis", c->trellis); whole(b, "nonlinear", c->nonlinear); whole(b, "expanded_shaping", c->shaping);
    whole(b, "precoding", c->precoding); whole(b, "preemphasis", c->preemph);
    shut(b, "},");
}

static void snap_json(sbuf_t *b, const char *k, const st_snap_t *p)
{
    int i, any = 0;
    key(b, k); sb_putc(b, '{');
    num(b, "down_bps", p->down_bps); num(b, "up_bps", p->up_bps);
    num(b, "down_symbols", (uint64_t)p->down_sym); num(b, "up_symbols", (uint64_t)p->up_sym);
    coding_json(b, "down", &p->down); coding_json(b, "up", &p->up);
    whole(b, "power_reduction_db", p->pwr_red);
    tenths(b, "level_dbm0", p->level_x10); tenths(b, "snr_db", p->snr_x10); whole(b, "rtd_ms", p->rtd_ms);
    tenths(b, "near_echo_loss_db", p->near_x10); tenths(b, "far_echo_loss_db", p->far_x10);
    tenths(b, "timing_offset_ppm", p->clock_x10); whole(b, "carrier_offset_hz100", p->carrier_off_x100);
    for (i = 0; i < ST_TONES; i++) any |= HAVE(p->tone_x10[i]);
    key(b, "response_db");
    if (any) {
        sb_putc(b, '[');
        for (i = 0; i < ST_TONES; i++) {
            int v = report_tone(p, i);
            if (HAVE(v)) sb_fix1(b, v); else sb_puts(b, "null");
            sb_putc(b, ',');
        }
        shut(b, "]");
    } else sb_puts(b, "null");
    sb_puts(b, "},");
}

static void range_json(sbuf_t *b, const char *k, const st_range_t *v)
{
    key(b, k);
    if (!v->n) { sb_puts(b, "null,"); return; }
    sb_putc(b, '{');
    tenths(b, "min", v->min); tenths(b, "average", status_average(v)); tenths(b, "max", v->max); num(b, "seconds", v->n);
    shut(b, "},");
}

static void shifts_json(sbuf_t *b, const char *k, const uint32_t *n, int32_t unfinished)
{
    key(b, k); sb_putc(b, '{');
    num(b, "up", n[ST_SHIFT_UP]); num(b, "down", n[ST_SHIFT_DOWN]); num(b, "same", n[ST_SHIFT_SAME]);
    if (unfinished >= 0) num(b, "not_completed", (uint32_t)unfinished);
    shut(b, "},");
}

/* the text z as a JSON string: < > & as \u escapes, so that it stays inert
 * in a page as well */
static void text_json(sbuf_t *b, const char *z)
{
    sb_putc(b, '"');
    for (; *z; z++) {
        unsigned ch = (unsigned char)*z;
        if (ch == '"' || ch == '\\') { sb_putc(b, '\\'); sb_putc(b, *z); }
        else if (ch < 0x20 || ch > 0x7e || ch == '<' || ch == '>' || ch == '&') { sb_puts(b, "\\u00"); sb_hex2(b, ch); }
        else sb_putc(b, *z);
    }
    sb_putc(b, '"');
}

void report_json(sbuf_t *b, const st_report_t *r, int id)
{
    if (!r->valid) { sb_puts(b, "null"); return; }
    sb_putc(b, '{');
    snap_json(b, "connect", &r->first); snap_json(b, "last", &r->last);
    range_json(b, "level_dbm0", &r->level); range_json(b, "snr_db", &r->snr);
    whole(b, r->tx_most ? "sent_level_max_dbm0" : "sent_level_dbm0", r->tx_level);
    num(b, "down_bps_min", r->down_min); num(b, "down_bps_max", r->down_max);
    num(b, "up_bps_min", r->up_min); num(b, "up_bps_max", r->up_max);
    num(b, "retrains_requested", r->retrain_ours); num(b, "retrains_granted", r->retrain_far);
    shifts_json(b, "shifts_requested", r->shift_ours, (int32_t)r->shift_unfinished);
    shifts_json(b, "shifts_granted", r->shift_far, -1);
    if (has_blocks(r)) {
        num(b, "block_size_tx", r->block_tx); num(b, "block_size_rx", r->block_rx);
        num(b, "window_tx", r->window_tx); num(b, "window_rx", r->window_rx);
        num(b, "blocks_sent", r->blocks_tx); num(b, "blocks_again", r->blocks_again);
        num(b, "blocks_received", r->blocks_rx); num(b, "blocks_dropped", r->blocks_dropped);
        num(b, "rej_sent", r->rej_tx); num(b, "rej_received", r->rej_rx); num(b, "timeouts", r->timeouts);
    }
    if (r->compressed) {
        num(b, "comp_in", r->comp_in); num(b, "comp_out", r->comp_out);
        num(b, "decomp_in", r->decomp_in); num(b, "decomp_out", r->decomp_out);
    }
    if (id && r->id_len > 0) {
        char t[ST_REMOTE_ID_MAX * 6 + 8];
        const char *name = report_id_name(r);
        sbuf_t c;
        sb_init(&c, t, sizeof t); report_id(&c, r); (void)sb_end(&c);
        key(b, "remote_id"); text_json(b, t); sb_putc(b, ',');
        if (name) { key(b, "remote_id_name"); text_json(b, name); sb_putc(b, ','); }
    }
    shut(b, "}");
}

/* ---- the status page's cells ------------------------------------------------ */

static void rate_cell(sbuf_t *b, uint32_t bps, int sym, int32_t carrier)
{
    sb_u64(b, bps); sb_puts(b, " bit/s");
    if (sym > 0) { sb_puts(b, ", "); sb_i32(b, sym); sb_puts(b, " symbols/s"); }
    if (HAVE(carrier)) { sb_puts(b, ", carrier "); sb_u64(b, hz(carrier)); sb_puts(b, " Hz"); }
}

void report_cell(const status_t *s, int cell, char *buf, size_t cap)
{
    const st_report_t *r = &s->report;
    const st_snap_t *p = &r->last;
    int v = r->valid;
    sbuf_t b;
    sb_init(&b, buf, cap);
    switch (cell) {
    case RC_DOWN: rate_cell(&b, s->down_bps, v ? p->down_sym : 0, v ? p->down.carrier_x10 : ST_NO_FIGURE); break;
    case RC_UP: rate_cell(&b, s->up_bps, v ? p->up_sym : 0, v ? p->up.carrier_x10 : ST_NO_FIGURE); break;
    case RC_RTD: sb_u64(&b, s->rtd_ms); sb_puts(&b, " ms"); break;
    case RC_LEVEL: sb_fix1(&b, s->rx_level_x10); sb_puts(&b, " dBm0"); break;
    case RC_SNR: sb_fix1(&b, s->snr_x10); sb_puts(&b, " dB"); break;
    case RC_TXLEVEL: if (v) sent_level(&b, r); break;
    case RC_ECHO: if (v) echo_text(&b, p); break;
    case RC_RESP:
        if (!v || !HAVE(report_tone(p, TONE_3000)) || !HAVE(report_tone(p, TONE_3300))) break;
        fix(&b, "3000 Hz ", report_tone(p, TONE_3000), " dB, "); fix(&b, "3300 Hz ", report_tone(p, TONE_3300), " dB");
        break;
    case RC_BLOCKS: if (v && has_blocks(r)) blocks_text(&b, r); break;
    case RC_BLOCKERR: if (v && has_blocks(r)) block_errors_text(&b, r); break;
    case RC_RETRAINS: retrains_text(&b, r); break;
    case RC_SHIFTS: shifts_text(&b, r); break;
    case RC_ID: if (v && r->id_len > 0) id_text(&b, r); break;
    default: break;
    }
    if (sb_end(&b) < 0 && cap) buf[0] = 0;
}

void report_cell_range(const status_t *s, int cell, char *buf, size_t cap)
{
    const st_report_t *r = &s->report;
    const st_range_t *v = cell == RC_LEVEL ? &r->level : &r->snr;
    int now = cell == RC_LEVEL ? s->rx_level_x10 : s->snr_x10;
    sbuf_t b;
    sb_init(&b, buf, cap);
    if ((cell == RC_LEVEL || cell == RC_SNR) && r->valid && v->n) {
        /* the value shown beside them may not be counted yet */
        int count = s->line == ST_LINE_CONNECTED && !s->retraining && s->report.steady;
        fix(&b, "min ", count && now < v->min ? now : v->min, "");
        fix(&b, ", max ", count && now > v->max ? now : v->max, "");
    }
    (void)sb_end(&b);
}
