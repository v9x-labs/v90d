/* BSD Compress (RFC 1977). See ppp_bsd.h.
 *
 * The dictionary maps a string to a code. Codes 0 to 255 are the single
 * octets, 256 says that the dictionary has been cleared, and each code from
 * 257 on is an earlier code (its prefix) and one more octet. The sender
 * emits the code of the longest string it knows, then adds that string
 * with the octet that followed it. The receiver adds the same entry when
 * the next code shows it that octet. The last code of a packet adds
 * nothing, since no octet follows it.
 *
 * Codes start at 9 bits and get one bit longer when the next code to be
 * added would not fit; they go most significant bit first. When the
 * dictionary is full nothing is added until the compression ratio falls:
 * then both ends clear it, at the same packet, from the same counts. */
#include <string.h>
#include "ppp_bsd.h"

#define CLEAR       256u        /* the dictionary is cleared behind this packet */
#define FIRST       257u        /* the first code that is added */
#define CHECK_GAP   10000u      /* octets between two looks at the ratio */
#define COUNT_MAX   (0x7fffffffu >> 8)  /* the counts are aged from here on, so
                                           that 256 times one fits in 32 bits */

/* The tables lie one behind the other in tab, 1 << bits entries each. The
 * hash is the prefix with the octet over its upper eight bits: of the codes
 * in one list no two have the same last octet, so that a list has at most
 * 256 of them, whatever the data. A list ends with 0, which is no added
 * code. */
typedef struct { uint16_t *prefix, *next, *head; uint8_t *last; } dict_t;

static dict_t dict(const ppp_bsd_t *s, uint16_t *tab)
{
    const size_t n = (size_t)1 << s->bits;
    dict_t d;

    d.prefix = tab;
    d.next = tab + n;
    d.head = tab + 2 * n;
    d.last = (uint8_t *)(tab + 3 * n);
    return d;
}

static unsigned hash(const ppp_bsd_t *s, unsigned prefix, unsigned c)
{
    return prefix ^ c << (s->bits - 8);
}

void ppp_bsd_reset(ppp_bsd_t *s, uint16_t *tab)
{
    /* no list has a code in it, so the other tables need no clearing */
    memset(dict(s, tab).head, 0, sizeof *tab << s->bits);
    s->width = PPP_BSD_MIN_BITS;
    s->top = CLEAR;
    s->in = s->out = 0;
    s->check = CHECK_GAP;
    s->ratio = 0;
}

void ppp_bsd_init(ppp_bsd_t *s, uint16_t *tab, int bits)
{
    s->bits = (uint8_t)(bits < PPP_BSD_MIN_BITS ? PPP_BSD_MIN_BITS :
                        bits > PPP_BSD_MAX_BITS ? PPP_BSD_MAX_BITS : bits);
    s->clears = 0;
    ppp_bsd_reset(s, tab);
}

static int full(const ppp_bsd_t *s)
{
    return s->top >= (1u << s->bits) - 1;
}

/* before the next code is added: one more bit if it needs it */
static void widen(ppp_bsd_t *s)
{
    if (!full(s) && s->top >= (1u << s->width) - 1)
        s->width++;
}

static void add(ppp_bsd_t *s, const dict_t *d, unsigned prefix, unsigned c)
{
    const unsigned h = hash(s, prefix, c), code = ++s->top;

    d->prefix[code] = (uint16_t)prefix;
    d->last[code] = (uint8_t)c;
    d->next[code] = d->head[h];
    d->head[h] = (uint16_t)code;
}

/* At the end of a packet: whether the dictionary is to be cleared. It is
 * looked at every CHECK_GAP octets, and cleared when it is full and the
 * ratio is worse than at the last look or below 1. */
static int worse(ppp_bsd_t *s)
{
    uint32_t r;

    if (s->in < s->check)
        return 0;
    if (s->in >= COUNT_MAX || s->out >= COUNT_MAX) {
        s->in -= s->in / 4;
        s->out -= s->out / 4;
    }
    s->check = s->in + CHECK_GAP;
    if (!full(s))
        return 0;
    r = s->in << 8;
    if (s->out)
        r /= s->out;
    if (r < s->ratio || r < 256) {
        s->clears++;
        return 1;
    }
    s->ratio = r;
    return 0;
}

typedef struct {
    uint8_t *p;
    size_t   n, max;
    uint32_t acc;
    unsigned cnt;
} bitw_t;

/* Most significant bit first. n counts on past max, where nothing is
 * written any more. */
static void put(bitw_t *w, unsigned v, unsigned nbits)
{
    w->acc = w->acc << nbits | v;
    w->cnt += nbits;
    while (w->cnt >= 8) {
        w->cnt -= 8;
        if (w->n < w->max)
            w->p[w->n] = (uint8_t)(w->acc >> w->cnt);
        w->n++;
    }
}

size_t ppp_bsd_compress(ppp_bsd_t *s, uint16_t *tab,
                        const uint8_t *a, size_t an, const uint8_t *b, size_t bn,
                        uint8_t *out, size_t max)
{
    const dict_t d = dict(s, tab);
    bitw_t w = { out, 0, max, 0, 0 };
    unsigned at = 0, code, c;
    int part, begun = 0;

    s->in += (uint32_t)(an + bn);
    for (part = 0; part < 2; part++) {
        const uint8_t *p = part ? b : a, *end = p + (part ? bn : an);

        if (p != end && !begun) {
            at = *p++;
            begun = 1;
        }
        while (p != end) {
            c = *p++;
            for (code = d.head[hash(s, at, c)]; code; code = d.next[code])
                if (d.prefix[code] == at && d.last[code] == c)
                    break;
            if (code) {
                at = code;
                continue;
            }
            put(&w, at, s->width);
            if (!full(s)) {
                widen(s);
                add(s, &d, at, c);
            }
            at = c;
        }
    }
    if (!begun)
        return 0;
    put(&w, at, s->width);
    s->out += (uint32_t)(w.n + (w.cnt != 0));
    if (worse(s)) {
        put(&w, CLEAR, s->width);       /* not counted: the counts start again */
        ppp_bsd_reset(s, tab);
    } else {
        widen(s);
    }
    if (w.cnt)
        put(&w, 0xffu >> w.cnt, 8 - w.cnt);
    return w.n <= max ? w.n : 0;
}

int ppp_bsd_decompress(ppp_bsd_t *s, uint16_t *tab, const uint8_t *in, size_t n,
                       uint8_t *out, size_t max)
{
    const dict_t d = dict(s, tab);
    const uint8_t *end = in + n;
    unsigned before = CLEAR;            /* the code before this one, CLEAR: none */
    unsigned cnt = 0;
    uint32_t acc = 0;
    size_t o = 0;

    s->out += (uint32_t)n;
    for (;;) {
        unsigned code, c;
        size_t i, k;
        int own;

        while (cnt < s->width && in != end) {
            acc = acc << 8 | *in++;
            cnt += 8;
        }
        if (cnt < s->width)
            break;                      /* what is left is padding */
        cnt -= s->width;
        code = acc >> cnt & ((1u << s->width) - 1);
        if (code == CLEAR) {
            /* only as the last code of a packet */
            if (before == CLEAR || in != end)
                return -1;
            s->clears++;
            ppp_bsd_reset(s, tab);
            return (int)o;
        }
        /* The code that this very octet string is about to add: the string
         * before it, and that string's first octet once more */
        own = code == s->top + 1u;
        if (code > s->top && (!own || before == CLEAR || full(s)))
            return -1;
        /* the string, last octet first, and then turned round */
        i = o;
        c = own ? before : code;
        if (own) {
            if (o >= max)
                return -1;
            o++;                        /* its last octet, filled in below */
        }
        for (; c >= FIRST; c = d.prefix[c]) {
            if (o >= max)
                return -1;
            out[o++] = d.last[c];
        }
        if (o >= max)
            return -1;
        out[o++] = (uint8_t)c;
        if (own)
            out[i] = (uint8_t)c;
        for (k = o - 1; i < k; i++, k--) {
            uint8_t t = out[i];
            out[i] = out[k];
            out[k] = t;
        }
        if (before != CLEAR && !full(s)) {
            add(s, &d, before, c);
            widen(s);
        }
        before = code;
    }
    if (before == CLEAR)
        return -1;                      /* not one code in it */
    s->in += (uint32_t)o;
    if (worse(s))
        ppp_bsd_reset(s, tab);
    return (int)o;
}
