/* dce in the calling role (dce_cfg_t.originate, the box's bench mode)
 * against dce answering, both carrying octets with V.42 error control
 * (raw_rx with raw_ec), over a 2-wire line (libv90modem's sim/v32line). */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "dce.h"
#include "v90modem_priv.h"
#include "v32line.h"

#define FS 8000
#define MS(ms) ((long)(ms) * FS / 1000)

typedef struct { uint8_t got[512]; size_t n; } sink_t;
static sink_t s_orig, s_ans;
static void rx_orig(void *ctx, const uint8_t *o, size_t n) { (void)ctx; if (s_orig.n + n <= sizeof s_orig.got) { memcpy(s_orig.got + s_orig.n, o, n); s_orig.n += n; } }
static void rx_ans(void *ctx, const uint8_t *o, size_t n) { (void)ctx; if (s_ans.n + n <= sizeof s_ans.got) { memcpy(s_ans.got + s_ans.n, o, n); s_ans.n += n; } }
static sink_t s_twin;
static void rx_twin(void *ctx, const uint8_t *o, size_t n) { (void)ctx; if (s_twin.n + n <= sizeof s_twin.got) { memcpy(s_twin.got + s_twin.n, o, n); s_twin.n += n; } }

static dce_t O, A;
/* the twin: answering as A does, made by dce_init_zeroed in memory that
 * was all 0, fed what A is fed; it must send what A sends, every sample */
static dce_t Z;
static int twin, z_alive, z_differs;
static int16_t clip(double x) { long q = lrint(x); return (int16_t)(q > 32767 ? 32767 : q < -32768 ? -32768 : q); }
static int a_alive = 1;
static double peer(void *u, double rx)
{
    int16_t tx = 0, ztx = 0;
    (void)u;
    if (twin && z_alive == a_alive) {
        if (z_alive) z_alive = dce_tick(&Z, clip(rx), &ztx);
    } else if (twin) z_differs++;
    if (a_alive) a_alive = dce_tick(&A, clip(rx), &tx);
    if (twin && ztx != tx) z_differs++;
    return tx;
}

static void call(unsigned modulations, int realistic, const char *what)
{
    static const char up[] = "octets from the box, the calling side", down[] = "octets from the answering modem";
    dce_cfg_t oc, ac; v32line_cfg lc; v32line_t *L; static v32line_t line;
    dce_status_t so, sa;
    int16_t rx = 0, tx; long n; int sent = 0;
    L = &line;
    memset(&s_orig, 0, sizeof s_orig); memset(&s_ans, 0, sizeof s_ans);
    memset(&lc, 0, sizeof lc);
    lc.mulaw = 1; lc.seed = 5; lc.delay = 40;
    lc.noise_a_dbm0 = lc.noise_c_dbm0 = -300; lc.near_db = lc.far_db = lc.c_near_db = lc.c_far_db = 300;
    if (realistic) {
        lc.loss_db = 10; lc.delay = 160; lc.near_db = 12; lc.far_db = 15; lc.c_near_db = 12; lc.c_far_db = 18;
        lc.noise_a_dbm0 = lc.noise_c_dbm0 = -45; lc.freq_offset = 1; lc.ppm = 50;
    }
    v32line_init(L, &lc);
    dce_cfg_default(&oc); dce_cfg_default(&ac);
    oc.originate = 1; oc.modulations = modulations; oc.raw_rx = rx_orig; oc.raw_ec = 1;
    ac.modulations = modulations; ac.raw_rx = rx_ans; ac.raw_ec = 1;
    if (modulations & V90M_MOD_HST) {
        oc.v42.mnp.enable = ac.v42.mnp.enable = 1;
        ac.options |= V90M_OPT_HST_XID | V90M_OPT_NO_V8;
        ac.exact_conn = V90M_CONN_HST;
    }
    if (modulations == V90M_MOD_V22 || modulations == V90M_MOD_V32BIS) {
        ac.exact_conn = modulations == V90M_MOD_V22 ? V90M_CONN_V22 : V90M_CONN_V32;
        if (modulations == V90M_MOD_V22) ac.options |= V90M_OPT_NO_V8;
    }
    if (modulations == V90M_MOD_BELL103) {
        ac.modulations |= V90M_MOD_V22 | V90M_MOD_BELL212A;
        ac.options |= V90M_OPT_NO_V8;
        ac.exact_conn = V90M_CONN_BELL103;
    }
    if (modulations == V90M_MOD_BELL212A) {
        ac.modulations |= V90M_MOD_V22;
        ac.options |= V90M_OPT_NO_V8;
        ac.exact_conn = V90M_CONN_BELL212A;
    }
    /* dce_init clears the object itself: A begins in memory full of junk */
    memset(&O, 0, sizeof O); memset(&A, 0xA5, sizeof A);
    dce_init(&O, &oc); dce_init(&A, &ac); a_alive = 1;
    if (twin) {
        dce_cfg_t zc = ac;
        zc.raw_rx = rx_twin; memset(&s_twin, 0, sizeof s_twin);
        memset(&Z, 0, sizeof Z); dce_init_zeroed(&Z, &zc); z_alive = 1; z_differs = 0;
    }
    for (n = 0; n < MS(30000); n++) {
        if (!dce_tick(&O, rx, &tx)) break;
        rx = v32line_tick(L, tx, peer, NULL);
        if (!sent && O.line.now.state == DCE_ONLINE && A.line.now.state == DCE_ONLINE) {
            dce_raw_write(&O, (const uint8_t *)up, sizeof up - 1);
            dce_raw_write(&A, (const uint8_t *)down, sizeof down - 1);
            if (twin) dce_raw_write(&Z, (const uint8_t *)down, sizeof down - 1);
            sent = 1;
        }
        if (sent && s_orig.n == sizeof down - 1 && s_ans.n == sizeof up - 1) break;
    }
    dce_get_status(&O, &so); dce_get_status(&A, &sa);
    printf("  %-40s calling side: state %d, modulation %d, %d bit/s, error control %d (V.42 state %d); answering: state %d, error control %d; "
           "got %zu and %zu octets\n", what, so.state, so.modulation, so.bitrate, so.error_control, so.v42_state, sa.state, sa.error_control,
           s_orig.n, s_ans.n);
    CHECK_EQ_I(so.state, DCE_ONLINE);
    CHECK_EQ_I(sa.state, DCE_ONLINE);
    CHECK_EQ_I(so.error_control, modulations != V90M_MOD_BELL103);
    CHECK_EQ_I(sa.error_control, modulations != V90M_MOD_BELL103);
    if (ac.exact_conn) CHECK_EQ_I(sa.conn, ac.exact_conn);
    if (modulations & V90M_MOD_HST) {
        CHECK_EQ_I(sa.ec_protocol, V90M_EC_PROTO_MNP);
        CHECK_EQ_I(so.ec_protocol, V90M_EC_PROTO_MNP);
    }
    CHECK(s_orig.n == sizeof down - 1 && !memcmp(s_orig.got, down, sizeof down - 1));
    CHECK(s_ans.n == sizeof up - 1 && !memcmp(s_ans.got, up, sizeof up - 1));
    if (twin) {
        dce_status_t sz;
        dce_get_status(&Z, &sz);
        CHECK_EQ_I(z_differs, 0);
        CHECK(s_twin.n == s_ans.n && !memcmp(s_twin.got, s_ans.got, s_ans.n));
        CHECK_EQ_I(sz.state, sa.state);
        CHECK_EQ_I(sz.bitrate, sa.bitrate);
        CHECK_EQ_I(sz.error_control, sa.error_control);
    }
}

/* the decision records kept for the owner, oldest first, the oldest
 * dropped (and counted) when the ring is full */
static void decision_ring(void)
{
    static dce_t d;
    v90m_decision r;
    unsigned i;
    memset(&d, 0, sizeof d);
    CHECK_EQ_I(dce_take_decision(&d, &r), 0);
    for (i = 1; i <= DCE_DEC_RING + 3; i++) {
        memset(&r, 0, sizeof r);
        r.seq = i;
        dce_note_decision(&d, &r);
    }
    CHECK_EQ_I((int)dce_take_dec_lost(&d), 3);
    for (i = 4; i <= DCE_DEC_RING + 3; i++) {
        CHECK_EQ_I(dce_take_decision(&d, &r), 1);
        CHECK_EQ_I((int)r.seq, (int)i);
    }
    CHECK_EQ_I(dce_take_decision(&d, &r), 0);
}

/* the modem's own decisions reach the ring: a V.34 call reaching data mode
 * with the echo search on (the library's default) records "armed" at each
 * end, which dce_take_decision hands over */
static int armed(dce_t *d)
{
    v90m_decision r;
    int n = 0;
    while (dce_take_decision(d, &r)) if (r.rule == V90M_RULE_ECHO_ARMED && !r.shadow) n++;
    return n;
}

/* (libv90modem 0.9.4) a V.92 start-up's B1u fit is handed over once, as it
 * leaves -1; the same record read again is not a new start-up, and only a
 * record back at -1 (the retrain's Phase 2) lets the next one through */
static void b1u_once(void)
{
    static dce_t d;
    int fit = -2, min = -2;
    uint32_t ms = 0;
    memset(&d, 0, sizeof d);
    CHECK_EQ_I(dce_take_b1u(&d, &fit, &min, &ms), 0);
    dce_note_b1u(&d, -1, 100);                  /* B1u not yet in */
    CHECK_EQ_I(dce_take_b1u(&d, &fit, &min, &ms), 0);
    d.line.now.call_ms = 4321;
    dce_note_b1u(&d, 87, 100);                  /* rejected: under the gate */
    d.line.now.call_ms = 4331;
    dce_note_b1u(&d, 87, 100);                  /* the same record, 10 ms on */
    CHECK_EQ_I(dce_take_b1u(&d, &fit, &min, &ms), 1);
    CHECK_EQ_I(fit, 87); CHECK_EQ_I(min, 100); CHECK_EQ_I((int)ms, 4321);
    CHECK_EQ_I(dce_take_b1u(&d, &fit, &min, &ms), 0);
    dce_note_b1u(&d, 87, 100);                  /* still the old record */
    CHECK_EQ_I(dce_take_b1u(&d, &fit, &min, &ms), 0);
    dce_note_b1u(&d, -1, 100);                  /* the retrain's Phase 2 replaced it */
    d.line.now.call_ms = 9000;
    dce_note_b1u(&d, 131, 100);
    CHECK_EQ_I(dce_take_b1u(&d, &fit, &min, &ms), 1);
    CHECK_EQ_I(fit, 131); CHECK_EQ_I((int)ms, 9000);
}

/* calling a modem without error control: V.42's detection phase lasts the
 * caller's T400, 750 ms, not the answerer's 3 s, unless the owner set one */
static void detection(int t400_ms, uint32_t min, uint32_t max)
{
    dce_cfg_t oc, ac;
    int16_t rx = 0, tx = 0; long n;
    uint32_t took;
    dce_cfg_default(&oc); dce_cfg_default(&ac);
    oc.originate = 1; oc.raw_rx = rx_orig; oc.raw_ec = 1;
    oc.modulations = ac.modulations = V90M_MOD_V22;
    if (t400_ms) oc.v42.t400_ms = t400_ms;
    ac.raw_rx = rx_ans;             /* no raw_ec: straight to start-stop */
    memset(&s_orig, 0, sizeof s_orig); memset(&s_ans, 0, sizeof s_ans);
    memset(&O, 0, sizeof O); memset(&A, 0, sizeof A);
    dce_init(&O, &oc); dce_init(&A, &ac);
    for (n = 0; n < MS(20000) && O.line.now.state != DCE_ONLINE; n++) {
        if (!dce_tick(&O, rx, &tx)) break;
        dce_tick(&A, tx, &rx);
    }
    took = O.line.now.call_ms - O.line.now.connect_ms;
    printf("  calling a modem without error control, T400 %d: online %u ms after the connect\n", t400_ms, (unsigned)took);
    CHECK_EQ_I(O.line.now.state, DCE_ONLINE);
    CHECK(took >= min && took <= max);
}

/* V.90 and V.92 called as the digital modem (dce_cfg_t.v90_digital): the box
 * O sends codewords, the answerer A is the analogue modem of
 * v90m_set_v90_sides, or offers what `answers` says. A digital line of 5 ms
 * each way. want: the modulation both must reach; limits: ceilings of the
 * box, max_tx_code: its power code; again: a retrain asked for by the box,
 * then one by A. A rounds what it sends to G.711 values, which counts in
 * V.92 upstream: rx_linear is 0 for V.92, 1 for the rest */
#define LAG 40
static int detecting;                   /* the box ran V.42's detection phase (ODP) */
typedef struct { const char *what; unsigned calls, answers; int digital, analog, alaw, want, max_down, max_up, max_tx_code, again; } pcm_t;
static int pcm_run(long samples, int until_online)
{
    static int16_t to_o[LAG], to_a[LAG];
    static unsigned at;
    uint8_t cw;
    if (!until_online && !samples) { memset(to_o, 0, sizeof to_o); memset(to_a, 0, sizeof to_a); return 0; }
    for (; samples > 0; samples--, at = (at + 1) % LAG) {
        int16_t o = to_o[at], a = to_a[at];
        if (!dce_tick_lin(&O, o, &cw)) return 0;
        to_a[at] = v90m_g711_decode(O.cfg.alaw, cw);
        if (O.line.now.v42_on && v90m_ec_state(O.line.v42) == V90M_EC_DETECT) detecting = 1;
        if (!dce_tick_lin(&A, a, &cw)) return 0;
        to_o[at] = v90m_g711_decode(O.cfg.alaw, cw);
        if (until_online && O.line.now.state == DCE_ONLINE && A.line.now.state == DCE_ONLINE) return 1;
    }
    return !until_online;
}
static void pcm_octets(const char *when)
{
    static uint8_t up[400], down[400];
    unsigned i;
    long n;
    for (i = 0; i < sizeof up; i++) { up[i] = (uint8_t)(i * 7 + 1); down[i] = (uint8_t)(i * 13 + 5); }
    s_orig.n = s_ans.n = 0;
    dce_raw_write(&O, up, sizeof up); dce_raw_write(&A, down, sizeof down);
    for (n = 0; n < 500 && (s_orig.n < sizeof down || s_ans.n < sizeof up); n++) (void)pcm_run(MS(10), 0);
    printf("    %s: %zu and %zu octets\n", when, s_orig.n, s_ans.n);
    CHECK(s_orig.n == sizeof down && !memcmp(s_orig.got, down, sizeof down));
    CHECK(s_ans.n == sizeof up && !memcmp(s_ans.got, up, sizeof up));
}
static void pcm_call(const pcm_t *k)
{
    dce_cfg_t oc, ac;
    dce_status_t so, sa;
    dce_neg_t n;
    uint32_t took;
    int i, pcm = k->want != V90M_CONN_V34;
    dce_cfg_default(&oc); dce_cfg_default(&ac);
    oc.originate = 1; oc.v90_digital = k->digital; oc.modulations = k->calls; oc.raw_rx = rx_orig; oc.raw_ec = 1;
    oc.rx_linear = k->want != V90M_CONN_V92; oc.alaw = ac.alaw = k->alaw;
    oc.max_down = k->max_down; oc.max_up = k->max_up; oc.max_tx_code = k->max_tx_code;
    ac.modulations = k->answers; ac.raw_rx = rx_ans; ac.raw_ec = 1;
    memset(&O, 0, sizeof O); memset(&A, 0, sizeof A);
    dce_init(&O, &oc); dce_init(&A, &ac);
    if (k->analog) CHECK_EQ_I(v90m_set_v90_sides(A.line.modem, V90M_V90_ANALOG), V90M_OK);
    (void)pcm_run(0, 0); detecting = 0;
    i = pcm_run(MS(40000), 1);
    dce_get_status(&O, &so); dce_get_status(&A, &sa); dce_get_neg(&O, &n);
    took = O.line.now.online_ms ? 0 : O.line.now.call_ms - O.line.now.connect_ms;
    printf("  %s: %s, sends %d, receives %d bit/s; the answerer %s, %d / %d; error control %d, CM's PCM octet %02x, JM's %02x, V.42 %u ms\n",
           k->what, v90m_conn_name((v90m_conn)so.modulation), so.bitrate, so.rx_bitrate,
           v90m_conn_name((v90m_conn)sa.modulation), sa.bitrate, sa.rx_bitrate, so.error_control, n.cm_pcm, n.jm_pcm, (unsigned)took);
    CHECK_EQ_I(i, 1);
    if (!i) return;
    CHECK_EQ_I(so.modulation, k->want); CHECK_EQ_I(sa.modulation, k->want);
    CHECK_EQ_I(so.bitrate, sa.rx_bitrate); CHECK_EQ_I(so.rx_bitrate, sa.bitrate);
    CHECK_EQ_I(so.error_control, 1); CHECK_EQ_I(sa.error_control, 1);
    CHECK_EQ_I(n.used_v8, 1);
    CHECK_EQ_I(detecting, k->want != V90M_CONN_V92);        /* V.92 9.3.1: none between two V.92 modems with LAPM */
    CHECK_EQ_I(n.jm_pcm, pcm ? V90M_V8_PCM_ANALOG : 0);
    if (pcm) {
        CHECK(so.bitrate > 33600); CHECK(so.rx_bitrate <= (k->want == V90M_CONN_V92 ? 48000 : 33600));
        CHECK_EQ_I(n.cm_pcm, V90M_V8_PCM_DIGITAL);
        CHECK_EQ_I(v90m__answer(O.line.modem)->cfg.rx_linear, oc.rx_linear);
    }
    if (k->max_down) CHECK(so.bitrate <= k->max_down);
    if (k->max_up) CHECK(so.rx_bitrate <= k->max_up);
    if (pcm && k->max_tx_code) CHECK_EQ_I(v90m__orig(A.line.modem)->e.v90.p2.info0d.max_tx_power, k->max_tx_code);
    pcm_octets("data");
    for (i = 0; i < 2 * k->again; i++) {
        CHECK_EQ_I(v90m_retrain(i ? A.line.modem : O.line.modem), V90M_OK);
        CHECK_EQ_I(pcm_run(MS(20000), 0), 1);
        dce_get_status(&O, &so); dce_get_status(&A, &sa);
        CHECK_EQ_I(O.line.now.moving, 1); CHECK_EQ_I(so.modulation, k->want); CHECK_EQ_I((int)so.retrains, i + 1);
        CHECK(so.bitrate > 33600); CHECK_EQ_I(so.bitrate, sa.rx_bitrate);
        pcm_octets(i ? "after a retrain of the answerer's" : "after a retrain of the box's");
    }
    if (k->again) {
        CHECK_EQ_I(v90m_renegotiate(O.line.modem), V90M_OK);
        CHECK_EQ_I(pcm_run(MS(5000), 0), 1);
        CHECK_EQ_I(O.line.now.moving, 1); CHECK_EQ_I(O.line.now.modulation, k->want);
        pcm_octets("after a rate renegotiation of the box's");
    }
}
static void pcm_calls(void)
{
#define M34 (V90M_MOD_V34 | V90M_MOD_V22)
#define M90 (M34 | V90M_MOD_V90)
#define M92 (M90 | V90M_MOD_V92)
    static const pcm_t k[] = {
        { "V.90, mu-law", M90, M90, 1, 1, 0, V90M_CONN_V90, 0, 0, 0, 1 },
        { "V.90, A-law", M90, M90, 1, 1, 1, V90M_CONN_V90, 0, 0, 0, 0 },
        { "V.92, mu-law", M92, M92, 1, 1, 0, V90M_CONN_V92, 0, 0, 0, 1 },
        { "V.92, A-law", M92, M92, 1, 1, 1, V90M_CONN_V92, 0, 0, 0, 0 },
        { "V.92 offered, a V.90 answerer", M92, M90, 1, 1, 0, V90M_CONN_V90, 0, 0, 0, 0 },
        { "V.90, ceilings of 44000 and 24000, power code 27", M90, M90, 1, 1, 0, V90M_CONN_V90, 44000, 24000, 27, 0 },
        { "V.92 offered, a V.34 answerer, mu-law", M92, M34, 1, 0, 0, V90M_CONN_V34, 0, 0, 0, 0 },
        { "V.92 offered, a V.34 answerer, A-law", M92, M34, 1, 0, 1, V90M_CONN_V34, 0, 0, 0, 0 },
        { "V.92 offered, a digital answerer", M92, M92, 1, 0, 0, V90M_CONN_V34, 0, 0, 0, 0 },
    };
    unsigned i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) pcm_call(&k[i]);
}

int main(void)
{
    int fit, min;
    uint32_t ms;
    decision_ring();
    b1u_once();
    detection(0, 700, 900);
    detection(1500, 1450, 1650);
    detection(1, 0, 50);
    call(V90M_MOD_V22, 0, "V.22, exact answer");
    call(V90M_MOD_V32BIS, 0, "V.32, exact answer");
    call(V90M_MOD_BELL103, 0, "Bell 103, exact answer");
    call(V90M_MOD_BELL212A, 0, "Bell 212A, exact answer");
    call(V90M_MOD_V22 | V90M_MOD_HST, 0, "HST over MNP");
    call(V90M_MOD_V22 | V90M_MOD_V21, 0, "V.22bis, clean line");
    call(V90M_MOD_V22 | V90M_MOD_V21, 1, "V.22bis, loss, echoes, noise");
    call(V90M_MOD_V34 | V90M_MOD_V22 | V90M_MOD_V21, 0, "V.34, clean line");
    CHECK_EQ_I(O.line.now.modulation, V90M_CONN_V34);
    CHECK_EQ_I(armed(&O), 1);
    CHECK_EQ_I(armed(&A), 1);
    /* no V.92 start-up in a V.34 call: no B1u fit for the log */
    CHECK_EQ_I(dce_take_b1u(&O, &fit, &min, &ms), 0);
    CHECK_EQ_I(dce_take_b1u(&A, &fit, &min, &ms), 0);
    /* dce_init_zeroed in memory already clear is dce_init: the same call */
    twin = 1;
    call(V90M_MOD_V34 | V90M_MOD_V22 | V90M_MOD_V21, 1, "V.34, a twin made by dce_init_zeroed");
    twin = 0;
    pcm_calls();
    T_REPORT("dce_orig");
}
