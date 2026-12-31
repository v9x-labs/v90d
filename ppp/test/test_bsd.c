/* BSD Compress (ppp_bsd.c) against RFC 1977: bit patterns worked out by
 * hand, the compressor's output read by a second, plain reader in this
 * file that keeps every string whole, packets that go out in their native
 * form, the clearing of the dictionary, lost packets, garbage.
 *
 *   test_bsd          everything
 *   test_bsd quick    shorter sequences */
#include <string.h>
#include "test.h"
#include "ppp_bsd.h"
#include "gen.h"

#define MAXP 1501u
static ppp_bsd_t E, D;
static uint16_t Et[PPP_BSD_TAB(PPP_BSD_MAX_BITS)], Dt[PPP_BSD_TAB(PPP_BSD_MAX_BITS)];
static uint8_t pkt[MAXP], comp[2 * MAXP], back[MAXP];

/* ---- bit patterns ---- */
static uint8_t vec[4000];
static size_t vec_bits;
static void v_start(void) { memset(vec, 0, sizeof vec); vec_bits = 0; }
static void v_code(unsigned v, unsigned n)
{
    while (n-- > 0) { if (v >> n & 1) vec[vec_bits >> 3] |= (uint8_t)(0x80 >> (vec_bits & 7)); vec_bits++; }
}
static size_t v_end(void) { while (vec_bits & 7) v_code(1, 1); return vec_bits >> 3; }

static void both(int bits) { ppp_bsd_init(&E, Et, bits); ppp_bsd_init(&D, Dt, bits); }

static int same_state(void)
{
    return E.width == D.width && E.top == D.top && E.in == D.in && E.out == D.out && E.check == D.check && E.ratio == D.ratio;
}

static void test_vectors(void)
{
    size_t n;
    /* a string that needs the code it is just adding: 257 is "aa" when it
     * is read for the first time */
    both(12);
    v_start(); v_code('a', 9); v_code(257, 9); v_code(258, 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_compress(&E, Et, (const uint8_t *)"a", 1, (const uint8_t *)"aaaaa", 5, comp, sizeof comp), (long)n);
    CHECK(!memcmp(comp, vec, n));
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), 6);
    CHECK(!memcmp(back, "aaaaaa", 6) && same_state());
    /* the last code of a packet adds nothing: 259 is new in this one */
    v_start(); v_code(258, 9); v_code('b', 9); v_code(259, 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_compress(&E, Et, (const uint8_t *)"aaabaaab", 8, NULL, 0, comp, sizeof comp), (long)n);
    CHECK(!memcmp(comp, vec, n));
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), 8);
    CHECK(!memcmp(back, "aaabaaab", 8) && same_state());
    /* a code that is not there yet, the one that is just being added as the
     * first of a packet, "cleared" in the middle, and no code at all */
    v_start(); v_code('a', 9); v_code(E.top + 2u, 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), -1);
    both(12);
    v_start(); v_code(257, 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), -1);
    v_start(); v_code('a', 9); v_code(256, 9); v_code('a', 9); v_code('a', 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), -1);
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, 1, back, sizeof back), -1);
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, 0, back, sizeof back), -1);
    v_start(); v_code(256, 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), -1);
    /* "cleared" as the last code */
    ppp_bsd_reset(&D, Dt);
    v_start(); v_code('a', 9); v_code('b', 9); v_code(256, 9); n = v_end();
    CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, vec, n, back, sizeof back), 2);
    CHECK_EQ_I(D.top, 256); CHECK_EQ_I(D.clears, 1);
    CHECK_EQ_I(ppp_bsd_compress(&E, Et, NULL, 0, NULL, 0, comp, sizeof comp), 0);
}

/* A reader that keeps each string whole and works out the width from the
 * number of codes known to the sender (RFC 1977 appendix). */
typedef struct { int bits, n, width; size_t in, out, check; unsigned long ratio; uint16_t len[65536]; uint8_t *str[65536]; uint8_t mem[24u << 20]; size_t used; } plain_t;
static plain_t P;
static void p_reset(void)
{
    int i;
    P.n = 257; P.width = 9; P.in = P.out = 0; P.check = 10000; P.ratio = 0; P.used = 256;
    for (i = 0; i < 256; i++) { P.mem[i] = (uint8_t)i; P.str[i] = P.mem + i; P.len[i] = 1; }
}
static int p_look(void)
{
    if (P.in >= P.check) {
        if (P.in >= 8388607 || P.out >= 8388607) { P.in -= P.in / 4; P.out -= P.out / 4; }
        P.check = P.in + 10000;
        if (P.n >= 1 << P.bits) {
            unsigned long r = (unsigned long)P.in * 256 / P.out;
            if (r < P.ratio || r < 256) return 1;
            P.ratio = r;
        }
    }
    return 0;
}
static int p_read(const uint8_t *in, size_t n, uint8_t *out)
{
    size_t at = 0, o = 0;
    int prev = -1;
    P.out += n;
    while (at + (size_t)P.width <= n * 8) {
        int code = 0, i;
        for (i = 0; i < P.width; i++, at++) code = code << 1 | (in[at >> 3] >> (7 - (at & 7)) & 1);
        if (code == 256) { p_reset(); return n * 8 - at < 8 ? (int)o : -1; }
        if (prev >= 0 && P.n < 1 << P.bits) {
            /* the string before and the first octet of this one */
            uint8_t *s = P.mem + P.used;
            memcpy(s, P.str[prev], P.len[prev]);
            s[P.len[prev]] = code == P.n ? s[0] : P.str[code][0];
            P.str[P.n] = s; P.len[P.n] = (uint16_t)(P.len[prev] + 1); P.used += P.len[P.n];
            P.n++;
        }
        if (code >= P.n) return -1;
        memcpy(out + o, P.str[code], P.len[code]); o += P.len[code];
        if (P.n == 1 << P.width && P.width < P.bits) P.width++;
        prev = code;
    }
    P.in += o;
    if (p_look()) p_reset();
    return (int)o;
}

/* packets of every kind through each code size: what our reader and the
 * plain one make of them, and that sender and receiver stay in step over
 * packets that go out in their native form */
static void test_stream(int bits, int packets)
{
    gen_t g = { (uint32_t)bits * 77u + 1u };
    unsigned long comped = 0, native = 0;
    int i, bad = 0;

    both(bits);
    P.bits = bits; p_reset();
    for (i = 0; i < packets && !bad; i++) {
        /* long runs of one kind: text fills the dictionary, noise spoils it */
        const int kind = i / 40 % 3 == 1 ? GEN_RANDOM : i / 40 % 3 ? GEN_HTML : GEN_TEXT;
        size_t n = 1 + gen_n(&g, i % 7 ? 1500 : 60), cn;
        int plain = P.used + 4u * 1024 * 1024 < sizeof P.mem && !native;
        pkt[0] = 0x21;
        gen_fill(&g, kind, pkt + 1, n);
        cn = ppp_bsd_compress(&E, Et, pkt, 1, pkt + 1, n, comp, n > 3 ? n - 3 : 0);
        if (cn) {
            comped++;
            bad |= ppp_bsd_decompress(&D, Dt, comp, cn, back, sizeof back) != (int)n + 1 || memcmp(back, pkt, n + 1);
            if (plain) bad |= p_read(comp, cn, back) != (int)n + 1 || memcmp(back, pkt, n + 1);
        } else {
            native++;
            CHECK_EQ_I(ppp_bsd_compress(&D, Dt, pkt, 1, pkt + 1, n, NULL, 0), 0);
        }
        bad |= !same_state();
    }
    CHECK(!bad);
    CHECK(comped > 0 && native > 0);
    CHECK_EQ_I(E.clears, D.clears);
    if (bits <= 14 && packets > 400) CHECK(E.clears > 0);
}

/* the plain reader over packets that are all sent compressed, also when
 * they grow: "cleared" codes then go over the line */
static void test_plain(int bits, int packets)
{
    gen_t g = { (uint32_t)bits };
    unsigned long clears = 0;
    int i, bad = 0;
    both(bits);
    P.bits = bits; p_reset();
    for (i = 0; i < packets && !bad; i++) {
        size_t n = 1 + gen_n(&g, 1400), cn;
        gen_fill(&g, i / 20 & 1 ? GEN_RANDOM : GEN_HTML, pkt, n);
        if (P.used + 4u * 1024 * 1024 > sizeof P.mem) break;
        cn = ppp_bsd_compress(&E, Et, pkt, n, NULL, 0, comp, sizeof comp);
        bad |= !cn || p_read(comp, cn, back) != (int)n || memcmp(back, pkt, n);
        bad |= ppp_bsd_decompress(&D, Dt, comp, cn, back, sizeof back) != (int)n || memcmp(back, pkt, n) || !same_state();
        bad |= P.width != E.width || P.n != E.top + 1;
        if (E.clears != clears) { clears = E.clears; CHECK_EQ_I(E.top, 256); }
    }
    CHECK(!bad);
    if (bits <= 12) CHECK(clears > 0);
}

/* too little room: nothing past it is touched, on either side */
static void test_room(void)
{
    gen_t g = { 5 };
    size_t n, full, k;
    gen_fill(&g, GEN_HTML, pkt, 600);
    both(12);
    full = ppp_bsd_compress(&E, Et, pkt, 600, NULL, 0, comp, sizeof comp);
    for (n = 0; n <= full; n++) {
        both(12);
        memset(comp, 0xa5, sizeof comp);
        CHECK_EQ_I(ppp_bsd_compress(&E, Et, pkt, 600, NULL, 0, comp, n), n < full ? 0 : (long)full);
        for (k = n; k < sizeof comp; k++) if (comp[k] != 0xa5) break;
        CHECK_EQ_I(k, sizeof comp);
    }
    for (n = 0; n <= 600; n++) {
        ppp_bsd_reset(&D, Dt);
        memset(back, 0xa5, sizeof back);
        CHECK_EQ_I(ppp_bsd_decompress(&D, Dt, comp, full, back, n), n < 600 ? -1 : 600);
        for (k = n; k < sizeof back; k++) if (back[k] != 0xa5) break;
        CHECK_EQ_I(k, sizeof back);
    }
}

/* damaged packets and noise: refused or turned into something, always
 * within the room, and after a reset all is well */
static void test_garbage(int rounds)
{
    gen_t g = { 99 };
    int i, r;
    for (i = 0; i < rounds; i++) {
        const int bits = 9 + (int)gen_n(&g, 8);
        size_t n = 1 + gen_n(&g, 1400), cn;
        if (i % 50 == 0) both(bits);
        gen_fill(&g, GEN_HTML, pkt, n);
        cn = ppp_bsd_compress(&E, Et, pkt, n, NULL, 0, comp, sizeof comp);
        if (i & 1) comp[gen_n(&g, (unsigned)cn)] ^= (uint8_t)(1 + gen_n(&g, 255));
        else gen_fill(&g, GEN_RANDOM, comp, cn);
        r = ppp_bsd_decompress(&D, Dt, comp, cn, back, sizeof back);
        CHECK(r >= -1 && r <= (int)sizeof back);
        if (i % 50 == 49) {
            ppp_bsd_reset(&E, Et); ppp_bsd_reset(&D, Dt);
            cn = ppp_bsd_compress(&E, Et, pkt, n, NULL, 0, comp, sizeof comp);
            CHECK(ppp_bsd_decompress(&D, Dt, comp, cn, back, sizeof back) == (int)n && !memcmp(back, pkt, n) && same_state());
        }
    }
}

int main(int argc, char **argv)
{
    const int quick = argc > 1 && !strcmp(argv[1], "quick");
    int bits;
    test_vectors();
    for (bits = PPP_BSD_MIN_BITS; bits <= PPP_BSD_MAX_BITS; bits++) {
        test_stream(bits, quick ? 300 : 3000);
        test_plain(bits, quick ? 100 : 600);
    }
    test_room();
    test_garbage(quick ? 500 : 5000);
    printf("  tables: %lu octets at %d bits, %lu at %d\n", (unsigned long)(2 * PPP_BSD_TAB(PPP_BSD_TX_BITS)), PPP_BSD_TX_BITS,
           (unsigned long)(2 * PPP_BSD_TAB(PPP_BSD_RX_BITS)), PPP_BSD_RX_BITS);
    T_REPORT("test_bsd");
}
