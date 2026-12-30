/* The work the server does in one block of the daemon's loop (80 samples,
 * 10 ms; srv_tick once per sample) stays small all through a call's life:
 * the answer, the call, the hang-up, a second call. The daemon carries two
 * lines in one SCHED_FIFO loop with 2 ms of slack in the TDM FIFO, so a
 * block that does far more than the others costs audio on both lines.
 *
 * Wall-clock time would make a flaky test; the measure is srv_t.work, the
 * octets the server cleared or had initialised in a sample (the call
 * object, about 375 kB, and the start-up picture's two halves, 64 kB
 * each), which is most of what a call's start costs. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "srv.h"
#include "caller.h"
#include "channel.h"

#define FS 8000
#define BLOCK 80                    /* samples in one block of the daemon's loop */
/* the most one block may clear: the largest step of the idle preparation
 * (one half of the picture) and the pace's 512 octets a sample */
#define BLOCK_BUDGET (sizeof(v90m_spec_t) + BLOCK * 512u)
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static srv_t S;
static caller_t C;
static channel_t CH;
static int hook, modem_on;
static uint8_t s_tx = 0xFF;
static double c_tx;
static long now;
static unsigned long blk_work, max_block, max_tick, answer_block;
static long max_block_at;
static int answered_in_block;

static void lan_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }
static void cli_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }

static void line_init(void)
{
    static const double one[1] = { 1.0 };
    channel_cfg cc;
    memset(&cc, 0, sizeof cc);
    cc.ds_noise_dbfs = cc.us_noise_dbfs = -60; cc.ds_taps = one; cc.ds_ntaps = 1; cc.us_taps = one; cc.us_ntaps = 1;
    cc.echo_gain = 0.15; cc.echo_delay = 21; cc.full_scale = 32124.0; cc.seed = 3;
    channel_init(&CH, &cc);
    hook = 0; modem_on = 0; s_tx = 0xFF; c_tx = 0; now = 0;
    blk_work = max_block = max_tick = answer_block = 0; max_block_at = -1;
}

/* one sample, and the books on the block it belongs to */
static void step(double tone)
{
    double crx; uint8_t rx; int16_t x;
    int was_answered = S.tel.state == TEL_ANSWERED;
    channel_tick(&CH, s_tx, hook ? c_tx : 0.0, &crx, &rx);
    if (!hook) rx = 0xFF;
    s_tx = srv_tick(&S, hook, rx);
    if (S.work > max_tick) max_tick = S.work;
    blk_work += S.work;
    if (!was_answered && S.tel.state == TEL_ANSWERED) answered_in_block = 1;
    x = (int16_t)lround(crx);
    c_tx = modem_on ? caller_tick_pcm(&C, x, s_tx) : tone;
    if (++now % BLOCK == 0) {
        if (blk_work > max_block) { max_block = blk_work; max_block_at = now; }
        if (answered_in_block) answer_block = blk_work;
        blk_work = 0; answered_in_block = 0;
    }
}
static void run_ms(int ms) { long i; for (i = 0; i < (long)ms * 8; i++) step(0); }

static void dial(const char *num)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double rowf[4] = { 697, 770, 852, 941 }, colf[4] = { 1209, 1336, 1477, 1633 };
    for (; *num; num++) {
        int idx = (int)(strchr(keys, *num) - keys), i;
        for (i = 0; i < 70 * 8; i++)
            step(2500 * sin(2 * M_PI * rowf[idx / 4] * i / FS) + 2500 * sin(2 * M_PI * colf[idx % 4] * i / FS));
        run_ms(70);
    }
}

/* off hook, dial; returns on the sample before the answer */
static void to_answer(void)
{
    long i;
    hook = 1; run_ms(400);
    dial("5551234");
    for (i = 0; i < 9000L * 8 && !(S.tel.state == TEL_CONNECTING && S.tel.t >= S.tel.delay); i++) step(0);
    CHECK_EQ_I(S.tel.state, TEL_CONNECTING);
}

/* from the answer: a V.22bis caller logs in, a few packets each way */
static void a_call(const char *what)
{
    caller_cfg_t cc;
    long i; int up = 0;
    uint8_t p[40];
    step(0);
    CHECK_EQ_I(S.tel.state, TEL_ANSWERED);
    caller_cfg_default(&cc);
    cc.v90 = cc.v34 = cc.v32 = cc.v92 = 0;      /* V.22bis */
    cc.ppp.user = "alice"; cc.ppp.pass = "wonderland"; cc.ppp.want_dns = 1; cc.ip_rx = cli_rx;
    caller_init(&C, &cc);
    modem_on = 1;
    for (i = 0; i < 20000L * 8 && !up; i++) { step(0); up = srv_ip_up(&S) && C.ppp_on && C.ppp.ip_up; }
    CHECK(up);
    memset(p, 0, sizeof p); p[0] = 0x45; p[3] = 40; p[8] = 64; p[9] = 17;
    for (i = 0; i < 4; i++) { CHECK_EQ_I(srv_send_ip(&S, p, sizeof p), 0); CHECK_EQ_I(caller_send_ip(&C, p, sizeof p), 0); run_ms(300); }
    caller_hangup(&C);
    modem_on = 0; hook = 0; c_tx = 0;
    run_ms(800);
    CHECK_EQ_I(S.status.line, ST_LINE_IDLE);
    /* the call is left as it ended until the line goes off hook again: the
     * daemon reads its log, and its picture, after the block it ended in */
    {
        const callspec_t *p = NULL;
        CHECK(S.dce.line.modem != NULL && S.dce.line.now.call_ms > 1000);
        CHECK(srv_spec(&S, &p) == 1 && p && p->rx.n > 0);
    }
    printf("  %s: the answer's block %lu octets, the most in a block so far %lu (at %.2f s), in a sample %lu\n",
           what, answer_block, max_block, max_block_at / (double)FS, max_tick);
}

static void base_cfg(cfg_t *c)
{
    cfg_default(c);
    strcpy(c->line_number, "5551234");
    c->rings = 0;
    c->auth = CFG_AUTH_LOGIN;
    c->n_users = 1; strcpy(c->users[0].name, "alice"); strcpy(c->users[0].secret, "wonderland");
    c->modulations = CFG_MOD_V22BIS | CFG_MOD_V22 | CFG_MOD_V21;
}

/* two calls one after the other: no block does more than the budget */
static void test_two_calls(void)
{
    cfg_t c;
    const st_call_t *h;
    base_cfg(&c);
    line_init();
    srv_init(&S, &c, 41, lan_rx, NULL);
    run_ms(300);
    to_answer();
    a_call("first call");
    h = status_call(&S.status, 0);
    CHECK(h && h->tel_result == ST_TEL_ANSWERED && h->modulation == ST_MOD_V22BIS);
    to_answer();
    a_call("second call");
    h = status_call(&S.status, 0);
    CHECK(h && h->tel_result == ST_TEL_ANSWERED && h->modulation == ST_MOD_V22BIS);
    CHECK_EQ_I(S.status.calls_total, 2);
    CHECK(max_block <= BLOCK_BUDGET);
    CHECK(max_tick <= sizeof(v90m_spec_t));
}

/* a call that comes before the line's waiting has made it ready (here: half
 * of the call object, and neither half of the picture): the answer clears
 * the rest itself, and the call works */
static void test_too_soon(void)
{
    cfg_t c;
    const callspec_t *p = NULL;
    size_t half = sizeof S.dce / 2;
    base_cfg(&c);
    line_init();
    srv_init(&S, &c, 43, lan_rx, NULL);
    run_ms(300);
    to_answer();
    a_call("a call");
    to_answer();
    CHECK(srv_spec(&S, &p) == 0);               /* off hook again: the last picture is gone */
    CHECK_EQ_I(S.prep, 0);
    CHECK(S.dce_clean == sizeof S.dce && (S.spec.ready & 3) == 3);
    memset((uint8_t *)&S.dce + half, 0xA5, sizeof S.dce - half);
    S.dce_clean = half;
    memset(&S.spec.rx, 0x5A, sizeof S.spec.rx); memset(&S.spec.tx, 0x5A, sizeof S.spec.tx);
    S.spec.ready = 0;
    a_call("a call too soon");
    CHECK_EQ_I(answer_block, sizeof S.dce - half + 2 * sizeof(v90m_spec_t));
    CHECK(srv_spec(&S, &p) == 1 && p && p->rx.n > 0 && p->tx.n > 0);
}

int main(void)
{
    printf("== the work of one block (budget %lu octets) ==\n", (unsigned long)BLOCK_BUDGET);
    test_two_calls();
    test_too_soon();
    T_REPORT("tickwork");
}
