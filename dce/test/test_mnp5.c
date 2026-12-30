/* MNP class 5 on simulated V.22bis calls: the answering DCE in octet mode
 * and a caller that asks for MNP (mnpcaller.h), with text that compresses
 * and random octets that do not, both ways at once. */
#include "test.h"
#include "harness.h"
#include "mnpcaller.h"

static mnpcaller_t M;
static uint8_t up[MNPC_MAX], down[MNPC_MAX], got[MNPC_MAX];
static size_t got_n;
static void raw(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    if (got_n + n <= sizeof got) { memcpy(got + got_n, b, n); got_n += n; }
}

static void ms(void) { int i; for (i = 0; i < 8; i++) step(); mnpcaller_tick(&M); }

static void fill(uint8_t *b, size_t n, int random, uint32_t x)
{
    static const char t[] = "  0 files copied, 0 errors. The quick brown fox jumps over the lazy dog.\r\n";
    size_t i;
    for (i = 0; i < n; i++) { x = x * 1664525u + 1013904223u; b[i] = random ? (uint8_t)(x >> 24) : (uint8_t)t[i % (sizeof t - 1)]; }
}

/* enable: ours; offer: the caller's; policy: v42.comp_policy */
static void call(int framing, int enable, int offer, int policy, int random)
{
    dce_cfg_t sc; caller_cfg_t cc;
    v90m_ec_status e;
    dce_status_t *s;
    size_t n = random ? 1500 : 4000, sent = 0;
    int t, five = enable && offer && policy != V90M_COMP_NEVER;
    printf("  framing %d, class 5 %s here, %s by the caller%s, %s:\n", framing, enable ? "on" : "off", offer ? "offered" : "not offered",
           policy == V90M_COMP_NEVER ? ", policy never" : "", random ? "random" : "text");
    server_cfg(&sc); client_cfg(&cc);
    sc.modulations = V90M_MOD_V22; sc.raw_rx = raw; sc.raw_ec = 1;
    sc.v42.mnp.enable = 1; sc.v42.comp_policy = policy; sc.mnp5 = enable;
    call_begin(&sc, &cc, &line_clean);
    mnpcaller_start(&M, &C, framing, offer);
    fill(up, n, random, 5); fill(down, n, random, 6);
    got_n = 0;
    for (t = 0; t < 40000 && status()->state != DCE_ONLINE; t++) ms();
    s = status();
    CHECK_EQ_I(s->state, DCE_ONLINE);
    CHECK_EQ_I(s->ec_protocol, V90M_EC_PROTO_MNP); CHECK_EQ_I(s->error_control, 1);
    CHECK_EQ_I(s->agreed_alg, five ? V90M_EC_COMP_MNP5 : V90M_EC_COMP_NONE);
    CHECK_EQ_I(s->comp_alg, five ? V90M_EC_COMP_MNP5 : V90M_EC_COMP_NONE);
    CHECK_EQ_I(s->comp_tx, five); CHECK_EQ_I(s->comp_rx, five);
    mnpcaller_say(&M, up, n);
    for (t = 0; t < 60000 && (got_n < n || M.got_n < n); t++) {
        if (sent < n) sent += dce_raw_write(&D, down + sent, n - sent);
        ms();
    }
    CHECK_EQ_I(mnpcaller_class5(&M), five);
    CHECK_EQ_I(got_n, n); CHECK(memcmp(got, up, n) == 0);
    CHECK_EQ_I(M.got_n, n); CHECK(memcmp(M.got, down, n) == 0); CHECK_EQ_I(M.bad, 0);
    v90m_ec_get_status(D.line.v42, &e);
    CHECK_EQ_I(e.comp_in, five ? n : 0); CHECK_EQ_I(e.decomp_out, five ? n : 0);
    if (five) { CHECK_EQ_I(e.comp_out, M.wire_rx); CHECK_EQ_I(e.decomp_in, M.wire_tx); }
    if (five && !random) CHECK(M.wire_rx < n * 3 / 4 && M.wire_tx < n * 3 / 4);
    printf("    %.1f s; %zu octets each way as %lu down, %lu up\n", t / 1000.0, n, M.wire_rx, M.wire_tx);
}

int main(void)
{
    call(3, 1, 1, V90M_COMP_AUTO, 0);
    call(3, 1, 1, V90M_COMP_AUTO, 1);
    call(2, 1, 1, V90M_COMP_AUTO, 0);
    call(2, 1, 1, V90M_COMP_AUTO, 1);
    call(3, 0, 1, V90M_COMP_AUTO, 0);
    call(3, 1, 0, V90M_COMP_AUTO, 0);
    call(3, 1, 1, V90M_COMP_NEVER, 0);
    T_REPORT("test_mnp5");
}
