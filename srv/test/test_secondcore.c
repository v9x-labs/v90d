/* Calls on the second processor core (secondcore.c): the server, the core's
 * program (core/core.c) and the driver's logic (fw/drv/core2.c, pump.c) in
 * one program, with the ioctls of /dev/v90core carried out here. Whole calls
 * from a simulated caller, and the core stopping in the middle of one.
 * Linked at fixed addresses (-no-pie): the exchange area holds 32 bits. */
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#include "secondcore.h"
#include "caller.h"
#include "channel.h"
#include "core2.h"
#include "../../fw/kernel/include/uapi/linux/v90core.h"

/* ---- the core's program, with its memories here ---- */
static uint32_t ram[XCHG_SIZE / 4], itcm[CORE_HOT_MAX / 4];
static uint32_t timer;
#define CORE_HOST
#define HEAD ((volatile struct xchg_head *)ram)
#define REPORT ((volatile uint32_t *)ram + XCHG_REPORT / 4)
#define V (&vars)
#define CORE_POINTER(a) ((void *)(uintptr_t)(a))
#define TIMER timer
#define pages_in(k, n) ((void)(k), (void)(n))
#define pages_out(k) ((void)(k))
#include "core.h"
static struct core_vars vars;
#define own_tick core_own_tick
#include "../../core/core.c"

/* ---- the driver ---- */
#define LATENCY 240
static struct c2 C2 = { .itcm = itcm, .ram = ram, .steps_ms = 8333 };
static pump_t pump;
static uint8_t copy[C2_COPIES * C2_RECORD];
static int running, held, core_dead, open_fails, opens, mems;
static int dies_in_report;              /* the core never comes back from the next report */
static int dies_waiting, core_deaths;   /* it stops as soon as it has the pages of the tables */
static pump_t other;                    /* the other port, whose modem runs in the daemon */
static uint32_t ms;

void c2_gate(unsigned nr, int on) { (void)nr; (void)on; }
void c2_reset(unsigned nr, int a) { (void)nr; (void)a; }
uint32_t c2_ms(void) { return ms; }
static void other_ms(void) { static const int16_t in[8]; uint8_t out[8]; ms++; if (running) c2_beat(&C2); pump_tick(&other, in, out, 8); }

static void core_step(void)
{
    int i;
    timer -= 8333;
    if (running && dies_in_report && HEAD->cmd == XC_CALL && HEAD->asked != HEAD->done) { core_dead = 1; dies_in_report = 0; }
    if (running && dies_waiting && !core_dead && HEAD->done == 1) { core_dead = 1; core_deaths++; }
    if (running && !core_dead) for (i = 0; i < 3; i++) (void)core_round();
}
/* the daemon waits: the lines go on */
void c2_wait(unsigned us) { for (us = (us + 999) / 1000; us; us--) { other_ms(); core_step(); } }
int secondcore_test_open(void) { return 5; }
int secondcore_test_ioctl(int fd, unsigned long what, void *arg)
{
    uint32_t i, at;
    CHECK_EQ_I(fd, 5);
    if (what == V90CORE_OPEN) {
        if (open_fails) { errno = EIO; return -1; }
        CHECK(!held);
        c2_open(&C2);
        for (i = 0; i < XCHG_LINES; i++) c2_ring(&C2, (int)i, (volatile struct xchg_line *)(ram + XCHG_LINE(i) / 4), (uint32_t)(uintptr_t)ram + XCHG_LINE(i));
        C2.line[1].copy = copy; held = 1; mems = 0; opens++;
        return 0;
    }
    if (what == V90CORE_STOP) { if (held) { c2_drop(&C2, 1); held = running = core_dead = 0; } return 0; }
    if (!held) { errno = ENODEV; return -1; }
    if (what == V90CORE_LOAD) return 0;
    if (what == V90CORE_RUN) { memset(&vars, 0, sizeof vars); c2_run(&C2); HEAD->mark = MARK_RUNNING; running = 1; return 0; }
    if (what == V90CORE_MEM) { struct v90core_mem *a = arg; CHECK(a->len && !((a->at | a->len) & 4095)); mems++; return 0; }
    if (what == V90CORE_STATE) { memset(arg, 0, sizeof(struct v90core_state)); return 0; }
    if (what == V90CORE_CMD) {
        struct v90core_cmd *a = arg;
        if (c2_command(&C2, a->cmd, a->line, a->arg, (const uint32_t *)(uintptr_t)a->page, a->pages, 200, &a->result)) { errno = EIO; return -1; }
        return 0;
    }
    if (what == V90CORE_REPORT) {
        struct v90core_report *a = arg;
        if (!c2_done(&C2, &a->result)) { errno = EAGAIN; return -1; }
        memcpy((void *)(uintptr_t)a->to, ram + XCHG_REPORT / 4, a->len);
        return 0;
    }
    if (what == V90CORE_PORT) {
        struct v90core_port *a = arg;
        CHECK_EQ_I(a->line, 1);
        if (a->on) { if (C2.line[1].pump || C2.line[1].dead) { errno = EBUSY; return -1; } c2_attach(&C2, 1, &pump); return 0; }
        c2_detach(&C2, 1);
        for (i = 0; i < 200 && C2.line[1].pump && !c2_stopped(&C2); i++) { c2_wait(1000); c2_tick(&C2, 1); }
        if (!C2.line[1].pump) return 0;
        c2_drop(&C2, 1);
        errno = EIO;
        return -1;
    }
    if (what == V90CORE_XFER) {
        struct v90core_xfer *a = arg;
        struct c2_line *l = &C2.line[a->line];
        const uint8_t *d = (const uint8_t *)(uintptr_t)a->down;
        if (a->up_max) a->up_n = c2_up(&C2, (int)a->line, (uint32_t *)(uintptr_t)a->up, a->up_max);
        a->answers = c2_now(&C2, (int)a->line, a->now);
        for (at = 0; at + XM_HEAD <= a->down_n; at += xm_size(i >> 16)) {
            memcpy(&i, d + at, 4);
            if (c2_down(&C2, (int)a->line, 0, d + at + XM_HEAD, i >> 16)) break;
        }
        a->down_done = at;
        if (a->ip_ms) l->x->ip_ms = a->ip_ms;
        if (a->hangup) l->x->hangup = a->hangup;
        if (a->close) l->x->close = a->close;
        a->blocks = l->rx_w; a->copy_lost = l->copy_lost; a->dead = (uint32_t)l->dead;
        a->attached = l->pump != NULL; a->mark = c2_mark(&C2); a->down_used = c2_down_used(&C2, (int)a->line);
        return 0;
    }
    errno = ENOTTY;
    return -1;
}

/* ---- the line, the daemon's loop and the caller ---- */
static srv_t S[2];
static line_t line[2];
static caller_t C;
static channel_t CH;
static int hook, modem_on, on_core, over_blocks;
static uint8_t s_tx = 0xFF;
static double c_tx;
static uint32_t loop_ms;
static long lan_n, cli_n, lan_bad, cli_bad;
static char logs[8000];

static void check_packet(const uint8_t *p, size_t n, long *good, long *bad)
{
    size_t i;
    if (n < 28 || p[9] != 17) return;
    for (i = 28; i < n && p[i] == (uint8_t)(i * 7 + p[27]); i++) { }
    if (i == n) ++*good; else ++*bad;
}
static void lan_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; check_packet(p, n, &lan_n, &lan_bad); }
static void cli_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; check_packet(p, n, &cli_n, &cli_bad); }
static void packet(uint8_t *p, size_t n, int seq)
{
    size_t i;
    memset(p, 0, n);
    p[0] = 0x45; p[2] = (uint8_t)(n >> 8); p[3] = (uint8_t)n; p[8] = 64; p[9] = 17; p[27] = (uint8_t)seq;
    for (i = 28; i < n; i++) p[i] = (uint8_t)(i * 7 + p[27]);
}
static void on_log(int level, const char *fmt, ...)
{
    char b[300]; va_list ap;
    (void)level;
    va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    printf("    %s\n", b);
    if (strlen(logs) + strlen(b) < sizeof logs - 2) { strcat(logs, b); strcat(logs, "\n"); }
}

/* the daemon's part of a block, as in main.c */
static void daemon_block(void)
{
    int16_t smp[PUMP_BLOCK]; uint8_t rec[C2_RECORD], tx[LINE_BLOCK]; int i;
    for (;;) {
        line[1].answered = 0;
        if (C2.line[1].copy && c2_record_ready(&C2, 1)) {
            (void)c2_record(&C2, 1, rec);
            memcpy(smp, rec, sizeof smp); memcpy(line[1].sent, rec + sizeof smp, LINE_BLOCK);
            line[1].answered = 1;
        } else if (C2.line[1].pump || !pump_read(&pump, smp)) return;
        for (i = 0; i < PUMP_BLOCK; i++) smp[i] = line_lin_sample(smp[i]);
        secondcore_block(1);
        if (S[1].dce.away) on_core++;
        srv_run_lin(&S[1], hook, smp, tx, LINE_BLOCK);
        if (!line[1].answered) (void)pump_write(&pump, tx);
        else if (S[1].dce.away) over_blocks += memcmp(tx, line[1].sent, LINE_BLOCK) != 0;
        secondcore_after(1, 1, loop_ms);
        loop_ms += 10;
    }
}

static int was_hook;
static void step(double tone)
{
    static int n; static int16_t in[8]; static uint8_t out[8] = { 255, 255, 255, 255, 255, 255, 255, 255 };
    double crx; uint8_t rx;
    s_tx = out[n];
    channel_tick(&CH, s_tx, hook ? c_tx : 0.0, &crx, &rx);
    if (!hook) rx = 0xFF;
    in[n] = (int16_t)lround(v90m_g711_decode(0, rx) * 2 / 7.0);
    c_tx = modem_on ? caller_tick_pcm(&C, (int16_t)lround(crx), s_tx) : tone;
    if (++n < 8) return;
    n = 0;
    if (hook != was_hook) {             /* pump_restart */
        was_hook = hook;
        if (C2.line[1].copy) { c2_drop(&C2, 1); C2.line[1].copy_r = C2.line[1].tx_r; }
        pump_start(&pump, 0xFF, LATENCY);
    }
    pump_tick(&pump, in, out, 8);
    other_ms();
    if (held) c2_tick(&C2, 1);
    core_step();
    daemon_block();
    { int16_t s[PUMP_BLOCK]; uint8_t quiet[PUMP_BLOCK]; memset(quiet, 0xFF, sizeof quiet); while (pump_read(&other, s)) (void)pump_write(&other, quiet); }
}
static void run_ms(int ms) { long i; for (i = 0; i < (long)ms * 8; i++) step(0); }
static void dial(const char *num)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double rowf[4] = { 697, 770, 852, 941 }, colf[4] = { 1209, 1336, 1477, 1633 };
    for (; *num; num++) {
        int idx = (int)(strchr(keys, *num) - keys), i;
        for (i = 0; i < 70 * 8; i++) step(2500 * sin(2 * M_PI * rowf[idx / 4] * i / 8000) + 2500 * sin(2 * M_PI * colf[idx % 4] * i / 8000));
        run_ms(70);
    }
}

#define CHECK_Q(x) do { if (!(x)) CHECK(x); } while (0)
static int until_over;
static int connect_(int v90, int v34)
{
    caller_cfg_t cc; long i; int seen;
    hook = 1; run_ms(400);
    dial("5551234");
    for (i = 0; i < 9000L * 8 && S[1].tel.state != TEL_ANSWERED; i++) step(0);
    CHECK_EQ_I(S[1].tel.state, TEL_ANSWERED);
    caller_cfg_default(&cc);
    cc.v92 = cc.v32 = 0; cc.v90 = v90; cc.v34 = v34;
    cc.ppp.user = "alice"; cc.ppp.pass = "wonderland"; cc.ppp.want_dns = 1; cc.ip_rx = cli_rx;
    caller_init(&C, &cc);
    modem_on = 1;
    seen = 0;
    for (i = 0; i < 40000L * 8; i++) { step(0);
        if (S[1].ds.state == DCE_ONLINE && !seen++) CHECK_EQ_I(S[1].ds.bitrate, dce_now(&S[1].dce)->bitrate);     /* data mode is shown with its own rates */
        if (until_over && !S[1].in_call) return 0;
        if (srv_ip_up(&S[1]) && C.ppp_on && C.ppp.ip_up) return 1; }
    return 0;
}
static int connect_until_over(void) { int r; until_over = 1; r = connect_(0, 1); until_over = 0; return r; }
static void data(int ms, int every)
{
    uint8_t p[600]; long i; int k = 0, down = 0, up = 0; size_t below = 0;
    S[1].dce.cfg.ppp.multilink = 1;         /* PPP is told what waits in front of the line */
    lan_n = cli_n = lan_bad = cli_bad = 0;
    for (i = 0; i < ms / every; i++) {
        packet(p, sizeof p, k++);
        if (srv_send_ip(&S[1], p, sizeof p) == 0) down++;
        if (caller_send_ip(&C, p, sizeof p) == 0) up++;
        run_ms(every);
        if (S[1].dce.ppp.line_below > below) below = S[1].dce.ppp.line_below;
    }
    run_ms(every == 10 ? 6000 : 12000);
    printf("  sent %d down, %d up; received %ld down, %ld up, wrong %ld, %ld\n", down, up, cli_n, lan_n, cli_bad, lan_bad);
    CHECK_EQ_I(cli_n, down); CHECK_EQ_I(lan_n, up); CHECK_EQ_I(cli_bad + lan_bad, 0); CHECK(down > 5 && up > 5);
    printf("  at most %lu octets in front of the line\n", (unsigned long)below);
    CHECK_EQ_I(S[1].dce.ppp.line_rate, dce_now(&S[1].dce)->bitrate);
    CHECK(below > 0 && below <= 512 + 1400);
    CHECK_EQ_I(S[1].dce.ppp.line_below, 0);
    S[1].dce.cfg.ppp.multilink = 0;
}
static void hang_up(void) { caller_hangup(&C); modem_on = 0; hook = 0; c_tx = 0; run_ms(1500); CHECK_EQ_I(S[1].status.line, ST_LINE_IDLE); }

static void start(int second)
{
    static const double one[1] = { 1.0 };
    channel_cfg cc; cfg_t c;
    memset(&cc, 0, sizeof cc);
    cc.ds_noise_dbfs = cc.us_noise_dbfs = -60; cc.ds_taps = one; cc.ds_ntaps = 1; cc.us_taps = one; cc.us_ntaps = 1;
    cc.echo_gain = 0.15; cc.echo_delay = 21; cc.full_scale = 32124.0; cc.seed = 3;
    channel_init(&CH, &cc);
    cfg_default(&c);
    strcpy(c.line_number, "5551234");
    c.rings = 0; c.auth = CFG_AUTH_LOGIN; c.n_users = 1;
    strcpy(c.users[0].name, "alice"); strcpy(c.users[0].secret, "wonderland");
    if (second) c.opts |= CFG_OPT(CFG_OPT_SECOND_CORE);
    srv_init(&S[0], &c, 40, lan_rx, NULL); srv_init(&S[1], &c, 41, lan_rx, NULL);
    srv_set_rx_linear(&S[1], 1);
    line[0].dev = line[1].dev = 1;
    pump_start(&pump, 0xFF, LATENCY);
    pump_start(&other, 0xFF, LATENCY);
    on_core = over_blocks = 0;
    run_ms(500);
}

static void a_call(int v90, int v34, st_mod_t want, int second)
{
    const st_call_t *h; const callspec_t *p = NULL;
    v90m_ec_status ec;
    on_core = 0;
    CHECK(connect_(v90, v34));
    data(8000, v90 || v34 ? 10 : 1000);
    CHECK_EQ_I(S[1].ds.state, DCE_ONLINE);
    CHECK_EQ_I(S[1].dce.away != NULL, second);
    CHECK(S[1].status.report.valid);
    CHECK(dce_ec_status(&S[1].dce, &ec) == 0);
    CHECK(ec.n401_tx > 0);
    hang_up();
    h = status_call(&S[1].status, 0);
    CHECK(h && h->modulation == want && h->tel_result == ST_TEL_ANSWERED && h->neg.valid && h->report.valid);
    CHECK(srv_spec(&S[1], &p) == 1 && p && p->rx.n > 0);
    CHECK(S[1].dce.away == NULL && S[1].dce.line.modem != NULL);
    CHECK_EQ_I(held, 0);
    CHECK(second ? on_core > 1000 : on_core == 0);
    CHECK_EQ_I(over_blocks, 0);
    printf("  %u/%u bit/s, %d blocks on the core, underruns %lu\n", h ? (unsigned)h->down_bps : 0, h ? (unsigned)h->up_bps : 0, on_core, pump.underruns);
}

int main(void)
{
    long i;
    secondcore_init(S, line, 2, on_log);
    printf("== without the second core\n");
    start(0);
    a_call(0, 1, ST_MOD_V34, 0);
    CHECK_EQ_I(opens, 0);
    printf("== V.34, V.90, V.22bis on it\n");
    start(1);
    a_call(0, 1, ST_MOD_V34, 1);
    a_call(1, 0, ST_MOD_V90, 1);
    a_call(0, 0, ST_MOD_V22BIS, 1);
    CHECK_EQ_I(opens, 3);
    start(1);
    printf("== hung up from here\n");
    CHECK(connect_(0, 1));
    CHECK(S[1].dce.away != NULL);
    srv_hangup(&S[1]);
    for (i = 0; i < 20000L * 8 && S[1].in_call; i++) step(0);
    CHECK_EQ_I(S[1].in_call, 0);
    CHECK(S[1].dce.away == NULL);
    CHECK_EQ_I(S[1].ds.end_reason, DCE_END_LOCAL);
    printf("  over after %.2f s\n", (double)i / 8000);
    hang_up();
    printf("== a hook flicker shorter than a hang-up\n");
    CHECK(connect_(0, 1));
    hook = 0; run_ms(20); hook = 1;
    run_ms(100);
    CHECK(S[1].dce.away != NULL && C2.line[1].pump != NULL);
    hang_up();
    printf("== the core stops while it waits for the call: the other port loses no sample\n");
    dies_waiting = 1;
    CHECK(!connect_until_over());
    dies_waiting = 0;
    CHECK_EQ_I(core_deaths, 1);
    CHECK_EQ_I(S[1].ds.end_reason, DCE_END_CORE);
    CHECK_EQ_I(other.underruns + other.overruns, 0);
    printf("  the other port: %lu late, %lu lost\n", other.underruns, other.overruns);
    hang_up();
    loop_ms += 11 * 60000;              /* that fault is not counted with the next */
    printf("== the core stops in a call, in the report it was asked for: the other port loses no sample\n");
    CHECK(connect_(0, 1));
    CHECK(S[1].dce.away != NULL);
    CHECK_EQ_I(other.underruns + other.overruns, 0);
    dies_in_report = 1;
    for (i = 0; i < 2000L * 8 && !core_dead; i++) step(0);
    CHECK_EQ_I(core_dead, 1);
    for (i = 0; i < 5000L * 8 && S[1].in_call; i++) step(0);
    CHECK_EQ_I(S[1].in_call, 0);
    CHECK_EQ_I(S[1].ds.end_reason, DCE_END_CORE);
    CHECK(S[1].dce.away == NULL);
    CHECK(i < 400L * 8);
    CHECK_EQ_I(other.underruns + other.overruns, 0);
    printf("  over after %.2f s; the other port: %lu late, %lu lost\n", (double)i / 8000, other.underruns, other.overruns);
    hang_up();
    printf("== the next call has it again\n");
    a_call(0, 1, ST_MOD_V34, 1);
    CHECK_EQ_I(other.underruns + other.overruns, 0);
    printf("== a second fault, in the start: the call runs here, and all after it\n");
    open_fails = 1;
    a_call(0, 1, ST_MOD_V34, 0);
    open_fails = 0;
    i = opens;
    a_call(0, 1, ST_MOD_V34, 0);
    CHECK_EQ_I(opens, i);
    secondcore_stop();
    T_REPORT("secondcore");
}
