/* Callback of PPP users (srv/callback.c): a modem calls port 1, its PPP logs
 * in and asks for callback, the call ends, the box rings the port, the modem
 * answers and logs in again. The ports and modems are test_calls.c's.
 *
 *   test_callback                 with a PPP client of its own, and a RADIUS
 *                                 server in this process (radsrv.h)
 *   test_callback pppd [SECRET]   with the system's pppd on a pseudo terminal,
 *                                 and with SECRET the RADIUS server on
 *                                 127.0.0.1:1812. For a container with a
 *                                 network of its own only. */
#define _GNU_SOURCE
#define main test_calls_main
#include "test_calls.c"
#undef main
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <termios.h>
#include <time.h>
#include <sys/wait.h>
#include "callback.h"
#include "ppp_md5.h"
#include "radsvc.h"
#include "radsrv.h"

int n_ports = 1;
uint32_t loop_ms;
int loop_changed;
static wake_t w_rad, w_back;
static int loud;
void logf_(int level, const char *fmt, ...)
{
    va_list ap;
    (void)level;
    if (!loud) return;
    va_start(ap, fmt); printf("  log: "); vprintf(fmt, ap); printf("\n"); va_end(ap);
}
static char lastlog[700], alllog[8000];
static void on_log(int port, const char *t) { size_t n = strlen(alllog); snprintf(lastlog, sizeof lastlog, "%s", t); snprintf(alllog + n, sizeof alllog - n, "%d:%s\n", port + 1, t); logf_(0, "port %d: %s", port + 1, t); }

/* ---- a PPP client ---- */
static int at;      /* the port with its modem: 0, or 1 for a callback on line 2 */
static struct {
    int on, op, answer;         /* op: the callback operation asked for, -1 none; answer: CBCP type */
    int delay;                  /* the seconds asked for in CBCP */
    const char *user, *pass, *number;
    ppp_hdlc_rx_t rx;
    int network, terminated, success, failure, cbcp, sent, up;
} K;

static void put_cp(uint16_t proto, uint8_t code, uint8_t id, const uint8_t *d, size_t n)
{
    uint8_t h[4] = { 0xff, 3, (uint8_t)(proto >> 8), (uint8_t)proto }, p[300], w[800];
    p[0] = code; p[1] = id; p[2] = 0; p[3] = (uint8_t)(n + 4);
    if (n) memcpy(p + 4, d, n);
    n = ppp_hdlc_encode(w, sizeof w, h, 4, p, n + 4, 0xffffffffu, 1);
    CHECK(v90m_async_write(P[at].a, w, n) == n);
}

static void client_frame(void)
{
    uint16_t proto; size_t off, n; const uint8_t *d; uint8_t o[120];
    if (ppp_hdlc_parse(K.rx.buf, K.rx.len, 1, 1, &proto, &off) != 0) return;
    d = K.rx.buf + off; n = K.rx.len - off;
    if (n < 4) return;
    n = (size_t)(d[2] << 8 | d[3]);
    if (proto == PPP_PROTO_LCP && d[0] == PPP_CONF_REQ) {
        static const uint8_t md5[] = { 3, 5, 0xc2, 0x23, 5 };
        size_t at = 4;
        while (at + 2 <= n && d[at] != 3 && d[at + 1] >= 2) at += d[at + 1];
        /* CHAP with MD5 is all this client knows */
        if (at + 5 <= n && memcmp(d + at, md5, 5) != 0) put_cp(proto, PPP_CONF_NAK, d[1], md5, 5);
        else put_cp(proto, PPP_CONF_ACK, d[1], d + 4, n - 4);
        if (!K.sent) {
            size_t k = 0;
            o[k++] = 5; o[k++] = 6; o[k++] = 1; o[k++] = 2; o[k++] = 3; o[k++] = 4;
            if (K.op >= 0) { size_t m = K.op == 3 ? strlen(K.number) : 0; o[k++] = 13; o[k++] = (uint8_t)(3 + m); o[k++] = (uint8_t)K.op; memcpy(o + k, K.number, m); k += m; }
            K.sent = 1; put_cp(proto, PPP_CONF_REQ, 1, o, k);
        }
    } else if (proto == PPP_PROTO_LCP && d[0] == PPP_CONF_REJ) {
        o[0] = 5; o[1] = 6; o[2] = 1; o[3] = 2; o[4] = 3; o[5] = 4; put_cp(proto, PPP_CONF_REQ, 2, o, 6);
    } else if (proto == PPP_PROTO_LCP && d[0] == PPP_TERM_REQ) {
        put_cp(proto, PPP_TERM_ACK, d[1], NULL, 0); K.terminated = 1;
    } else if (proto == PPP_PROTO_CHAP && d[0] == 1) {
        ppp_md5_t m;
        o[0] = 16;
        ppp_md5_init(&m); ppp_md5_update(&m, d + 1, 1); ppp_md5_update(&m, (const uint8_t *)K.pass, strlen(K.pass));
        ppp_md5_update(&m, d + 5, d[4]); ppp_md5_final(&m, o + 1);
        memcpy(o + 17, K.user, strlen(K.user));
        put_cp(proto, 2, d[1], o, 17 + strlen(K.user));
    } else if (proto == PPP_PROTO_CHAP) {
        if (d[0] == 3) K.success = 1; else K.failure = 1;
    } else if (proto == PPP_PROTO_CBCP && d[0] == 1) {
        size_t k = 2;
        o[0] = (uint8_t)K.answer;
        if (K.answer > 1) o[k++] = (uint8_t)K.delay;
        if (K.answer == 2) { o[k++] = 1; memcpy(o + k, K.number, strlen(K.number) + 1); k += strlen(K.number) + 1; }
        o[1] = (uint8_t)k;
        put_cp(proto, 2, d[1], o, k);
    } else if (proto == PPP_PROTO_CBCP && d[0] == 3) {
        K.cbcp = 1;
        if (K.answer > 1) put_cp(PPP_PROTO_LCP, PPP_TERM_REQ, 9, NULL, 0);
    } else if (proto == PPP_PROTO_IPCP) K.network = 1;
}

/* ---- pppd ---- */
static struct { int fd; pid_t pid; int status; } D = { -1, 0, 0 };
static void pppd(const char *user, const char *pass, const char *number)
{
    const char *a[24]; int n = 0, slave; struct termios t;
    D.fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    CHECK(D.fd >= 0 && grantpt(D.fd) == 0 && unlockpt(D.fd) == 0);
    slave = open(ptsname(D.fd), O_RDWR | O_NOCTTY); tcgetattr(slave, &t); cfmakeraw(&t); tcsetattr(slave, TCSANOW, &t);
    a[n++] = "pppd"; a[n++] = ptsname(D.fd); a[n++] = "local"; a[n++] = "nodetach"; a[n++] = "noauth"; a[n++] = "debug"; a[n++] = "nolock";
    a[n++] = "nodefaultroute"; a[n++] = "noipv6"; a[n++] = "user"; a[n++] = user; a[n++] = "password"; a[n++] = pass;
    if (number) { a[n++] = "callback"; a[n++] = number; }
    a[n] = NULL;
    fflush(stdout);
    if (!(D.pid = fork())) { close(slave); execv("/usr/sbin/pppd", (char *const *)a); _exit(99); }
    usleep(300000); close(slave);
}
static void pace(void)
{
    static struct timespec t; struct timespec n;
    if (!t.tv_sec) clock_gettime(CLOCK_MONOTONIC, &t);
    t.tv_nsec += 5000000; if (t.tv_nsec >= 1000000000) { t.tv_nsec -= 1000000000; t.tv_sec++; }
    clock_gettime(CLOCK_MONOTONIC, &n);
    if (n.tv_sec > t.tv_sec + 1) t = n;
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, NULL);
}

static radsrv_t F;
static radacct_t G;
static int fake;        /* the RADIUS server of this process */

/* one block of everything */
static void go(void)
{
    uint8_t b[256]; size_t n, i;
    block();
    if (P[at].m) {
        v90m_state st; v90m_get_state(P[at].m, &st); K.up = st.connected;
        if (st.connected) while ((n = v90m_async_read(P[at].a, b, sizeof b)) > 0) {
            if (K.on) for (i = 0; i < n; i++) if (ppp_hdlc_rx_byte(&K.rx, b[i])) client_frame();
            if (D.pid && write(D.fd, b, n) != (ssize_t)n) logf_(0, "pppd's terminal is full");
        }
        if (D.pid && st.connected) { ssize_t r = read(D.fd, b, 64); if (r > 0) v90m_async_write(P[at].a, b, (size_t)r); }
    }
    if (D.pid) {
        pace();
        if (waitpid(D.pid, &D.status, WNOHANG) == D.pid) { D.pid = 0; close(D.fd); D.fd = -1; }
    }
    if (fake) { radsrv_poll(&F); if (G.port) radacct_poll(&G); }
    loop_ms = now_ms;
    if (wake_step(&w_rad, radsvc_wait, now_ms)) radsvc_poll(now_ms);
    if (wake_step(&w_back, callback_wait, now_ms)) callback_poll(now_ms);
}
static void go_ms(int ms) { for (; ms > 0; ms -= 10) go(); }

static void setup(int back, int radius, const char *secret, int port)
{
    static srv_t *both[2] = { &S[0], &S[1] };
    int i;
    start(CID_OFF);
    C.callback = 1; C.auth = CFG_AUTH_LOGIN; C.v42 = 0; C.n_users = 2;
    strcpy(C.users[0].name, "alice"); strcpy(C.users[0].secret, "wonderland"); C.users[0].back = (uint8_t)back;
    strcpy(C.users[1].name, "bob"); strcpy(C.users[1].secret, "builder");
    if (radius && G.port) { C.radius_acct = 1; C.radius_acct_port = G.port; }
    if (radius) { C.radius_on = 1; C.radius_addr = 0x7f000001u; C.radius_port = port; strcpy(C.radius_secret, secret); }
    for (i = 0; i < 2; i++) { cfg_t v; cfg_for_port(&C, i, &v); srv_reconfigure(&S[i], &v); }
    callsvc_apply(&C);
    callback_init(both, 2); callback_on_log(on_log); callback_apply();
    radsvc_attach(&S[0], 0); radsvc_apply(&C);
    lastlog[0] = alllog[0] = 0;
}

static void client(const char *user, const char *pass, int op, int answer, const char *number)
{
    memset(&K, 0, sizeof K); K.on = 1; K.user = user; K.pass = pass; K.op = op; K.answer = answer; K.number = number; K.delay = 5;
    ppp_hdlc_rx_init(&K.rx, PPP_HDLC_BUF);
}

static void fresh_modem(int role)
{
    if (P[at].m) { v90m_destroy(P[at].m); v90m_async_destroy(P[at].a); P[at].m = NULL; P[at].a = NULL; }
    modem(&P[at], role, V90M_MOD_V34);
}
/* a caller of port 1's own service; 1 once the modems have connected */
static int call_in(void)
{
    int i;
    at = 0; P[0].m ? (v90m_destroy(P[0].m), v90m_async_destroy(P[0].a)) : (void)0; P[0].m = NULL; P[0].a = NULL;
    dial("5550123"); fresh_modem(V90M_ROLE_ORIGINATE);
    for (i = 0; i < 4000 && S[0].status.line != ST_LINE_CONNECTED; i++) go();
    CHECK_EQ_I(S[0].status.line, ST_LINE_CONNECTED);
    return S[0].status.line == ST_LINE_CONNECTED;
}
static void hang_up(void) { P[at].off = 0; P[at].bursts = 0; go_ms(500); }
/* the port rings within ms: the time it took, else -1 */
static int rings(int ms)
{
    int t;
    for (t = 0; t < ms; t += 10) { go(); if (P[at].bursts) return t; }
    return -1;
}
static void answer(void) { fresh_modem(V90M_ROLE_ANSWER); P[at].off = 1; }

static void linked(uint32_t first, uint32_t second)
{
    static char h[32768];
    const st_call_t *a = status_call(&S[0].status, S[0].status.calls_total - first);
    const st_call_t *b = status_call(&S[0].status, S[0].status.calls_total - second);
    CHECK(a && a->number == first && a->link_port == 1 && a->link_call == second && !a->outgoing);
    CHECK(b && b->number == second && b->link_port == 1 && b->link_call == first && b->outgoing);
    {
        const status_t *both[STATUS_PORTS] = { &S[0].status, &S[1].status };
        char w[60];
        CHECK(status_render_call_log(both, 1, first, 0, h, sizeof h) > 0);
        snprintf(w, sizeof w, "Called back: port 1, call %u", (unsigned)second); CHECK(strstr(h, w) != NULL);
        CHECK(status_render_call_log(both, 1, second, 0, h, sizeof h) > 0);
        snprintf(w, sizeof w, "Callback of: port 1, call %u", (unsigned)first); CHECK(strstr(h, w) != NULL);
    }
    CHECK(status_render_json(&S[0].status, h, sizeof h) > 0 && strstr(h, "\"callback\":{\"port\":1,\"call\":"));
}

/* the state of port 1's callback, and what the pages say of it */
static const st_back_t *view(int state)
{
    const st_back_t *v = callback_view(0);
    CHECK_EQ_I(v->state, state);
    return v;
}
static void said(int state, const char *words)
{
    char t[700]; sbuf_t b;
    sb_init(&b, t, sizeof t); status_back_words(&b, view(state), ST_WORDS_PAGE); sb_end(&b);
    CHECK(strcmp(t, words) == 0); if (strcmp(t, words)) printf("    \"%s\", want \"%s\"\n", t, words);
}
/* the call log's record of the last call but i */
static const st_call_t *past(unsigned i) { return status_call(&S[0].status, i); }

static void test_whole(void)
{
    int t;
    const st_back_t *v;
    /* CBCP, the client gives a number and asks for 5 s */
    setup(CFG_BACK_OPTIONAL, 0, "", 0); client("alice", "wonderland", 6, 2, "+1 (555) 0177");
    if (!call_in()) return;
    go_ms(6000);
    CHECK(K.success && K.cbcp && !K.network);
    said(ST_BACK_AGREED, "Callback agreed, alice at +1 (555) 0177 on line 1");
    CHECK(strstr(alllog, "1:callback agreed, \"alice\" at +1 (555) 0177 on line 1 (source: client)\n") != NULL);
    v = view(ST_BACK_AGREED);
    CHECK(!strcmp(v->user, "alice") && v->source == ST_BACKSRC_CLIENT && v->asked == 7 && v->first == 1 && v->tries == 0 && !v->required);
    hang_up(); v = view(ST_BACK_WAITING); CHECK(v->in_s > 3 && v->in_s <= 5); t = rings(20000); printf("  called back %.1f s after hanging up\n", (t + 500) / 1000.0);
    CHECK(t >= 4000 && t <= 6500); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    CHECK(past(0) && past(0)->back_state == ST_BACK_AGREED);
    said(ST_BACK_CALLING, "Calling back alice at +1 (555) 0177 on line 1");
    CHECK(strstr(alllog, "1:calling back \"alice\" at +1 (555) 0177 on line 1 (source: client)\n") != NULL);
    client("alice", "wonderland", -1, 0, ""); answer(); go_ms(600);
    said(ST_BACK_LOGIN, "Called back alice at +1 (555) 0177 on line 1, logging in");
    go_ms(16000);
    v = view(ST_BACK_LOGIN); CHECK(v->second == 2 && v->first == 1);     /* this client brings no IP up */
    CHECK(K.success && K.network && !K.cbcp); CHECK_EQ_I(S[0].status.line, ST_LINE_CONNECTED);
    CHECK(!strcmp(S[0].status.peer_name, "alice"));
    hang_up(); go_ms(500); linked(1, 2); said(ST_BACK_FAILED, "Callback failed: PPP did not come up");
    CHECK(past(0)->back_try == 1 && !strcmp(past(0)->back_user, "alice") && past(0)->back_state == ST_BACK_FAILED && past(0)->back_why == ST_WHY_NO_PPP && !past(1)->back_try);
    CHECK_EQ_I(rings(40000), -1);
    /* another user on the second call is turned away, and not called again */
    client("alice", "wonderland", 6, 2, "5550101"); if (!call_in()) return;
    go_ms(6000); hang_up(); CHECK(rings(20000) >= 0);
    client("bob", "builder", -1, 0, ""); answer(); go_ms(16000);
    CHECK(!K.network && K.terminated);
    said(ST_BACK_FAILED, "Callback failed: another user logged in"); CHECK(!strcmp(view(ST_BACK_FAILED)->user, "alice"));
    hang_up(); view(ST_BACK_FAILED); CHECK_EQ_I(rings(40000), -1); CHECK(past(0)->back_state == ST_BACK_FAILED && past(0)->back_why == ST_WHY_OTHER_USER && past(0)->back_line == 1);
    /* a user without callback goes on in the first call: nothing new to show */
    client("bob", "builder", 6, 1, ""); if (!call_in()) return;
    go_ms(6000); CHECK(K.cbcp && K.network); hang_up(); CHECK_EQ_I(rings(40000), -1);
    view(ST_BACK_FAILED);
    /* one that has it goes on without it */
    client("alice", "wonderland", 6, 1, ""); if (!call_in()) return;
    go_ms(6000); CHECK(K.cbcp && K.network);
    said(ST_BACK_UNUSED, "No callback: the client declined"); hang_up(); CHECK_EQ_I(rings(40000), -1);
    /* the client asks for 5 s and the settings for 12 */
    setup(CFG_BACK_OPTIONAL, 0, "", 0); C.callback_wait = 12; callsvc_apply(&C); callback_apply();
    view(ST_BACK_NONE); client("alice", "wonderland", 6, 2, "5550101"); if (!call_in()) return;
    go_ms(6000); hang_up(); t = rings(30000); CHECK(t >= 11000 && t <= 13500);
}

/* what the user may have, what the client asks for, and the number it gives
 * against the setting: called back, on in the first call, or turned away */
static void test_rules(void)
{
    enum { OFF = CFG_BACK_OFF, OPT = CFG_BACK_OPTIONAL, REQ = CFG_BACK_REQUIRED, SHOW = CFG_BACKNUM_SHOW, MATCH = CFG_BACKNUM_MATCH, NONE_ASKED = -1 };
    static const char line1[] = "Callback agreed, alice at 5550101 on line 1";
    static const struct { int back, number, own, op, answer; const char *gives; int what; const char *words; } T[] = {
        /* off */
        { OFF, SHOW, 1, 6, 1, "", 0, "" }, { OFF, SHOW, 1, 0, 0, "", 0, "" }, { OFF, SHOW, 1, NONE_ASKED, 0, "", 0, "" },
        /* optional */
        { OPT, SHOW, 1, NONE_ASKED, 0, "", 0, "No callback: the client did not ask" }, { OPT, SHOW, 1, 6, 1, "", 0, "No callback: the client declined" },
        { OPT, SHOW, 1, 0, 0, "", 1, line1 }, { OPT, SHOW, 1, 6, 3, "", 1, line1 }, { OPT, SHOW, 1, 6, 2, "", 1, line1 },
        { OPT, SHOW, 0, 6, 3, "", 1, "Callback agreed, alice on line 1" }, { OPT, SHOW, 1, 3, 0, "5550177", 1, "Callback agreed, alice at 5550177 on line 1" },
        /* required */
        { REQ, SHOW, 1, NONE_ASKED, 0, "", 1, line1 }, { REQ, SHOW, 1, 6, 3, "", 1, line1 }, { REQ, SHOW, 1, 6, 2, "5550177", 1, "Callback agreed, alice at 5550177 on line 1" },
        { REQ, SHOW, 1, 6, 1, "", -1, "Callback refused: the client did not agree to it" },
        /* the number must be the line's */
        { OPT, MATCH, 1, 6, 2, "+555-01.01", 1, "Callback agreed, alice at +555-01.01 on line 1" }, { OPT, MATCH, 1, 6, 2, "", 1, line1 }, { REQ, MATCH, 1, NONE_ASKED, 0, "", 1, line1 },
        { OPT, MATCH, 1, 6, 2, "555010", -1, "Callback refused: 555010 is not the number of line 1 (5550101)" },
        { REQ, MATCH, 1, 6, 2, "5550102", -1, "Callback refused: 5550102 is not the number of line 1 (5550101)" },
        { OPT, MATCH, 1, 3, 0, "5550102", 0, "Callback refused: 5550102 is not the number of line 1 (5550101)" },
        { REQ, MATCH, 1, 3, 0, "5550102", -1, "Callback refused: 5550102 is not the number of line 1 (5550101)" },
        { REQ, MATCH, 1, 3, 0, "555 0101", 1, "Callback agreed, alice at 555 0101 on line 1" },
        { OPT, MATCH, 0, 6, 2, "5550101", -1, "Callback refused: line 1 has no number" }, { REQ, MATCH, 0, 3, 0, "5550101", -1, "Callback refused: line 1 has no number" },
        { REQ, MATCH, 0, NONE_ASKED, 0, "", 1, "Callback agreed, alice on line 1" } };
    size_t i;
    for (i = 0; i < sizeof T / sizeof *T; i++) {
        const int fails = t_fails;
        setup(T[i].back, 0, "", 0); C.callback_number = T[i].number; if (!T[i].own) C.call_number[0][0] = 0;
        callsvc_apply(&C); callback_apply();
        client("alice", "wonderland", T[i].op, T[i].answer, T[i].gives); if (!call_in()) return;
        go_ms(6000);
        CHECK_EQ_I(K.network, T[i].what == 0); CHECK_EQ_I(S[0].dce.ppp.cb.agreed, T[i].what == 1);
        if (T[i].what < 0) CHECK(K.terminated);
        said(!T[i].words[0] ? ST_BACK_NONE : T[i].what > 0 ? ST_BACK_AGREED : T[i].words[0] == 'N' ? ST_BACK_UNUSED : ST_BACK_REFUSED, T[i].words);
        hang_up();
        if (T[i].what <= 0) { CHECK_EQ_I(rings(8000), -1); CHECK_EQ_I(past(0)->back_state, T[i].what ? ST_BACK_REFUSED : T[i].op == NONE_ASKED || !T[i].words[0] ? 0 : ST_BACK_UNUSED); CHECK(!T[i].what || !strcmp(past(0)->back_user, "alice")); } else CHECK(rings(8000) >= 0);
        if (t_fails != fails) printf("    (row %u)\n", (unsigned)i);
    }
}

/* callback is not possible: a user who must have it is turned away, another
 * is offered none and goes on */
static void test_barred(void)
{
    static const char *const why[] = { "Calling is off", "line 1 cannot ring", "line fault", "already one for alice" };
    int k, back;
    char w[100];
    for (k = 0; k < 4; k++) for (back = CFG_BACK_OPTIONAL; back <= CFG_BACK_REQUIRED; back++) {
        setup(back, 0, "", 0);
        if (k == 0) C.call_on = 0;
        if (k == 1) callsvc_line(0, 0, 0);
        if (k == 2) callsvc_line(0, 1, 1);
        callsvc_apply(&C); callback_apply();
        client("alice", "wonderland", 6, 1, "");
        if (k == 3) {
            /* the same user has one agreed on line 2, which is still in use */
            ppp_callback_t cb;
            memset(&cb, 0, sizeof cb); S[1].in_call = 1; S[1].episode = 1;
            CHECK_EQ_I(S[1].back_fn(S[1].back_ctx, &S[1], "alice", &cb), 0); CHECK(cb.allow != 0);
            S[1].dce.ppp.cb.agreed = 1; callback_poll(now_ms); S[1].in_call = 0; S[1].dce.ppp.cb.agreed = 0;
            CHECK_EQ_I(callback_view(1)->state, ST_BACK_AGREED);
        }
        if (!call_in()) return;
        go_ms(6000);
        CHECK_EQ_I(K.network, back == CFG_BACK_OPTIONAL); CHECK_EQ_I(K.cbcp, back == CFG_BACK_OPTIONAL);
        snprintf(w, sizeof w, "Callback refused: %s", why[k]); said(ST_BACK_REFUSED, w);
        CHECK(strstr(lastlog, why[k]) != NULL && strstr(lastlog, "user \"alice\"") != NULL);
        hang_up(); go_ms(500); CHECK_EQ_I(past(0)->back_state, back == CFG_BACK_REQUIRED ? ST_BACK_REFUSED : ST_BACK_UNUSED); CHECK(past(0)->back_why == view(ST_BACK_REFUSED)->why); S[1].episode = 0; callsvc_line(0, 1, 0);
    }
}

/* the number picks the line, and the second call is on another one than the first */
static void by_number(int back)
{
    setup(back, 0, "", 0); C.callback_number = CFG_BACKNUM_LINE; strcpy(C.call_also[1][1], "18005550199"); strcpy(C.call_also[0][0], "5550191");
    callsvc_apply(&C); callback_apply();
}
/* the callback of port 1's client goes to line 2: hung up, it waits there and rings; the modem there is the client's */
static int over_there(int ms)
{
    int t;
    hang_up(); view(ST_BACK_WAITING);
    CHECK(callback_on(0) == NULL && callback_on(1) == callback_view(0) && callback_view(1)->state == ST_BACK_NONE);
    at = 1; P[1].bursts = P[0].bursts = 0; t = rings(ms); CHECK(P[0].bursts == 0);
    return t;
}
static void test_by_number(void)
{
    enum { OPT = CFG_BACK_OPTIONAL, REQ = CFG_BACK_REQUIRED, NONE_ASKED = -1 };
    /* line: the one that is called, 0 = refused */
    static const struct { int back, op, answer; const char *gives; int line; const char *words; } T[] = {
        { OPT, 6, 2, "5550102", 2, "Callback agreed, alice at 5550102 on line 2" }, { OPT, 6, 2, "+1 (800) 555-0199", 2, "Callback agreed, alice at +1 (800) 555-0199 on line 2" },
        { OPT, 3, 0, "555.0102", 2, "Callback agreed, alice at 555.0102 on line 2" }, { REQ, 6, 2, "5550102", 2, "Callback agreed, alice at 5550102 on line 2" },
        { REQ, 6, 2, "5550191", 1, "Callback agreed, alice at 5550191 on line 1" }, { REQ, 6, 2, "5550101", 1, "Callback agreed, alice at 5550101 on line 1" },
        { REQ, 6, 2, "", 1, "Callback agreed, alice at 5550101 on line 1" }, { REQ, 6, 3, "", 1, "Callback agreed, alice at 5550101 on line 1" }, { REQ, NONE_ASKED, 0, "", 1, "Callback agreed, alice at 5550101 on line 1" },
        { OPT, 6, 2, "5550199", 0, "Callback refused: 5550199 is not the number of a line" }, { REQ, 3, 0, "102", 0, "Callback refused: 102 is not the number of a line" } };
    static srv_t *one[1] = { &S[0] };
    const st_call_t *a, *b;
    ppp_callback_t cb;
    char w[60];
    static char h[32768];
    size_t i;
    for (i = 0; i < sizeof T / sizeof *T; i++) {
        const int fails = t_fails;
        by_number(T[i].back); client("alice", "wonderland", T[i].op, T[i].answer, T[i].gives); if (!call_in()) return;
        go_ms(6000); said(T[i].line ? ST_BACK_AGREED : ST_BACK_REFUSED, T[i].words);
        if (T[i].line) CHECK(callback_on(0) == callback_view(0) && callback_on(1) == NULL);
        if (T[i].line == 2) CHECK(over_there(9000) >= 0);
        else { hang_up(); CHECK_EQ_I(rings(8000) >= 0, T[i].line); CHECK(P[1].bursts == 0); }
        if (t_fails != fails) printf("    (row %u)\n", (unsigned)i);
    }
    /* the whole of it, and what the records of both lines say */
    by_number(REQ); client("alice", "wonderland", 6, 2, "5550102"); if (!call_in()) return;
    go_ms(6000); CHECK(over_there(9000) >= 0); said(ST_BACK_CALLING, "Calling back alice at 5550102 on line 2");
    CHECK(strstr(alllog, "1:callback agreed, \"alice\" at 5550102 on line 2 (source: client)\n") && strstr(alllog, "2:calling back \"alice\" at 5550102 on line 2 (source: client)\n"));
    client("alice", "wonderland", NONE_ASKED, 0, ""); answer(); go_ms(16000);
    view(ST_BACK_LOGIN); CHECK(K.network && callback_on(1) == callback_view(0) && callback_on(0) == NULL);
    hang_up(); go_ms(500); said(ST_BACK_FAILED, "Callback failed: PPP did not come up"); CHECK(callback_on(1) == NULL);
    a = status_call(&S[0].status, 0); b = status_call(&S[1].status, 0);
    CHECK(a && b && a->link_port == 2 && a->link_call == b->number && b->link_port == 1 && b->link_call == a->number);
    CHECK(a && a->back_state == ST_BACK_AGREED && a->back_line == 2 && !a->back_try); CHECK(b && b->back_state == ST_BACK_FAILED && b->back_why == ST_WHY_NO_PPP && b->back_try == 1 && !strcmp(b->back_user, "alice") && !strcmp(b->dialed, "5550102"));
    if (a && b) {
        const status_t *both[STATUS_PORTS] = { &S[0].status, &S[1].status };
        CHECK(status_render_call_log(both, 1, a->number, 0, h, sizeof h) > 0); snprintf(w, sizeof w, "Called back: port 2, call %u", (unsigned)b->number); CHECK(strstr(h, w) != NULL);
        CHECK(status_render_call_log(both, 2, b->number, 0, h, sizeof h) > 0); snprintf(w, sizeof w, "Callback of: port 1, call %u", (unsigned)a->number); CHECK(strstr(h, w) != NULL);
    }
    /* another user logs in there */
    by_number(REQ); client("alice", "wonderland", 6, 2, "5550102"); if (!call_in()) return;
    go_ms(6000); CHECK(over_there(9000) >= 0); client("bob", "builder", NONE_ASKED, 0, ""); answer(); go_ms(16000);
    CHECK(!K.network && K.terminated); said(ST_BACK_FAILED, "Callback failed: another user logged in"); hang_up();
    b = status_call(&S[1].status, 0); CHECK(b && b->back_state == ST_BACK_FAILED && b->back_why == ST_WHY_OTHER_USER);
    /* cancelled on the line where it waits, not on the other */
    by_number(REQ); client("alice", "wonderland", 6, 2, "5550102"); if (!call_in()) return;
    go_ms(6000); hang_up(); CHECK_EQ_I(callback_cancel(0), 0); CHECK_EQ_I(callback_cancel(1), 1); CHECK_EQ_I(callback_cancel(1), 0);
    said(ST_BACK_GIVEN_UP, "Callback given up: cancelled here"); at = 1; CHECK_EQ_I(rings(10000), -1); CHECK(past(0)->back_state == ST_BACK_GIVEN_UP);
    /* line 2 is in use when the time comes; the client may call line 1 meanwhile, and gets no second callback */
    by_number(REQ); client("alice", "wonderland", 6, 2, "5550102"); if (!call_in()) return;
    go_ms(6000); P[1].off = 1; go_ms(200); hang_up(); go_ms(70000); CHECK_EQ_I(view(ST_BACK_WAITING)->tries, 1); CHECK(strstr(alllog, "2:waiting to call back \"alice\"") && strstr(lastlog, "try 2 of 3 in 30 s (line in use)"));
    client("bob", "builder", NONE_ASKED, 0, ""); if (!call_in()) return;
    go_ms(5000); CHECK(K.network); hang_up();
    client("alice", "wonderland", 6, 2, "5550101"); if (!call_in()) return;
    go_ms(5000); CHECK(!K.network && strstr(alllog, "1:callback refused: already one on line 2, user \"alice\"")); hang_up();
    go_ms(140000); said(ST_BACK_GIVEN_UP, "Callback given up: line in use, 3 tries"); P[1].off = 0; go_ms(500);
    /* line 2 has one agreed with its own client, or a fault */
    for (i = 0; i < 2; i++) {
        by_number(REQ); client("alice", "wonderland", 6, 2, "5550102");
        if (i) { callsvc_line(1, 1, 1); go_ms(10); }
        else {
            memset(&cb, 0, sizeof cb); S[1].in_call = 1; S[1].episode = 1;
            CHECK_EQ_I(S[1].back_fn(S[1].back_ctx, &S[1], "bob", &cb), 0); CHECK(cb.allow == 0);
            C.users[1].back = CFG_BACK_REQUIRED; callsvc_apply(&C); CHECK_EQ_I(S[1].back_fn(S[1].back_ctx, &S[1], "bob", &cb), 0); CHECK(cb.allow != 0);
            S[1].dce.ppp.cb.agreed = 1; callback_poll(now_ms); S[1].in_call = 0; S[1].dce.ppp.cb.agreed = 0; CHECK_EQ_I(callback_view(1)->state, ST_BACK_AGREED);
        }
        if (!call_in()) return;
        go_ms(6000); said(ST_BACK_REFUSED, i ? "Callback refused: line fault" : "Callback refused: already one on line 2"); CHECK(!K.network);
        hang_up(); S[1].episode = 0; callsvc_line(1, 1, 0);
    }
    /* a box with one line has nothing to choose */
    by_number(REQ); callback_init(one, 1); client("alice", "wonderland", 6, 2, "5550102"); if (!call_in()) return;
    go_ms(6000); said(ST_BACK_AGREED, "Callback agreed, alice at 5550102 on line 1"); hang_up(); CHECK(rings(8000) >= 0);
    /* a further number fits where the number must be the line's */
    by_number(REQ); C.callback_number = CFG_BACKNUM_MATCH; callsvc_apply(&C); client("alice", "wonderland", 6, 2, "+5550191"); if (!call_in()) return;
    go_ms(6000); said(ST_BACK_AGREED, "Callback agreed, alice at +5550191 on line 1"); hang_up();
    by_number(REQ); C.callback_number = CFG_BACKNUM_MATCH; C.call_number[0][0] = 0; callsvc_apply(&C); client("alice", "wonderland", 6, 2, "5550102"); if (!call_in()) return;
    go_ms(6000); said(ST_BACK_REFUSED, "Callback refused: 5550102 is not the number of line 1 (5550191)"); hang_up();
}

/* the delay the caller asks for in CBCP, one octet of seconds, is kept in
 * full; the line gets [ppp] callback_wait to come free */
static void test_delay(void)
{
    static const int ask[] = { 0, 61, 120, 255 };
    size_t i;
    for (i = 0; i < sizeof ask / sizeof *ask; i++) {
        int t, want;
        setup(CFG_BACK_OPTIONAL, 0, "", 0); client("alice", "wonderland", 6, 2, "5550101"); K.delay = ask[i];
        want = (ask[i] < C.callback_wait ? C.callback_wait : ask[i]) * 1000;
        if (!call_in()) return;
        go_ms(6000); CHECK(K.cbcp);
        hang_up(); t = rings(300000);
        printf("  %d s asked for: called back %.1f s after hanging up\n", ask[i], (t + 500) / 1000.0);
        CHECK(t + 500 >= want && t + 500 <= want + 2000);
        hang_up();
    }
}

static void test_limits(void)
{
    int i, n;
    /* a fixed number, a client that does not ask: three attempts, then no more */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, "");
    if (!call_in()) return;
    go_ms(6000); CHECK(K.success && K.terminated && !K.network);
    hang_up();
    for (i = n = 0; i < 180000; i += 10) { go(); if (S[0].tel.state == TEL_RINGOUT && P[0].bursts) { n++; while (S[0].tel.state == TEL_RINGOUT) { go(); i += 10; } P[0].bursts = 0; } }
    CHECK_EQ_I(n, ST_BACK_TRIES); CHECK(strstr(alllog, "1:waiting to call back \"alice\" at 5550101 on line 1, try 2 of 3 in 30 s (no answer) (source: line)\n1:calling back \"alice\" at 5550101 on line 1, try 2 of 3 (source: line)\n") != NULL);
    said(ST_BACK_GIVEN_UP, "Callback given up: no answer after 3 tries"); CHECK(view(ST_BACK_GIVEN_UP)->tries == 3 && view(ST_BACK_GIVEN_UP)->required == 1 && view(ST_BACK_GIVEN_UP)->asked == 0);
    CHECK_EQ_I(past(0)->back_try, 3); CHECK_EQ_I(past(2)->back_try, 1);
    /* the line is taken when the time comes, each time */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); P[0].off = 1; go_ms(70000); CHECK_EQ_I(view(ST_BACK_WAITING)->tries, 1); CHECK(strstr(lastlog, "try 2 of 3 in 30 s (line in use)") != NULL);
    go_ms(200000); said(ST_BACK_GIVEN_UP, "Callback given up: line in use, 3 tries"); hang_up();
    /* cancelled while it waits; there is nothing to cancel then */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); view(ST_BACK_WAITING); CHECK_EQ_I(callback_cancel(0), 1); CHECK_EQ_I(callback_cancel(0), 0); CHECK_EQ_I(callback_cancel(1), 0);
    said(ST_BACK_GIVEN_UP, "Callback given up: cancelled here"); CHECK_EQ_I(rings(40000), -1);
    CHECK(past(0)->back_state == ST_BACK_GIVEN_UP && past(0)->back_why == ST_WHY_CANCELLED);
    /* the client stays on the line */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); { int k; for (k = 0; k < 14000 && callback_view(0)->state == ST_BACK_AGREED; k++) go(); }
    said(ST_BACK_GIVEN_UP, "Callback given up: the client did not hang up"); hang_up(); go_ms(500);
    CHECK(past(0)->back_state == ST_BACK_GIVEN_UP && past(0)->back_why == ST_WHY_STAYED);
    /* no modem answers, and a login that is refused */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); CHECK(rings(8000) >= 0); P[0].off = 1; go_ms(3000); view(ST_BACK_LOGIN); hang_up(); go_ms(3000);
    said(ST_BACK_FAILED, "Callback failed: no connection with a modem"); CHECK(past(0)->back_state == ST_BACK_FAILED && past(0)->back_why == ST_WHY_NO_MODEM);
    client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); CHECK(rings(8000) >= 0); client("alice", "wrong", -1, 0, ""); answer(); go_ms(16000); CHECK(K.failure); hang_up(); go_ms(500);
    said(ST_BACK_FAILED, "Callback failed: login refused");
    /* a line fault after the answer */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); CHECK(rings(8000) >= 0); P[0].off = 1; go_ms(3000); view(ST_BACK_LOGIN); callsvc_line(0, 1, 1); go_ms(500); hang_up(); go_ms(500);
    said(ST_BACK_FAILED, "Callback failed: line fault"); CHECK(past(0)->end == ST_END_LINE_FAULT && past(0)->back_why == ST_WHY_FAULT);
    callsvc_line(0, 1, 0);
    /* the sixth callback of a user in ten minutes is refused */
    setup(CFG_BACK_REQUIRED, 0, "", 0);
    for (i = 0; i <= CALLBACK_ROUNDS; i++) {
        client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
        go_ms(4000); hang_up(); n = rings(8000);
        CHECK_EQ_I(n >= 0, i < CALLBACK_ROUNDS);
        if (n >= 0) { P[0].off = 1; go_ms(500); hang_up(); }
    }
    said(ST_BACK_REFUSED, "Callback refused: 5 in ten minutes reached");
    go_ms((int)CALLBACK_SPAN_MS);
    client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); CHECK(rings(8000) >= 0);
    /* hung up from the page while it rings: not tried again */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); CHECK(rings(8000) >= 0); CHECK_EQ_I(srv_operator_hangup(&S[0]), 1); go_ms(500);
    P[0].bursts = 0; CHECK_EQ_I(rings(40000), -1); said(ST_BACK_GIVEN_UP, "Callback given up: call ended here");
    /* switched off while one waits */
    setup(CFG_BACK_REQUIRED, 0, "", 0); client("alice", "wonderland", -1, 0, ""); if (!call_in()) return;
    go_ms(4000); hang_up(); C.callback = 0; callsvc_apply(&C); callback_apply(); CHECK_EQ_I(rings(40000), -1);
    said(ST_BACK_GIVEN_UP, "Callback given up: callback was turned off");
}

static void test_radius(void)
{
    static const radsrv_user_t u[] = { { "carol", "sample" } };
    enum { SHOW = CFG_BACKNUM_SHOW, MATCH = CFG_BACKNUM_MATCH, LINE = CFG_BACKNUM_LINE };
    /* back 1: called back, 0: turned away, -1: a call without callback */
    static const struct { int service; const char *number, *id; int back, match; const char *words; } T[] = {
        { 4, "555-0177", "", 1, SHOW, "Callback agreed, carol at 555-0177 on line 1" }, { 4, "", "sales", 1, SHOW, "Callback agreed, carol at ID sales on line 1" },
        { 4, "", "", 1, SHOW, "Callback agreed, carol at 5550101 on line 1" }, { 4, "5550177", "sales", 1, SHOW, "Callback agreed, carol at 5550177 on line 1" },
        { 4, "+5550101", "", 1, MATCH, "Callback agreed, carol at +5550101 on line 1" }, { 4, "", "", 1, MATCH, "Callback agreed, carol at 5550101 on line 1" },
        { 4, "5550177", "", 0, MATCH, "Callback refused: 5550177 is not the number of line 1 (5550101)" },
        { 4, "", "5550101", 0, MATCH, "Callback refused: ID 5550101 is not the number of line 1 (5550101)" },
        { 4, "<b>\"&\377\001 9876543210987654321098765432109876543210", "", 1, SHOW,
          "Callback agreed, carol at &lt;b&gt;&quot;&amp;\\xff\\x01 9876543210987654321098765432109~ on line 1" },
        { 4, "555-0102", "", 1, LINE, "Callback agreed, carol at 555-0102 on line 2" }, { 4, "", "5550102", 1, LINE, "Callback agreed, carol at ID 5550102 on line 2" },
        { 4, "", "", 1, LINE, "Callback agreed, carol at 5550101 on line 1" }, { 4, "5550177", "", 0, LINE, "Callback refused: 5550177 is not the number of a line" },
        { 4, "", "sales", 0, LINE, "Callback refused: ID sales is not the number of a line" },
        { 3, "5550101", "", 0, SHOW, "" }, { 9, "", "", 0, SHOW, "" }, { 11, "", "", 0, SHOW, "" }, { 2, "5550101", "", -1, SHOW, "" } };
    size_t i;
    memset(&F, 0, sizeof F); F.secret = "testing123"; F.users = u; F.n_users = 1;
    CHECK_EQ_I(radsrv_open(&F), 0); fake = 1;
    G.secret = F.secret; G.fd = radsrv_socket(&G.port); CHECK(G.fd >= 0);
    for (i = 0; i < sizeof T / sizeof *T; i++) {
        const int fails = t_fails;
        setup(CFG_BACK_REQUIRED, 1, F.secret, F.port); C.callback_number = T[i].match; callsvc_apply(&C); callback_apply(); client("carol", "sample", -1, 0, "");
        F.service = T[i].service; F.back = T[i].number; F.back_id = T[i].id;
        if (!call_in()) return;
        go_ms(5000); CHECK_EQ_I(srv_login_how(&S[0]), T[i].service == 4 || T[i].service == 2 ? ST_LOGIN_RADIUS_OK : ST_LOGIN_REJECT_LOCAL_BAD); CHECK_EQ_I(K.network, T[i].back < 0);
        said(!T[i].words[0] ? ST_BACK_NONE : T[i].back ? ST_BACK_AGREED : ST_BACK_REFUSED, T[i].words);
        if (T[i].words[0]) CHECK_EQ_I(callback_view(0)->required, 2);
        hang_up(); at = strstr(T[i].words, "line 2") != NULL; P[at].bursts = 0; CHECK_EQ_I(rings(10000) >= 0, T[i].back > 0); at = 0;
        if (T[i].match == LINE && T[i].back > 0) CHECK_EQ_I(radacct_num(&G, G.seen - 1, 49), 16);      /* also when the other line is called */
        if (t_fails != fails) printf("    (RADIUS row %u)\n", (unsigned)i);
        if (T[i].back <= 0 || i) continue;
        /* the server says the same on the second call, which goes on */
        client("carol", "sample", -1, 0, ""); answer(); go_ms(16000);
        CHECK(K.success && K.network); hang_up(); go_ms(500); linked(1, 2);
        /* accounted: the first call, ended to call back (Acct-Terminate-Cause
         * 16), and nothing of the second, whose client brought no IP up */
        CHECK_EQ_I(G.seen, 2); CHECK_EQ_I(G.bad, 0);
        CHECK_EQ_I(radacct_num(&G, 0, 40), 1); CHECK_EQ_I(radacct_num(&G, 1, 40), 2);
        CHECK_EQ_I(radacct_num(&G, 0, 49), -1); CHECK_EQ_I(radacct_num(&G, 1, 49), 16);
        CHECK_EQ_I(radacct_num(&G, 1, 42), 0); CHECK_EQ_I(radacct_num(&G, 1, 8), -1);
    }
    /* a number from both: that of RADIUS is shown, the other one is in the log */
    setup(CFG_BACK_REQUIRED, 1, F.secret, F.port); client("carol", "sample", 6, 2, "5550188"); F.service = 4; F.back = "5550177"; F.back_id = "";
    if (!call_in()) return;
    go_ms(6000); said(ST_BACK_AGREED, "Callback agreed, carol at 5550177 on line 1"); CHECK_EQ_I(callback_view(0)->source, ST_BACKSRC_RADIUS);
    CHECK(strstr(alllog, "1:the client \"carol\" gave 5550188, RADIUS 5550177\n") != NULL); hang_up();
    /* Callback Framed while callback is off counts as a reject */
    setup(CFG_BACK_REQUIRED, 1, F.secret, F.port); client("carol", "sample", -1, 0, ""); F.service = 4;
    C.callback = 0; { cfg_t v; cfg_for_port(&C, 0, &v); srv_reconfigure(&S[0], &v); } callsvc_apply(&C); callback_apply();
    if (!call_in()) return;
    go_ms(5000); CHECK_EQ_I(srv_login_how(&S[0]), ST_LOGIN_REJECT_LOCAL_BAD); CHECK(K.failure && !K.network);
    hang_up(); CHECK_EQ_I(rings(10000), -1);
    fake = 0; close(F.fd); close(G.fd); G.port = 0;
}

/* pppd in both roles: it asks for callback, then takes the call. Its exit
 * status: 14 it will be called back, 16 the modem hung up */
static void with_pppd(const char *secret)
{
    int i, t;
    loud = 1;
    setup(secret ? CFG_BACK_OFF : CFG_BACK_OPTIONAL, secret != NULL, secret ? secret : "", 1812);
    if (!call_in()) return;
    pppd(secret ? "carol" : "alice", secret ? "sample" : "wonderland", secret ? NULL : "5550101");
    for (i = 0; i < 3000 && D.pid; i++) go();
    printf("  first call: pppd ended with status %d\n", WEXITSTATUS(D.status));
    CHECK(!D.pid); CHECK_EQ_I(WEXITSTATUS(D.status), secret ? 16 : 14);
    hang_up(); t = rings(20000); printf("  called back %.1f s after hanging up\n", (t + 500) / 1000.0); CHECK(t >= 0);
    answer(); for (i = 0; i < 3000 && !K.up; i++) go();
    pppd(secret ? "carol" : "alice", secret ? "sample" : "wonderland", NULL);
    for (i = 0; i < 2000 && !S[0].status.peer_ip; i++) go();
    go_ms(3000);
    CHECK_EQ_I(S[0].status.line, ST_LINE_CONNECTED); CHECK(S[0].status.peer_ip != 0); CHECK(D.pid != 0);
    CHECK_EQ_I(system("ip -brief address show dev ppp0"), 0);
    if (D.pid) kill(D.pid, SIGTERM);
    for (i = 0; i < 2000 && D.pid; i++) go();
    CHECK(!D.pid); hang_up(); go_ms(500); linked(1, 2);
}

int main(int argc, char **argv)
{
    if (argc > 1) with_pppd(argc > 2 ? argv[2] : NULL);
    else { test_whole(); test_rules(); test_by_number(); test_barred(); test_delay(); test_limits(); test_radius(); }
    T_REPORT("test_callback");
}
