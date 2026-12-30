/* The dial-out modem (dialout.h) through whole calls: AT commands from the
 * host, dial tone, DTMF (checked with the telephony layer's own receiver),
 * then libv90modem's answering modem over its 2-wire line model answers;
 * CONNECT, data both ways, +++, ATH. And what goes wrong: no dial tone, no
 * line, no carrier, a key while dialling, DTR. And the line interface's DC taken out
 * of what it hears (dialout_dcblock). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include "test.h"
#include "dialout.h"
#include "tel.h"
#include "v90modem_priv.h"
#include "v32line.h"
#include "v14.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define FS 8000
#define MS(ms) ((long)(ms) * FS / 1000)

static dialout_t D;
static dce_t D_dce;
static callspec_t D_spec;
static answer_t A;
static v32line_t L;            /* the line of the call in progress */
static v14_t dte;
static char host[8192]; static size_t host_n;
static void to_host(void *ctx, const uint8_t *o, size_t n)
{
    (void)ctx;
    if (host_n + n < sizeof host) { memcpy(host + host_n, o, n); host_n += n; host[host_n] = 0; }
}
static void logline(void *ctx, const char *m) { (void)ctx; printf("    log: %s\n", m); }
static int16_t clip(double x) { long q = lrint(x); return (int16_t)(q > 32767 ? 32767 : q < -32768 ? -32768 : q); }
/* (libv90modem 0.8.14) 1: the far end is a V.32 modem, made one as its V.32
 * start-up begins */
static int far_v32;
static double peer(void *u, double rx)
{
    (void)u;
    if (far_v32 && A.phase == ANS_V32) { v32_set_v32(&A.u.v32); far_v32 = 0; }
    return answer_tick(&A, clip(rx));
}
/* the band of 62.5 Hz with the highest level in slice i of s */
static int loudest(const v90m_spec_t *s, unsigned i)
{
    int b, best = 0;
    for (b = 1; b < V90M_SPEC_BANDS; b++) if (s->lvl[i][b] > s->lvl[i][best]) best = b;
    return best;
}
static void say(const char *s) { CHECK_EQ_I((int)dialout_host(&D, (const uint8_t *)s, strlen(s)), (int)strlen(s)); }

static void setup(void)
{
    dce_cfg_t c;
    dce_cfg_default(&c);
    c.modulations = V90M_MOD_V34 | V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21;
    c.rx_linear = 1;
    dialout_init(&D, &c, &D_dce, &D_spec, to_host, logline, NULL);
    host_n = 0; host[0] = 0;
}

/* the exchange's dial tone: 350 + 440 Hz */
static int16_t dialtone(long n)
{
    return (int16_t)(2000 * sin(2 * M_PI * 350 * n / FS) + 2000 * sin(2 * M_PI * 440 * n / FS));
}

/* A whole call: dial tone while the box is off hook and dialling, digits
 * collected, then the far modem (`modes`) on the line. Returns the digits. */
static void call(unsigned modes, const char *number, char *digits)
{
    v32line_cfg lc; answer_cfg ac; tel_dtmf dt;
    int16_t rx = 0; long n; size_t nd = 0; int answered = 0;
    memset(&lc, 0, sizeof lc);
    lc.mulaw = 1; lc.seed = 9; lc.delay = 80; lc.loss_db = 6;
    lc.near_db = 15; lc.far_db = 20; lc.c_near_db = 15; lc.c_far_db = 20;
    lc.noise_a_dbm0 = lc.noise_c_dbm0 = -50;
    v32line_init(&L, &lc);
    v14_init(&dte);
    memset(&ac, 0, sizeof ac);
    ac.level = 3000; ac.modes = modes; ac.getbit = v14_getbit; ac.putbit = v14_putbit; ac.user = &dte;
    answer_init(&A, &ac);
    tel_dtmf_init(&dt);
    {
        char cmd[64];
        snprintf(cmd, sizeof cmd, "ATDT%s\r", number);
        say(cmd);
    }
    for (n = 0; n < MS(40000); n++) {
        int line = DIALOUT_LINE_PRESENT | (D.hook ? DIALOUT_LINE_OFFHOOK : 0);
        uint8_t tx = dialout_tick(&D, line, rx);
        int16_t lin = v90m_g711_decode(0, tx);
        if (!answered) {
            int k = tel_dtmf_rx(&dt, lin);
            if (k && nd < 31) digits[nd++] = (char)k;
            rx = D.hook ? dialtone(n) : 0;
            if (D.state == DIALOUT_CONNECTING) answered = 1;    /* the exchange puts the far end through */
            if (D.state == DIALOUT_IDLE && n > MS(100)) break;
        } else {
            rx = v32line_tick(&L, lin, peer, NULL);
            if (D.state == DIALOUT_ONLINE || D.state == DIALOUT_IDLE) break;
        }
    }
    digits[nd] = 0;
}

/* n samples more of the call in progress, the far end's DTE echoing what it gets when echo is set */
static void run(long samples, int echo)
{
    long n;
    int16_t rx = 0;
    for (n = 0; n < samples; n++) {
        int line = DIALOUT_LINE_PRESENT | (D.hook ? DIALOUT_LINE_OFFHOOK : 0);
        uint8_t tx = dialout_tick(&D, line, rx);
        rx = v32line_tick(&L, v90m_g711_decode(0, tx), peer, NULL);
        if (echo && n % 80 == 0) {
            uint8_t b[64]; int k = v14_read(&dte, b, sizeof b);
            if (k > 0) v14_write(&dte, b, k);
        }
    }
}

static void test_connect_and_data(void)
{
    char digits[32], want[64];
    uint8_t far[64]; int k;
    const callspec_t *sp = NULL;
    printf("  a V.34 answerer:\n");
    setup();
    say("ATE0V1\r");
    CHECK(strstr(host, "OK") != NULL);
    host_n = 0; host[0] = 0;
    say("ATI6\r");                                         /* no call yet */
    CHECK(strstr(host, "No call yet") != NULL);
    host_n = 0;
    say("AT+MR=1;+ER=1;+DR=1\r");
    host_n = 0;
    call(V8_MOD_V34 | V8_MOD_V32 | V8_MOD_V22 | V8_MOD_V21, "0123456789*#", digits);
    {   /* V.250: these reports, in this order, before CONNECT */
        const char *mcr = strstr(host, "+MCR: V34\r\n"), *mrr = strstr(host, "+MRR: "), *er = strstr(host, "+ER: NONE\r\n"),
                   *dr = strstr(host, "+DR: NONE\r\n"), *con = strstr(host, "CONNECT ");
        CHECK(mcr && mrr && er && dr && con && mcr < mrr && mrr < er && er < dr && dr < con);
    }
    /* the start-up picture runs from the dialling to data mode, then stops */
    CHECK(D.spec->kept && !D.spec->live && D.spec->m == D.dce->line.modem);
    CHECK(D.spec->rx.n > 50 && D.spec->rx.n < 1000 && D.spec->tx.n == D.spec->rx.n);
    CHECK_EQ_I(dialout_spec(&D, &sp), 0);                /* not until the call has ended */
    printf("    digits heard: %s; to the host: %s\n", digits, host);
    CHECK(strcmp(digits, "0123456789*#") == 0);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE);
    CHECK(strstr(host, "CONNECT ") != NULL);
    CHECK_EQ_I(dialout_dcd(&D), 1);
    CHECK_EQ_I(D.ds.modulation, V90M_CONN_V34);
    CHECK(strstr(host, "/V34\r\n") != NULL);             /* \V1, the default: the long form */
    /* data both ways; what the far DTE made of the training is not data */
    run(MS(500), 0);
    while (v14_read(&dte, far, sizeof far) > 0) ;
    host_n = 0; host[0] = 0;
    say("hello, board");
    run(MS(1500), 0);
    k = v14_read(&dte, far, sizeof far - 1);
    far[k > 0 ? k : 0] = 0;
    printf("    the far end got \"%s\" (%d octets)\n", (char *)far, k);
    CHECK(k == 12 && memcmp(far, "hello, board", 12) == 0);
    v14_write(&dte, (const uint8_t *)"welcome", 7);
    run(MS(1500), 0);
    CHECK(strstr(host, "welcome") != NULL);
    /* +++ with the guard time either side: commands, the call stays */
    host_n = 0; host[0] = 0;
    run(MS(1100), 0);
    say("+++");
    run(MS(1200), 0);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE_CMD);
    CHECK(strstr(host, "OK") != NULL);
    CHECK_EQ_I(dialout_dcd(&D), 1);
    /* back on line, and again out */
    host_n = 0; host[0] = 0;
    say("AT\\V0O\r");                                      /* \V0: the rate alone */
    CHECK_EQ_I(D.state, DIALOUT_ONLINE);
    CHECK(strstr(host, "CONNECT") != NULL);
    CHECK(strchr(host, '/') == NULL);
    /* "+++" inside the data is data */
    say("a+++b");
    run(MS(1500), 0);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE);
    run(MS(1100), 0);
    say("+++");
    run(MS(1200), 0);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE_CMD);
    /* ATI6 in the call: this call so far, both rates, no end yet */
    host_n = 0; host[0] = 0;
    say("ATI6\r");
    printf("    ATI6 in the call:%s", host);
    snprintf(want, sizeof want, "Speed           %d/%d\r\n", D.ds.rx_bitrate, D.ds.bitrate);
    CHECK(D.ds.rx_bitrate > 0 && strstr(host, want) != NULL);            /* from / to the far end */
    CHECK(strstr(host, "Current call") != NULL);
    CHECK(strstr(host, "Chars sent") != NULL);
    CHECK(strstr(host, "Disconnect reason") == NULL);
    CHECK(strstr(host, "OK") != NULL);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE_CMD);
    /* ATH: an orderly end, OK, on hook */
    host_n = 0; host[0] = 0;
    say("ATH\r");
    run(MS(6000), 0);
    printf("    after ATH: %s\n", host);
    CHECK_EQ_I(D.state, DIALOUT_IDLE);
    CHECK_EQ_I(D.hook, 0);
    CHECK(strstr(host, "OK") != NULL);
    CHECK_EQ_I(dialout_dcd(&D), 0);
    /* ATI6 after it: the last call, and why it ended */
    host_n = 0; host[0] = 0;
    say("ATI6\r");
    printf("    ATI6 after it:%s", host);
    CHECK(strstr(host, "Last call") != NULL);
    CHECK(strstr(host, "Modulation      V.34") != NULL);
    CHECK(strstr(host, "Disconnect reason is ") != NULL);
    CHECK(strstr(host, "SNR ") != NULL);

    /* its line of history: dialed by us, V.34, ended by ATH, its start-up */
    CHECK_EQ_I((int)D.calls_ended, 1);
    CHECK_EQ_I(D.call.outgoing, 1);
    CHECK_EQ_I(D.call.tel_result, ST_TEL_DIALED);
    CHECK(strcmp(D.call.dialed, "0123456789*#") == 0);
    CHECK_EQ_I(D.call.modulation, ST_MOD_V34);
    CHECK(D.call.down_bps >= 2400 && D.call.up_bps >= 2400);
    CHECK_EQ_I(D.call.end, ST_END_LOCAL);
    CHECK(D.call.duration_s >= 8);
    CHECK_EQ_I(D.call.neg.valid, 1);
    CHECK_EQ_I(D.call.neg.data_reached, 1);
    CHECK(D.call.neg.offered & (1u << ST_MOD_V34));
    CHECK(!(D.call.neg.offered & (1u << ST_MOD_V90)));     /* AT+MS: V.34 and below */
    CHECK(D.call.neg.n_events > 0);
    printf("    its line: %s down %u up %u, %u s, V.8 %s, JM %s, last on %s\n", D.call.dialed,
           (unsigned)D.call.down_bps, (unsigned)D.call.up_bps, (unsigned)D.call.duration_s,
           D.call.neg.used_v8 ? "yes" : "no", D.call.neg.far_menu ? "came" : "did not come", D.call.neg.trying);

    /* its start-up picture, now the call has ended: off the modem, and the
     * call's own. We called: the answerer's 2100 Hz (band 33) came in, and
     * our V.8 went out on V.21's low channel (980 and 1180 Hz: bands 15 to
     * 19, band b reading 62.5 b - 15.6 to 62.5 b + 46.9 Hz). Kept as the dial-out modem's (port 3) by the daemon. */
    CHECK(dialout_spec(&D, &sp) == 1 && sp == D.spec && sp->m == NULL);
    if (sp) {
        unsigned i, heard = 0, sent = 0;
        char dir[] = "/tmp/v90d-spec-out-XXXXXX", path[200];
        for (i = 0; i < sp->rx.n; i++) heard += loudest(&sp->rx, i) == 33;
        for (i = 0; i < sp->tx.n; i++) { int b = loudest(&sp->tx, i); sent += b >= 15 && b <= 19; }
        printf("    its start-up picture: %u slices, 2100 Hz heard in %u, V.21 low sent in %u\n",
               (unsigned)sp->rx.n, heard, sent);
        CHECK(heard >= 10);
        CHECK(sent >= 10);
        CHECK(mkdtemp(dir) != NULL);
        CHECK_EQ_I(callspec_store(dir, 3, 1, sp, CALLSPEC_KEEP), 0);
        snprintf(path, sizeof path, "%s/3-1.bin", dir);
        {
            FILE *f = fopen(path, "rb");
            uint8_t h[14]; long len = -1;
            CHECK(f != NULL);
            if (f) {
                CHECK_EQ_I(fread(h, 1, 14, f), 14);
                fseek(f, 0, SEEK_END); len = ftell(f); fclose(f);
                CHECK(memcmp(h, "V9SP\x01\x40\x32\x00", 8) == 0);
                CHECK_EQ_I((unsigned)h[8] | (unsigned)h[9] << 8, sp->rx.n);
            }
            CHECK_EQ_I(len, 28 + ((long)sp->rx.n + sp->tx.n) * 64);
        }
        unlink(path);
        CHECK(rmdir(dir) == 0);
    }
}

static void test_far_hangs_up_and_dtr(void)
{
    char digits[32];
    printf("  a V.32bis answerer, then DTR:\n");
    setup();
    call(V8_MOD_V32 | V8_MOD_V22 | V8_MOD_V21, "5", digits);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE);
    /* the host drops DTR (&D2): the call ends, on hook */
    host_n = 0; host[0] = 0;
    dialout_dtr(&D, 0);
    run(MS(6000), 0);
    CHECK_EQ_I(D.state, DIALOUT_IDLE);
    CHECK_EQ_I(D.hook, 0);
    /* with &D0 DTR is ignored */
    say("AT&D0\r");
    CHECK_EQ_I(D.v.dtr_mode, 0);
}

/* (libv90modem 0.8.14) a V.32 modem answers: the box's modem says V.32bis
 * all along, the call is named V.32 (v90m_get_conn) in ATI6 and its line
 * of history; CONNECT keeps the family's "V32" */
static void test_v32_answerer(void)
{
    char digits[32];
    printf("  a V.32 answerer:\n");
    setup();
    far_v32 = 1;
    call(V8_MOD_V32 | V8_MOD_V22 | V8_MOD_V21, "5", digits);
    CHECK_EQ_I(far_v32, 0);
    CHECK_EQ_I(D.state, DIALOUT_ONLINE);
    printf("    the host saw: %s\n", host);
    CHECK(strstr(host, "/V32") != NULL && strstr(host, "/V.32") == NULL);
    CHECK_EQ_I(D.ds.modulation, V90M_CONN_V32BIS);
    CHECK_EQ_I(D.ds.conn, V90M_CONN_V32);
    CHECK_EQ_I((int)D.ds.bitrate, 9600);
    host_n = 0; host[0] = 0;
    dialout_dtr(&D, 0);
    run(MS(6000), 0);
    CHECK_EQ_I(D.state, DIALOUT_IDLE);
    say("ATI6\r");
    printf("    ATI6 after it:%s", host);
    CHECK(strstr(host, "Modulation      V.32\r\n") != NULL);
    CHECK_EQ_I((int)D.calls_ended, 1);
    CHECK_EQ_I(D.call.modulation, ST_MOD_V32);
    CHECK(D.call.neg.modulation && strcmp(D.call.neg.modulation, "V.32") == 0);
}

static void test_failures(void)
{
    long n;
    printf("  failures:\n");
    /* no dial tone */
    setup();
    say("ATDT123\r");
    for (n = 0; n < MS(6000) && D.state != DIALOUT_IDLE; n++) dialout_tick(&D, DIALOUT_LINE_PRESENT | DIALOUT_LINE_OFFHOOK, 0);
    CHECK_EQ_I(D.state, DIALOUT_IDLE); CHECK_EQ_I(D.hook, 0);
    CHECK(strstr(host, "NO DIALTONE") != NULL);
    CHECK_EQ_I((int)D.calls_ended, 0);          /* no modem ran: no line of history */
    /* no line at all */
    host_n = 0; host[0] = 0;
    say("ATDT123\r");
    for (n = 0; n < MS(2000) && D.state != DIALOUT_IDLE; n++) dialout_tick(&D, DIALOUT_LINE_OFFHOOK, 0);
    CHECK(n < MS(1500));
    CHECK(strstr(host, "NO DIALTONE") != NULL);
    /* nobody answers: NO CARRIER after S7 seconds */
    host_n = 0; host[0] = 0;
    say("ATS7=5DT1\r");
    for (n = 0; n < MS(20000) && D.state != DIALOUT_IDLE; n++)
        dialout_tick(&D, DIALOUT_LINE_PRESENT | DIALOUT_LINE_OFFHOOK, D.state == DIALOUT_DIALTONE ? dialtone(n) : 0);
    printf("    nobody answers: %s (%.1f s)\n", host, n / (double)FS);
    CHECK_EQ_I(D.state, DIALOUT_IDLE);
    CHECK(strstr(host, "NO CARRIER") != NULL);
    CHECK(n < MS(17000));
    CHECK_EQ_I((int)D.calls_ended, 1);
    CHECK(strcmp(D.call.dialed, "1") == 0);
    CHECK_EQ_I(D.call.end, ST_END_TRAIN_FAILED);
    CHECK_EQ_I(D.call.modulation, ST_MOD_NONE);
    CHECK_EQ_I(D.call.down_bps, 0);
    CHECK_EQ_I(D.call.neg.valid, 1); CHECK_EQ_I(D.call.neg.data_reached, 0);
    /* a key while dialling gives up */
    host_n = 0; host[0] = 0;
    say("ATDT1234567890\r");
    for (n = 0; n < MS(800); n++) dialout_tick(&D, DIALOUT_LINE_PRESENT | DIALOUT_LINE_OFFHOOK, dialtone(n));
    CHECK_EQ_I(D.state, DIALOUT_DIALING);
    say("x");
    for (n = 0; n < MS(100); n++) dialout_tick(&D, DIALOUT_LINE_PRESENT, 0);
    CHECK_EQ_I(D.state, DIALOUT_IDLE); CHECK_EQ_I(D.hook, 0);
    CHECK(strstr(host, "NO CARRIER") != NULL);
}

static void test_commands(void)
{
    setup();
    say("AT\r");
    CHECK(strcmp(host, "AT\r\n\r\nOK\r\n") == 0);
    host_n = 0; host[0] = 0;
    say("ATE0\r"); host_n = 0; host[0] = 0;
    say("ats7=30s7?\r");
    CHECK(strstr(host, "030") != NULL && strstr(host, "OK") != NULL);
    host_n = 0; host[0] = 0;
    say("ATV0\r");
    CHECK(strcmp(host, "0\r") == 0);
    host_n = 0; host[0] = 0;
    say("ATQX\r");                          /* X0 is taken; Q... */
    say("ATV1Q0J\r");
    CHECK(strstr(host, "ERROR") != NULL);
    host_n = 0; host[0] = 0;
    say("A/");                              /* the last line again */
    CHECK(strstr(host, "ERROR") != NULL);
    host_n = 0; host[0] = 0;
    say("AT&FE0\rATI3\r");
    CHECK(strstr(host, "HT813") != NULL);
    /* +MS: the modulation selection */
    host_n = 0; host[0] = 0;
    say("AT+MS?\r");
    CHECK(strstr(host, "+MS: V34") != NULL);
    host_n = 0; host[0] = 0;
    say("AT+MS=v34\r");
    CHECK(strstr(host, "OK") != NULL);
    CHECK(strstr(host, "ERROR") == NULL);
    host_n = 0; host[0] = 0;
    say("AT+MS=V34,1,300,33600\r");         /* V.250's other fields: taken */
    CHECK(strstr(host, "OK") != NULL);
    host_n = 0; host[0] = 0;
    say("AT+MS=K56\r");
    CHECK(strstr(host, "ERROR") != NULL);
    say("AT+MS=V34\r");
    host_n = 0; host[0] = 0;
    say("ATO\r");                            /* no call to go back to */
    CHECK(strstr(host, "ERROR") != NULL);
    /* RING, and S0 answers */
    host_n = 0; host[0] = 0;
    {
        long n;
        for (n = 0; n < MS(1500); n++) dialout_tick(&D, DIALOUT_LINE_PRESENT | (n < MS(1000) ? DIALOUT_LINE_RINGING : 0), 0);
        CHECK(strstr(host, "RING") != NULL);
        CHECK_EQ_I(D.state, DIALOUT_IDLE);
        say("ATS0=2\r");
        for (n = 0; n < MS(1500); n++) dialout_tick(&D, DIALOUT_LINE_PRESENT | (n < MS(1000) ? DIALOUT_LINE_RINGING : 0), 0);
        CHECK_EQ_I(D.state, DIALOUT_CONNECTING);
        CHECK_EQ_I(D.hook, 1);
        CHECK_EQ_I(D.answering, 1);
    }
}

/* the command's answer: the text without echo */
static int answers(const char *cmd, const char *want)
{
    host_n = 0; host[0] = 0;
    say(cmd);
    if (strcmp(host, want) == 0) return 1;
    printf("    %s answered %s, not %s\n", cmd, host, want);
    return 0;
}
#define OK_ "\r\nOK\r\n"
#define ERR_ "\r\nERROR\r\n"

static void test_extended(void)
{
    dce_cfg_t c;
    int k;
    static const char *const bad[] = { "AT+FCLASS=1\r", "AT+FCLASS=2\r", "AT+NONE\r", "AT+NONE?\r", "AT+VERYLONGNAME=1\r", "AT+MS=V34,0\r",
        "AT+MS=V34,1,0,100\r", "AT+MS=V34,1,x\r", "AT+MS=V34,1,0,0,0,0,0\r", "AT+ES=2\r", "AT+ES=3,1\r", "AT+ES=3,0,3\r", "AT+DS=4\r", "AT+DS=3,1\r",
        "AT+IFC=1,1\r", "AT+ILRR=1\r", "AT+IPR=299\r", "AT+IPR=921601\r", "AT+IPR=9600,1\r", "AT+MR=2\r", "AT+GMI=1\r", "AT+MS=V34 X\r", "ATE2\r", "ATQ2\r", "ATV2\r", "ATX8\r", "ATH1\r", "AT&C2\r",
        "AT&D4\r", "AT\\N5\r", "ATS3=128\r", "ATS7=0\r" };
    printf("  extended commands:\n");
    setup();
    say("ATE0\r");
    CHECK(answers("AT+GCAP\r", "\r\n+GCAP: +MS,+ES,+DS\r\n" OK_));
    CHECK(answers("AT+GMI\r", "\r\nv90d\r\n" OK_));
    CHECK(answers("AT+FCLASS=?\r", "\r\n0\r\n" OK_));
    CHECK(answers("AT+FCLASS=0;+FCLASS?\r", "\r\n0\r\n" OK_));
    CHECK(answers("AT+IPR=115200;+IPR?\r", "\r\n+IPR: 115200\r\n" OK_));
    CHECK(answers("AT+IPR=0;+IPR?;+IPR=?\r", "\r\n+IPR: 0\r\n\r\n+IPR: (0,300-921600)\r\n" OK_));
    CHECK(answers("AT+IFC=2,2;+IFC?\r", "\r\n+IFC: 2,2\r\n" OK_));
    CHECK(answers("AT+MS?\r", "\r\n+MS: V34,1,0,0,0,0\r\n" OK_));
    CHECK(answers("AT+ES?\r", "\r\n+ES: 3,0,2\r\n" OK_));
    CHECK(answers("AT+DS=?\r", "\r\n+DS: (0-3),(0)\r\n" OK_));
    for (k = 0; k < (int)(sizeof bad / sizeof *bad); k++) CHECK(answers(bad[k], ERR_));
    CHECK(answers("AT+MS?;+ES?;+DS?\r", "\r\n+MS: V34,1,0,0,0,0\r\n\r\n+ES: 3,0,2\r\n\r\n+DS: 3,0\r\n" OK_));
    /* what pppd's chat, terminal programs and the common drivers send first */
    CHECK(answers("ATZ\r", OK_));
    say("ATE0\r");
    CHECK(answers("ATQ0V1E0S0=0&C1&D2+FCLASS=0\r", OK_));
    CHECK(answers("AT&F E0 V1 &C1 &D2 S95=47\r", ERR_) || answers("ATE0\r", OK_));
    CHECK(answers("ATX4M1L2&K3&S0\\V1%C3\r", OK_));

    /* what a call then gets */
    dce_cfg_default(&c);
    c.modulations = V90M_MOD_V92 | V90M_MOD_V90 | V90M_MOD_V34 | V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21 | V90M_MOD_V23;
    c.v42.mnp.enable = 1; c.mnp5 = 1; c.max_down = 0; c.max_up = 14400;
    CHECK(answers("AT+MS=V32B,1,0,9600,0,33600;+ES=3,0,1;+DS=1\r", OK_));
    dialout_narrow(&D, &c);
    CHECK_EQ_I(c.modulations, V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21 | V90M_MOD_V23);
    CHECK_EQ_I(c.max_down, 9600); CHECK_EQ_I(c.max_up, 14400);          /* never above the settings */
    CHECK_EQ_I(c.v42.detect, 1); CHECK_EQ_I(c.v42.fallback, 1); CHECK_EQ_I(c.v42.mnp.enable, 0);
    CHECK_EQ_I(c.v42.lapm.v42bis_rx, 0); CHECK_EQ_I(c.mnp5, 0);          /* class 5 is both ways only */
    dce_cfg_default(&c); c.v42.mnp.enable = 1;
    CHECK(answers("AT+MS=V21\\N4\r", ERR_));                             /* no ';' after an extended command */
    CHECK(answers("AT\\N4\r", OK_));
    dialout_narrow(&D, &c);
    CHECK_EQ_I(c.v42.fallback, 0); CHECK_EQ_I(c.v42.mnp.enable, 0);

    /* S3 and S4 in the texts, V0's short form of them (V.250 5.7.1) */
    CHECK(answers("ATV0+GMI\r", "v90d\r\n0\r"));
    CHECK(answers("ATV1S4=33\r", "\r!OK\r!"));
    CHECK(answers("ATS4=10\r", OK_));
    CHECK(answers("ATQ1\r", ""));
    CHECK(answers("ATQ0\r", OK_));
    /* &W keeps, Z and a computer that goes bring back, &F is the factory's */
    CHECK(answers("ATS0=3&W\r", OK_));
    CHECK(answers("ATS0=5\r", OK_));
    dialout_host_gone(&D);
    CHECK(answers("ATS0?\r", "\r\n003\r\n" OK_));
    say("AT&FE0\r");
    CHECK(answers("ATS0?\r", "\r\n000\r\n" OK_));
    say("ATZ\r");
    CHECK_EQ_I(D.v.s[0], 3);
    /* &C0: carrier always on; &D3 brings &W's settings back */
    CHECK_EQ_I(dialout_dcd(&D), 0);
    say("AT&C0&D3S0=1\r");
    CHECK_EQ_I(dialout_dcd(&D), 1);
    dialout_dtr(&D, 0);
    CHECK_EQ_I(D.v.s[0], 3); CHECK_EQ_I(dialout_dcd(&D), 0);
    /* no automatic answer while DTR is off (V.250 6.2.9) */
    {
        long n;
        say("AT&D2S0=1\r");
        for (n = 0; n < MS(1500); n++) dialout_tick(&D, DIALOUT_LINE_PRESENT | (n < MS(1000) ? DIALOUT_LINE_RINGING : 0), 0);
        CHECK_EQ_I(D.state, DIALOUT_IDLE);
        dialout_dtr(&D, 1);
        for (n = 0; n < MS(1500); n++) dialout_tick(&D, DIALOUT_LINE_PRESENT | (n < MS(1000) ? DIALOUT_LINE_RINGING : 0), 0);
        CHECK_EQ_I(D.state, DIALOUT_CONNECTING);
    }
    /* the LF of a CR LF does not give up the call; a key 125 ms later does */
    setup();
    CHECK_EQ_I((int)dialout_host(&D, (const uint8_t *)"ATDT1\r\n", 7), 6);
    CHECK_EQ_I((int)dialout_host(&D, (const uint8_t *)"\n", 1), 1);
    CHECK_EQ_I(D.state, DIALOUT_DIALTONE);
    for (k = 0; k < MS(130); k++) dialout_tick(&D, DIALOUT_LINE_PRESENT | DIALOUT_LINE_OFFHOOK, 0);
    say("x");
    CHECK_EQ_I(D.state, DIALOUT_IDLE);
}

/* the line interface's offset out (dialout_dcblock): the HT813's Si3050
 * gives -20 on a quiet line, -190 with its 5 Hz high-pass */
static void test_dcblock(void)
{
    int64_t dc = 0;
    long n;
    double m = 0, p_in = 0, p_out = 0;
    int16_t v = 0;
    printf("  the line's DC out:\n");
    /* a quiet line at -20: nothing left within a second */
    for (n = 0; n < FS; n++) v = dialout_dcblock(&dc, -20);
    printf("    -20 for 1 s: %d\n", v);
    CHECK_EQ_I(v, 0);
    /* -190 under a 300 Hz tone: the mean goes, the tone stays */
    dc = 0;
    for (n = 0; n < 3 * FS; n++) {
        double x = 2000 * sin(2 * M_PI * 300 * n / FS);
        v = dialout_dcblock(&dc, (int16_t)lrint(x - 190));
        if (n >= 2 * FS) { m += v; p_in += x * x; p_out += (double)v * v; }
    }
    m /= FS;
    printf("    -190 under a 300 Hz tone, the third second: mean %.2f, the tone %.3f dB\n", m, 10 * log10(p_out / p_in));
    CHECK(fabs(m) < 1);
    CHECK(fabs(10 * log10(p_out / p_in)) < 0.01);
    /* full scale either way stays in range */
    dc = (int64_t)200 * 65536;
    CHECK_EQ_I(dialout_dcblock(&dc, -32768), -32768);
    dc = (int64_t)-200 * 65536;
    CHECK_EQ_I(dialout_dcblock(&dc, 32767), 32767);
}

int main(void)
{
    test_dcblock();
    test_commands();
    test_extended();
    test_failures();
    test_connect_and_data();
    test_far_hangs_up_and_dtr();
    test_v32_answerer();
    T_REPORT("dialout");
}
