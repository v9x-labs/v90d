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

#define CHECK_EQ_S(a, b) CHECK(strcmp((a), (b)) == 0)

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
    uint8_t m[CID_MSG_MAX]; cid_info c; size_t n, i; unsigned sum; int f;
    known(&c);
    n = cid_message(m, sizeof m, CID_SDMF, &c);
    CHECK_EQ_I(n, sizeof sdmf + 1); CHECK(memcmp(m, sdmf, sizeof sdmf) == 0);
    n = cid_message(m, sizeof m, CID_MDMF, &c);
    CHECK_EQ_I(n, sizeof mdmf + 1); CHECK(memcmp(m, mdmf, sizeof mdmf) == 0);
    for (f = CID_ETSI; f <= CID_ETSI_REVERSAL; f++) {
        CHECK_EQ_I(cid_message(m, sizeof m, f, &c), sizeof mdmf + 1); CHECK(memcmp(m, mdmf, sizeof mdmf) == 0);
    }
    CHECK_EQ_I(cid_message(m, sizeof m, CID_OFF, &c), 0);
    CHECK_EQ_I(cid_message(m, sizeof m, CID_DTMF, &c), 0);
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

/* the number called and the kind of caller, in the formats that have them */
static void test_fields(void)
{
    static const uint8_t more[] = { 3, 7, '5','5','5','0','1','0','2', 0x16, 1, 0x0c };
    static const struct { int format; size_t more; } has[] = {
        { CID_SDMF, 0 }, { CID_MDMF, 0 }, { CID_ETSI, 12 }, { CID_ETSI_PULSE, 12 }, { CID_ETSI_TONE, 12 }, { CID_ETSI_REVERSAL, 12 }, { CID_BT, 9 }, { CID_NTT, 0 } };
    uint8_t a[CID_MSG_MAX], b[CID_MSG_MAX]; cid_info c; size_t n, k; unsigned i;
    for (i = 0; i < sizeof has / sizeof has[0]; i++) {
        known(&c); n = cid_message(a, sizeof a, has[i].format, &c);
        strcpy(c.called, "5550102"); c.from = CID_FROM_DATA;
        k = cid_message(b, sizeof b, has[i].format, &c);
        CHECK_EQ_I(k, n + has[i].more);
        CHECK(memcmp(b + n - 1, more, has[i].more) == 0);
        if (!has[i].more) CHECK(memcmp(a, b, n) == 0);
    }
    /* everything in full: the longest message there is */
    memset(c.number, '7', CID_NUMBER_MAX); memset(c.name, 'N', CID_NAME_MAX); memset(c.called, '8', CID_NUMBER_MAX);
    CHECK_EQ_I(cid_message(a, sizeof a, CID_ETSI, &c), CID_MSG_MAX);
    CHECK_EQ_I(cid_message(a, sizeof a, CID_BT, &c), 2 + 10 + 22 + 22 + 22 + 1);
}

/* NTT 4.2.5: a length of 16 has a DLE before it */
static void test_ntt(void)
{
    static const uint8_t frame[] = { 0x90, 0x81, 0x87, 0x90, 0x82, 0xc0, 9, 0x82, 0x87, '5', '5', '5', '0', '1' | 0x80, '0', '0', 0x90, 0x03, 0x82, 0x50 };
    static const struct { int digits; size_t n; int length; } sizes[] = { { 7, 20, 9 }, { 13, 26, 15 }, { 14, 28, 16 }, { 15, 28, 17 }, { 16, 30, 19 }, { 17, 30, 19 }, { 20, 33, 22 } };
    uint8_t m[CID_MSG_MAX]; cid_info c; size_t n; unsigned i;
    known(&c);
    n = cid_message(m, sizeof m, CID_NTT, &c);
    CHECK_EQ_I(n, sizeof frame); CHECK(memcmp(m, frame, sizeof frame) == 0);
    CHECK_EQ_I(cid_message(m, n - 1, CID_NTT, &c), 0);
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        int dle = sizes[i].length == 16;
        memset(c.number, 0, sizeof c.number); memset(c.number, '0', (size_t)sizes[i].digits);
        CHECK_EQ_I(cid_message(m, sizeof m, CID_NTT, &c), sizes[i].n);
        CHECK_EQ_I(m[6 + dle] & 127, sizes[i].length);
        if (sizes[i].digits == 16) { CHECK_EQ_I(m[8] & 127, 16); CHECK_EQ_I(m[9] & 127, 16); }
        if (dle) CHECK_EQ_I(m[6] & 127, 16);
    }
    c.identity = CID_PRIVATE;
    CHECK_EQ_I(cid_message(m, sizeof m, CID_NTT, &c), 14);
    CHECK_EQ_I(m[7] & 127, 4); CHECK_EQ_I(m[8] & 127, 1); CHECK_EQ_I(m[9] & 127, 'P');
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
    /* V.253 table 13 example 2: type, length, digits, and the octet that makes their sum zero */
    memset(&c, 0, sizeof c); strcpy(c.number, "5550100"); strcpy(c.called, "5550102");
    cid_text(b, sizeof b, &c, 0);
    CHECK(strcmp(b, "NMBR = 5550100\r\nMESG = 03073535353031303294\r\n") == 0);
    /* the longest of both kinds fits what the serial port has for it */
    known(&c); memset(c.number, '7', CID_NUMBER_MAX); memset(c.name, 'N', CID_NAME_MAX); memset(c.called, '8', CID_NUMBER_MAX); c.from = CID_FROM_DATA;
    CHECK(cid_text(b, sizeof b, &c, 0) > 0); CHECK_EQ_I(cid_text(b, sizeof b, &c, 1), 7 + 2 * CID_MSG_MAX + 2);
}

static void test_digits(void)
{
    static const struct { int format; const char *shown, *priv, *none; } want[] = {
        { CID_DTMF, "D5550100C", "B01C", "B00C" }, { CID_DTMF_RING, "D5550100C", "B01C", "B00C" },
        { CID_DTMF_TONE, "D5550100C", "B01C", "B00C" }, { CID_DTMF_REVERSAL_TONE, "D5550100C", "B01C", "B00C" },
        { CID_DTMF_PULSE, "D5550100C", "B01C", "B00C" },
        { CID_DENMARK, "A5550100#", "D1#", "D3#" }, { CID_DENMARK_REVERSAL, "A5550100#", "D1#", "D3#" },
        { CID_SWEDEN, "A5550100C", "B10C", "B00C" }, { CID_BRAZIL, "A15550100C", "", "" },
        { CID_ETSI, "", "", "" }, { CID_NTT, "", "", "" }, { CID_OFF, "", "", "" } };
    char b[32]; cid_info c; unsigned i;
    for (i = 0; i < sizeof want / sizeof want[0]; i++) {
        known(&c);
        CHECK_EQ_I(cid_digits(b, sizeof b, want[i].format, &c), strlen(want[i].shown)); CHECK_EQ_S(b, want[i].shown);
        c.identity = CID_PRIVATE; cid_digits(b, sizeof b, want[i].format, &c); CHECK_EQ_S(b, want[i].priv);
        c.identity = CID_UNAVAILABLE; cid_digits(b, sizeof b, want[i].format, &c); CHECK_EQ_S(b, want[i].none);
    }
    known(&c);
    CHECK_EQ_I(cid_digits(b, 9, CID_DTMF, &c), 0);
    c.from = CID_FROM_DATA; cid_digits(b, sizeof b, CID_BRAZIL, &c); CHECK_EQ_S(b, "A65550100C");
    c.start = 'B'; c.stop = '#'; cid_digits(b, sizeof b, CID_SWEDEN, &c); CHECK_EQ_S(b, "B5550100#");
    c.identity = CID_PRIVATE; cid_digits(b, sizeof b, CID_SWEDEN, &c); CHECK_EQ_S(b, "B10#");
}

static void test_data(int format, const char *name)
{
    int v23 = format >= CID_ETSI, seizure = format == CID_NTT ? 0 : 300, start = seizure + (format == CID_NTT ? 100 : format == CID_BT ? 80 : 180);
    double mark = v23 ? 1300 : 1200, space = v23 ? 2100 : 2200;
    uint8_t m[CID_MSG_MAX]; cid_info c; cid_tx t; int n, len, i, k, v, bad = 0;
    known(&c); strcpy(c.called, "5550102"); c.from = CID_FROM_DATA;
    n = (int)cid_message(m, sizeof m, format, &c);
    cid_tx_data(&t, format, m, (size_t)n, 5000);
    len = play(&t, name);
    CHECK_EQ_I(len, ((start + 10 * n + 4) * 20 + 2) / 3);
    for (i = 0; i < seizure; i++) bad += bit_at(i, mark, space) != (i & 1);
    for (; i < start; i++) bad += !bit_at(i, mark, space);
    for (k = 0; k < n; k++, i += 10) {
        for (v = 0; v < 8; v++) bad += bit_at(i + 1 + v, mark, space) != (m[k] >> v & 1);
        bad += bit_at(i, mark, space) || !bit_at(i + 9, mark, space);
    }
    for (k = 0; k < 4; k++) bad += !bit_at(i + k, mark, space);
    CHECK_EQ_I(bad, 0);
    /* the whole cycles of the mark in 80 bits of it */
    CHECK_NEAR(tone(sig + seizure * 20 / 3 + 1, 480, mark), 5000, 25);
    /* no jump of phase: a step is never longer than the higher tone's */
    for (i = 1; i < len; i++) if (abs(sig[i] - sig[i - 1]) > 2 * 5000 * sin(M_PI * space / 8000) + 40) bad++;
    CHECK_EQ_I(bad, 0);
}

static void test_tones(void)
{
    cid_tx t; int n;
    cid_tx_alert(&t, 4000);
    n = play(&t, "alert");
    CHECK_EQ_I(n, 800);
    CHECK_NEAR(tone(sig, 800, 2130), 4000, 40);
    CHECK_NEAR(tone(sig, 800, 2750), 4000, 40);
    cid_tx_digits(&t, "D5550100C", 4000);
    n = play(&t, "dtmf");
    CHECK_EQ_I(n, 9 * 1120);
    CHECK_NEAR(tone(sig, 560, 941), 4000, 120);
    CHECK_NEAR(tone(sig, 560, 1633), 5035, 150);        /* 2 dB above */
    CHECK_EQ_I(sig[560], 0); CHECK_EQ_I(sig[1119], 0);
    CHECK_NEAR(tone(sig + 8 * 1120, 560, 852), 4000, 120);
    CHECK_NEAR(tone(sig + 8 * 1120, 560, 1633), 5035, 150);
    cid_tx_digits(&t, "0123456789*#ABCD", 4000);
    CHECK_EQ_I(play(&t, "dtmf_all"), 16 * 1120);
}

/* a format's own signal and level */
static void test_info(void)
{
    static const struct { int format; const char *name; } all[] = {
        { CID_DTMF_RING, "dtmf_ring" }, { CID_DENMARK, "dtmf_denmark" }, { CID_SWEDEN, "dtmf_sweden" }, { CID_BRAZIL, "dtmf_brazil" } };
    cid_info c; cid_tx t; unsigned i; int16_t v;
    for (i = 0; i < sizeof all / sizeof all[0]; i++) {
        known(&c); cid_tx_info(&t, all[i].format, &c, 5000, 4000);
        CHECK(play(&t, all[i].name) >= 9 * 1120); CHECK_NEAR(tone(sig, 560, 697) + tone(sig, 560, 941), 4000, 300);
    }
    cid_tx_info(&t, CID_NTT, &c, 5000, 4000); play(&t, "ntt_info");
    CHECK_NEAR(tone(sig + 1, 480, 1300), 5000 * 0.708, 60);
    memset(c.number, '0', 14); cid_tx_info(&t, CID_NTT, &c, 5000, 4000); play(&t, "ntt_14");
    memset(c.number, '1', 16); cid_tx_info(&t, CID_NTT, &c, 5000, 4000); play(&t, "ntt_16");
    /* the longest there are: A, the category, 20 digits, C */
    memset(c.number, '2', CID_NUMBER_MAX); cid_tx_info(&t, CID_BRAZIL, &c, 5000, 4000); CHECK_EQ_I(play(&t, "dtmf_longest"), 23 * 1120);
    known(&c);
    cid_tx_info(&t, CID_BT, &c, 5000, 4000); play(&t, "bt_info");
    CHECK_NEAR(tone(sig + 2001, 480, 1300), 5000, 25);
    /* Brazil sends nothing for a number that is not shown */
    c.identity = CID_PRIVATE; cid_tx_info(&t, CID_BRAZIL, &c, 5000, 4000);
    CHECK_EQ_I(cid_tx_tick(&t, &v), 0);
    cid_tx_info(&t, CID_NTT, &c, 5000, 4000); play(&t, "ntt_private");
}

int main(int argc, char **argv)
{
    if (argc > 1) dir = argv[1];
    test_messages(); test_fields(); test_ntt(); test_text(); test_digits();
    test_data(CID_SDMF, "sdmf"); test_data(CID_MDMF, "mdmf"); test_data(CID_ETSI, "etsi"); test_data(CID_BT, "bt"); test_data(CID_NTT, "ntt");
    test_tones(); test_info();
    T_REPORT("test_cid");
}
