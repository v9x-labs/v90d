/* The detector of a fax machine's signals before T.30 begins: the calling tone
 * at the edges of its tolerances, whole and cut short by our answer tone, weak,
 * noisy and under that tone's echo; the flags of T.30's preamble; and the
 * signals that it must not take for either. */
#include <math.h>
#include <string.h>
#include "test.h"
#include "../cngdet.h"
#include "tools/rec.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define FS 8000
#define DBM0(d) (15770.0 * 1.41421356 * pow(10, (d) / 20.0))    /* the peak of a tone */

static cngdet_t D;
static long now, found, flags;          /* samples; the first sample with the calling tone and with flags, -1: none */
static int ours;                        /* our answer tone is on */
static uint32_t rnd = 1;
static double noise_rms, echo;          /* echo: peak of our ANSam in what is heard */
static double ph[2];

static double gauss(void)
{
    double s = 0; int i;
    for (i = 0; i < 12; i++) { rnd = rnd * 1664525u + 1013904223u; s += (rnd >> 8) / 16777216.0; }
    return s - 6;
}
static void begin(void)
{
    cngdet_init(&D); now = 0; found = flags = -1; ours = 0; noise_rms = echo = 0; rnd = 1; memset(ph, 0, sizeof ph);
}
static void put(double y)
{
    int hit;
    if (ours && echo > 0) {             /* V.8, 7.2: 15 Hz on the envelope, a reversal each 450 ms */
        double t = now / (double)FS;
        y += echo * (1 + 0.2 * sin(2 * M_PI * 15 * t)) * sin(2 * M_PI * 2100 * t) * (now / 3600 % 2 ? -1 : 1);
    }
    y += noise_rms * gauss();
    y = y > 32767 ? 32767 : y < -32768 ? -32768 : y;
    hit = cngdet_tick(&D, (int16_t)lround(y), ours);
    if (hit & CNGDET_TONE && found < 0) found = now;
    if (hit & CNGDET_FLAGS && flags < 0) flags = now;
    now++;
}
/* up to two tones for ms */
static void tone(double f1, double a1, double f2, double a2, double ms)
{
    long i, n = (long)(ms * 8);
    for (i = 0; i < n; i++) {
        put(a1 * sin(ph[0]) + a2 * sin(ph[1]));
        ph[0] += 2 * M_PI * f1 / FS; ph[1] += 2 * M_PI * f2 / FS;
    }
}
static void quiet(double ms) { tone(0, 0, 0, 0, ms); }
/* tones for ms, our answer tone from ms `at` of them on */
static void met(double f1, double a1, double f2, double a2, double ms, double at)
{
    tone(f1, a1, f2, a2, at); ours = 1; tone(f1, a1, f2, a2, ms - at);
}

static const double f[] = { 1062, 1081, 1100, 1119, 1138 }, lvl[] = { -6, -20, -38 };
#define NF 5
static void wanted(void)
{
    static const double on[] = { 425, 500, 575 }, cut[] = { 110, 140, 200, 290, 400 };
    size_t i, j, l; int start, k;
    for (i = 0; i < NF; i++) for (l = 0; l < 3; l++) {
        /* one whole burst, told 50 ms after its end at the latest */
        for (j = 0; j < 3; j++) {
            begin(); quiet(803 + 3.7 * (double)(i + j)); start = (int)now;
            tone(f[i], DBM0(lvl[l]), 0, 0, on[j]); quiet(100);
            CHECK(found >= start + (long)(on[j] * 8) - 80 && found <= start + (long)((on[j] + 50) * 8)); CHECK(D.held);
        }
        /* one that ends early because our answer tone has begun, at ten places of the detector's blocks */
        for (j = 0; j < sizeof cut / sizeof cut[0]; j++) for (k = 0; k < 10; k++) {
            begin(); echo = DBM0(lvl[l] - 6); quiet(203 + k); met(f[i], DBM0(lvl[l]), 0, 0, cut[j], k * 6);
            quiet(100); CHECK(found >= 0 && D.held);
            if (found < 0) printf("  %g Hz, %g dBm0, cut after %g ms: not found\n", f[i], lvl[l], cut[j]);
        }
    }
    /* our answer tone comes back up to 10 dB louder than the caller's tone */
    for (i = 0; i < NF; i++) for (start = 0; start < 9; start++) {
        begin(); echo = DBM0(-20); ours = 1; quiet(300 + 53 * start); tone(f[i], DBM0(-30), 0, 0, 500); quiet(100); CHECK(found >= 0);
    }
    /* noise 10 dB under the tone, over the whole band */
    for (i = 0; i < NF; i++) {
        begin(); noise_rms = DBM0(-40) / 1.41421356; echo = DBM0(-30); quiet(700); met(f[i], DBM0(-30), 0, 0, 500, 200); quiet(100); CHECK(found >= 0);
    }
    /* it stays held through our answer tone, and other bursts do not end it */
    begin(); echo = DBM0(-20); quiet(300); tone(1100, DBM0(-12), 0, 0, 500); quiet(1500); ours = 1; quiet(5000); CHECK(D.held);
    begin(); echo = DBM0(-20); ours = 1; for (k = 0; k < 3; k++) { tone(1100, DBM0(-12), 0, 0, 500); quiet(3000); }
    CHECK(D.held);
}

/* the flags of T.30's preamble, 01111110 at 300 bit/s in V.21's channel No. 2 */
static void preamble(double a, double shift, double ms, int bit)
{
    long i, n = (long)(ms * 8);
    for (i = 0; i < n; i++) {
        int b = (int)((i * 300 / FS + bit) % 8);
        put(a * sin(ph[0])); ph[0] += 2 * M_PI * ((b == 0 || b == 7 ? 1850 : 1650) + shift) / FS;
    }
}
static void wanted_flags(void)
{
    static const double shift[] = { -12, 0, 12 };
    size_t i, l; int k;
    for (i = 0; i < 3; i++) for (l = 0; l < 3; l++) for (k = 0; k < 8; k++) {
        begin(); quiet(300 + k); preamble(DBM0(lvl[l]), shift[i], 850, k); CHECK(flags >= 0 && found < 0);
        if (flags < 0) printf("  flags %+g Hz, %g dBm0, from bit %d: not found\n", shift[i], lvl[l], k);
    }
    begin(); noise_rms = DBM0(-40) / 1.41421356; quiet(300); preamble(DBM0(-25), 0, 850, 0); CHECK(flags >= 0);
    begin(); echo = DBM0(-30); ours = 1; quiet(300); preamble(DBM0(-20), 0, 850, 0); CHECK(flags >= 0);
}

static void none(const char *what)
{
    if (found >= 0) printf("  %s: taken for the calling tone after %ld ms\n", what, found / 8);
    if (flags >= 0) printf("  %s: taken for flags after %ld ms\n", what, flags / 8);
    CHECK(found < 0 && flags < 0 && !D.held);
}
/* a carrier shifted between two frequencies at 300 bit/s */
static void fsk(double mark, double space, double a, double ms)
{
    long i, n = (long)(ms * 8); int bit = 1;
    for (i = 0; i < n; i++) {
        if (i % 27 == 0) { rnd = rnd * 1664525u + 1013904223u; bit = (int)(rnd >> 20 & 1); }
        put(a * sin(ph[0])); ph[0] += 2 * M_PI * (bit ? mark : space) / FS;
    }
}
/* V.22's low channel: 600 baud, four phases, the caller's carrier at 1200 Hz */
static void v22(double a, double ms)
{
    long i, n = (long)(ms * 8); double turn = 0;
    for (i = 0; i < n; i++) {
        if (i % 40 < 3 && i % 13 == 0) { rnd = rnd * 1664525u + 1013904223u; turn += M_PI / 2 * (rnd >> 20 & 3); }
        put(a * sin(ph[0] + turn)); ph[0] += 2 * M_PI * 1200 / FS;
    }
}
/* voiced sounds and pauses: a pitch of 90 to 250 Hz, resonances that move */
static void voice(double a, double s)
{
    long i, n = (long)(s * FS), left = 0; double p = 0, dp = 0, r[3] = { 0 }, y1[3] = { 0 }, y2[3] = { 0 }; int on = 0, k;
    for (i = 0; i < n; i++) {
        double e = 0, y = 0;
        if (left-- <= 0) {
            rnd = rnd * 1664525u + 1013904223u; on = (rnd >> 20) % 4 != 0; left = 400 + (long)((rnd >> 10) % 5000);
            dp = (90 + (rnd >> 18) % 160) / (double)FS;
            r[0] = 300 + (rnd >> 12) % 500; r[1] = 900 + (rnd >> 9) % 1300; r[2] = 2300 + (rnd >> 7) % 700;
        }
        p += dp; dp *= 1 + 1e-5 * gauss();
        if (p >= 1) { p -= 1; e = on; }
        for (k = 0; k < 3; k++) {
            double q = 0.975, o = 2 * q * cos(2 * M_PI * r[k] / FS) * y1[k] - q * q * y2[k] + e;
            y2[k] = y1[k]; y1[k] = o; y += o / (k + 1);
        }
        put(a * y / 3);
    }
}

static void unwanted(void)
{
    static const double row[] = { 697, 770, 852, 941 }, col[] = { 1209, 1336, 1477, 1633 };
    static const double near_[] = { 980, 1000, 1020, 1035, 1165, 1180, 1200, 1209, 1300, 1400, 1500, 1650, 1800, 1850, 2100, 2200, 2225 };
    static const double two[][2] = { { 1100, 1300 }, { 1100, 1700 }, { 900, 1100 }, { 1375, 2002 }, { 1529, 2225 }, { 350, 440 }, { 440, 480 }, { 480, 620 }, { 400, 450 } };
    double a = DBM0(-15); size_t i, j; int k;
    /* wrong times: only our answer tone makes a short burst a right one */
    begin(); quiet(500); tone(1100, a, 0, 0, 12000); quiet(1000); none("a continuous tone");
    begin(); quiet(500); met(1100, a, 0, 0, 5000, 200); quiet(1000); none("a continuous tone, and our own");
    for (k = 0; k < 4; k++) { begin(); quiet(500); tone(1100, a, 0, 0, 100 + 80 * k); quiet(500); none("a short tone"); }
    begin(); quiet(500); tone(1100, a, 0, 0, 660); quiet(500); none("a long one");
    begin(); quiet(500); met(1100, a, 0, 0, 660, 100); quiet(500); none("a long one, and our own");
    begin(); quiet(500); met(1100, a, 0, 0, 70, 30); quiet(500); none("70 ms of it, and our own");
    /* other frequencies with the times of the calling tone, whole and cut */
    for (i = 0; i < sizeof near_ / sizeof near_[0]; i++) for (k = 100; k < 600; k += 50) {
        begin(); quiet(500 + k % 7); met(near_[i], a, 0, 0, k, 60); quiet(500); none("another frequency");
        begin(); quiet(500 + k % 7); tone(near_[i], a, 0, 0, k); quiet(500); none("another frequency");
    }
    /* two tones at once, one of them 1100 Hz; V.8bis's; dial, busy and ringing tones; the keys of a telephone */
    for (k = 150; k < 600; k += 50) {
        for (i = 0; i < sizeof two / sizeof two[0]; i++) { begin(); quiet(500); met(two[i][0], a, two[i][1], a, k, 60); quiet(500); none("two tones"); }
        for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) { begin(); quiet(500); met(row[i], a, col[j], a, k, 60); quiet(500); none("a telephone key"); }
    }
    begin(); tone(425, a, 0, 0, 5000); none("dial tone");
    /* a data modem that calls: V.25's 1300 Hz, V.8's CI and menu in V.21's low channel, and the others */
    for (k = 0; k < 2; k++) {
        begin(); ours = k; echo = DBM0(-20);
        for (i = 0; i < 10; i++) { tone(1285 + 15.0 * (double)(i % 3), a, 0, 0, 500 + 20.0 * (double)i); quiet(1500 + 50.0 * (double)i); }
        none("V.25 calling tone");
        for (i = 0; i < 8; i++) { fsk(980, 1180, a, 500); quiet(400 + 200 * (double)i); }
        none("V.8 CI");
        fsk(980, 1180, a, 20000); none("V.21 low channel");
        fsk(1650, 1850, a, 20000); none("V.21 high channel");
        fsk(1270, 1070, a, 20000); none("Bell 103");
        fsk(1300, 2100, a, 20000); none("V.23");
        fsk(1400, 1800, a, 20000); none("a text telephone");
        tone(1200, a, 0, 0, 3000); v22(a, 20000); none("V.22");
        for (i = 0; i < 4; i++) { v22(a, 500); quiet(3000); }
        none("V.22 in bursts");
        tone(900, a, 1500, a, 100); none("V.22bis S1");
        tone(600, a, 3000, a, 3000); tone(1800, a, 0, 0, 5000); none("V.32");
    }
    begin(); ours = 1; echo = DBM0(-10); quiet(20000); none("our own answer tone");
    begin(); noise_rms = DBM0(-20) / 1.41421356; quiet(60000); none("noise");
    begin(); voice(DBM0(-6), 600); none("voice");
    begin(); ours = 1; voice(DBM0(-6), 600); none("voice, and our own tone");
    /* a data signal after the calling tone counts more */
    for (i = 0; i < 3; i++) {
        static const double carrier[] = { 1300, 980, 1800 };
        begin(); echo = DBM0(-20); tone(1100, a, 0, 0, 500); quiet(500); CHECK(D.held); ours = 1; tone(carrier[i], a, 0, 0, 500); CHECK(!D.held);
    }
}

/* What a line heard of a call, from the answer on; the file whose name has
 * "usrb1" is A-law. fax: the caller is one that sends the calling tone */
static void recording(const char *path, int fax)
{
    static uint8_t buf[16 << 20];
    rec_t r; long i, len = rec_read("test_cngdet", path, buf, sizeof buf); int longest = 0, alaw = strstr(path, "usrb1") != NULL;
    CHECK(len > 0);
    if (len <= 0) return;
    rec_open(&r, buf, len);
    begin();
    for (i = 0; i < r.n; i++) {
        int k;
        if (i % 80 == 0) for (k = ours = 0; k < 80; k++) ours |= !rec_silent(alaw, rec_sent(&r, i + k));
        put(rec_heard(&r, i, alaw));
        if (D.on && D.len > longest) longest = D.len;
    }
    if (fax) CHECK(found >= 0 && flags < 0); else none(path);
    printf("  %s: %.1f s, near 1100 Hz for %d ms at most%s\n", path, (double)r.n / FS, longest * 10, found >= 0 ? ", the calling tone" : "");
}

int main(int argc, char **argv)
{
    int i, fax = argc > 1 && !strcmp(argv[1], "-f");
    for (i = 1 + fax; i < argc; i++) recording(argv[i], fax);
    if (argc > 1) T_REPORT("test_cngdet, recordings");
    wanted();
    wanted_flags();
    unwanted();
    T_REPORT("test_cngdet");
}
