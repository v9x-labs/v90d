/* Ringing: the line's timetable for every caller ID format against the
 * windows of EN 300 659-1 clause 6, the answer, no answer, and the states of
 * the telephone layer round it. */
#include <string.h>
#include "../../test/test.h"
#include "../tel.h"

#define MS(x) ((long)(x) * 8)
enum { SECS = 70 };

/* one ring out, nobody answering, as runs of the line's state */
typedef struct { int line, sound; long from, n; } run_t;
static run_t runs[400]; static int n_runs;
static tel_t T;

static void config(ringout_cfg *c, int format, int eu, int rings)
{
    memset(c, 0, sizeof *c);
    c->format = format; c->eu = eu; c->rings = rings; c->data_amp = 5000;
    strcpy(c->who.number, "5550100"); strcpy(c->who.name, "FRONT DESK");
    c->who.month = 12; c->who.day = 28;
}

/* sound: a stretch of what is sent, silences up to 3 ms inside it included */
static long ring_all(const ringout_cfg *c)
{
    tel_cfg tc; long n, quiet = 1000; int bad = 0;
    memset(&tc, 0, sizeof tc);
    tel_init(&T, &tc);
    n_runs = 0;
    CHECK_EQ_I(tel_ring(&T, c), 1);
    CHECK_EQ_I(tel_ring(&T, c), 0);
    for (n = 0; n < MS(SECS * 1000) && T.state == TEL_RINGOUT; n++) {
        int16_t v = tel_tick(&T, 0, 0);
        int line = T.ringout.line, sound;
        if (T.state != TEL_RINGOUT) break;
        quiet = v ? 0 : quiet + 1;
        sound = quiet < MS(3);
        if (v && !(line & RINGOUT_ONHOOK)) bad++;               /* nobody would hear it */
        if (v && line & RINGOUT_RING) bad++;
        if (!n_runs || runs[n_runs - 1].line != line || runs[n_runs - 1].sound != sound) {
            if (n_runs == 400) break;
            runs[n_runs].line = line; runs[n_runs].sound = sound; runs[n_runs].from = n; runs[n_runs++].n = 0;
        }
        runs[n_runs - 1].n++;
    }
    CHECK_EQ_I(bad, 0);
    return n;
}

static int find(int from, int line, int sound)
{
    for (; from < n_runs; from++)
        if ((line < 0 || (runs[from].line & RINGOUT_RING) == line) && (sound < 0 || runs[from].sound == sound)) return from;
    return n_runs - 1;
}
static double at(int i) { return runs[i].from / 8.0; }
static double end(int i) { return (runs[i].from + runs[i].n) / 8.0; }
static void between(double x, double lo, double hi) { CHECK(x >= lo && x <= hi); if (x < lo || x > hi) printf("    %.1f ms, wants %.1f to %.1f\n", x, lo, hi); }

static void test_cadence(void)
{
    ringout_cfg c; int eu, k, r; long n;
    for (eu = 0; eu < 2; eu++) {
        double on = eu ? 1000 : 2000;
        config(&c, CID_OFF, eu, 3);
        n = ring_all(&c);
        CHECK_NEAR(n / 8.0, 3 * on + 2 * 4000, 1);
        CHECK_EQ_I(n_runs, 5);
        for (k = 0, r = 0; k < 5; k += 2, r++) { CHECK_EQ_I(runs[k].line, RINGOUT_RING); CHECK_NEAR(at(k), r * (on + 4000), 1); CHECK_NEAR(runs[k].n / 8.0, on, 1); }
        CHECK_EQ_I(T.state, TEL_ONHOOK); CHECK_EQ_I(T.end, TEL_END_NO_ANSWER); CHECK_EQ_I(T.answered_this, 0); CHECK_EQ_I(T.rung_this, 1);
    }
}

static void test_after(int format)
{
    ringout_cfg c; int k, eu, d, r2;
    /* a short message and the longest, in each rhythm */
    for (k = 0; k < 4; k++) {
        eu = k & 1;
        config(&c, format, eu, 2);
        if (k & 2) { memset(c.who.number, '5', 20); memset(c.who.name, 'W', 50); }
        ring_all(&c);
        CHECK_EQ_I(runs[0].line, RINGOUT_RING);
        d = find(1, 0, 1); r2 = find(d, RINGOUT_RING, -1);
        between(at(d) - end(0), 500, 1999);             /* T5 */
        CHECK_NEAR(at(d) - end(0), 700, 1);
        between(at(r2) - end(d), 200, 5000);            /* T6 */
        CHECK_NEAR(at(r2), eu ? 5000 : 6000, 1);        /* the cadence is not moved */
        printf("  format %d, %s rhythm, %s message: ends %.0f ms after the ring, %.0f ms before the next\n", format, eu ? "1/4 s" : "2/4 s",
               k & 2 ? "longest" : "short", end(d) - end(0), at(r2) - end(d));
    }
}

static void test_answer(void)
{
    /* at 1 s in the first ring, in the data, between rings, in the second ring */
    static const int when[] = { 1000, 3000, 5000, 7000 };
    ringout_cfg c; tel_cfg tc; unsigned k; long n; int bad;
    for (k = 0; k < 4; k++) {
        memset(&tc, 0, sizeof tc); tel_init(&T, &tc);
        config(&c, CID_MDMF, 0, 4); tel_ring(&T, &c);
        for (n = 0; n < MS(when[k]); n++) tel_tick(&T, 0, 0);
        CHECK_EQ_I(T.state, TEL_RINGOUT);
        for (n = 0, bad = 0; n < MS(1000) && T.state == TEL_RINGOUT; n++) {
            int16_t v = tel_tick(&T, 1, 0);
            if (T.state == TEL_RINGOUT) bad += v != 0 || T.ringout.line != 0;
        }
        CHECK_EQ_I(bad, 0);                             /* silent from the first sample */
        CHECK_EQ_I(T.state, TEL_ANSWERED); CHECK_NEAR(n / 8.0, 200, 1);
        CHECK_EQ_I(T.answered_this, 1); CHECK_EQ_I(T.calls, 1);
        for (n = 0; n < MS(260); n++) tel_tick(&T, 0, 0);
        CHECK_EQ_I(T.state, TEL_ONHOOK); CHECK_EQ_I(T.end, TEL_END_CALLER);
    }
    /* a loop closed for 100 ms is no answer; the ringing goes on 1 s later */
    tel_init(&T, &tc); config(&c, CID_OFF, 0, 4); tel_ring(&T, &c);
    for (n = 0; n < MS(1000); n++) tel_tick(&T, 0, 0);
    for (n = 0; n < MS(100); n++) tel_tick(&T, 1, 0);
    CHECK_EQ_I(T.state, TEL_RINGOUT);
    for (n = 0; n < MS(3000); n++) { tel_tick(&T, 0, 0); if (T.ringout.line & RINGOUT_RING) break; }
    CHECK_NEAR(n / 8.0, 1000, 2); CHECK_EQ_I(T.ringout.rung, 2);
    /* ended by the owner; off hook the port cannot be rung */
    CHECK_EQ_I(tel_end_unanswered(&T), 1);
    CHECK_EQ_I(T.state, TEL_ONHOOK); CHECK_EQ_I(T.ringout.line, 0); CHECK_EQ_I(T.end, TEL_END_FAR);
    for (n = 0; n < 10; n++) tel_tick(&T, 1, 0);
    CHECK_EQ_I(tel_ring(&T, &c), 0);
}

/* another line behind the number: the tones follow the owner */
static void test_far(void)
{
    static const struct { tel_far far; tel_state want; } end_of[] = {
        { TEL_FAR_ANSWERED, TEL_ANSWERED }, { TEL_FAR_BUSY, TEL_BUSY }, { TEL_FAR_SILENT, TEL_TIMEOUT } };
    tel_cfg c; unsigned k; long n, heard;
    for (k = 0; k < 3; k++) {
        memset(&c, 0, sizeof c); strcpy(c.number, "0"); c.rings = 1;
        tel_init(&T, &c);
        for (n = 0; n < MS(100); n++) tel_tick(&T, 1, 0);
        for (n = 0; n < 10; n++) { int i; for (i = 0; i < MS(60); i++) tel_tick(&T, 0, 0); for (i = 0; i < MS(40); i++) tel_tick(&T, 1, 0); }
        for (n = 0; n < MS(1000) && T.state != TEL_CONNECTING; n++) tel_tick(&T, 1, 0);
        CHECK_EQ_I(T.state, TEL_CONNECTING);
        T.far = TEL_FAR_RINGING;
        for (n = 0, heard = 0; n < MS(30000); n++) heard += tel_tick(&T, 1, 0) != 0;
        CHECK_EQ_I(T.state, TEL_CONNECTING);            /* however long it rings */
        CHECK_NEAR(heard / 8.0, 10000, 100);            /* 2 s in 6 s */
        T.far = end_of[k].far;
        tel_tick(&T, 1, 0);
        CHECK_EQ_I(T.state, end_of[k].want);
    }
}

int main(void)
{
    test_cadence();
    test_after(CID_SDMF); test_after(CID_MDMF); test_after(CID_ETSI);
    test_answer(); test_far();
    T_REPORT("test_ringout");
}
