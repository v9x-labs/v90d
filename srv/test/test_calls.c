/* Calls the box places (srv/callsvc.c): the page's ring with a modem that
 * answers, no answer, a port in use, giving up; and a caller on one port who
 * dials the other. The modems on the ports are libv90modem's, joined to the
 * box's codewords without a line between. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "waketest.h"
#include <errno.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include "callsvc.h"
#include "line.h"
#include "v90modem.h"

#define FS 8000
#define MS(ms) ((long)(ms) * 8)
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static srv_t S[2];
static cfg_t C;
static uint32_t now_ms;
static long clk;
static void lan_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }

/* what stands on a port */
typedef struct {
    int off;                    /* the loop is closed */
    int16_t say, hear;
    v90m_t *m; v90m_async_t *a;
    long rang;                  /* samples of ringing seen */
    int bursts, ring_now;
} phone_t;
static phone_t P[2];

static int  get_(void *u) { return v90m_async_getbit(u); }
static void put_(void *u, int b) { v90m_async_putbit(u, b); }

static void modem(phone_t *p, int role, unsigned mods)
{
    v90m_cfg c; int err;
    p->a = v90m_async_create(&err);
    v90m_cfg_default(&c);
    c.role = role; c.modulations = mods; c.getbit = get_; c.putbit = put_; c.user = p->a;
    p->m = v90m_create(&c, &err);
    CHECK(p->m && p->a);
}

static struct { uint32_t id; int ev[8], n; uint32_t number; } E;
static void seen(void *ctx, uint32_t id, int ev, uint32_t number)
{
    CHECK(ctx == &E);
    E.id = id; E.number = number;
    if (E.n < 8) E.ev[E.n++] = ev;
}

static wake_t w_call;
static void calls(void) { if (wake_step(&w_call, callsvc_wait, now_ms)) callsvc_poll(now_ms); }

/* the two ports' blocks, then what the daemon does once a block */
static void block(void)
{
    int p, i;
    for (p = 0; p < 2; p++)
        for (i = 0; i < 80; i++) {
            phone_t *h = &P[p];
            int ring;
            if (h->m && h->off) v90m_process_linear(h->m, &h->hear, &h->say, 1);
            h->hear = v90m_g711_decode(0, srv_tick_lin(&S[p], h->off, h->off ? h->say : 0));
            ring = !!(srv_line(&S[p]) & RINGOUT_RING);
            h->rang += ring; h->bursts += ring && !h->ring_now; h->ring_now = ring;
        }
    clk += 80; now_ms += 10;
    calls();
}
static void run(int ms) { for (; ms > 0; ms -= 10) block(); }

static void key(phone_t *h, char k)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double row[4] = { 697, 770, 852, 941 }, col[4] = { 1209, 1336, 1477, 1633 };
    int at = (int)(strchr(keys, k) - keys), n, i, b;
    long t = 0;
    for (b = 0; b < 16; b++) {
        for (i = 0; i < 80; i++, t++) {
            int p = (int)(h - P);
            int16_t v = b < 8 ? (int16_t)(2500 * sin(2 * M_PI * row[at / 4] * (double)t / FS) + 2500 * sin(2 * M_PI * col[at % 4] * (double)t / FS)) : 0;
            srv_tick_lin(&S[p], 1, v);
            n = !p;
            srv_tick_lin(&S[n], P[n].off, 0);
        }
        clk += 80; now_ms += 10;
        calls();
    }
}

static void start(int cid)
{
    static srv_t *both[2] = { &S[0], &S[1] };
    int i;
    for (i = 0; i < 2; i++) {
        if (P[i].m) v90m_destroy(P[i].m);
        if (P[i].a) v90m_async_destroy(P[i].a);
    }
    memset(P, 0, sizeof P); memset(&E, 0, sizeof E);
    cfg_default(&C);
    C.call_on = 1; C.call_rings = 3; C.cid_format = C.port2.cid_format = cid;
    strcpy(C.call_number[0], "5550101"); strcpy(C.call_number[1], "5550102");
    strcpy(C.call_from, "5550199"); strcpy(C.call_name, "FRONT DESK");
    for (i = 0; i < 2; i++) {
        cfg_t v;
        cfg_for_port(&C, i, &v);
        srv_init(&S[i], &v, 7u + (uint32_t)i, lan_rx, NULL);
        srv_set_clock(&S[i], 1798448700u);      /* 28 December 2026, 09:05 UTC */
        srv_set_rx_linear(&S[i], 1);
    }
    callsvc_init(both, 2);
    callsvc_apply(&C);
    callsvc_line(0, 1, 0); callsvc_line(1, 1, 0);
    run(100);
}

static char logged[2000];
static void log_line(int port, const char *text)
{
    size_t n = strlen(logged);
    snprintf(logged + n, sizeof logged - n, "%d %s\n", port + 1, text);
}

static uint32_t ring_port(int port)
{
    call_req_t q; memset(&q, 0, sizeof q); q.port = port; q.source = ST_SRC_SERVER;
    return callsvc_place(&q, seen, &E);
}

static void test_ring_modem(void)
{
    const st_call_t *h; int i; long t0;
    start(CID_MDMF);
    CHECK(ring_port(1) != 0);
    CHECK_EQ_I(ring_port(1), 0); CHECK(strstr(callsvc_why(), "already") != NULL);
    run(5000);
    CHECK_EQ_I(S[0].status.line, ST_LINE_RUNG); CHECK_EQ_I(S[0].status.can_hang_up, 1);
    CHECK_EQ_I(E.n, 1); CHECK_EQ_I(E.ev[0], CALL_RINGING); CHECK_EQ_I(E.number, 1);
    CHECK_EQ_I(P[0].bursts, 1); CHECK_EQ_I(P[0].rang, MS(2000));
    CHECK_EQ_I(callsvc_caller(0)->month, 12); CHECK_EQ_I(callsvc_caller(0)->day, 28);
    CHECK_EQ_I(callsvc_caller(0)->hour, 9); CHECK_EQ_I(callsvc_caller(0)->minute, 5);
    run(1500);                                  /* into the second ring */
    CHECK_EQ_I(P[0].bursts, 2);
    modem(&P[0], V90M_ROLE_ANSWER, V90M_MOD_V34 | V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21);
    P[0].off = 1; t0 = clk;
    for (i = 0; i < 3000 && S[0].status.line != ST_LINE_CONNECTED; i++) block();
    printf("  the port rung, a V.34 modem answers: connected %.1f s after it went off hook, %s, %u / %u bit/s\n",
           (double)(clk - t0) / FS, v90m_conn_name((v90m_conn)S[0].ds.conn), S[0].status.down_bps, S[0].status.up_bps);
    CHECK_EQ_I(S[0].status.line, ST_LINE_CONNECTED); CHECK_EQ_I(S[0].status.modulation, ST_MOD_V34);
    CHECK_EQ_I(E.n, 2); CHECK_EQ_I(E.ev[1], CALL_ANSWERED);
    CHECK_EQ_I(S[0].dce.cfg.originate, 1);
    P[0].off = 0; run(400);
    CHECK_EQ_I(E.n, 3); CHECK_EQ_I(E.ev[2], CALL_ENDED); CHECK_EQ_I(E.number, 1);
    h = status_call(&S[0].status, 0);
    CHECK(h && h->outgoing && h->number == 1 && h->tel_result == ST_TEL_ANSWERED && h->end == ST_END_CALLER_HANGUP);
    CHECK(h && !strcmp(h->dialed, "5550101") && !strcmp(h->from, "5550199"));
    /* the next call on the port is a caller's again */
    P[0].off = 1; run(500);
    CHECK_EQ_I(S[0].tel.state, TEL_DIALTONE); CHECK_EQ_I(S[0].originate, 0);
}

static void test_no_modem(void)
{
    const st_call_t *h; uint32_t id; call_req_t q;
    start(CID_ETSI_REVERSAL);
    ring_port(2);
    run(20000);
    CHECK_EQ_I(P[1].bursts, 3); CHECK_EQ_I(E.n, 2); CHECK_EQ_I(E.ev[1], CALL_NO_ANSWER);
    h = status_call(&S[1].status, 0);
    CHECK(h && h->tel_result == ST_TEL_NO_ANSWER && h->outgoing && !h->duration_s);
    CHECK_EQ_I(S[1].status.line, ST_LINE_IDLE);
    /* one at a time: port 2 waits until port 1 is no longer rung */
    memset(&E, 0, sizeof E); P[0].bursts = P[1].bursts = 0;
    id = ring_port(1); CHECK(ring_port(2) != 0);
    run(3000); CHECK_EQ_I(P[0].bursts, 1); CHECK_EQ_I(P[1].bursts, 0);
    CHECK_EQ_I(callsvc_cancel(id), 1); CHECK_EQ_I(callsvc_cancel(id + 100), 0);
    run(2000); CHECK_EQ_I(S[0].tel.state, TEL_ONHOOK); CHECK_EQ_I(P[1].bursts, 1);
    CHECK_EQ_I(status_call(&S[0].status, 0)->tel_result, ST_TEL_OPERATOR);
    CHECK_EQ_I(srv_operator_hangup(&S[1]), 1); run(50);
    CHECK_EQ_I(srv_line(&S[1]), 0); CHECK_EQ_I(E.ev[E.n - 1], CALL_FAILED);
    /* in use: refused, but with a delay it waits for the port */
    memset(&E, 0, sizeof E); P[0].off = 1; run(500);
    CHECK_EQ_I(ring_port(1), 0); CHECK(strstr(callsvc_why(), "in use") != NULL);
    memset(&q, 0, sizeof q); strcpy(q.number, "5550101"); q.delay_ms = 3000; P[0].bursts = 0;
    CHECK(callsvc_place(&q, seen, &E) != 0);
    run(4000); CHECK_EQ_I(E.n, 0);
    P[0].off = 0; run(3000); CHECK_EQ_I(P[0].bursts, 1); CHECK_EQ_I(E.ev[0], CALL_RINGING);
    /* a fault ends it; then, and with calling off or no driver for it, nothing rings */
    callsvc_line(0, 1, 1); run(20); CHECK_EQ_I(E.ev[E.n - 1], CALL_FAILED); CHECK_EQ_I(srv_line(&S[0]), 0);
    CHECK_EQ_I(ring_port(1), 0); callsvc_line(0, 1, 0);
    strcpy(q.number, "5550103"); CHECK_EQ_I(callsvc_place(&q, seen, &E), 0);
    C.call_on = 0; callsvc_apply(&C); CHECK_EQ_I(ring_port(1), 0); CHECK(S[0].far_number[0] == 0);
    C.call_on = 1; callsvc_apply(&C); CHECK(S[0].far_number[0] != 0);
    callsvc_line(1, 0, 0); CHECK(S[0].far_number[0] == 0); CHECK_EQ_I(ring_port(2), 0);
}

static void dial(const char *number) { P[0].off = 1; run(500); for (; *number; number++) key(&P[0], *number); }

/* a fault ends the call of its own line, answered or not, once */
static void test_fault(void)
{
    const st_call_t *h; int i;
    start(CID_MDMF);
    CHECK_EQ_I(srv_line_fault(&S[0]), 0);
    P[1].off = 1; run(500); CHECK_EQ_I(S[1].tel.state, TEL_DIALTONE);
    CHECK(ring_port(1) != 0); run(500);
    modem(&P[0], V90M_ROLE_ANSWER, V90M_MOD_V34 | V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21);
    P[0].off = 1; run(3000);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED);
    callsvc_line(0, 1, 1);
    for (i = 0; i < 1000 && S[0].tel.state == TEL_ANSWERED; i++) block();
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED); CHECK_EQ_I(S[1].tel.state, TEL_DIALTONE);
    P[0].off = 0; run(400);
    h = status_call(&S[0].status, 0);
    CHECK(h && h->tel_result == ST_TEL_ANSWERED && h->end == ST_END_LINE_FAULT && h->outgoing);
    CHECK_EQ_I(E.ev[E.n - 1], CALL_ENDED); CHECK_EQ_I(ring_port(1), 0);
    /* the fault stays: the next call is not ended by it, and has its own end */
    P[0].off = 1; for (i = 0; i < 50; i++) { callsvc_line(0, 1, 1); block(); }
    CHECK_EQ_I(S[0].tel.state, TEL_DIALTONE); P[0].off = 0; run(400);
    CHECK_EQ_I(status_call(&S[0].status, 0)->end, ST_END_NONE);
    /* not answered yet */
    P[1].off = 1; callsvc_line(1, 1, 1); run(20); CHECK_EQ_I(S[1].tel.state, TEL_ENDED);
    P[1].off = 0; run(400); h = status_call(&S[1].status, 0);
    CHECK(h && h->tel_result == ST_TEL_ABANDONED && h->end == ST_END_LINE_FAULT);
}

static void test_port_to_port(void)
{
    v90m_state a, b; const st_call_t *h; int i;
    start(CID_MDMF);
    dial("5550102");
    CHECK_EQ_I(S[0].tel.state, TEL_CONNECTING); run(100);
    CHECK_EQ_I(S[1].tel.state, TEL_RINGOUT);
    CHECK(strcmp(callsvc_caller(1)->number, "5550101") == 0);       /* the caller's port */
    run(1000); CHECK_EQ_I(S[0].tel.state, TEL_CONNECTING);
    modem(&P[1], V90M_ROLE_ANSWER, V90M_MOD_V34); P[1].off = 1;
    run(250);
    CHECK_EQ_I(S[0].status.line, ST_LINE_JOINED); CHECK_EQ_I(S[1].status.line, ST_LINE_JOINED);
    modem(&P[0], V90M_ROLE_ORIGINATE, V90M_MOD_V34);
    memset(&a, 0, sizeof a); memset(&b, 0, sizeof b);
    for (i = 0; i < 3000 && !(a.connected && b.connected); i++) { block(); v90m_get_state(P[0].m, &a); v90m_get_state(P[1].m, &b); }
    printf("  port 1 dials port 2, two V.34 modems: connected after %.1f s, %d / %d bit/s\n", i / 100.0, a.tx_bps, a.rx_bps);
    CHECK(a.connected && b.connected); CHECK_EQ_I(a.modulation, V90M_CONN_V34);
    CHECK_EQ_I(S[0].in_call | S[1].in_call, 0);
    run(3000);
    P[1].off = 0; run(400);                     /* the called end hangs up: the caller hears busy tone */
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    P[0].off = 0; run(400);
    h = status_call(&S[0].status, 0);
    CHECK(h && h->tel_result == ST_TEL_JOINED && !h->outgoing && !strcmp(h->dialed, "5550102") && h->duration_s >= 3);
    h = status_call(&S[1].status, 0);
    CHECK(h && h->tel_result == ST_TEL_JOINED && h->outgoing && !strcmp(h->from, "5550101") && !strcmp(h->dialed, "5550102"));
    CHECK_EQ_I(h->end, ST_END_CALLER_HANGUP);
}

static void test_port_tones(void)
{
    /* nobody answers, the other port is in use, the caller gives up */
    start(CID_OFF);
    dial("5550102"); run(20000);
    CHECK_EQ_I(S[0].tel.state, TEL_TIMEOUT); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    start(CID_OFF);
    P[1].off = 1; dial("5550102"); run(50);
    CHECK_EQ_I(S[0].tel.state, TEL_BUSY);
    P[0].off = 0; run(400); CHECK_EQ_I(status_call(&S[0].status, 0)->tel_result, ST_TEL_BUSY);
    start(CID_OFF);
    dial("5550102"); run(1000); CHECK_EQ_I(S[1].tel.state, TEL_RINGOUT);
    P[0].off = 0; run(400); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    CHECK_EQ_I(status_call(&S[0].status, 0)->tel_result, ST_TEL_ABANDONED);
    /* the page hangs a joined call up: both ends */
    start(CID_OFF);
    dial("5550102"); run(500); P[1].off = 1; run(500);
    CHECK_EQ_I(S[1].status.line, ST_LINE_JOINED);
    CHECK_EQ_I(srv_operator_hangup(&S[1]), 1); run(20);
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED); CHECK_EQ_I(S[1].tel.state, TEL_ENDED);
    /* another number is still the port's own service */
    start(CID_OFF);
    dial("5550123"); run(3500); CHECK(S[0].tel.far == TEL_FAR_NONE && !S[0].joined && S[1].tel.state == TEL_ONHOOK);
}

/* the commands a line's driver gets, one packet each */
static char *told(int fd)
{
    static char t[32]; int n = 0;
    while (n < 31 && recv(fd, t + n, 1, MSG_DONTWAIT) == 1) n++;
    t[n] = 0;
    return t;
}
static void test_line(void)
{
    int fd[2], linear, hook, i; line_t l; uint8_t in[1 + LINE_BLOCK], rx[LINE_BLOCK]; int16_t lin[LINE_BLOCK];
    CHECK(LINE_RING == RINGOUT_RING && LINE_REVERSED == RINGOUT_REVERSED && LINE_ONHOOK == RINGOUT_ONHOOK);
    CHECK_EQ_I(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fd), 0);
    memset(&l, 0, sizeof l); l.fd = fd[0]; l.dev = 1;
    memset(in, 0, sizeof in);
    CHECK(write(fd[1], in, sizeof in) == sizeof in); CHECK_EQ_I(line_read2(&l, rx, lin, &linear, &hook), 1);
    CHECK_EQ_I(line_ring(&l, LINE_RING, hook), 0); CHECK(!strcmp(told(fd[1]), ""));     /* a driver without ringing */
    in[0] = LINE_CAN_RING;
    CHECK(write(fd[1], in, sizeof in) == sizeof in); CHECK_EQ_I(line_read2(&l, rx, lin, &linear, &hook), 1);
    CHECK_EQ_I(hook, 0);
    line_ring(&l, LINE_REVERSED | LINE_ONHOOK, 0); CHECK(!strcmp(told(fd[1]), "VT"));
    line_ring(&l, LINE_REVERSED | LINE_ONHOOK, 0); CHECK(!strcmp(told(fd[1]), ""));
    for (i = 0; i < LINE_TAIL; i++) { line_ring(&l, 0, 0); CHECK(!strcmp(told(fd[1]), "")); }
    line_ring(&l, LINE_RING, 0); CHECK(!strcmp(told(fd[1]), "Rvt"));
    line_ring(&l, LINE_ONHOOK, 0); CHECK(!strcmp(told(fd[1]), "rT"));
    in[0] = LINE_CAN_RING | LINE_ANSWERED;
    CHECK(write(fd[1], in, sizeof in) == sizeof in); CHECK_EQ_I(line_read2(&l, rx, lin, &linear, &hook), 1);
    CHECK_EQ_I(hook, 1);
    line_ring(&l, LINE_ONHOOK | LINE_RING, hook); CHECK(!strcmp(told(fd[1]), "t"));
    /* off hook a reversal stays as long as it is wanted */
    line_ring(&l, LINE_REVERSED | LINE_RING, hook); CHECK(!strcmp(told(fd[1]), "V"));
    line_ring(&l, LINE_REVERSED, hook); CHECK(!strcmp(told(fd[1]), ""));
    line_ring(&l, 0, hook); CHECK(!strcmp(told(fd[1]), "v"));
    close(fd[0]); close(fd[1]);
}

/* the voltages, written to the attributes of the port */
static void attr_is(const char *dir, const char *name, const char *want)
{
    char path[200], t[20] = ""; FILE *f;
    snprintf(path, sizeof path, "%s/5f00000.line/%s", dir, name);
    f = fopen(path, "r"); CHECK(f != NULL);
    if (f) { if (!fgets(t, sizeof t, f)) t[0] = 0; fclose(f); }
    CHECK(!strcmp(t, want));
}
static void test_volts(void)
{
    static const char *const name[] = { "ring", "ring2", "standby", "standby2" };
    char dir[] = "/tmp/v90volts.XXXXXX", path[200]; const char *was = line_driver_dir; int i;
    CHECK(mkdtemp(dir) != NULL); line_driver_dir = dir;
    CHECK_EQ_I(line_set_ring(0, 20), ENOENT); /* no device */
    snprintf(path, sizeof path, "%s/5f00000.line", dir); CHECK_EQ_I(mkdir(path, 0700), 0);
    CHECK_EQ_I(line_set_ring(0, 25), ENOENT); /* a driver without the attribute */
    for (i = 0; i < 4; i++) { FILE *f; snprintf(path, sizeof path, "%s/5f00000.line/%s", dir, name[i]); f = fopen(path, "w"); CHECK(f != NULL); if (f) fclose(f); }
    CHECK_EQ_I(line_set_ring(0, 20), 0); CHECK_EQ_I(line_set_ring(1, 25), 0);
    CHECK_EQ_I(line_set_standby_v(0, 48), 0); CHECK_EQ_I(line_set_standby_v(1, 30), 0);
    attr_is(dir, "ring", "20\n"); attr_is(dir, "ring2", "25\n"); attr_is(dir, "standby", "48\n"); attr_is(dir, "standby2", "30\n");
    for (i = 0; i < 4; i++) { snprintf(path, sizeof path, "%s/5f00000.line/%s", dir, name[i]); CHECK_EQ_I(unlink(path), 0); }
    snprintf(path, sizeof path, "%s/5f00000.line", dir); CHECK_EQ_I(rmdir(path), 0); CHECK_EQ_I(rmdir(dir), 0);
    line_driver_dir = "/nonexistent"; CHECK_EQ_I(line_set_standby_v(0, 48), ENOENT);
    line_driver_dir = was;
}

/* what the settings put into the caller ID */
static void test_fields(void)
{
    const cid_info *w = callsvc_caller(0); cid_info own;
    CHECK(CFG_CID_FORMATS == CID_FORMATS);
    start(CID_ETSI); ring_port(1); run(20);
    CHECK(w->month == 12 && !w->called[0] && !w->from && !w->start && !w->stop);
    start(CID_ETSI);
    C.cid_date = 0; C.cid_called = C.cid_type = 1; C.cid_start = 1; C.cid_stop = 5; callsvc_apply(&C);
    ring_port(1); run(20);
    CHECK(!w->month && !strcmp(w->called, "5550101") && w->from == CID_FROM_DATA && w->start == 'A' && w->stop == '#');
    /* the other line's call: nothing is known of what calls */
    start(CID_ETSI);
    C.cid_called = C.port2.cid_called = C.port2.cid_type = 1; callsvc_apply(&C);
    dial("5550102"); run(100);
    w = callsvc_caller(1);
    CHECK(w->month == 12 && !strcmp(w->called, "5550102") && !w->from && !strcmp(w->number, "5550101"));
    callsvc_own(0, &own);
    CHECK(own.month == 12 && !strcmp(own.called, "5550102") && !strcmp(own.number, "5550101"));
    C.cid_called = 0; C.cid_date = 0; callsvc_apply(&C); callsvc_own(0, &own);
    CHECK(own.month == 12 && !own.called[0]);
}

/* a number and a source: the caller ID, the state of both lines, the history and the log */
static void test_source(void)
{
    call_req_t q; const st_call_t *h;
    memset(&q, 0, sizeof q); strcpy(q.number, "5550102"); q.source = ST_SRC_SERIAL; q.source_line = 1;
    start(CID_MDMF); callsvc_on_log(log_line); logged[0] = 0;
    CHECK(callsvc_place(&q, seen, &E) != 0); run(100);
    CHECK(!strcmp(callsvc_caller(1)->number, "5550101") && !callsvc_caller(1)->name[0]);
    CHECK_EQ_I(S[0].status.dial.role, ST_DIAL_CALLS); CHECK(S[0].status.dial.called == &S[1].status);
    CHECK_EQ_I(S[1].status.dial.role, ST_DIAL_CALLED); CHECK(!strcmp(S[1].status.dial.from, "5550101") && !strcmp(S[1].status.dial.number, "5550102"));
    run(20000);
    CHECK_EQ_I(S[0].status.dial.role, ST_DIAL_NONE); CHECK_EQ_I(S[1].status.dial.role, ST_DIAL_NONE);
    h = status_call(&S[1].status, 0);
    CHECK(h && h->source == ST_SRC_SERIAL && h->source_line == 1 && !strcmp(h->from, "5550101"));
    CHECK(!strcmp(logged, "2 5550102 from serial port, line 1: ringing\n2 5550102 from serial port, line 1: no answer\n"));
    /* why a call is not made */
    logged[0] = 0; strcpy(q.number, "555"); CHECK_EQ_I(callsvc_place(&q, seen, &E), 0);
    C.call_on = 0; callsvc_apply(&C); CHECK_EQ_I(callsvc_place(&q, seen, &E), 0);
    CHECK(!strcmp(logged, "1 555 from serial port, line 1: No line has this number.\n1 555 from serial port, line 1: Calling is off.\n"));
    /* the server shows its own number and name, or a line's number */
    start(CID_MDMF); callsvc_on_log(log_line); logged[0] = 0;
    strcpy(q.number, "5550102"); q.source = ST_SRC_SERVER; q.source_line = 0; CHECK(callsvc_place(&q, seen, &E) != 0); run(100);
    CHECK(!strcmp(callsvc_caller(1)->number, "5550199") && !strcmp(callsvc_caller(1)->name, "FRONT DESK"));
    CHECK_EQ_I(S[0].status.dial.role, ST_DIAL_NONE); CHECK_EQ_I(S[1].status.dial.role, ST_DIAL_CALLED);
    start(CID_MDMF);
    q.source_line = 1; CHECK(callsvc_place(&q, seen, &E) != 0); run(100);
    CHECK(!strcmp(callsvc_caller(1)->number, "5550101") && !callsvc_caller(1)->name[0]); CHECK_EQ_I(S[1].joined, 0);
    CHECK(strstr(logged, "5550102 from server, as line 1: ringing") != NULL);
    /* a caller on line 1 */
    start(CID_MDMF); logged[0] = 0;
    dial("5550102"); run(100);
    CHECK_EQ_I(S[0].status.dial.role, ST_DIAL_CALLS); CHECK_EQ_I(S[1].status.dial.source, ST_SRC_LINE); CHECK_EQ_I(S[1].status.dial.source_line, 1);
    P[0].off = 0; run(400); CHECK_EQ_I(S[0].status.dial.role, ST_DIAL_NONE);
    h = status_call(&S[1].status, 0); CHECK(h && h->source == ST_SRC_LINE && h->source_line == 1);
    CHECK(strstr(logged, "2 5550102 from line 1: ringing\n") != NULL);
    callsvc_on_log(NULL);
}

/* NTT: the telephone closes the loop in a short ring, hears the data, opens
 * the loop, is rung, and answers */
static void test_ntt(void)
{
    int i, loud = 0;
    start(CID_NTT); ring_port(1);
    run(700); CHECK_EQ_I(P[0].bursts, 1); CHECK_EQ_I(srv_line(&S[0]), RINGOUT_RING | RINGOUT_REVERSED);
    P[0].off = 1;
    for (i = 0; i < 100; i++) { block(); loud += P[0].hear > 500 || P[0].hear < -500; CHECK_EQ_I(srv_line(&S[0]), RINGOUT_REVERSED); }
    CHECK(loud > 10); CHECK_EQ_I(S[0].tel.state, TEL_RINGOUT); CHECK_EQ_I(E.n, 1);
    P[0].off = 0; run(1500);
    CHECK_EQ_I(P[0].bursts, 2); CHECK_EQ_I(srv_line(&S[0]), RINGOUT_RING | RINGOUT_REVERSED); CHECK_EQ_I(E.n, 1);
    P[0].off = 1; run(400);
    CHECK_EQ_I(E.n, 2); CHECK_EQ_I(E.ev[1], CALL_ANSWERED); CHECK_EQ_I(srv_line(&S[0]), 0);
}

static void test_page(void)
{
    static char h[4000]; size_t n;
    start(CID_MDMF);
    n = callsvc_html(h, sizeof h);
    CHECK(n && strstr(h, "<option value=0>Server: 5550199 FRONT DESK</option><option value=1>Line 1: 5550101</option><option value=2>Line 2: 5550102</option>"));
    CHECK(strstr(h, "action=/calling/dial") && strstr(h, "<small>line 1: 5550101, line 2: 5550102</small>") && strstr(h, "<td><i class=led></i>On hook</td><td class=muted></td>"));
    ring_port(1); run(300); h[callsvc_html(h, sizeof h)] = 0;
    CHECK(strstr(h, "Ringing") && !strstr(h, "called already"));
    P[0].off = 1; run(600); P[0].off = 0; run(400); h[callsvc_html(h, sizeof h)] = 0;
    CHECK(strstr(h, "Last call: Answered") != NULL);
    /* a line that cannot ring is not called, and says why */
    callsvc_line(1, 0, 0); h[callsvc_html(h, sizeof h)] = 0;
    CHECK(strstr(h, "<td>Line 2</td><td><i class=led></i>On hook</td><td class=muted>This server does not ring its phone lines.") != NULL);
    CHECK_EQ_I(callsvc_port_of("5550102"), -1); CHECK_EQ_I(callsvc_port_of("5550101"), 0);
    { call_req_t q; memset(&q, 0, sizeof q); strcpy(q.number, "5550102"); q.source = ST_SRC_SERVER;
      callsvc_on_log(log_line); logged[0] = 0; CHECK_EQ_I(callsvc_place(&q, NULL, NULL), 0); callsvc_on_log(NULL);
      CHECK(!strcmp(logged, "2 5550102 from server: This server does not ring its phone lines.\n")); }
    /* a line without a number is no source */
    C.call_number[1][0] = 0; callsvc_apply(&C); h[callsvc_html(h, sizeof h)] = 0;
    CHECK(strstr(h, "line 2: no number") && !strstr(h, "option value=2"));
    C.call_on = 0; callsvc_apply(&C); h[callsvc_html(h, sizeof h)] = 0;
    CHECK(strstr(h, "Set Calling to On") && !strstr(h, "/calling/dial"));
    callsvc_apply(&C); callsvc_line(0, 0, 0); callsvc_line(1, 0, 0); h[callsvc_html(h, sizeof h)] = 0;
    CHECK(strstr(h, "does not ring its phone lines") != NULL);
    CHECK_EQ_I(callsvc_html(h, 100), 0);
}

int main(void)
{
    test_line(); test_volts(); test_page(); test_fields(); test_source(); test_ntt();
    test_no_modem(); test_fault(); test_port_tones(); test_ring_modem(); test_port_to_port();
    T_REPORT("test_calls");
}
