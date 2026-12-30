/* Caller ID: see cid.h. */
#include <string.h>
#include "cid.h"
#include "sintab.h"

#define SEIZURE_BITS 300
#define MARK_BITS    180
#define BT_MARK      80         /* 67 ms; SIN 242 figure 1-1: 45 to 75 ms */
#define NTT_MARK     100        /* 83 ms; at least 60 ms */
#define TAIL_BITS    4          /* EN 300 659-1 5.3: 1 to 10 */
#define BIT_THIRDS   20         /* 8000 / 1200 samples, in thirds */
#define DIGIT_ON     560        /* 70 ms */
#define DIGIT_OFF    560
#define ALERT_ON     800        /* 100 ms */

enum { IDLE, DATA, DIGITS, ALERT };

/* EN 300 659-3 table 6 */
enum { P_DATE = 0x01, P_NUMBER = 0x02, P_CALLED = 0x03, P_NO_NUMBER = 0x04, P_NAME = 0x07, P_NO_NAME = 0x08, P_FROM = 0x16 };

/* what a format sends: data, or digits in one of the forms of digits[] */
enum { BELL, V23, BT, NTT, FORMS };
static const uint8_t sends[CID_FORMATS] = {
    BELL, BELL, BELL, V23, V23, V23, V23, FORMS, BT, NTT, FORMS, FORMS, FORMS, FORMS, FORMS + 1, FORMS + 1, FORMS + 2, FORMS + 3
};
/* the first and last digit, and what is sent for a private number and for none */
static const struct { char start, stop, no[2][4]; } digits[] = {
    { 'D', 'C', { "B01", "B00" } },     /* EN 300 659-1 annex B */
    { 'A', '#', { "D1", "D3" } },       /* Denmark */
    { 'A', 'C', { "B10", "B00" } },     /* Sweden, Finland */
    { 'A', 'C', { "", "" } },           /* Brazil: nothing is sent */
};

typedef struct { uint8_t *b; size_t n, cap; } put_t;
static void put(put_t *p, int v) { if (p->n < p->cap) p->b[p->n] = (uint8_t)v; p->n++; }
static void put_text(put_t *p, const char *s, size_t n) { while (n--) put(p, (uint8_t)*s++); }
static void put_param(put_t *p, int type, const char *s, size_t n) { put(p, type); put(p, (int)n); put_text(p, s, n); }

static size_t len_of(const char *s, size_t max) { size_t n = 0; while (n < max && s[n]) n++; return n; }

/* 'P', 'O', or 0 when the number is shown */
static char absent(const cid_info *c)
{
    return c->identity == CID_PRIVATE ? 'P' : c->identity != CID_SHOWN || !c->number[0] ? 'O' : 0;
}

static void two(char *b, int v) { b[0] = (char)('0' + v / 10 % 10); b[1] = (char)('0' + v % 10); }

/* MMDDHHMM */
static void date(char b[8], const cid_info *c)
{
    two(b, c->month); two(b + 2, c->day); two(b + 4, c->hour); two(b + 6, c->minute);
}

/* the octet that makes the sum of n octets zero */
static int checksum(const uint8_t *b, size_t n)
{
    unsigned sum = 0;
    while (n--) sum += *b++;
    return (int)(-sum & 0xff);
}

/* The frame of NTT's technical reference for the telephone service, 4.2.5:
 * DLE SOH 07h DLE STX, 40h and the length of the parameters, those, DLE ETX,
 * CRC. An octet of 10h in between has a DLE before it. */
static size_t ntt_frame(uint8_t *buf, size_t cap, const cid_info *c)
{
    static const uint8_t head[] = { 0x10, 0x01, 0x07, 0x10, 0x02, 0x40 };
    put_t p = { buf, 0, cap };
    char no = absent(c);
    size_t i, n = no ? 1 : len_of(c->number, CID_NUMBER_MAX), all = n + 2 + (n == 16);
    unsigned crc = 0;
    int k;
    put_text(&p, (const char *)head, sizeof head);
    if (all == 16) put(&p, 0x10);
    put(&p, (int)all);
    put(&p, no ? P_NO_NUMBER : P_NUMBER);
    if (n == 16) put(&p, 0x10);
    put(&p, (int)n);
    put_text(&p, no ? &no : c->number, n);
    put(&p, 0x10); put(&p, 0x03);
    if (p.n + 2 > cap) return 0;
    for (i = 0; i < p.n; i++) {
        /* bit 8: even parity */
        for (k = 0; k < 7; k++) buf[i] ^= (uint8_t)((buf[i] >> k & 1) << 7);
        if (i < 2) continue;
        /* X16 + X12 + X5 + 1 over the bits as they are sent, the lowest first */
        crc ^= buf[i];
        for (k = 0; k < 8; k++) crc = crc & 1 ? crc >> 1 ^ 0x8408 : crc >> 1;
    }
    put(&p, (int)(crc & 0xff)); put(&p, (int)(crc >> 8));
    return p.n;
}

size_t cid_message(uint8_t *buf, size_t cap, int format, const cid_info *c)
{
    put_t p = { buf, 0, cap };
    char d[8], no = absent(c);
    size_t n, max;
    int how;
    if (format <= CID_OFF || format >= CID_FORMATS || cap < 3) return 0;
    how = sends[format];
    if (how >= FORMS) return 0;
    if (how == NTT) return ntt_frame(buf, cap, c);
    date(d, c);
    put(&p, format == CID_SDMF ? 0x04 : 0x80);
    put(&p, 0);
    if (format == CID_SDMF) {
        /* the date has a fixed place: 1 January 00:00 when it is not known */
        if (!c->month) memcpy(d, "01010000", 8);
        put_text(&p, d, 8);
        if (no) put(&p, no);
        else put_text(&p, c->number, len_of(c->number, CID_NUMBER_MAX));
    } else {
        if (c->month) put_param(&p, P_DATE, d, 8);
        if (no) put_param(&p, P_NO_NUMBER, &no, 1);
        else put_param(&p, P_NUMBER, c->number, len_of(c->number, CID_NUMBER_MAX));
        max = how == BELL ? CID_BELL_NAME : how == BT ? CID_BT_NAME : CID_NAME_MAX;
        n = len_of(c->name, max);
        if (c->identity != CID_SHOWN) put_param(&p, P_NO_NAME, &no, 1);
        else if (n) put_param(&p, P_NAME, c->name, n);
        n = len_of(c->called, CID_NUMBER_MAX);
        if (how != BELL && n) put_param(&p, P_CALLED, c->called, n);
        if (how == V23 && c->from) put_param(&p, P_FROM, (const char *)&c->from, 1);
    }
    if (p.n + 1 > cap) return 0;
    buf[1] = (uint8_t)(p.n - 2);
    put(&p, checksum(buf, p.n));
    return p.n;
}

size_t cid_digits(char *buf, size_t cap, int format, const cid_info *c)
{
    put_t p = { (uint8_t *)buf, 0, cap };
    char no = absent(c);
    int form = format > CID_OFF && format < CID_FORMATS ? sends[format] - FORMS : -1;
    if (!cap) return 0;
    buf[0] = 0;
    if (form < 0) return 0;
    if (no) {
        const char *s = digits[form].no[no != 'P'];
        if (!*s) return 0;
        put_text(&p, s, strlen(s));
    } else {
        put(&p, c->start ? c->start : digits[form].start);
        /* the caller's category (Anatel resolution 473/2007, table 7): 1 a subscriber, 6 data equipment */
        if (format == CID_BRAZIL) put(&p, c->from ? '6' : '1');
        put_text(&p, c->number, len_of(c->number, CID_NUMBER_MAX));
    }
    put(&p, c->stop ? c->stop : digits[form].stop);
    put(&p, 0);
    if (p.n > cap) { buf[0] = 0; return 0; }
    return p.n - 1;
}

static void line(put_t *p, const char *tag, const char *v, size_t n)
{
    put_text(p, tag, 4); put_text(p, " = ", 3); put_text(p, v, n); put_text(p, "\r\n", 2);
}

static void hex_line(put_t *p, const uint8_t *m, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    put_text(p, "MESG = ", 7);
    for (; n--; m++) { put(p, hex[*m >> 4]); put(p, hex[*m & 15]); }
    put_text(p, "\r\n", 2);
}

size_t cid_text(char *buf, size_t cap, const cid_info *c, int raw)
{
    put_t p = { (uint8_t *)buf, 0, cap };
    char d[8], no = absent(c);
    uint8_t m[CID_MSG_MAX];
    size_t n = len_of(c->called, CID_NUMBER_MAX);
    if (raw) {
        n = cid_message(m, sizeof m, CID_ETSI, c);
        hex_line(&p, m, n);
    } else {
        date(d, c);
        if (c->month) { line(&p, "DATE", d, 4); line(&p, "TIME", d + 4, 4); }
        if (no) line(&p, "NMBR", &no, 1);
        else line(&p, "NMBR", c->number, len_of(c->number, CID_NUMBER_MAX));
        if (c->identity != CID_SHOWN) line(&p, "NAME", &no, 1);
        else if (c->name[0]) line(&p, "NAME", c->name, len_of(c->name, CID_NAME_MAX));
        if (n) {
            put_t q = { m, 0, sizeof m };
            put_param(&q, P_CALLED, c->called, n);
            put(&q, checksum(m, q.n));
            hex_line(&p, m, q.n);
        }
    }
    put(&p, 0);
    if (p.n > cap) { if (cap) buf[0] = 0; return 0; }
    return p.n - 1;
}

/* ---- the signal ---- */

/* 2^32 / 24000: a phase step per Hz for a third of a sample */
static uint32_t step3(int hz) { return (uint32_t)(((uint64_t)(uint32_t)hz << 32) / 24000u); }
static int32_t sine(uint32_t ph, int amp) { return (int32_t)sintab[ph >> 22] * amp >> 15; }

void cid_tx_data(cid_tx *t, int format, const uint8_t *msg, size_t n, int amp)
{
    int how = sends[format];
    memset(t, 0, sizeof *t);
    if (!n || n > sizeof t->msg) return;
    memcpy(t->msg, msg, n);
    t->kind = DATA; t->amp = amp;
    t->inc[1] = step3(how != BELL ? 1300 : 1200);
    t->inc[0] = step3(how != BELL ? 2100 : 2200);
    t->seizure = how == NTT ? 0 : SEIZURE_BITS;
    t->start = t->seizure + (how == NTT ? NTT_MARK : how == BT ? BT_MARK : MARK_BITS);
    t->bits = t->start + 10 * (int)n + TAIL_BITS;
    t->thirds = BIT_THIRDS;
}

/* bit i of the signal, 1 mark */
static int data_bit(const cid_tx *t, int i)
{
    int in;
    if (i < t->seizure) return i & 1;
    if (i < t->start || i >= t->bits - TAIL_BITS) return 1;
    i -= t->start;
    in = i % 10;
    return in == 0 ? 0 : in == 9 ? 1 : t->msg[i / 10] >> (in - 1) & 1;
}

void cid_tx_digits(cid_tx *t, const char *dig, int amp)
{
    memset(t, 0, sizeof *t);
    memcpy(t->dig, dig, len_of(dig, sizeof t->dig - 1));
    t->kind = t->dig[0] ? DIGITS : IDLE; t->amp = amp;
    t->amp2 = amp * 161 / 128;                  /* 2 dB */
}

void cid_tx_alert(cid_tx *t, int amp)
{
    memset(t, 0, sizeof *t);
    t->kind = ALERT; t->amp = t->amp2 = amp;
    t->inc[0] = step3(2130) * 3; t->inc[1] = step3(2750) * 3;
}

void cid_tx_info(cid_tx *t, int format, const cid_info *info, int data_amp, int digit_amp)
{
    if (sends[format] >= FORMS) {
        char d[sizeof t->dig];
        cid_digits(d, sizeof d, format, info);
        cid_tx_digits(t, d, digit_amp);
    } else {
        uint8_t m[CID_MSG_MAX];
        /* NTT: 3 dB less, table 4.2.3 has at most -14 dBm at the telephone */
        cid_tx_data(t, format, m, cid_message(m, sizeof m, format, info), format == CID_NTT ? data_amp * 23 / 32 : data_amp);
    }
}

static int16_t two_tones(cid_tx *t)
{
    int32_t v = sine(t->ph[0], t->amp) + sine(t->ph[1], t->amp2);
    t->ph[0] += t->inc[0]; t->ph[1] += t->inc[1];
    return (int16_t)v;
}

int cid_dtmf(char c, int *low, int *high)
{
    static const char keys[] = "123A456B789C*0#D";
    static const int16_t row[4] = { 697, 770, 852, 941 }, col[4] = { 1209, 1336, 1477, 1633 };
    const char *k = c ? strchr(keys, c) : NULL;
    if (!k) { *low = *high = 0; return 0; }
    *low = row[(k - keys) >> 2]; *high = col[(k - keys) & 3];
    return 1;
}

int cid_tx_tick(cid_tx *t, int16_t *out)
{
    int left;
    *out = 0;
    switch (t->kind) {
    case DATA:
        if (t->bit >= t->bits) break;
        *out = (int16_t)sine(t->ph[0], t->amp);
        for (left = 3; left && t->bit < t->bits; ) {
            int k = left < t->thirds ? left : t->thirds;
            t->ph[0] += (uint32_t)k * t->inc[data_bit(t, t->bit)];
            left -= k; t->thirds -= k;
            if (!t->thirds) { t->bit++; t->thirds = BIT_THIRDS; }
        }
        return 1;
    case DIGITS:
        if (!t->dig[t->at]) break;
        if (t->n == 0) {
            int low, high;
            cid_dtmf(t->dig[t->at], &low, &high);
            t->ph[0] = t->ph[1] = 0;
            t->inc[0] = step3(low) * 3; t->inc[1] = step3(high) * 3;
        }
        if (t->n < DIGIT_ON) *out = two_tones(t);
        if (++t->n == DIGIT_ON + DIGIT_OFF) { t->n = 0; t->at++; }
        return 1;
    case ALERT:
        if (t->n >= ALERT_ON) break;
        t->n++;
        *out = two_tones(t);
        return 1;
    default: break;
    }
    t->kind = IDLE;
    return 0;
}
