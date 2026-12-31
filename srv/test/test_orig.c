/* The server's bench mode where the box calls (srv_set_originate): a modem
 * on the port goes off hook as if told ATA, and the box's calling modem
 * reaches V.22bis with it. The far end is libv90modem's answering modem over
 * its 2-wire line model. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "srv.h"
#include "v90modem_priv.h"
#include "v32line.h"
#include "v14.h"

#define FS 8000
#define MS(ms) ((long)(ms) * FS / 1000)

static srv_t S;
static answer_t A;
static v14_t dte;
static void lan_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }
static int16_t clip(double x) { long q = lrint(x); return (int16_t)(q > 32767 ? 32767 : q < -32768 ? -32768 : q); }
static double peer(void *u, double rx) { (void)u; return answer_tick(&A, clip(rx)); }

/* one call: the far modem offers `modes`; returns the box's status modulation */
static void call(unsigned modes, int want_st, int want_ans, const char *what)
{
    static v32line_t L;
    v32line_cfg lc; cfg_t c; answer_cfg ac;
    int16_t rx = 0; long n, connected_at = -1, first_sound = -1;
    memset(&lc, 0, sizeof lc);
    lc.mulaw = 1; lc.seed = 9; lc.delay = 80; lc.loss_db = 6;
    lc.near_db = 15; lc.far_db = 20; lc.c_near_db = 15; lc.c_far_db = 20;
    lc.noise_a_dbm0 = lc.noise_c_dbm0 = -50;
    v32line_init(&L, &lc);
    cfg_default(&c);
    memset(&S, 0, sizeof S);
    srv_init(&S, &c, 3, lan_rx, NULL);
    srv_set_originate(&S, 1);
    v14_init(&dte);
    memset(&ac, 0, sizeof ac);
    ac.level = 3000; ac.modes = modes; ac.getbit = v14_getbit; ac.putbit = v14_putbit; ac.user = &dte;
    answer_init(&A, &ac);

    for (n = 0; n < MS(30000); n++) {
        uint8_t tx = srv_tick_lin(&S, 1, rx);              /* the modem is off hook from the start */
        int16_t lin = v90m_g711_decode(0, tx);
        if (first_sound < 0 && lin != 0) first_sound = n;
        rx = v32line_tick(&L, lin, peer, NULL);
        if (connected_at < 0 && S.status.line == ST_LINE_CONNECTED) connected_at = n;
        if (connected_at >= 0 && n > connected_at + MS(500)) break;
    }
    printf("  %s: first sound from the box at %.2f s (after the answerer's ANSam), connected at %.2f s, "
           "modulation %d, %u / %u bit/s; the answerer: %d, modulation %d\n", what, first_sound / (double)FS, connected_at / (double)FS,
           S.status.modulation, S.status.down_bps, S.status.up_bps, A.connected, A.modulation);
    CHECK(first_sound > MS(300));                           /* no dial tone */
    CHECK(connected_at > 0);
    CHECK_EQ_I(S.status.modulation, want_st);
    CHECK_EQ_I(A.connected, 1);
    CHECK_EQ_I(A.modulation, want_ans);
    CHECK_EQ_I(A.used_v8, 1);
}

/* terbo = on, the box calling: it offers V.32terbo too. The far end is
 * libv90modem's answerer (public API, V.32bis and terbo, no V.34), back to
 * back; want = the rate both ways. v32: the answerer made a V.32 modem as
 * its V.32 start-up begins (V.32's rate signals: 4800 and 9600). From
 * libv90modem 0.8.14 the box names the call as it is (v90m_get_conn):
 * V.32terbo above 14400, V.32 for a V.32 modem, else V.32bis; the
 * modem's own modulation stays V.32bis for all three. */
static v90m_async_t *ta;
static int  t_get(void *u) { (void)u; return v90m_async_getbit(ta); }
static void t_put(void *u, int b) { (void)u; v90m_async_putbit(ta, b); }
static void terbo_call(int terbo, int v32, int want)
{
    cfg_t c; v90m_cfg ac; v90m_t *am; int err, made_v32 = 0;
    int16_t rx = 0, atx = 0; long n, connected_at = -1;
    st_neg_t g;
    static status_t st;
    static char text[8192];
    const status_t *only[STATUS_PORTS] = { &st, NULL, NULL };
    st_call_t h;
    int want_st = v32 ? ST_MOD_V32 : want > 14400 ? ST_MOD_V32TERBO : ST_MOD_V32BIS;
    const char *want_name = v32 ? "V.32" : want > 14400 ? "V.32terbo" : "V.32bis";
    cfg_default(&c);
    if (terbo) c.opts |= CFG_OPT(CFG_OPT_TERBO);
    memset(&S, 0, sizeof S);
    srv_init(&S, &c, 3, lan_rx, NULL);
    srv_set_originate(&S, 1);
    ta = v90m_async_create(&err);
    v90m_cfg_default(&ac);
    ac.role = V90M_ROLE_ANSWER;
    ac.modulations = V90M_MOD_V32BIS | V90M_MOD_V32TERBO | V90M_MOD_V22 | V90M_MOD_V21;
    ac.getbit = t_get; ac.putbit = t_put;
    am = v90m_create(&ac, &err);
    CHECK(am != NULL && ta != NULL);
    if (!am || !ta) return;
    for (n = 0; n < MS(30000); n++) {
        uint8_t tx = srv_tick_lin(&S, 1, rx);
        int16_t lin = v90m_g711_decode(0, tx);
        if (v32 && !made_v32 && v90m__answer(am)->phase == ANS_V32) { v32_set_v32(&v90m__answer(am)->u.v32); made_v32 = 1; }
        v90m_process_linear(am, &lin, &atx, 1);
        rx = atx;
        if (connected_at < 0 && S.status.line == ST_LINE_CONNECTED) connected_at = n;
        if (connected_at >= 0 && n > connected_at + MS(500)) break;
    }
    printf("  terbo = %s, calling a %s answerer: offered %s, connected at %.2f s, modulation %d (the modem's %s, named %s), %u / %u bit/s\n",
           terbo ? "on" : "off", v32 ? "V.32" : "terbo", S.dce.cfg.modulations & V90M_MOD_V32TERBO ? "terbo" : "no terbo",
           connected_at / (double)FS, S.status.modulation, v90m_conn_name((v90m_conn)S.ds.modulation),
           v90m_conn_name((v90m_conn)S.ds.conn), S.status.down_bps, S.status.up_bps);
    CHECK_EQ_I((int)(S.dce.cfg.modulations & V90M_MOD_V32TERBO), terbo ? (int)V90M_MOD_V32TERBO : 0);
    CHECK_EQ_I(made_v32, v32);
    CHECK(connected_at > 0);
    CHECK_EQ_I(S.status.modulation, want_st);
    CHECK_EQ_I(S.ds.modulation, V90M_CONN_V32BIS);
    CHECK_EQ_I(S.ds.conn, v32 ? V90M_CONN_V32 : want > 14400 ? V90M_CONN_V32TERBO : V90M_CONN_V32BIS);
    CHECK_EQ_I((int)S.status.down_bps, want); CHECK_EQ_I((int)S.status.up_bps, want);
    /* the page and status.json, live */
    CHECK(status_render_json(&S.status, text, sizeof text) > 0);
    CHECK(strstr(text, v32 ? "\"modulation\":\"v32\"," : want > 14400 ? "\"modulation\":\"v32terbo\"," : "\"modulation\":\"v32bis\",") != NULL);
    CHECK(strstr(text, "\"step\":null,") != NULL);     /* calling: no step */
    /* the call's log: chosen, and the timeline, by its name */
    memset(&h, 0, sizeof h);
    h.outgoing = 1; h.tel_result = ST_TEL_DIALED; h.modulation = S.status.modulation;
    h.down_bps = S.status.down_bps; h.up_bps = S.status.up_bps;
    srv_neg_record(&S.dce, srv_offered_of(S.dce.cfg.modulations), &h.neg);
    g = h.neg;
    CHECK(g.modulation && strcmp(g.modulation, want_name) == 0);
    CHECK(g.step.name == NULL);
    status_init(&st);
    status_add_call(&st, &h);
    CHECK(status_render_call_log(only, 1, 1, 0, text, sizeof text) > 0);
    if (v32 && terbo) printf("%s", strstr(text, "Furthest stage") ? strstr(text, "Furthest stage") : text);
    {
        char want_line[64];
        snprintf(want_line, sizeof want_line, "\nModulation chosen: %s\n", want_name);
        CHECK(strstr(text, want_line) != NULL);
        snprintf(want_line, sizeof want_line, ", modulation %s, ", want_name);
        CHECK(strstr(text, want_line) != NULL);
        /* no line of the timeline calls it V.32bis any more, and none says
         * it was on V.32bis's start-up */
        if (strcmp(want_name, "V.32bis")) CHECK(strstr(text, ", modulation V.32bis,") == NULL && strstr(text, " on V.32bis (") == NULL);
    }
    CHECK(status_render_calls(only, text, sizeof text) > 0);
    {
        char want_row[160];
        snprintf(want_row, sizeof want_row, "dialed, %d / %d bit/s\">%s<br><small>%d / %d</small></td>", want, want, want_name, want, want);
        CHECK(strstr(text, want_row) != NULL);
    }
    v90m_destroy(am); v90m_async_destroy(ta);
}

/* the calling mask with the port's switches: vfc, terbo, hst (each in it
 * with its switch on, nothing else changed); returns .modulations, and the
 * options in *opts */
static uint32_t orig_mask(unsigned opts_on, int hst, uint32_t mods, uint32_t *opts)
{
    cfg_t c; long n; int16_t rx = 0;
    cfg_default(&c);
    c.opts |= opts_on; c.hst = hst;
    if (mods) c.modulations = mods;
    memset(&S, 0, sizeof S);
    srv_init(&S, &c, 3, lan_rx, NULL);
    srv_set_originate(&S, 1);
    for (n = 0; n < MS(5000) && !S.dce.cfg.originate; n++) (void)srv_tick_lin(&S, 1, rx);
    CHECK_EQ_I(S.dce.cfg.originate, 1);
    if (opts) *opts = S.dce.cfg.options;
    return S.dce.cfg.modulations;
}
static void test_orig_masks(void)
{
    uint32_t o, off = orig_mask(0, 0, 0, NULL), m;
    m = orig_mask(CFG_OPT(CFG_OPT_VFC), 0, 0, NULL);
    CHECK_EQ_I((int)m, (int)(off | V90M_MOD_VFC));
    m = orig_mask(CFG_OPT(CFG_OPT_TERBO), 0, 0, NULL);
    CHECK_EQ_I((int)m, (int)(off | V90M_MOD_V32TERBO));
    /* HST calling: with MNP on and the endpoint linked; no HST_XID (answering's) */
    m = orig_mask(0, 1, 0, &o);
    CHECK_EQ_I((int)m, (int)(off | V90M_MOD_HST));
    CHECK_EQ_I(S.dce.cfg.v42.mnp.enable, 1);
    CHECK_EQ_I((int)(o & V90M_OPT_HST_XID), 0);
    /* without V.22 the modem would refuse it: not offered */
    m = orig_mask(0, 1, CFG_MOD_V34 | CFG_MOD_V32BIS | CFG_MOD_V21, NULL);
    CHECK_EQ_I((int)(m & V90M_MOD_HST), 0);
    CHECK_EQ_I(S.dce.cfg.v42.mnp.enable, 0);
    /* the calling-only options reach the calling modem */
    m = orig_mask(CFG_OPT(CFG_OPT_V90_SLIP) | CFG_OPT(CFG_OPT_CLICK_RENEG), 0, 0, &o);
    CHECK_EQ_I((int)m, (int)off);
    CHECK_EQ_I((int)(o & (V90M_OPT_V90_SLIP_REPAIR | V90M_OPT_CLICK_RENEG)), (int)(V90M_OPT_V90_SLIP_REPAIR | V90M_OPT_CLICK_RENEG));
    printf("  calling masks: %08x; vfc, terbo, hst each add its bit\n", off);
}

/* the box calls an answerer with V.90 (V.92 too) as the analogue modem, or
 * V.34 alone: what it offers, its rates each way, and how the page, the
 * log and the JSON name them. A digital line, the far end dce answering */
static size_t far_n;
static void far_rx(void *ctx, const uint8_t *o, size_t n) { (void)ctx; (void)o; far_n += n; }
static void pcm_call(int v92, unsigned answers, int alaw, int want, const char *name)
{
    static dce_t F;
    static char text[8192];
    const status_t *only[STATUS_PORTS] = { &S.status, NULL, NULL };
    int pcm = want != ST_MOD_V34, down, up, ec_at_connect = -1;
    dce_cfg_t fc; cfg_t c; const st_call_t *h; char line[96];
    int16_t rx = 0; uint8_t cw; long n, connected_at = -1;
    cfg_default(&c);
    c.v92 = v92; if (alaw) c.law = CFG_LAW_ALAW;
    memset(&S, 0, sizeof S); memset(&F, 0, sizeof F);
    srv_init(&S, &c, 3, lan_rx, NULL);
    /* the analogue modem rounds what it sends to G.711 values, so V.92 is not received as from a linear codec */
    srv_set_rx_linear(&S, want != ST_MOD_V92);
    srv_set_originate(&S, 1);
    dce_cfg_default(&fc);
    fc.modulations = answers; fc.alaw = alaw; fc.raw_rx = far_rx; fc.raw_ec = 1;
    dce_init(&F, &fc);
    if (answers & V90M_MOD_V90) CHECK_EQ_I(v90m_set_v90_sides(F.line.modem, V90M_V90_ANALOG), V90M_OK);
    /* on for 2 s: the status is a second's, V.42 may still be starting in the first */
    for (n = 0; n < MS(40000) && (connected_at < 0 || n < connected_at + MS(2000)); n++) {
        uint8_t tx = srv_tick_lin(&S, 1, rx);
        if (!dce_tick_lin(&F, v90m_g711_decode(alaw, tx), &cw)) break;
        rx = v90m_g711_decode(alaw, cw);
        if (connected_at < 0 && S.status.line == ST_LINE_CONNECTED) { connected_at = n; ec_at_connect = S.ds.error_control; }
    }
    down = (int)S.status.down_bps; up = (int)S.status.up_bps;
    printf("  %s, %s: the box called, connected at %.2f s, down %d, up %d bit/s, error control then %d\n", name, alaw ? "A-law" : "mu-law",
           connected_at / (double)FS, down, up, ec_at_connect);
    CHECK(connected_at > 0);
    CHECK_EQ_I(S.dce.cfg.originate, 1); CHECK_EQ_I(S.dce.cfg.alaw, alaw);
    CHECK((S.dce.cfg.modulations & V90M_MOD_V90) != 0);
    CHECK_EQ_I((S.dce.cfg.modulations & V90M_MOD_V92) != 0, v92);
    CHECK_EQ_I(S.status.modulation, want);
    CHECK_EQ_I(down, F.line.now.rx_bitrate); CHECK_EQ_I(up, F.line.now.bitrate);
    CHECK_EQ_I(S.ds.error_control, 1);
    if (pcm) { CHECK(down > 33600); CHECK(down > up); }
    CHECK(status_render_json(&S.status, text, sizeof text) > 0);
    snprintf(line, sizeof line, "\"down_bps\":%d,\"up_bps\":%d,", down, up);
    CHECK(strstr(text, line) != NULL);
    CHECK(strstr(text, want == ST_MOD_V92 ? "\"modulation\":\"v92\"," : pcm ? "\"modulation\":\"v90\"," : "\"modulation\":\"v34\",") != NULL);
    /* hung up at the far end: the record the server keeps */
    for (n = 0; n < MS(2000); n++) srv_tick_lin(&S, 0, 0);
    h = status_call(&S.status, 0);
    CHECK(h != NULL);
    if (!h) return;
    CHECK_EQ_I(h->modulation, want);
    CHECK_EQ_I((int)h->down_bps, down); CHECK_EQ_I((int)h->up_bps, up);
    CHECK(status_render_call_log(only, 1, 1, 0, text, sizeof text) > 0);
    snprintf(line, sizeof line, "\nModulation chosen: %s\n", name);
    CHECK(strstr(text, line) != NULL);
    CHECK_EQ_I(h->neg.cm_pcm, V90M_V8_PCM_DIGITAL); CHECK_EQ_I(h->neg.jm_pcm, pcm ? V90M_V8_PCM_ANALOG : 0);
    CHECK(status_render_calls(only, text, sizeof text) > 0);
    snprintf(line, sizeof line, ">%s<br><small>%d / %d</small>", name, down, up);
    CHECK(strstr(text, line) != NULL);
}

int main(void)
{
    const unsigned v34 = V90M_MOD_V34 | V90M_MOD_V22, v90 = v34 | V90M_MOD_V90;
    test_orig_masks();
    call(V8_MOD_V22 | V8_MOD_V21, ST_MOD_V22BIS, ANS_MOD_V22BIS, "a V.22bis answerer");
    call(V8_MOD_V34 | V8_MOD_V32 | V8_MOD_V22 | V8_MOD_V21, ST_MOD_V34, ANS_MOD_V34, "a V.34 answerer");
    terbo_call(1, 0, 19200);
    terbo_call(0, 0, 14400);
    terbo_call(1, 1, 9600);         /* (libv90modem 0.8.14) a V.32 modem: V.32, terbo offered or not */
    terbo_call(0, 1, 9600);
    pcm_call(0, v90, 0, ST_MOD_V90, "V.90");
    pcm_call(0, v90, 1, ST_MOD_V90, "V.90");
    pcm_call(1, v90 | V90M_MOD_V92, 0, ST_MOD_V92, "V.92");
    pcm_call(1, v90 | V90M_MOD_V92, 1, ST_MOD_V92, "V.92");
    pcm_call(1, v34, 0, ST_MOD_V34, "V.34");
    pcm_call(1, v34, 1, ST_MOD_V34, "V.34");
    T_REPORT("srv_orig");
}
