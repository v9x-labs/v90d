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
 * back; want = the rate both ways */
static v90m_async_t *ta;
static int  t_get(void *u) { (void)u; return v90m_async_getbit(ta); }
static void t_put(void *u, int b) { (void)u; v90m_async_putbit(ta, b); }
static void terbo_call(int terbo, int want)
{
    cfg_t c; v90m_cfg ac; v90m_t *am; int err;
    int16_t rx = 0, atx = 0; long n, connected_at = -1;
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
        v90m_process_linear(am, &lin, &atx, 1);
        rx = atx;
        if (connected_at < 0 && S.status.line == ST_LINE_CONNECTED) connected_at = n;
        if (connected_at >= 0 && n > connected_at + MS(500)) break;
    }
    printf("  terbo = %s, calling a terbo answerer: offered %s, connected at %.2f s, modulation %d, %u / %u bit/s\n",
           terbo ? "on" : "off", S.dce.cfg.modulations & V90M_MOD_V32TERBO ? "terbo" : "no terbo", connected_at / (double)FS,
           S.status.modulation, S.status.down_bps, S.status.up_bps);
    CHECK_EQ_I((int)(S.dce.cfg.modulations & V90M_MOD_V32TERBO), terbo ? (int)V90M_MOD_V32TERBO : 0);
    CHECK(connected_at > 0);
    CHECK_EQ_I(S.status.modulation, ST_MOD_V32BIS);
    CHECK_EQ_I((int)S.status.down_bps, want); CHECK_EQ_I((int)S.status.up_bps, want);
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

int main(void)
{
    test_orig_masks();
    call(V8_MOD_V22 | V8_MOD_V21, ST_MOD_V22BIS, ANS_MOD_V22BIS, "a V.22bis answerer");
    call(V8_MOD_V34 | V8_MOD_V32 | V8_MOD_V22 | V8_MOD_V21, ST_MOD_V34, ANS_MOD_V34, "a V.34 answerer");
    terbo_call(1, 19200);
    terbo_call(0, 14400);
    T_REPORT("srv_orig");
}
