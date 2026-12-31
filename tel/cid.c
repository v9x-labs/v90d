/* Caller ID: see cid.h. */
#include <string.h>
#include "cid.h"
#include "sintab.h"

#define SEIZURE_BITS 300
#define MARK_BITS    180
#define TAIL_BITS    4          /* EN 300 659-1 5.3: 1 to 10 */
#define BIT_THIRDS   20         /* 8000 / 1200 samples, in thirds */

/* EN 300 659-3 table 6 */
enum { P_DATE = 0x01, P_NUMBER = 0x02, P_NO_NUMBER = 0x04, P_NAME = 0x07, P_NO_NAME = 0x08 };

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

size_t cid_message(uint8_t *buf, size_t cap, int format, const cid_info *c)
{
    put_t p = { buf, 0, cap };
    char d[8], no = absent(c);
    size_t i, n, max;
    unsigned sum = 0;
    if (format <= CID_OFF || format >= CID_FORMATS || cap < 3) return 0;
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
        max = format == CID_MDMF ? CID_BELL_NAME : CID_NAME_MAX;
        n = len_of(c->name, max);
        if (c->identity != CID_SHOWN) put_param(&p, P_NO_NAME, &no, 1);
        else if (n) put_param(&p, P_NAME, c->name, n);
    }
    if (p.n + 1 > cap) return 0;
    buf[1] = (uint8_t)(p.n - 2);
    for (i = 0; i < p.n; i++) sum += buf[i];
    put(&p, (int)(-sum & 0xff));
    return p.n;
}

static void line(put_t *p, const char *tag, const char *v, size_t n)
{
    put_text(p, tag, 4); put_text(p, " = ", 3); put_text(p, v, n); put_text(p, "\r\n", 2);
}

size_t cid_text(char *buf, size_t cap, const cid_info *c, int raw)
{
    put_t p = { (uint8_t *)buf, 0, cap };
    char d[8], no = absent(c);
    if (raw) {
        static const char hex[] = "0123456789ABCDEF";
        uint8_t m[CID_MSG_MAX];
        size_t i, n = cid_message(m, sizeof m, CID_ETSI, c);
        put_text(&p, "MESG = ", 7);
        for (i = 0; i < n; i++) { put(&p, hex[m[i] >> 4]); put(&p, hex[m[i] & 15]); }
        put_text(&p, "\r\n", 2);
    } else {
        date(d, c);
        if (c->month) { line(&p, "DATE", d, 4); line(&p, "TIME", d + 4, 4); }
        if (no) line(&p, "NMBR", &no, 1);
        else line(&p, "NMBR", c->number, len_of(c->number, CID_NUMBER_MAX));
        if (c->identity != CID_SHOWN) line(&p, "NAME", &no, 1);
        else if (c->name[0]) line(&p, "NAME", c->name, len_of(c->name, CID_NAME_MAX));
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
    int v23 = format == CID_ETSI;
    memset(t, 0, sizeof *t);
    if (!n || n > sizeof t->msg) return;
    memcpy(t->msg, msg, n);
    t->amp = amp;
    t->inc[1] = step3(v23 ? 1300 : 1200);
    t->inc[0] = step3(v23 ? 2100 : 2200);
    t->bits = SEIZURE_BITS + MARK_BITS + 10 * (int)n + TAIL_BITS;
    t->thirds = BIT_THIRDS;
}

/* bit i of the signal, 1 mark */
static int data_bit(const cid_tx *t, int i)
{
    int in;
    if (i < SEIZURE_BITS) return i & 1;
    i -= SEIZURE_BITS + MARK_BITS;
    if (i < 0 || i >= t->bits - SEIZURE_BITS - MARK_BITS - TAIL_BITS) return 1;
    in = i % 10;
    return in == 0 ? 0 : in == 9 ? 1 : t->msg[i / 10] >> (in - 1) & 1;
}

int cid_tx_tick(cid_tx *t, int16_t *out)
{
    int left;
    *out = 0;
    if (t->bit >= t->bits) return 0;
    *out = (int16_t)sine(t->ph, t->amp);
    for (left = 3; left && t->bit < t->bits; ) {
        int k = left < t->thirds ? left : t->thirds;
        t->ph += (uint32_t)k * t->inc[data_bit(t, t->bit)];
        left -= k; t->thirds -= k;
        if (!t->thirds) { t->bit++; t->thirds = BIT_THIRDS; }
    }
    return 1;
}
