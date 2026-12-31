/* The PPP log's store and its text (ppplog.h) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "../ppplog.c"

#define LCP  0xc021
#define PAP  0xc023
#define CHAP 0xc223
#define SPAP 0xc027
#define EAP  0xc227
#define IPCP 0x8021
#define CCP  0x80fd
#define CBCP 0xc029
#define BACP 0xc02b
#define BAP 0xc02d

static int room = 1;
static int spare(void) { return room; }

static int count(int port, uint32_t call, ppplog_count_t *c)
{
    const ppplog_count_t *n = ppplog_count(port, call);
    memset(c, 0, sizeof *c);
    if (n) *c = *n;
    return n ? 0 : -1;
}

/* a packet with its length in the header, given whole */
static void add(uint32_t call, int out, uint16_t proto, uint8_t code, uint8_t id, const void *d, size_t n)
{
    uint8_t p[1500];
    p[0] = code; p[1] = id; p[2] = (uint8_t)((n + 4) >> 8); p[3] = (uint8_t)(n + 4);
    if (n) memcpy(p + 4, d, n);
    ppplog_add(0, call, out, 1234, proto, p, n + 4);
}
static const char *last(uint32_t call)
{
    static char t[PPPLOG_TEXT];
    size_t pos = 0; ppplog_line_t l;
    static char whole[PPPLOG_TEXT + PPPLOG_MESSAGE + 4];
    char m[PPPLOG_MESSAGE];
    int kind = 0;
    t[0] = m[0] = 0;
    while (ppplog_next(0, call, &pos, &l)) kind = ppplog_text(&l, m, t, sizeof t);
    /* "Ack+: options", with a sign for the kind of message */
    snprintf(whole, sizeof whole, "%s%s%s%s", m, kind == PPPLOG_GOOD ? "+" : kind == PPPLOG_NAK ? "~" : kind == PPPLOG_BAD ? "!" : "", t[0] ? ": " : "", t);
    return whole;
}
/* 1: the octets are somewhere in the memory of the store */
static int holds(const char *s)
{
    size_t n = strlen(s), i;
    int p, k;
    for (p = 0; p < PPPLOG_PORTS; p++)
        for (k = 0; k < PPPLOG_CALLS; k++)
            for (i = 0; i + n <= log_[p][k].used; i++) if (!memcmp(log_[p][k].d + i, s, n)) return 1;
    return 0;
}

static void test_text(void)
{
#define T(out, proto, code, want, ...) do { static const uint8_t d_[] = { __VA_ARGS__ }; \
        add(1, out, proto, code, 7, d_, sizeof d_); \
        CHECK(!strcmp(last(1), want)); if (strcmp(last(1), want)) printf("    %s\n", last(1)); } while (0)
    T(0, LCP, 1, "Request: ACCM=0 (none escaped);Magic;PFC;ACFC;Callback=CBCP;MRRU=1614;Endpoint=6 octets",
        2, 6, 0, 0, 0, 0, 5, 6, 1, 2, 3, 4, 7, 2, 8, 2, 13, 3, 6, 17, 4, 6, 0x4e, 19, 9, 3, 1, 2, 3, 4, 5, 6);
    T(1, LCP, 1, "Request: MTU=576;Auth=MS-CHAP v2;ACFC", 1, 4, 2, 0x40, 3, 5, 0xc2, 0x23, 0x81, 8, 2);
    T(0, LCP, 2, "Ack+: ACCM=0;Auth=MS-CHAP v1", 2, 6, 0, 0, 0, 0, 3, 5, 0xc2, 0x23, 0x80);
    T(0, LCP, 1, "Request: ACCM=ffffffff (all escaped)", 2, 6, 255, 255, 255, 255);
    T(0, LCP, 3, "Nak~: Auth=PAP", 3, 4, 0xc0, 0x23);
    T(0, LCP, 1, "Request: ACCM=000a0000;Option 99=1 octets;Callback=555-0102", 2, 6, 0, 10, 0, 0, 99, 3, 1, 13, 11, 3, '5', '5', '5', '-', '0', '1', '0', '2');
    T(0, LCP, 1, "Request: Callback=number set by the server;Callback=type 4;Short sequence", 13, 3, 0, 13, 5, 4, 1, 2, 18, 2);
    T(1, LCP, 7, "Code-Reject!: Identification", 12, 2, 0, 18, 1, 2, 3, 4);
    T(1, LCP, 7, "Code-Reject!: Code=200", 200, 2, 0, 18, 1, 2, 3, 4);
    T(1, LCP, 8, "Protocol-Reject!: CCP", 0x80, 0xfd, 1, 1, 0, 4);
    T(0, LCP, 5, "Terminate-Request: Windows error=742", 1, 2, 3, 4, 0, 0x3c, 0xcd, 0x74, 0, 0, 2, 0xe6);
    T(0, LCP, 12, "Identification: Text=5 octets", 1, 2, 3, 4, 'M', 'S', 'R', 'A', 'S');
    T(0, CCP, 1, "Request: MPPC;MPPE=128/56/40 stateful", 18, 6, 0, 0, 0, 0xe1);
    T(1, CCP, 1, "Request: MPPE=128 stateless", 18, 6, 1, 0, 0, 0x40);
    T(1, CCP, 1, "Request: MPPE=none", 18, 6, 1, 0, 0, 0);
    T(1, CCP, 4, "Reject!: Deflate=32768;Deflate draft=32768;BSD;MPPC", 26, 4, 0x78, 0, 24, 4, 0x78, 0, 21, 3, 0x2f, 18, 6, 0, 0, 0, 1);
    T(0, IPCP, 1, "Request: VJ=16;Client IP=0.0.0.0;DNS 1=192.0.2.1;DNS 2=0.0.0.0;WINS 1=0.0.0.0;WINS 2=0.0.0.0",
        2, 6, 0, 0x2d, 15, 1, 3, 6, 0, 0, 0, 0, 129, 6, 192, 0, 2, 1, 131, 6, 0, 0, 0, 0, 130, 6, 0, 0, 0, 0, 132, 6, 0, 0, 0, 0);
    T(0, IPCP, 1, "Request: VJ", 2, 4, 0, 0x2d);
    /* whose address it is, from the direction and the message */
    T(1, IPCP, 1, "Request: Server IP=10.64.64.1", 3, 6, 10, 64, 64, 1);
    T(0, IPCP, 2, "Ack+: Server IP=10.64.64.1", 3, 6, 10, 64, 64, 1);
    T(0, IPCP, 3, "Nak~: Server IP=192.0.2.9;Server DNS 1=192.0.2.8", 3, 6, 192, 0, 2, 9, 129, 6, 192, 0, 2, 8);
    T(1, IPCP, 3, "Nak~: Client IP=10.64.64.2;DNS 1=192.0.2.1;DNS 2=192.0.2.2", 3, 6, 10, 64, 64, 2, 129, 6, 192, 0, 2, 1, 131, 6, 192, 0, 2, 2);
    T(0, IPCP, 1, "Request: Client IP=10.64.64.2", 3, 6, 10, 64, 64, 2);
    T(1, IPCP, 4, "Reject!: WINS 1=0.0.0.0;WINS 2=0.0.0.0", 130, 6, 0, 0, 0, 0, 132, 6, 0, 0, 0, 0);
    T(1, CBCP, 1, "Request: No callback;Client's number;Number set by the server", 1, 2, 2, 5, 0, 1, 0, 3, 3, 0);
    T(0, CBCP, 2, "Response: Client's number=555-0102;Delay=4 s", 2, 13, 4, 1, '5', '5', '5', '-', '0', '1', '0', '2', 0);
    T(1, CBCP, 3, "Ack+: Client's number=555-0102;Delay=4 s", 2, 13, 4, 1, '5', '5', '5', '-', '0', '1', '0', '2', 0);
    T(1, CBCP, 1, "Request: Number from list=5550103", 4, 12, 0, 1, '5', '5', '5', '0', '1', '0', '3', 0);
    T(0, CBCP, 2, "Response: Number from list=5550103;Delay=9 s", 4, 12, 9, 1, '5', '5', '5', '0', '1', '0', '3', 0);
    T(0, CBCP, 2, "Response: Number set by the server;Delay=5 s", 3, 3, 5);
    T(1, CBCP, 3, "Ack+: Number set by the server;Delay=5 s", 3, 3, 5);
    T(0, CBCP, 2, "Response: Client's number=?scr", 2, 9, 0, 1, '<', 's', 'c', 'r', 0);
    T(1, LCP, 1, "Request: MRRU=1500;Link number=2", 17, 4, 5, 0xdc, 23, 4, 0, 2);
    T(0, BACP, 1, "Request: Favored-Peer=5", 1, 6, 0, 0, 0, 5);
    T(0, BAP, 1, "Call-Request: Link=modem 56 kbit/s;Number known", 1, 5, 0, 56, 4, 3, 2);
    T(1, BAP, 2, "Call-Response+: Ack;Number=3 (last 1)", 0, 2, 8, 1, 3, 1, 2, 3, '3');
    T(1, BAP, 2, "Call-Response~: Full-Nak", 3);
    T(0, BAP, 3, "Callback-Request: Link=modem 56 kbit/s;Number=50102 (last 5);Reason=3 octets", 1, 5, 0, 56, 4, 2, 12, 1, 3, 5, 2, 7, '5', '0', '1', '0', '2', 4, 5, 'x', 'y', 'z');
    T(1, BAP, 4, "Callback-Response!: Reject", 2);
    T(0, BAP, 5, "Link-Drop-Query-Request: Link number=2", 5, 4, 0, 2);
    T(1, BAP, 6, "Link-Drop-Query-Response~: Nak", 1);
    T(1, BAP, 7, "Call-Status-Indication: Status=no answer", 6, 4, 19, 0);
    T(0, BAP, 7, "Call-Status-Indication: Status=failed (255);Tries again", 6, 4, 255, 1);
    T(0, BAP, 8, "Call-Status-Response+: Ack", 0);
#undef T
    add(1, 1, CCP, 14, 3, NULL, 0); CHECK(!strcmp(last(1), "Reset-Request"));
    add(1, 1, CCP, 15, 3, NULL, 0); CHECK(!strcmp(last(1), "Reset-Ack"));
    add(1, 1, LCP, 2, 3, NULL, 0); CHECK(!strcmp(last(1), "Ack+"));
    add(1, 1, 0x8057, 1, 3, "abcdefgh", 8); CHECK(!strcmp(last(1), "Code 1"));
}

/* whatever the source hands over, no name or password is kept */
static void test_secrets(void)
{
    static const char pw[] = "\x05""alice\x08sesame77";
    uint8_t rej[64], term[40];
    int k;
    static const uint16_t protos[] = { PAP, CHAP, SPAP, EAP, 0xc281, 0xc481, 0x8057 };
    for (k = 0; k < (int)(sizeof protos / sizeof *protos); k++) {
        size_t n = sizeof pw - 1;
        add(2, 0, protos[k], 1, 1, pw, n);
        rej[0] = (uint8_t)(protos[k] >> 8); rej[1] = (uint8_t)protos[k]; rej[2] = 1; rej[3] = 1; rej[4] = 0; rej[5] = (uint8_t)(n + 4);
        memcpy(rej + 6, pw, n);
        add(2, 1, LCP, 8, 2, rej, n + 6);
        add(2, 1, LCP, 7, 2, rej + 2, n + 4);
    }
    add(2, 0, LCP, 12, 3, pw, sizeof pw - 1);
    memcpy(term, pw, sizeof pw - 1); add(2, 0, LCP, 5, 3, term, 12);
    add(2, 0, LCP, 200, 3, pw, sizeof pw - 1);
    add(2, 0, IPCP, 9, 3, pw, sizeof pw - 1); add(2, 0, CBCP, 9, 3, pw, sizeof pw - 1);
    add(2, 0, CCP, 14, 3, pw, sizeof pw - 1);
    {   /* the values of options that may hold text, and a list that breaks off */
        static const struct { uint16_t proto; uint8_t type, first; } o[] = {
            { LCP, 13, 4 }, { LCP, 13, 2 }, { LCP, 19, 1 }, { LCP, 99, 0 }, { LCP, 5, 1 }, { LCP, 3, 0xc2 }, { IPCP, 1, 1 }, { IPCP, 200, 1 }, { CCP, 0, 1 }, { CCP, 18, 1 }, { BACP, 2, 1 } };
        uint8_t d[40];
        for (k = 0; k < (int)(sizeof o / sizeof *o); k++) {
            d[0] = o[k].type; d[1] = 3 + 13; d[2] = o[k].first; memcpy(d + 3, "alicesesame77", 13);
            add(2, 0, o[k].proto, 1, 1, d, 16); add(2, 1, o[k].proto, 4, 1, d, 16);
        }
        memcpy(d, "\x01\x04\x05\xdc\x63\x20sesame77", 14); add(2, 0, LCP, 1, 1, d, 14); add(2, 0, CBCP, 2, 1, d, 14);
    }
    add(2, 0, BAP, 1, 1, "\x04\x0d" "alicesesame", 13); add(2, 1, BAP, 2, 1, "\x01\x04\x0d" "alicesesame", 14);
    {   /* octets behind the packet's own length */
        uint8_t p[40] = { 1, 1, 0, 4 };
        memcpy(p + 4, pw, sizeof pw - 1);
        ppplog_add(0, 2, 0, 0, LCP, p, 4 + sizeof pw - 1);
    }
    CHECK(!holds("sesame")); CHECK(!holds("alice")); CHECK(!holds("lice"));
    {   /* IP is not a control packet */
        ppplog_count_t a, b; uint8_t ip[40] = { 0x45 };
        CHECK_EQ_I(count(0, 2, &a), 0);
        ppplog_add(0, 2, 0, 0, 0x0021, ip, 40); ppplog_add(0, 2, 0, 0, 0x00fd, ip, 40);
        CHECK_EQ_I(count(0, 2, &b), 0); CHECK_EQ_I(a.lines, b.lines);
    }
    add(2, 0, PAP, 1, 1, pw, sizeof pw - 1); CHECK(!strcmp(last(2), "Request"));
    add(2, 1, CHAP, 3, 1, pw, sizeof pw - 1); CHECK(!strcmp(last(2), "Success+"));
}

/* every short length and every broken option list gives printable text */
static void test_broken(void)
{
    static const uint16_t protos[] = { LCP, IPCP, CCP, CBCP, PAP, 0x8057, BACP, BAP };
    uint32_t s = 1; int i; size_t k;
    for (i = 0; i < 60000; i++) {
        uint8_t p[PPP_TRACE_MAX]; size_t n = (s >> 8) % (sizeof p + 1), len = n + ((s >> 20) & 1) * 100;
        const char *t; ppplog_line_t l;
        for (k = 0; k < n; k++) { s = s * 1103515245u + 12345u; p[k] = (uint8_t)(s >> 16); }
        if (n) p[0] = (uint8_t)(p[0] % 17);
        if (n > 3) { p[2] = (uint8_t)(len >> 8); p[3] = (uint8_t)len; if (i & 1) p[4 % n] &= 31; }
        if (n > 5 && i & 2) p[5] = (uint8_t)(p[5] % 9);
        ppplog_add(0, 3, i & 1, (uint32_t)i, protos[i % 8], p, n);
        /* and straight to the text, past what the store takes off */
        l.out = 0; l.ms = 0; l.proto = protos[i % 8]; l.n = (uint8_t)n; l.pkt = p;
        {
            char b[PPPLOG_TEXT], m[PPPLOG_MESSAGE];
            ppplog_text(&l, m, b, sizeof b);
            for (t = b; *t; t++) if (*t < 32 || *t > 126 || strchr("<>&", *t)) { CHECK(0); return; }
            for (t = m; *t; t++) if (*t < 32 || *t > 126) { CHECK(0); return; }
            CHECK(t > m);
        }
        if (i % 97 == 0) for (t = last(3); *t; t++) if (*t < 32 || *t > 126) { CHECK(0); return; }
        if (i % 97 == 0) {
            ppplog_option_t o; unsigned at = 0, n = 0;
            while (ppplog_option(0, 3, &at, "alice", 2, &o) && ++n < 2000) {
                CHECK(o.group >= 0 && o.group < 5 && o.result >= 0 && o.result < PPPLOG_OUTCOMES && o.label[0]);
                for (t = o.client; *t; t++) if (*t < 32 || *t > 126) { CHECK(0); return; }
            }
            CHECK(n >= 20 && n < 2000);
        }
        s = s * 1103515245u + 12345u;
    }
}

static void test_room(void)
{
    ppplog_count_t c; size_t pos = 0; ppplog_line_t l; int gaps = 0, i; unsigned n = 0; uint32_t k, prev = 0;
    static const uint8_t o[20] = { 5, 6, 1, 2, 3, 4, 7, 2, 8, 2, 1, 4, 5, 0xdc, 2, 6, 0, 0, 0, 0 };
    size_t before;
    ppplog_init(spare);
    CHECK_EQ_I(ppplog_memory(), 0); CHECK_EQ_I(count(0, 1, &c), -1);
    add(1, 0, LCP, 1, 1, o, 20); CHECK_EQ_I(ppplog_memory(), PPPLOG_BLOCK);
    /* echoes are counted */
    for (i = 0; i < 5; i++) { add(1, 1, LCP, 9, 1, o, 4); if (i) add(1, 0, LCP, 10, 1, o, 4); add(1, 0, LCP, 9, 1, o, 4); }
    CHECK_EQ_I(count(0, 1, &c), 0); CHECK_EQ_I(c.lines, 1); CHECK_EQ_I(c.echo_out, 5); CHECK_EQ_I(c.echo_in, 4); CHECK_EQ_I(c.lost, 0);

    /* a long call: its first lines, a gap, the newest */
    for (i = 0; i < 1000; i++) { uint8_t p[24] = { 1, 1, 0, 24 }; memcpy(p + 4, o, 20); ppplog_add(0, 1, 0, 2000u + (uint32_t)i, LCP, p, 24); }
    CHECK_EQ_I(count(0, 1, &c), 0); CHECK_EQ_I(c.lines + c.lost, 1001); CHECK(c.lost > 800);
    while (ppplog_next(0, 1, &pos, &l)) {
        if (n == 1) CHECK_EQ_I(l.ms, 2000);
        if (l.gap) { gaps++; CHECK_EQ_I(l.ms, prev + 1 + c.lost); }
        else if (n > 1) CHECK_EQ_I(l.ms, prev + 1);
        prev = l.ms; n++;
    }
    CHECK_EQ_I(n, c.lines); CHECK_EQ_I(gaps, 1); CHECK_EQ_I(l.ms, 2999);
    CHECK_EQ_I(ppplog_memory(), PPPLOG_BLOCK * PPPLOG_BLOCKS);

    /* the 20 calls of the call log and the one under way, then the oldest goes */
    for (k = 2; k <= PPPLOG_CALLS; k++) add(k, 0, LCP, 1, 1, o, 20);
    CHECK_EQ_I(count(0, 1, &c), 0);
    before = ppplog_memory();
    add(PPPLOG_CALLS + 1, 0, LCP, 1, 1, o, 20);
    CHECK_EQ_I(count(0, 1, &c), -1); CHECK_EQ_I(count(0, 2, &c), 0);
    CHECK(ppplog_memory() <= before);            /* its memory went with it */

    /* no memory: what is there goes round, the oldest ended call first, of either port */
    ppplog_init(spare); room = 1;
    { uint8_t p[24] = { 1, 1, 0, 24 }; memcpy(p + 4, o, 20); ppplog_add(1, 50, 0, 1, LCP, p, 24); ppplog_add(1, 51, 0, 1, LCP, p, 24); }
    for (k = 10; k < 13; k++) add(k, 0, LCP, 1, 1, o, 20);
    room = 0; before = ppplog_memory();
    add(13, 0, LCP, 1, 1, o, 20);
    CHECK_EQ_I(count(1, 50, &c), -1); CHECK_EQ_I(count(0, 10, &c), 0); CHECK_EQ_I(count(0, 13, &c), 0);
    add(14, 0, LCP, 1, 1, o, 20);
    CHECK_EQ_I(count(0, 10, &c), -1); CHECK_EQ_I(count(0, 11, &c), 0); CHECK_EQ_I(count(1, 51, &c), 0);
    CHECK_EQ_I(ppplog_memory(), before);
    /* a call alone, with one block: later lines are counted as lost */
    ppplog_init(spare); room = 1; add(1, 0, LCP, 1, 1, o, 20); room = 0;
    for (i = 0; i < 100; i++) add(1, 0, LCP, 1, 1, o, 20);
    CHECK_EQ_I(ppplog_memory(), PPPLOG_BLOCK); CHECK_EQ_I(count(0, 1, &c), 0); CHECK_EQ_I(c.lines + c.lost, 101); CHECK(c.lost > 60);
    /* and none at all */
    ppplog_init(spare); add(1, 0, LCP, 1, 1, o, 20); CHECK_EQ_I(count(0, 1, &c), 0); CHECK_EQ_I(c.lines, 0); CHECK_EQ_I(c.lost, 1);
    room = 1;
    /* bad ports are nobody's */
    ppplog_add(2, 1, 0, 0, LCP, o, 4); ppplog_add(-1, 1, 0, 0, LCP, o, 4); CHECK_EQ_I(count(2, 1, &c), -1);

    /* everything full */
    ppplog_init(NULL);
    { int p; for (p = 0; p < 2; p++) for (k = 1; k <= PPPLOG_CALLS; k++) for (i = 0; i < 300; i++) {
        uint8_t q[24] = { 1, 1, 0, 24 }; memcpy(q + 4, o, 20); ppplog_add(p, k, 0, 1, LCP, q, 24); } }
    CHECK_EQ_I(ppplog_memory(), PPPLOG_MAX);
    printf("  at most %u octets for %d calls on %d ports\n", (unsigned)ppplog_memory(), PPPLOG_CALLS, PPPLOG_PORTS);
    ppplog_init(NULL);
}

int main(void)
{
    ppplog_init(spare);
    test_text();
    test_secrets();
    test_broken();
    test_room();
    T_REPORT("ppplog");
}
