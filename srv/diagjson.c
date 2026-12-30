/* See diagjson.h. */
#include <stdio.h>
#include <string.h>
#include "diagjson.h"
#include "sbuf.h"

#ifndef V90D_VERSION
#define V90D_VERSION "dev"
#endif

/* ---- a small JSON writer: members separated as they come ---------------- */

#define JW_DEPTH 8
typedef struct {
    sbuf_t *b;
    int     more[JW_DEPTH];     /* a member is already written at this depth */
    int     d;
} jw_t;

static void sep(jw_t *w)
{
    if (w->more[w->d]) sb_putc(w->b, ',');
    w->more[w->d] = 1;
}
/* a JSON string: the library's names and ours are printable ASCII, but
 * anything else is escaped all the same */
static void str(sbuf_t *b, const char *z)
{
    sb_putc(b, '"');
    for (; z && *z; z++) {
        unsigned char ch = (unsigned char)*z;
        if (ch == '"' || ch == '\\') { sb_putc(b, '\\'); sb_putc(b, (char)ch); }
        else if (ch < 0x20 || ch > 0x7e) { sb_puts(b, "\\u00"); sb_hex2(b, ch); }
        else sb_putc(b, (char)ch);
    }
    sb_putc(b, '"');
}
static void key(jw_t *w, const char *k) { sep(w); str(w->b, k); sb_putc(w->b, ':'); }
static void open_(jw_t *w, const char *k, char c)
{
    if (k) key(w, k); else sep(w);
    sb_putc(w->b, c);
    if (w->d + 1 < JW_DEPTH) w->more[++w->d] = 0;
}
static void close_(jw_t *w, char c) { sb_putc(w->b, c); if (w->d) w->d--; }
static void j_int(jw_t *w, const char *k, long v) { key(w, k); sb_i32(w->b, (int32_t)v); }
static void j_u32(jw_t *w, const char *k, unsigned long v) { key(w, k); sb_u64(w->b, (uint64_t)v); }
static void j_bool(jw_t *w, const char *k, int v) { key(w, k); sb_puts(w->b, v ? "true" : "false"); }
static void j_str(jw_t *w, const char *k, const char *v) { key(w, k); str(w->b, v); }
static void j_null(jw_t *w, const char *k) { key(w, k); sb_puts(w->b, "null"); }
static void j_hex(jw_t *w, const char *k, uint64_t v, int digits)
{
    static const char hx[] = "0123456789abcdef";
    char t[20];
    int i;
    for (i = 0; i < digits && i < 16; i++) t[i] = hx[(v >> (4 * (digits - 1 - i))) & 15u];
    t[i] = '\0';
    key(w, k); sb_puts(w->b, "\"0x"); sb_puts(w->b, t); sb_putc(w->b, '"');
}

/* a member of a versioned struct the library filled (size: its octets
 * filled), or null */
#define FILLED(size, T, m) ((size) >= offsetof(T, m) + sizeof(((T *)0)->m))
#define S_INT(w, size, T, x, m)  do { if (FILLED(size, T, m)) j_int(w, #m, (long)(x).m); else j_null(w, #m); } while (0)
#define S_U32(w, size, T, x, m)  do { if (FILLED(size, T, m)) j_u32(w, #m, (unsigned long)(x).m); else j_null(w, #m); } while (0)
#define S_HEX(w, size, T, x, m, n) do { if (FILLED(size, T, m)) j_hex(w, #m, (uint64_t)(x).m, n); else j_null(w, #m); } while (0)

/* ---- the parts -------------------------------------------------------------- */

static void vfc_snapshot(jw_t *w, v90m_vfc vf, int r, v90m_vfc_start vs, int vs_result)
{
    int i;
    size_t got = r < 0 ? 0 : vf.size;
    open_(w, "vfc", '{');
    j_int(w, "result", r);
    S_INT(w, got, v90m_vfc, vf, valid);
    if (FILLED(got, v90m_vfc, c)) {
        open_(w, "c", '['); for (i = 0; i < 5; i++) { sep(w); sb_puts(w->b, "\"0x"); { char t[16]; snprintf(t, sizeof t, "%08lx", (unsigned long)vf.c[i]); sb_puts(w->b, t); } sb_putc(w->b, '"'); } close_(w, ']');
    } else j_null(w, "c");
    if (FILLED(got, v90m_vfc, c_copies)) {
        open_(w, "c_copies", '['); for (i = 0; i < 5; i++) { sep(w); sb_i32(w->b, vf.c_copies[i]); } close_(w, ']');
    } else j_null(w, "c_copies");
    S_INT(w, got, v90m_vfc, vf, c_other);
    if (FILLED(got, v90m_vfc, a)) {
        open_(w, "a", '['); for (i = 0; i < 7; i++) { sep(w); sb_puts(w->b, "\"0x"); { char t[16]; snprintf(t, sizeof t, "%08lx", (unsigned long)vf.a[i]); sb_puts(w->b, t); } sb_putc(w->b, '"'); } close_(w, ']');
    } else j_null(w, "a");
    S_INT(w, got, v90m_vfc, vf, idle_bits); S_INT(w, got, v90m_vfc, vf, onset_ms);
    close_(w, '}');

    r = vs_result; got = r < 0 ? 0 : vs.size;
    open_(w, "vfc_start", '{');
    j_int(w, "result", r);
    S_INT(w, got, v90m_vfc_start, vs, valid);
    if (FILLED(got, v90m_vfc_start, error)) { j_int(w, "error", vs.error); j_str(w, "error_name", v90m_err_name(vs.error)); }
    else { j_null(w, "error"); j_null(w, "error_name"); }
    S_INT(w, got, v90m_vfc_start, vs, rx_sw); S_HEX(w, got, v90m_vfc_start, vs, r_far, 4); S_HEX(w, got, v90m_vfc_start, vs, r_ours, 4);
    S_INT(w, got, v90m_vfc_start, vs, line_db10); S_INT(w, got, v90m_vfc_start, vs, known_bad); S_INT(w, got, v90m_vfc_start, vs, t1_sw);
    S_INT(w, got, v90m_vfc_start, vs, webtv); S_INT(w, got, v90m_vfc_start, vs, c0_webtv);
    S_HEX(w, got, v90m_vfc_start, vs, c0, 8); S_HEX(w, got, v90m_vfc_start, vs, cx, 8);
    S_HEX(w, got, v90m_vfc_start, vs, win, 16); S_INT(w, got, v90m_vfc_start, vs, win_bits);
    S_INT(w, got, v90m_vfc_start, vs, s_ms); S_INT(w, got, v90m_vfc_start, vs, s_dbm10); S_INT(w, got, v90m_vfc_start, vs, res_dbm10);
    S_INT(w, got, v90m_vfc_start, vs, e_after_sw); S_INT(w, got, v90m_vfc_start, vs, s_late); S_INT(w, got, v90m_vfc_start, vs, s_drops);
    S_INT(w, got, v90m_vfc_start, vs, drop_bad); S_INT(w, got, v90m_vfc_start, vs, n_rec);
    if (FILLED(got, v90m_vfc_start, rec)) {
        open_(w, "rec", '['); for (i = 0; i < 6; i++) { sep(w); sb_puts(w->b, "\"0x"); { char t[16]; snprintf(t, sizeof t, "%08lx", (unsigned long)vs.rec[i]); sb_puts(w->b, t); } sb_putc(w->b, '"'); } close_(w, ']');
    } else j_null(w, "rec");
#ifdef V90M_HAS_VFC_R_REPEATED
    S_INT(w, got, v90m_vfc_start, vs, post_ones); S_INT(w, got, v90m_vfc_start, vs, r_repeated);
#endif
    S_INT(w, got, v90m_vfc_start, vs, clock_ppm); S_INT(w, got, v90m_vfc_start, vs, rockwell);
    close_(w, '}');

}

static void recording(jw_t *w, const diagcap_t *r)
{
    open_(w, "recording", '{');
    j_str(w, "format", "V90DLIN1");
    j_str(w, "layout", "per 10 ms block: 80 heard samples (int16 little-endian, the linear value handed to "
                       "libv90modem's receiver), then the 80 G.711 codewords it gave back to send");
    j_int(w, "rate_hz", DIAGCAP_RATE);
    j_int(w, "block_samples", DIAGCAP_BLOCK);
    j_u32(w, "samples", r->n);
    j_u32(w, "octets", (unsigned long)diagcap_size(r));
    j_u32(w, "duration_ms", r->n / (DIAGCAP_RATE / 1000));
    j_str(w, "starts_at", "the answer: the modem's first sample, nothing dialed before it");
    j_int(w, "replay_start_sample", 0);
    j_str(w, "cut", diagcap_cut_name(r->cut));
    j_int(w, "cap_s", r->full_limit ? r->full_limit / DIAGCAP_RATE : DIAGCAP_MAX_S);
    if (r->full_limit) {
        j_bool(w, "full_call", 1);
        j_bool(w, "truncated", r->cut == DIAGCAP_CUT_CAP);
    }
    /* where data mode began (the modem connected), when the call got there */
    if (r->data_at != DIAGCAP_NO_DATA) j_u32(w, "data_mode_sample", r->data_at);
    else j_null(w, "data_mode_sample");
    if (r->rt.n) {
        const v90m_stats *x = &r->rt.stats;
        open_(w, "retrain", '{');
        j_u32(w, "start_sample", r->rt.start);
        j_u32(w, "file_sample", r->rt.offset);
        j_u32(w, "samples", r->rt.n);
        j_bool(w, "capped", r->rt.n == DIAGCAP_RETRAIN_SAMPLES);
        j_bool(w, "resumed", r->rt.resumed);
        j_str(w, "cause", v90m_cause_name(r->rt.cause.last));
        j_str(w, "modulation", v90m_conn_name(x->modulation));
        j_int(w, "tx_bps", x->tx_bps); j_int(w, "rx_bps", x->rx_bps);
        j_int(w, "snr_db10", x->snr_db10); j_int(w, "rtd", x->rtd); j_int(w, "echo_delay", x->echo_delay);
        vfc_snapshot(w, r->rt.vf, r->rt.vf_result, r->rt.vs, r->rt.vs_result);
        close_(w, '}');
    }
    j_str(w, "kept", r->full_limit
                     ? (r->cut == DIAGCAP_CUT_CAP ? "continuous audio from answer to RAM limit" : "continuous audio from answer to disconnect")
                     : r->rt.n ? "start-up and latest retrain only, no intervening data" : r->cut == DIAGCAP_CUT_EC
                     ? "up to the sample in which error control came up (V.42's detection exchange after data mode"
                       " included); nothing after it was recorded"
                     : r->cut == DIAGCAP_CUT_NO_EC
                     ? "up to data mode: the call went on without error control, so nothing from the connect on was kept"
                     : r->data_at != DIAGCAP_NO_DATA
                     ? "up to data mode: the call ended, or reached the cap, in V.42's detection, so nothing from the"
                       " connect on was kept"
                     : r->cut == DIAGCAP_CUT_CAP ? "the first 40 s; nothing after them was recorded"
                     : "the whole call: it ended in its start-up");
    j_int(w, "last_block_padding", (int)((DIAGCAP_BLOCK - r->n % DIAGCAP_BLOCK) % DIAGCAP_BLOCK));
    j_hex(w, "padding_codeword", r->silence, 2);
    close_(w, '}');
}

/* how the modem was set up: what a replay must be told */
static void setup(jw_t *w, const srv_t *s)
{
    const dce_cfg_t *c = &s->dce.cfg;
    open_(w, "modem_setup", '{');
    j_str(w, "role", c->originate ? "calling" : "answering");
    if (c->exact_conn) j_str(w, "exact_mode", v90m_conn_name((v90m_conn)c->exact_conn));
    if (c->v34_precoding && !c->originate) j_str(w, "v34_precoding", cfg_v34pre_names[c->v34_precoding]);
    j_hex(w, "modulations", c->modulations, 8);
    j_hex(w, "options", c->options, 8);
    j_int(w, "tx_level_rms", c->tx_level);
    j_int(w, "tx_level_dbm0", s->cfg.tx_level);
    j_str(w, "law", c->alaw ? "alaw" : "ulaw");
    j_int(w, "echo_delay", c->echo_delay);
    j_int(w, "max_down_bps", c->max_down);
    j_int(w, "max_up_bps", c->max_up);
    j_int(w, "rx_linear", c->rx_linear);
    j_int(w, "max_tx_code", c->max_tx_code);
    j_int(w, "v42_detect", c->v42.detect); j_int(w, "v42_t400_ms", c->v42.t400_ms);
    j_bool(w, "mnp", c->v42.mnp.enable); j_bool(w, "mnp5", c->mnp5);
    j_str(w, "libv90modem", v90m_version());
    close_(w, '}');
}

static void decisions(jw_t *w, const diagcap_t *r)
{
    unsigned i;
    open_(w, "decisions", '[');
    for (i = 0; i < r->n_dec && i < DIAGCAP_DECISIONS; i++) {
        const v90m_decision *d = &r->dec[i];
        size_t got = d->size;
        open_(w, NULL, '{');
        S_U32(w, got, v90m_decision, *d, seq);
        S_U32(w, got, v90m_decision, *d, ms);
        j_str(w, "modulation", v90m_conn_name(FILLED(got, v90m_decision, conn) ? d->conn : d->modulation));
        j_str(w, "cause", v90m_cause_name(d->cause));
        j_str(w, "action", v90m_action_name(d->action));
        j_str(w, "rule", v90m_rule_name(d->rule));
        S_INT(w, got, v90m_decision, *d, shadow);
        S_INT(w, got, v90m_decision, *d, rx_bps);
        S_INT(w, got, v90m_decision, *d, tx_bps);
        S_INT(w, got, v90m_decision, *d, rx_bps_to);
        S_INT(w, got, v90m_decision, *d, snr_db10);
        S_INT(w, got, v90m_decision, *d, avg_db10);
        S_INT(w, got, v90m_decision, *d, margin_db10);
        S_INT(w, got, v90m_decision, *d, fit_bps);
        S_INT(w, got, v90m_decision, *d, step_db10);
        S_INT(w, got, v90m_decision, *d, best_db10);
        S_INT(w, got, v90m_decision, *d, level_db10);
        S_INT(w, got, v90m_decision, *d, below_best_s);
        S_INT(w, got, v90m_decision, *d, since_hole_ms);
        S_HEX(w, got, v90m_decision, *d, evid, 4);
        S_INT(w, got, v90m_decision, *d, echo_move);
        close_(w, '}');
    }
    close_(w, ']');
    j_u32(w, "decisions_not_kept", r->dec_more);
}

/* modem's plain getters: the state, the statistics and the negotiation */
static void modem_plain(jw_t *w, const v90m_t *m)
{
    v90m_state st; v90m_stats sx; v90m_diag dg; v90m_v34_cap vc; v90m_restarts rs;
    v90m_k56 k5; v90m_x2 x2; v90m_qc qc; v90m_data_end de; v90m_negotiation ng;
    memset(&st, 0, sizeof st); v90m_get_state(m, &st);
    open_(w, "state", '{');
    j_int(w, "connected", st.connected); j_int(w, "moving", st.moving); j_int(w, "retraining", st.retraining);
    j_str(w, "modulation", v90m_conn_name(st.modulation));
    j_int(w, "tx_bps", st.tx_bps); j_int(w, "rx_bps", st.rx_bps);
    j_int(w, "used_v8", st.used_v8); j_int(w, "odp_bypass", st.odp_bypass); j_int(w, "end", (long)st.end);
    close_(w, '}');

    memset(&sx, 0, sizeof sx); v90m_get_stats(m, &sx);
    open_(w, "stats", '{');
    j_str(w, "modulation", v90m_conn_name(sx.modulation));
    j_int(w, "tx_bps", sx.tx_bps); j_int(w, "rx_bps", sx.rx_bps); j_int(w, "snr_db10", sx.snr_db10);
    j_int(w, "rtd", sx.rtd); j_int(w, "echo_delay", sx.echo_delay);
    j_u32(w, "retrains", sx.retrains); j_u32(w, "renegotiations", sx.renegotiations); j_u32(w, "reversals", sx.reversals);
    close_(w, '}');
    j_int(w, "mp_snr_db10", v90m_get_mp_snr(m));

    memset(&dg, 0, sizeof dg); v90m_get_diag(m, &dg);
    open_(w, "diag", '{');
    j_int(w, "error", dg.error); j_str(w, "error_name", v90m_err_name(dg.error));
    j_str(w, "phase", v90m_phase_name(dg.phase)); j_str(w, "selected", v90m_conn_name(dg.selected));
    j_int(w, "data_reached", dg.data_reached); j_int(w, "sd_phase48", dg.sd_phase48);
    close_(w, '}');
    j_str(w, "conn", v90m_conn_name(v90m_get_conn(m)));

    memset(&vc, 0, sizeof vc); v90m_get_v34_cap(m, &vc);
    open_(w, "v34_cap", '{');
    j_int(w, "proj_bps", vc.proj_bps); j_int(w, "ask_bps", vc.ask_bps); j_int(w, "capped", vc.capped);
    close_(w, '}');

    memset(&rs, 0, sizeof rs); v90m_get_restarts(m, &rs);
    open_(w, "restarts", '{');
    j_u32(w, "reneg_ours", rs.reneg_ours); j_u32(w, "reneg_far", rs.reneg_far);
    j_u32(w, "retrain_ours", rs.retrain_ours); j_u32(w, "retrain_far", rs.retrain_far);
    j_u32(w, "retrain_host", rs.retrain_host); j_str(w, "last", v90m_cause_name(rs.last));
    j_int(w, "last_retrain", rs.last_retrain); j_u32(w, "last_ms", rs.last_ms);
    close_(w, '}');

    memset(&k5, 0, sizeof k5); v90m_get_k56(m, &k5);
    open_(w, "k56", '{');
    j_int(w, "offered", k5.offered); j_int(w, "exchanged", k5.exchanged); j_int(w, "chosen", k5.chosen);
    j_int(w, "declined", k5.declined); j_int(w, "agreed", k5.agreed); j_int(w, "profile", k5.profile);
    j_int(w, "law", k5.law); j_int(w, "trn1b", k5.trn1b); j_int(w, "js_words", k5.js_words);
    close_(w, '}');

    memset(&x2, 0, sizeof x2); v90m_get_x2(m, &x2);
    open_(w, "x2", '{');
    j_int(w, "offered", x2.offered); j_int(w, "law", x2.law); j_int(w, "marker", x2.marker);
    j_int(w, "retrains_far", x2.retrains_far); j_int(w, "retrains_ours", x2.retrains_ours);
    j_hex(w, "rec_w0", x2.rec_w0, 4); j_hex(w, "rec_w1", x2.rec_w1, 4);
    j_int(w, "asked_index", x2.asked_index); j_int(w, "cap_ignored", x2.cap_ignored); j_int(w, "up_bps", x2.up_bps);
    close_(w, '}');

    memset(&qc, 0, sizeof qc); v90m_get_qc(m, &qc);
    open_(w, "qc", '{');
    j_int(w, "heard", qc.heard); j_int(w, "uqts", qc.uqts); j_int(w, "lapm", qc.lapm);
    j_int(w, "accepted", qc.accepted); j_int(w, "level_db10", qc.level_db10); j_int(w, "toneq_ms", qc.toneq_ms);
    j_int(w, "fallback", qc.fallback); j_int(w, "bypass", qc.bypass); j_int(w, "short_p2", qc.short_p2);
    j_int(w, "v8bis_ack", qc.v8bis_ack);
    close_(w, '}');

    memset(&de, 0, sizeof de); v90m_get_data_end(m, &de);
    open_(w, "data_end", '{');
    j_str(w, "check", v90m_stop_name(de.check)); j_str(w, "stage", v90m_stage_name(de.stage));
    j_str(w, "retrain_phase", v90m_phase_name(de.retrain_phase));
    j_int(w, "reneg_far", de.reneg_far); j_int(w, "reneg_ms", de.reneg_ms);
    j_int(w, "tx_again", de.tx_again); j_int(w, "rx_again", de.rx_again);
    j_int(w, "far_ask_bps", de.far_ask_bps); j_int(w, "our_rx_bps", de.our_rx_bps);
    j_int(w, "snr_db10", de.snr_db10); j_int(w, "level_db10", de.level_db10); j_int(w, "quiet_ms", de.quiet_ms);
    j_bool(w, "b1_stop", de.check == V90M_STOP_B1);
    close_(w, '}');

    memset(&ng, 0, sizeof ng); v90m_get_negotiation(m, &ng);
    open_(w, "negotiation", '{');
    j_int(w, "far_menu", ng.far_menu);
    j_hex(w, "cm_modes", ng.cm_modes, 4); j_hex(w, "cm_pcm", ng.cm_pcm, 2);
    j_hex(w, "jm_modes", ng.jm_modes, 4); j_hex(w, "jm_pcm", ng.jm_pcm, 2);
    j_str(w, "trying", v90m_conn_name(ng.trying)); j_str(w, "basis", v90m_basis_name(ng.basis));
    close_(w, '}');
}

/* modem's versioned getters, each by its size, but for Phase 2 */
static void modem_versioned(jw_t *w, const v90m_t *m)
{
    v90m_step sp; v90m_echo ec; v90m_vfc vf; v90m_vfc_start vs; v90m_status su;
    int r;
    size_t got;
    /* the versioned ones, each by its size */
    memset(&sp, 0, sizeof sp); r = v90m_get_step(m, &sp, sizeof sp); got = r < 0 ? 0 : sp.size;
    open_(w, "step", '{');
    j_int(w, "result", r);
    if (FILLED(got, v90m_step, step)) j_str(w, "step", v90m_conn_name(sp.step)); else j_null(w, "step");
    S_INT(w, got, v90m_step, sp, step_ms);
    S_INT(w, got, v90m_step, sp, ans_ms);
    close_(w, '}');

    memset(&ec, 0, sizeof ec); r = v90m_get_echo(m, &ec, sizeof ec); got = r < 0 ? 0 : ec.size;
    open_(w, "echo", '{');
    j_int(w, "result", r);
    S_INT(w, got, v90m_echo, ec, valid); S_INT(w, got, v90m_echo, ec, in_db10); S_INT(w, got, v90m_echo, ec, res_db10);
    S_INT(w, got, v90m_echo, ec, near_delay); S_INT(w, got, v90m_echo, ec, near_peak); S_INT(w, got, v90m_echo, ec, near_loss_db10);
    S_INT(w, got, v90m_echo, ec, far_delay); S_INT(w, got, v90m_echo, ec, far_peak); S_INT(w, got, v90m_echo, ec, far_loss_db10);
    close_(w, '}');

    memset(&vf, 0, sizeof vf); r = v90m_get_vfc(m, &vf, sizeof vf);
    memset(&vs, 0, sizeof vs);
    { int result = v90m_get_vfc_start(m, &vs, sizeof vs); vfc_snapshot(w, vf, r, vs, result); }

    /* v90m_get_status: its members past the plain getters' (the symbol
     * rates and the host's line events); the rest is above */
    memset(&su, 0, sizeof su); r = v90m_get_status(m, &su, sizeof su); got = r < 0 ? 0 : su.size;
    open_(w, "status", '{');
    j_int(w, "result", r);
    S_INT(w, got, v90m_status, su, tx_sym_rate); S_INT(w, got, v90m_status, su, rx_sym_rate);
    if (FILLED(got, v90m_status, line)) {
        open_(w, "line", '{');
        j_u32(w, "gaps_host", su.line.gaps_host); j_u32(w, "slips_host", su.line.slips_host); j_u32(w, "hints", su.line.hints);
        close_(w, '}');
    } else j_null(w, "line");
    close_(w, '}');
}

/* modem's V.90 / V.92 Phase 2 */
static void modem_phase2(jw_t *w, const v90m_t *m)
{
    v90m_phase2_t p2;
    int r, i;
    size_t got;
    /* V.90 / V.92 Phase 2 (INFO0, INFO1d, INFO1a, the probing, MP and CP);
     * a pure V.34 call has none (V90M_ESTATE) */
    memset(&p2, 0, sizeof p2); r = v90m_get_phase2(m, &p2, sizeof p2); got = r < 0 ? 0 : p2.size;
    open_(w, "phase2", '{');
    j_int(w, "result", r);
    if (r >= 0) {
        S_INT(w, got, v90m_phase2_t, p2, mode); S_INT(w, got, v90m_phase2_t, p2, short_p2); S_INT(w, got, v90m_phase2_t, p2, info0_exchanged);
        if (FILLED(got, v90m_phase2_t, ours)) j_hex(w, "info0_ours", p2.ours.bits, 8); else j_null(w, "info0_ours");
        if (FILLED(got, v90m_phase2_t, peer)) j_hex(w, "info0_peer", p2.peer.bits, 8); else j_null(w, "info0_peer");
        if (FILLED(got, v90m_phase2_t, info1d)) {
            open_(w, "info1d", '[');
            for (i = 0; i < 6; i++) {
                open_(w, NULL, '{');
                j_int(w, "max_rate", p2.info1d[i].max_rate); j_int(w, "hi_carrier", p2.info1d[i].hi_carrier);
                j_int(w, "preemph", p2.info1d[i].preemph);
                close_(w, '}');
            }
            close_(w, ']');
        } else j_null(w, "info1d");
        S_INT(w, got, v90m_phase2_t, p2, info1d_min_pwr_red); S_INT(w, got, v90m_phase2_t, p2, info1d_add_pwr_red);
        S_INT(w, got, v90m_phase2_t, p2, info1d_freq_off); S_INT(w, got, v90m_phase2_t, p2, info1d_table17);
        S_INT(w, got, v90m_phase2_t, p2, info1d_pcm_up);
        S_INT(w, got, v90m_phase2_t, p2, up_sr); S_INT(w, got, v90m_phase2_t, p2, up_sym_rate);
        S_INT(w, got, v90m_phase2_t, p2, up_hi_carrier); S_INT(w, got, v90m_phase2_t, p2, up_preemph);
        S_INT(w, got, v90m_phase2_t, p2, up_max_rate); S_INT(w, got, v90m_phase2_t, p2, down_sr);
        S_INT(w, got, v90m_phase2_t, p2, info1a_hi_carrier); S_INT(w, got, v90m_phase2_t, p2, info1a_preemph);
        S_INT(w, got, v90m_phase2_t, p2, info1a_max_rate); S_INT(w, got, v90m_phase2_t, p2, info1a_md_len);
        S_INT(w, got, v90m_phase2_t, p2, info1a_uinfo); S_INT(w, got, v90m_phase2_t, p2, info1a_freq_off);
        S_INT(w, got, v90m_phase2_t, p2, probed); S_INT(w, got, v90m_phase2_t, p2, tilt_valid); S_INT(w, got, v90m_phase2_t, p2, tilt_db10);
        S_INT(w, got, v90m_phase2_t, p2, build_tilt_db10); S_INT(w, got, v90m_phase2_t, p2, build_force3429);
        S_INT(w, got, v90m_phase2_t, p2, up_bps); S_INT(w, got, v90m_phase2_t, p2, down_bps);
        S_INT(w, got, v90m_phase2_t, p2, mp_up_max_bps); S_HEX(w, got, v90m_phase2_t, p2, mp_up_rates, 4);
        S_HEX(w, got, v90m_phase2_t, p2, cp_up_rates, 4); S_INT(w, got, v90m_phase2_t, p2, cp_down_bps);
        S_INT(w, got, v90m_phase2_t, p2, b1u_fit); S_INT(w, got, v90m_phase2_t, p2, build_b1u_min);
    }
    close_(w, '}');
}

/* every getter of libv90modem 0.8.16 about the call */
static void modem(jw_t *w, const srv_t *s)
{
    const v90m_t *m = s->dce.away ? NULL : s->dce.line.modem;      /* told when the call is over */

    open_(w, "modem", '{');
    if (!m) { close_(w, '}'); return; }
#ifdef V90M_HAS_V32_START
    if (s->v32_count) {
        j_u32(w, "v32_dropped", s->v32_dropped);
        open_(w, "v32_start", '[');
        for (unsigned i = 0; i < s->v32_count; i++) {
            const v90m_v32_start *v = &s->v32_log[i].state;
            open_(w, NULL, '{');
            j_u32(w, "sample", s->v32_log[i].sample);
            j_int(w, "waiting", v->waiting); j_int(w, "receiver", v->receiver);
            j_int(w, "turnaround", v->turnaround); j_int(w, "rate_word", v->rate_word);
            j_int(w, "repeats", v->repeats); j_int(w, "e_word", v->e_word);
            close_(w, '}');
        }
        close_(w, ']');
    }
#endif
    modem_plain(w, m);
    modem_versioned(w, m);
    modem_phase2(w, m);
    /* what libv90modem does not give: V.34's MP (received and sent),
     * its trellis, nonlinear coding and precoding, and V.34's own Phase 2
     * (carriers, pre-emphasis) outside the V.90 / V.92 one above */
    j_str(w, "not_exposed", "V.34 MP received and sent (trellis, nonlinear coding, precoding), V.34 Phase 2 "
                            "INFO0 and INFO1 (carriers, pre-emphasis) of a pure V.34 call. libv90modem has "
                            "no getter for them");
    close_(w, '}');
}

/* error control as it was agreed (the link's parameters, not its traffic) */
static void error_control(jw_t *w, const srv_t *s)
{
    v90m_ec_status e;
    if (!dce_now(&s->dce)->v42_on) { j_null(w, "error_control"); return; }
    memset(&e, 0, sizeof e);
    (void)dce_ec_status(&s->dce, &e);
    open_(w, "error_control", '{');
    j_str(w, "protocol", e.protocol == V90M_EC_PROTO_LAPM ? "lapm" : e.protocol == V90M_EC_PROTO_MNP ? "mnp"
                         : e.protocol == V90M_EC_PROTO_ASYNC ? "async" : "none");
    j_int(w, "state", e.state); j_int(w, "reason", e.reason);
    j_int(w, "k_tx", e.k_tx); j_int(w, "k_rx", e.k_rx); j_int(w, "n401_tx", e.n401_tx); j_int(w, "n401_rx", e.n401_rx);
    j_str(w, "compression", e.comp_alg == V90M_EC_COMP_V42BIS ? "v42bis" : e.comp_alg == V90M_EC_COMP_V44 ? "v44"
                            : e.comp_alg == V90M_EC_COMP_MNP5 ? "mnp5" : "none");
    j_int(w, "comp_tx", e.comp_tx); j_int(w, "comp_rx", e.comp_rx); j_int(w, "fcs32", e.fcs32);
    j_int(w, "mnp_framing", e.mnp_framing); j_int(w, "mnp_opt", e.mnp_opt); j_int(w, "mnp_streamlined", e.mnp_streamlined);
    j_int(w, "hst", e.hst); j_hex(w, "hst_rates", (uint64_t)(unsigned)e.hst_rates, 4); j_int(w, "hst_back300", e.hst_back300);
    j_int(w, "peer_ld_reason", e.peer_ld_reason);
    close_(w, '}');
}

int diagjson_build(const srv_t *s, int port, const diagcap_t *r, char *buf, size_t cap)
{
    sbuf_t b;
    jw_t w;
    const st_call_t *c = status_call(&s->status, 0);
    memset(&w, 0, sizeof w);
    sb_init(&b, buf, cap);
    w.b = &b;
    open_(&w, NULL, '{');
    j_str(&w, "kind", r->full_limit ? "v90d full call recording" : "v90d start-up recording");
    j_int(&w, "version", 1);
    j_str(&w, "firmware", V90D_VERSION);
    j_int(&w, "port", port);
    recording(&w, r);
    setup(&w, s);
    /* the call's own log, as the Call Log page exports it (no number dialed) */
    key(&w, "call");
    if (c) {
        int n = status_call_json_private(c, port, b.p + b.len, b.cap - b.len);
        if (n < 0) b.ovf = 1; else b.len += (size_t)n;
    } else sb_puts(&b, "null");
    open_(&w, "end", '{');
    j_str(&w, "reason", dce_end_name(s->ds.end_reason));
    j_u32(&w, "connect_ms", dce_now(&s->dce)->connect_ms);
    j_u32(&w, "call_ms", dce_now(&s->dce)->call_ms);
    close_(&w, '}');
    modem(&w, s);
    error_control(&w, s);
    decisions(&w, r);
    j_str(&w, "submission_mode", r->automatic ? "automatic" : "manual");
    /* Reserve room for closing delimiters and the truncation flag. Drop
     * oldest events first so the reason for failure survives a full log. */
    {
        unsigned first = r->log_count > DIAGCAP_LOG_LINES ? r->log_count - DIAGCAP_LOG_LINES : 0;
        size_t start = b.len;
        for (;;) {
            unsigned i;
            b.len = start;
            open_(&w, "system_log", '[');
            for (i = first; i < r->log_count; i++) {
                sep(&w);
                str(&b, r->system_log[i % DIAGCAP_LOG_LINES]);
            }
            close_(&w, ']');
            j_bool(&w, "system_log_truncated", first != 0);
            if ((!b.ovf && b.len + 2 <= cap) || first == r->log_count) break;
            b.ovf = 0;
            first++;
        }
    }
    close_(&w, '}');
    return sb_end(&b);
}
