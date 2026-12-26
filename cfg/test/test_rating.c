/* Tests for the ratings: every limit from both sides, no data, a value that
 * flickers at a limit, each modulation, and whole calls. */
#include <string.h>
#include "test.h"
#include "rating.h"
#include "report.h"

static rater_t T;
static uint8_t R[RT_COUNT];

/* a V.34 call with nothing wrong */
static rating_in_t clean(void)
{
    rating_in_t v;
    memset(&v, 0, sizeof v);
    v.modulation = ST_MOD_V34; v.down_bps = v.up_bps = 33600; v.down_max = 56000; v.steady = 1;
    v.level_x10 = -170; v.snr_x10 = 448; v.near_x10 = 176; v.far_x10 = 585; v.loss_x10 = -10; v.rtd_ms = 9;
    v.blocks = 400;
    return v;
}

static void run(const rating_in_t *v, int seconds) { while (seconds--) rating_second(&T, R, v); }
/* the rating of one value in a call that is v from the start */
static int of(int which, const rating_in_t *v) { rating_start(&T, R); run(v, 20); return R[which]; }

#define SIDE(which, member, a, ra, b, rb) do { \
    rating_in_t v_ = clean(); \
    v_.member = (a); CHECK_EQ_I(of(which, &v_), ra); \
    v_.member = (b); CHECK_EQ_I(of(which, &v_), rb); } while (0)

static void test_limits(void)
{
    static const uint8_t in_line[] = { RT_SNR, RT_RESP, RT_BLOCKS, RT_RETRAINS, RT_SHIFTS };
    rating_in_t v = clean();
    int i;
    for (i = 0; i < RT_COUNT; i++) CHECK_EQ_I(of(i, &v), i == RT_DOWN ? RATE_NONE : RATE_GOOD);
    CHECK_EQ_I(rating_worst(R), -1);

    SIDE(RT_LEVEL, level_x10, -90, RATE_GOOD, -89, RATE_FAIR);
    SIDE(RT_LEVEL, level_x10, -250, RATE_GOOD, -251, RATE_FAIR);
    SIDE(RT_LEVEL, level_x10, -350, RATE_FAIR, -351, RATE_POOR);
    SIDE(RT_LEVEL, level_x10, -100, RATE_GOOD, 0, RATE_FAIR);
    SIDE(RT_SNR, snr_x10, 340, RATE_GOOD, 339, RATE_FAIR);
    SIDE(RT_SNR, snr_x10, 250, RATE_FAIR, 249, RATE_POOR);
    SIDE(RT_RESP, loss_x10, -50, RATE_GOOD, -51, RATE_FAIR);
    SIDE(RT_RESP, loss_x10, -80, RATE_FAIR, -81, RATE_POOR);
    SIDE(RT_ECHO, near_x10, 120, RATE_GOOD, 119, RATE_FAIR);
    SIDE(RT_ECHO, near_x10, 60, RATE_FAIR, 59, RATE_POOR);
    SIDE(RT_ECHO, far_x10, 300, RATE_GOOD, 299, RATE_FAIR);
    SIDE(RT_ECHO, far_x10, 200, RATE_FAIR, 199, RATE_POOR);
    SIDE(RT_RTD, rtd_ms, 50, RATE_GOOD, 51, RATE_FAIR);
    SIDE(RT_RTD, rtd_ms, 300, RATE_FAIR, 301, RATE_POOR);
    SIDE(RT_BLOCKS, blocks_bad, 4, RATE_GOOD, 5, RATE_FAIR);
    SIDE(RT_BLOCKS, blocks_bad, 20, RATE_FAIR, 21, RATE_POOR);
    SIDE(RT_RETRAINS, retrains, 1, RATE_FAIR, 2, RATE_POOR);
    SIDE(RT_SHIFTS, shifts_down, 2, RATE_FAIR, 3, RATE_POOR);
    /* an hour with six retrains is one in ten minutes, seven are more */
    v = clean(); v.retrains = 6;
    rating_start(&T, R); run(&v, 3605); CHECK_EQ_I(R[RT_RETRAINS], RATE_FAIR);
    v.retrains = 7; run(&v, 5); CHECK_EQ_I(R[RT_RETRAINS], RATE_POOR);

    /* blocks sent again count for a minute, then the newer ones decide */
    v = clean(); v.blocks = 119; v.blocks_bad = 16;
    CHECK_EQ_I(of(RT_BLOCKS, &v), RATE_POOR);
    for (i = 0; i < 30; i++) { v.blocks += 10; run(&v, 1); }
    CHECK_EQ_I(R[RT_BLOCKS], RATE_FAIR);
    for (i = 0; i < 60; i++) { v.blocks += 10; run(&v, 1); }
    CHECK_EQ_I(R[RT_BLOCKS], RATE_GOOD);
    v.blocks_bad += 40;                                 /* and new ones show in a long call */
    for (i = 0; i < 10; i++) { v.blocks += 10; run(&v, 1); }
    CHECK_EQ_I(R[RT_BLOCKS], RATE_POOR);

    /* echo, level and round trip do not lower the line's rating; the others do */
    v = clean(); v.near_x10 = 30; v.level_x10 = -400; v.rtd_ms = 900;
    CHECK_EQ_I(of(RT_LINE, &v), RATE_GOOD);
    CHECK_EQ_I(R[RT_ECHO], RATE_POOR); CHECK_EQ_I(R[RT_LEVEL], RATE_POOR); CHECK_EQ_I(R[RT_RTD], RATE_POOR);
    for (i = 0; i < (int)sizeof in_line; i++) {
        v = clean();
        switch (in_line[i]) {
        case RT_SNR: v.snr_x10 = 300; break;
        case RT_RESP: v.loss_x10 = -60; break;
        case RT_BLOCKS: v.blocks_bad = 10; break;
        case RT_RETRAINS: v.retrains = 1; break;
        default: v.shifts_down = 1; break;
        }
        CHECK_EQ_I(of(RT_LINE, &v), RATE_FAIR); CHECK_EQ_I(rating_worst(R), in_line[i]);
    }
    v = clean(); v.snr_x10 = 300; v.retrains = 5;       /* the worst of two is named */
    CHECK_EQ_I(of(RT_LINE, &v), RATE_POOR); CHECK_EQ_I(rating_worst(R), RT_RETRAINS);
}

static void test_no_data(void)
{
    rating_in_t v = clean();
    int i;
    /* the call's first seconds: averages from five, counts from ten */
    rating_start(&T, R);
    run(&v, 4); CHECK_EQ_I(R[RT_SNR], RATE_NONE); CHECK_EQ_I(R[RT_LEVEL], RATE_NONE); CHECK_EQ_I(R[RT_ECHO], RATE_NONE);
    run(&v, 1); CHECK_EQ_I(R[RT_SNR], RATE_GOOD); CHECK_EQ_I(R[RT_RETRAINS], RATE_NONE);
    run(&v, 5); CHECK_EQ_I(R[RT_RETRAINS], RATE_GOOD);
    v.blocks = 99; v.blocks_bad = 50; CHECK_EQ_I(of(RT_BLOCKS, &v), RATE_NONE);
    v.blocks = 100; CHECK_EQ_I(of(RT_BLOCKS, &v), RATE_POOR);
    /* what the call does not have, and seconds that are not of data */
    v = clean();
    v.level_x10 = v.snr_x10 = v.near_x10 = v.far_x10 = v.loss_x10 = v.rtd_ms = ST_NO_FIGURE; v.blocks = 0;
    (void)of(0, &v);
    for (i = RT_DOWN; i <= RT_BLOCKS; i++) CHECK_EQ_I(R[i], RATE_NONE);
    v = clean(); v.steady = 0;
    CHECK_EQ_I(of(RT_SNR, &v), RATE_NONE); CHECK_EQ_I(R[RT_LEVEL], RATE_NONE);
    /* one of the two echoes alone */
    v = clean(); v.far_x10 = ST_NO_FIGURE; CHECK_EQ_I(of(RT_ECHO, &v), RATE_GOOD);
    v = clean(); v.near_x10 = ST_NO_FIGURE; v.far_x10 = 100; CHECK_EQ_I(of(RT_ECHO, &v), RATE_POOR);
    rating_start(&T, R);
    for (i = 0; i < RT_COUNT; i++) CHECK_EQ_I(R[i], RATE_NONE);
}

static void test_hold(void)
{
    rating_in_t v = clean(), w = clean();
    int i, changes = 0, was;
    (void)of(0, &v);
    /* the round trip has no average, so its rating shows the hold alone */
    w.rtd_ms = 100;
    run(&w, 4); CHECK_EQ_I(R[RT_RTD], RATE_GOOD);
    run(&w, 1); CHECK_EQ_I(R[RT_RTD], RATE_FAIR);
    run(&v, 4); CHECK_EQ_I(R[RT_RTD], RATE_FAIR);
    run(&w, 1); run(&v, 4); CHECK_EQ_I(R[RT_RTD], RATE_FAIR);     /* begun again */
    run(&v, 1); CHECK_EQ_I(R[RT_RTD], RATE_GOOD);
    /* an SNR that swings over the limit every second, and one bad second */
    (void)of(0, &v);
    for (i = 0, was = R[RT_SNR]; i < 60; i++) {
        v.snr_x10 = i & 1 ? 335 : 345; w.rtd_ms = i & 1 ? 45 : 55; v.rtd_ms = w.rtd_ms;
        run(&v, 1); changes += R[RT_SNR] != was || R[RT_RTD] != RATE_GOOD; was = R[RT_SNR];
    }
    CHECK_EQ_I(changes, 0);
    v = clean(); (void)of(0, &v);
    v.snr_x10 = 200; run(&v, 1); v.snr_x10 = 448; run(&v, 15); CHECK_EQ_I(R[RT_SNR], RATE_GOOD);
    /* a retrain: its seconds do not count, the ratings stand */
    v.steady = 0; v.snr_x10 = 0; run(&v, 10); CHECK_EQ_I(R[RT_SNR], RATE_GOOD);
}

static void test_modulations(void)
{
    static const struct { st_mod_t m; uint32_t up; int good, fair; } k[] = {
        { ST_MOD_V34, 33600, 340, 250 }, { ST_MOD_V34, 2400, 340, 250 }, { ST_MOD_V90, 31200, 340, 250 },
        { ST_MOD_X2, 28800, 340, 250 }, { ST_MOD_K56FLEX, 28800, 340, 250 },
        { ST_MOD_V22BIS, 2400, 260, 230 }, { ST_MOD_V22BIS, 1200, 190, 160 }, { ST_MOD_V22, 1200, 190, 160 },
        { ST_MOD_BELL212A, 1200, 190, 160 } };
    static const st_mod_t none[] = { ST_MOD_NONE, ST_MOD_V92, ST_MOD_V32BIS, ST_MOD_V32, ST_MOD_V32TERBO, ST_MOD_V21, ST_MOD_BELL103,
        ST_MOD_V23, ST_MOD_HST, ST_MOD_VFC };
    rating_in_t v;
    char t[400];
    sbuf_t b;
    size_t i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) {
        v = clean(); v.modulation = k[i].m; v.up_bps = k[i].up;
        v.snr_x10 = k[i].good; CHECK_EQ_I(of(RT_SNR, &v), RATE_GOOD);
        v.snr_x10 = k[i].good - 1; CHECK_EQ_I(of(RT_SNR, &v), RATE_FAIR);
        v.snr_x10 = k[i].fair; CHECK_EQ_I(of(RT_SNR, &v), RATE_FAIR);
        v.snr_x10 = k[i].fair - 1; CHECK_EQ_I(of(RT_SNR, &v), RATE_POOR);
    }
    for (i = 0; i < sizeof none / sizeof none[0]; i++) {
        v = clean(); v.modulation = none[i]; CHECK_EQ_I(of(RT_SNR, &v), RATE_NONE);
    }
    /* the speed towards the caller, only where it is PCM and the port allows it */
    v = clean(); v.modulation = ST_MOD_V90; v.down_bps = 40000; CHECK_EQ_I(of(RT_DOWN, &v), RATE_GOOD);
    v.down_bps = 38666; CHECK_EQ_I(of(RT_DOWN, &v), RATE_FAIR); CHECK_EQ_I(R[RT_LINE], RATE_FAIR); CHECK_EQ_I(rating_worst(R), RT_DOWN);
    v.down_max = 38666; CHECK_EQ_I(of(RT_DOWN, &v), RATE_NONE); CHECK_EQ_I(R[RT_LINE], RATE_GOOD);

    /* the popups' words have the limits that are in force */
#define SAYS(which, m, up, want) do { sb_init(&b, t, sizeof t); rating_limits(&b, which, m, up); CHECK(sb_end(&b) > 0 && !strcmp(t, want)); } while (0)
    SAYS(RT_SNR, ST_MOD_V34, 33600, "34 dB and up|25 to 34 dB|under 25 dB");
    SAYS(RT_SNR, ST_MOD_V22BIS, 2400, "26 dB and up|23 to 26 dB|under 23 dB");
    SAYS(RT_RTD, ST_MOD_V34, 33600, "up to 50 ms|50 to 300 ms|over 300 ms");
    SAYS(RT_RESP, ST_MOD_V34, 33600, "up to 5 dB down|5 to 8 dB down|over 8 dB down");
    SAYS(RT_BLOCKS, ST_MOD_V34, 33600, "up to 1 %|1 to 5 %|over 5 %");
    SAYS(RT_DOWN, ST_MOD_V90, 33600, "40000 bit/s and up|less|");
    SAYS(RT_LEVEL, ST_MOD_V34, 33600, "-9 to -25 dBm0|-25 to -35, or louder than -9|under -35 dBm0");
    for (i = 0; i < RT_COUNT; i++) {
        const char *q;
        int bars = 0;
        sb_init(&b, t, sizeof t); rating_text(&b, (int)i, ST_MOD_V34, 33600); CHECK(sb_end(&b) > 0);
        for (q = t; *q; q++) { bars += *q == '|'; CHECK(*q != '"' && *q != '<' && *q != '&' && *q != '\\'); }
        CHECK_EQ_I(bars, 3);
    }
}

/* Calls between two modems of another make: level, SNR, echo, round trip and
 * response as those modems reported them. They test the rules, not the
 * limits, since another modem measures in its own way. */
static void test_calls(void)
{
    static const struct {
        st_mod_t m; uint32_t down, up; int level, snr, near, far, rtd; uint32_t shifts_down; int line, worst;
    } k[] = {
        { ST_MOD_V34, 33600, 33600, -171, 448, 176, 585, 0, 0, RATE_GOOD, -1 },
        { ST_MOD_V34, 33600, 33600, -170, 454, 175, 593, 0, 0, RATE_GOOD, -1 },
        { ST_MOD_V34, 31200, 31200, -196, 397, 154, 471, 9, 0, RATE_GOOD, -1 },
        { ST_MOD_V34, 31200, 31200, -196, 399, 151, 505, 9, 0, RATE_GOOD, -1 },
        { ST_MOD_V90, 30666, 24000, -243, 318, 158, ST_NO_FIGURE, 9, 0, RATE_FAIR, RT_SNR },
        { ST_MOD_V90, 37333, 26400, -244, 362, 157, ST_NO_FIGURE, 9, 0, RATE_FAIR, RT_DOWN } };
    size_t i;
    for (i = 0; i < sizeof k / sizeof k[0]; i++) {
        rating_in_t v = clean();
        v.modulation = k[i].m; v.down_bps = k[i].down; v.up_bps = k[i].up; v.level_x10 = k[i].level; v.snr_x10 = k[i].snr;
        v.near_x10 = k[i].near; v.far_x10 = k[i].far; v.rtd_ms = k[i].rtd; v.loss_x10 = -20;
        CHECK_EQ_I(of(RT_LINE, &v), k[i].line); CHECK_EQ_I(rating_worst(R), k[i].worst);
        CHECK_EQ_I(R[RT_LEVEL], RATE_GOOD); CHECK_EQ_I(R[RT_ECHO], RATE_GOOD); CHECK_EQ_I(R[RT_RTD], RATE_GOOD);
        CHECK_EQ_I(R[RT_RESP], RATE_GOOD); CHECK_EQ_I(R[RT_RETRAINS], RATE_GOOD); CHECK_EQ_I(R[RT_SHIFTS], RATE_GOOD);
    }
}

int main(void)
{
    test_limits();
    test_no_data();
    test_hold();
    test_modulations();
    test_calls();
    T_REPORT("test_rating");
}
