/* Caller ID: the messages octet by octet, and the signals by their length,
 * their tones and what a receiver written from the standard reads in them.
 * With a directory as argument the signals are also written there as 16-bit
 * raw files, for cid_decode.py and other decoders. */
#include <string.h>
#include "../../test/test.h"
#include "../cid.h"
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int16_t sig[8000 * 5];
static const char *dir;

static int play(cid_tx *t, const char *name)
{
    int n = 0, i; int16_t v;
    while (n < (int)(sizeof sig / sizeof sig[0]) && cid_tx_tick(t, &v)) sig[n++] = v;
    for (i = 0; i < 100; i++) { CHECK_EQ_I(cid_tx_tick(t, &v), 0); CHECK_EQ_I(v, 0); }
    if (dir) {
        char path[256]; FILE *f;
        snprintf(path, sizeof path, "%s/%s.raw", dir, name);
        f = fopen(path, "wb");
        CHECK(f != NULL);
        if (f) { CHECK_EQ_I(fwrite(sig, 2, (size_t)n, f), n); fclose(f); }
    }
    return n;
}

/* the amplitude of a tone in n samples */
static double tone(const int16_t *x, int n, double hz)
{
    double a = 0, b = 0; int i;
    for (i = 0; i < n; i++) { a += x[i] * cos(2 * M_PI * hz * i / 8000); b += x[i] * sin(2 * M_PI * hz * i / 8000); }
    return 2 * sqrt(a * a + b * b) / n;
}

/* bit k: the stronger of the two tones over its 6 whole samples */
static int bit_at(int k, double mark, double space)
{
    int at = (k * 20 + 2) / 3;
    return tone(sig + at, 6, mark) > tone(sig + at, 6, space);
}

static void known(cid_info *c)
{
    memset(c, 0, sizeof *c);
    strcpy(c->number, "5550100"); strcpy(c->name, "FRONT DESK");
    c->month = 12; c->day = 28; c->hour = 9; c->minute = 5;
}

static void test_messages(void)
{
    static const uint8_t sdmf[] = { 0x04, 15, '1','2','2','8','0','9','0','5','5','5','5','0','1','0','0' };
    static const uint8_t mdmf[] = { 0x80, 31, 1, 8, '1','2','2','8','0','9','0','5', 2, 7, '5','5','5','0','1','0','0',
                                    7, 10, 'F','R','O','N','T',' ','D','E','S','K' };
    static const uint8_t priv[] = { 0x80, 16, 1, 8, '1','2','2','8','0','9','0','5', 4, 1, 'P', 8, 1, 'P' };
    uint8_t m[CID_MSG_MAX]; cid_info c; size_t n, i; unsigned sum;
    known(&c);
    n = cid_message(m, sizeof m, CID_SDMF, &c);
    CHECK_EQ_I(n, sizeof sdmf + 1); CHECK(memcmp(m, sdmf, sizeof sdmf) == 0);
    n = cid_message(m, sizeof m, CID_MDMF, &c);
    CHECK_EQ_I(n, sizeof mdmf + 1); CHECK(memcmp(m, mdmf, sizeof mdmf) == 0);
    CHECK_EQ_I(cid_message(m, sizeof m, CID_ETSI, &c), sizeof mdmf + 1); CHECK(memcmp(m, mdmf, sizeof mdmf) == 0);
    CHECK_EQ_I(cid_message(m, sizeof m, CID_OFF, &c), 0);
    CHECK_EQ_I(cid_message(m, sizeof m, CID_FORMATS, &c), 0);
    CHECK_EQ_I(cid_message(m, sizeof mdmf, CID_MDMF, &c), 0);
    /* private: neither the number nor the name is in it */
    c.identity = CID_PRIVATE;
    n = cid_message(m, sizeof m, CID_MDMF, &c);
    CHECK_EQ_I(n, sizeof priv + 1); CHECK(memcmp(m, priv, sizeof priv) == 0);
    n = cid_message(m, sizeof m, CID_SDMF, &c);
    CHECK_EQ_I(n, 12); CHECK_EQ_I(m[10], 'P');
    c.identity = CID_UNAVAILABLE;
    n = cid_message(m, sizeof m, CID_SDMF, &c);
    CHECK_EQ_I(n, 12); CHECK_EQ_I(m[10], 'O');
    /* the longest: number and name full, name cut to 15 for Bellcore */
    known(&c); memset(c.number, '7', CID_NUMBER_MAX); memset(c.name, 'N', CID_NAME_MAX);
    n = cid_message(m, sizeof m, CID_ETSI, &c);
    CHECK_EQ_I(n, 2 + 10 + 22 + 52 + 1);
    for (sum = 0, i = 0; i < n; i++) sum += m[i];
    CHECK_EQ_I(sum & 0xff, 0);
    CHECK_EQ_I(cid_message(m, sizeof m, CID_MDMF, &c), 2 + 10 + 22 + 17 + 1);
    /* no clock: no date parameter */
    known(&c); c.month = 0;
    CHECK_EQ_I(cid_message(m, sizeof m, CID_ETSI, &c), sizeof mdmf + 1 - 10);
}

static void test_text(void)
{
    char b[256]; cid_info c;
    known(&c);
    cid_text(b, sizeof b, &c, 0);
    CHECK(strcmp(b, "DATE = 1228\r\nTIME = 0905\r\nNMBR = 5550100\r\nNAME = FRONT DESK\r\n") == 0);
    cid_text(b, sizeof b, &c, 1);
    CHECK(strncmp(b, "MESG = 801F01083132323830393035", 31) == 0);
    CHECK_EQ_I(cid_text(b, 20, &c, 0), 0); CHECK_EQ_I(b[0], 0);
    c.identity = CID_PRIVATE;
    cid_text(b, sizeof b, &c, 0);
    CHECK(strcmp(b, "DATE = 1228\r\nTIME = 0905\r\nNMBR = P\r\nNAME = P\r\n") == 0);
}

static void test_data(int format, const char *name)
{
    int v23 = format == CID_ETSI;
    double mark = v23 ? 1300 : 1200, space = v23 ? 2100 : 2200;
    uint8_t m[CID_MSG_MAX]; cid_info c; cid_tx t; int n, len, i, k, v, bad = 0;
    known(&c);
    n = (int)cid_message(m, sizeof m, format, &c);
    cid_tx_data(&t, format, m, (size_t)n, 5000);
    len = play(&t, name);
    CHECK_EQ_I(len, ((300 + 180 + 10 * n + 4) * 20 + 2) / 3);
    for (i = 0; i < 300; i++) bad += bit_at(i, mark, space) != (i & 1);
    for (; i < 480; i++) bad += !bit_at(i, mark, space);
    for (k = 0; k < n; k++, i += 10) {
        for (v = 0; v < 8; v++) bad += bit_at(i + 1 + v, mark, space) != (m[k] >> v & 1);
        bad += bit_at(i, mark, space) || !bit_at(i + 9, mark, space);
    }
    for (k = 0; k < 4; k++) bad += !bit_at(i + k, mark, space);
    CHECK_EQ_I(bad, 0);
    CHECK_NEAR(tone(sig + 2000, 1200, mark), 5000, 25);     /* the 180 bits of mark */
    /* no jump of phase: a step is never longer than the higher tone's */
    for (i = 1; i < len; i++) if (abs(sig[i] - sig[i - 1]) > 2 * 5000 * sin(M_PI * space / 8000) + 40) bad++;
    CHECK_EQ_I(bad, 0);
}

int main(int argc, char **argv)
{
    if (argc > 1) dir = argv[1];
    test_messages(); test_text();
    test_data(CID_SDMF, "sdmf"); test_data(CID_MDMF, "mdmf"); test_data(CID_ETSI, "etsi");
    T_REPORT("test_cid");
}
