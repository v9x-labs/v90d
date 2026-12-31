/* The daemon's RADIUS client end to end: whole calls (a V.22bis caller
 * dialling, its PPP logging in) against the server core, with the
 * daemon's RADIUS glue (srv/radsvc.c) asking a RADIUS server on a UDP
 * socket on 127.0.0.1 in this process (radsrv.h). The order of the owner's
 * issue #36: the server first; its reject, or no answer in time, leaves the
 * login to the local user list. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "waketest.h"
#include "srv.h"
#include "radsvc.h"
#include "radsrv.h"
#include "caller.h"
#include "channel.h"

#define FS 8000
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* what radsvc.c takes from the daemon */
int n_ports = 1;
static long now, sent_at, decided_at;
static char logbuf[16384];
static size_t log_n;
void logf_(int level, const char *fmt, ...)
{
    va_list ap;
    int k;
    (void)level;
    if (log_n >= sizeof logbuf - 2) return;
    va_start(ap, fmt);
    k = vsnprintf(logbuf + log_n, sizeof logbuf - log_n - 1, fmt, ap);
    va_end(ap);
    if (k < 0) return;
    log_n += (size_t)k < sizeof logbuf - log_n - 1 ? (size_t)k : sizeof logbuf - log_n - 2;
    logbuf[log_n++] = '\n'; logbuf[log_n] = 0;
    /* when a login went to the server, and when it was decided (sample clock) */
    if (strstr(logbuf + log_n - (size_t)k - 1, "login sent")) sent_at = now;
    if (strncmp(logbuf + log_n - (size_t)k - 1, "login ", 6) == 0) decided_at = now;
}
static int logged(const char *s) { return strstr(logbuf, s) != NULL; }

static srv_t S;
static caller_t C;
static channel_t CH;
static radsrv_t F;
static radacct_t G;
static srv_t S2;                        /* port 2, no line: its login is made by hand */
static int hook, modem_on;
static uint8_t s_tx = 0xFF;
static double c_tx;


static void lan_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }
static void cli_rx(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }

static void line_init(void)
{
    static const double one[1] = { 1.0 };
    channel_cfg cc;
    memset(&cc, 0, sizeof cc);
    cc.ds_noise_dbfs = cc.us_noise_dbfs = -60; cc.ds_taps = one; cc.ds_ntaps = 1; cc.us_taps = one; cc.us_ntaps = 1;
    cc.echo_gain = 0.15; cc.echo_delay = 21; cc.full_scale = 32124.0; cc.seed = 3;
    channel_init(&CH, &cc);
    hook = 0; modem_on = 0; s_tx = 0xFF; c_tx = 0;
}

uint32_t loop_ms; int loop_changed;
static wake_t W;
static int seen, seen_was;             /* of the port, as port_state() of the daemon */
static long svc_runs;
/* one sample; every 10 ms the daemon's loop and the RADIUS server get theirs */
static void step(double tone)
{
    double crx; uint8_t srv_rx; int16_t x;
    channel_tick(&CH, s_tx, hook ? c_tx : 0.0, &crx, &srv_rx);
    if (!hook) srv_rx = 0xFF;
    s_tx = srv_tick(&S, hook, srv_rx);
    x = (int16_t)lround(crx);
    if (modem_on) c_tx = caller_tick_pcm(&C, x, s_tx);
    else c_tx = tone;
    if (++now % 80 == 0) {
        radsrv_poll(&F);
        if (G.port) radacct_poll(&G);
        loop_ms = (uint32_t)(now / 8);
        seen = (S.tel.state << 2) | (!!S.in_call << 1) | !!srv_ip_up(&S) | (!!S2.in_call << 8);
        /* asked only after a change, as the daemon's loop does */
        if (loop_changed || W.n || W.timed || S.tel.hold_answer || seen != seen_was) {
            loop_changed = 0; seen_was = seen;
            if (wake_step(&W, radsvc_wait, loop_ms)) { radsvc_poll(loop_ms); svc_runs++; }
        }
    }
}
static void run_ms(int ms) { long i; for (i = 0; i < (long)ms * 8; i++) step(0); }

static void dial(const char *num)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double rowf[4] = { 697, 770, 852, 941 }, colf[4] = { 1209, 1336, 1477, 1633 };
    for (; *num; num++) {
        int idx = (int)(strchr(keys, *num) - keys), i;
        for (i = 0; i < 70 * 8; i++)
            step(2500 * sin(2 * M_PI * rowf[idx / 4] * i / FS) + 2500 * sin(2 * M_PI * colf[idx % 4] * i / FS));
        run_ms(70);
    }
}

static void base_cfg(cfg_t *c, int auth)
{
    cfg_default(c);
    strcpy(c->line_number, "5551234");
    c->rings = 0;
    c->auth = auth;
    c->n_users = 1; strcpy(c->users[0].name, "alice"); strcpy(c->users[0].secret, "wonderland");
    c->modulations = CFG_MOD_V22BIS | CFG_MOD_V22 | CFG_MOD_V21;
    c->radius_on = 1; c->radius_addr = 0x7f000001u; c->radius_port = F.port;
    strcpy(c->radius_secret, "testing123");
    c->radius_timeout = 1; c->radius_tries = 2;
}

/* a whole call up to IP (or to its end): the time IP came up after the
 * answer in ms, or -1 */
static long call_number(const char *digits, unsigned accept, const char *user, const char *pass)
{
    caller_cfg_t cc;
    long i, t0;
    hook = 1; run_ms(400);
    dial(digits);
    for (i = 0; i < 6000L * 8 && S.tel.state != TEL_ANSWERED; i++) step(0);
    CHECK_EQ_I(S.tel.state, TEL_ANSWERED);
    caller_cfg_default(&cc);
    cc.ppp.user = user; cc.ppp.pass = pass; cc.ppp.accept_auth = accept;
    cc.ppp.want_dns = 1;
    cc.ip_rx = cli_rx;
    caller_init(&C, &cc);
    modem_on = 1;
    t0 = now;
    for (i = 0; i < 40000L * 8; i++) {
        if (S.link == SRV_LINK_L2TP) return -2;
        if (srv_ip_up(&S) && C.ppp_on && C.ppp.ip_up) return (now - t0) / 8;
        if (S.tel.state != TEL_ANSWERED) return -1;
        step(0);
    }
    return -1;
}

static long call(unsigned accept, const char *user, const char *pass)
{
    return call_number("5551234", accept, user, pass);
}

static void hang_up(void)
{
    if (modem_on) caller_hangup(&C);
    modem_on = 0; hook = 0; c_tx = 0;
    run_ms(800);
}

static int last_login(void)
{
    const st_call_t *h = status_call(&S.status, 0);
    return h ? h->login : -100;
}

static const radsrv_user_t users[] = { { "zed", "elsewhere" }, { "alice", "not-the-local-one" } };

/* EAP logins (RFC 3579), S and F as test_calls has them */
static void eap_calls(cfg_t *c)
{
    const st_call_t *h;
    size_t vl;
    const uint8_t *v;
    long ms;
    int i, was;

    /* the caller Naks our methods with EAP: accepted, with two rounds of 1000
     * octets each way, the keys, and the name the server knows the user by */
    log_n = 0; logbuf[0] = 0;
    F.eap_rounds = 2; F.eap_size = 1000; F.eap_user = "zed@example.net"; F.seen = F.eap_bad = F.bad_ma = 0;
    ms = call(PPPC_AUTH_EAP, "zed", "elsewhere");
    printf("  EAP, 2 x 1000 octets each way: IP up %.2f s after the answer\n", ms / 1000.0);
    CHECK(ms > 0);
    CHECK_EQ_I(F.seen, 4); CHECK_EQ_I(F.eap_bad, 0); CHECK_EQ_I(F.bad_ma, 0);
    CHECK_EQ_I(F.eap_mtu, RADIUS_EAP_MTU);
    CHECK(strcmp(S.status.peer_name, "zed@example.net") == 0);
    CHECK(logged("login \"zed@example.net\" (EAP): RADIUS accepted\n"));
    v = radsrv_attr(F.last, F.last_n, 1, 0, &vl); CHECK(v && vl == 3 && memcmp(v, "zed", 3) == 0);
    v = radsrv_attr(F.last, F.last_n, 30, 0, &vl); CHECK(v && vl == 7);
    CHECK_EQ_I(S.dce.ppp.mppe_have, 1);
    for (i = 0; i < 16; i++) CHECK(S.dce.ppp.mppe_send[i] == RADSRV_EAP_SEND + i && S.dce.ppp.mppe_recv[i] == RADSRV_EAP_RECV + i);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);

    /* the server's verdict counts, not the EAP packet in it, nor its absence */
    F.eap_rounds = 0; F.eap_user = NULL; F.no_keys = 1;
    F.eap_inner = 4;
    CHECK(call(PPPC_AUTH_EAP, "zed", "elsewhere") == -1 || C.ppp.auth_failed);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);
    CHECK(logged("(EAP): RADIUS accepted; the server sent no MPPE keys: no encryption for this call\n"));
    F.eap_inner = 3;
    CHECK_EQ_I(call(PPPC_AUTH_EAP, "zed", "wrong"), -1);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_BAD);
    F.eap_inner = 0;

    /* encryption required, and no keys: refused */
    F.policy = 2;
    CHECK_EQ_I(call(PPPC_AUTH_EAP, "zed", "elsewhere"), -1);
    hang_up();
    h = status_call(&S.status, 0);
    CHECK(h && h->end == ST_END_ENCRYPTION);
    F.policy = 0; F.no_keys = 0;

    /* alice's password in the local list lets nobody in by EAP: neither after
     * a reject, nor when the server is silent, nor when its answers have no
     * Message-Authenticator, though the owner allows those for other logins */
    log_n = 0; logbuf[0] = 0;
    CHECK_EQ_I(call(PPPC_AUTH_EAP, "alice", "wonderland"), -1);
    CHECK_EQ_I(C.ppp.auth_failed, 1);
    CHECK(logged("(EAP): RADIUS rejected\n"));
    CHECK(!logged("alice") && !logged("local list"));
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_BAD);
    h = status_call(&S.status, 0);
    CHECK(h && h->end == ST_END_AUTH_FAILED);
    for (i = 0; i < 2; i++) {
        F.mode = i ? RADSRV_ANSWER : RADSRV_SILENT; F.no_ma = i;
        c->radius_require_ma = !i;
        radsvc_apply(c);
        was = F.seen;
        CHECK_EQ_I(call(PPPC_AUTH_EAP, "alice", "wonderland"), -1);
        CHECK_EQ_I(F.seen - was, 2);
        CHECK(logged("(EAP): RADIUS did not answer\n"));
        hang_up();
        CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_SILENT);
    }
    F.no_ma = 0; c->radius_require_ma = 1;
    radsvc_apply(c);
    /* a challenge without an EAP packet */
    F.mode = RADSRV_CHALLENGE;
    CHECK_EQ_I(call(PPPC_AUTH_EAP, "zed", "elsewhere"), -1);
    CHECK(logged("an Access-Challenge without an EAP request that this client can take"));
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_BAD);
    F.mode = RADSRV_ANSWER;

    /* EAP first: a caller that takes both gets it. The other way round the
     * same caller logs in by MS-CHAPv2 */
    for (i = 0; i < 2; i++) {
        c->radius_eap_first = i;
        srv_reconfigure(&S, c);
        CHECK(call(PPPC_AUTH_EAP | PPPC_AUTH_MSCHAPV2, "zed", "elsewhere") > 0);
        CHECK_EQ_I(C.ppp.auth, i ? PPPC_AUTH_EAP : PPPC_AUTH_MSCHAPV2);
        hang_up();
    }
    /* without RADIUS it is not there, asked for first or not */
    c->radius_on = 0;
    srv_reconfigure(&S, c);
    radsvc_apply(c);
    run_ms(10);
    CHECK(!S.eap);
    was = F.seen;
    CHECK_EQ_I(call(PPPC_AUTH_EAP, "alice", "wonderland"), -1);
    CHECK_EQ_I(F.seen, was); CHECK_EQ_I(C.ppp.eap_requests, 0);
    hang_up();
    c->radius_on = 1; c->radius_eap_first = 0;
    srv_reconfigure(&S, c);
    radsvc_apply(c);
    CHECK(S.eap != NULL);
    /* RADIUS turned off in a call that began with EAP: its memory stays until
     * the call is over */
    CHECK(call(PPPC_AUTH_EAP, "zed", "elsewhere") > 0);
    c->radius_on = 0;
    radsvc_apply(c);
    run_ms(100);
    CHECK(S.eap && S.dce.ppp.cfg.eap == S.eap);
    CHECK(ppp_login_is(&S.dce.ppp, "zed"));
    hang_up();
    run_ms(100);
    CHECK(!S.eap && !S.dce.ppp.cfg.eap);
    c->radius_on = 1;
    radsvc_apply(c);
    CHECK(S.eap != NULL);

    /* a Request lost on the line comes again after the server's Session-Timeout */
    F.eap_wait = 20;
    {
        caller_cfg_t cc;
        long t0, i2;
        hook = 1; run_ms(400); dial("5551234");
        for (i2 = 0; i2 < 6000L * 8 && S.tel.state != TEL_ANSWERED; i2++) step(0);
        caller_cfg_default(&cc);
        cc.ppp.user = "zed"; cc.ppp.pass = "elsewhere"; cc.ppp.accept_auth = PPPC_AUTH_EAP; cc.ip_rx = cli_rx;
        caller_init(&C, &cc); modem_on = 1;
        while (S.tel.state == TEL_ANSWERED && C.ppp.eap_requests < 1) step(0);
        C.ppp.eap_drop = 1; t0 = now;
        for (i2 = 0; i2 < 30000L * 8 && !srv_ip_up(&S) && S.tel.state == TEL_ANSWERED; i2++) step(0);
        CHECK(srv_ip_up(&S));
        CHECK_EQ_I(C.ppp.eap_requests, 3);
        CHECK(now - t0 > 20000L * 8 && now - t0 < 24000L * 8);
        hang_up();
    }
    F.eap_wait = 0;
}

static void test_calls(void)
{
    cfg_t c;
    long ms;
    int seen;
    size_t vl;
    const uint8_t *v;

    memset(&F, 0, sizeof F);
    F.secret = "testing123"; F.users = users; F.n_users = 2;
    CHECK_EQ_I(radsrv_open(&F), 0);

    base_cfg(&c, CFG_AUTH_LOGIN); c.logins |= CFG_LOGIN_PAP;
    line_init();
    srv_init(&S, &c, 77, lan_rx, NULL);
    srv_set_clock(&S, 1700000000u);
    radsvc_attach(&S, 0);
    radsvc_set_nas(0xC0A80102u);
    radsvc_apply(&c);
    CHECK(logged("RADIUS: each login goes to 127.0.0.1:"));
    run_ms(200);

    /* 1. PAP, a user the server knows and the box does not: in */
    ms = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    printf("  PAP, RADIUS accepted: IP up %.2f s after the answer\n", ms / 1000.0);
    CHECK(ms > 0);
    CHECK_EQ_I(F.seen, 1); CHECK_EQ_I(F.bad_ma, 0);
    CHECK(strcmp(S.status.peer_name, "zed") == 0);
    CHECK(logged("login \"zed\" (PAP): RADIUS accepted\n"));
    CHECK(decided_at - sent_at <= 20L * 8);            /* at once: the next 10 ms */
    /* what the box told the server about the call */
    v = radsrv_attr(F.last, F.last_n, 30, 0, &vl); CHECK(v && vl == 7 && memcmp(v, "5551234", 7) == 0);
    v = radsrv_attr(F.last, F.last_n, 5, 0, &vl);  CHECK(v && vl == 4 && v[3] == 1);
    v = radsrv_attr(F.last, F.last_n, 4, 0, &vl);  CHECK(v && vl == 4 && v[0] == 192 && v[3] == 2);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);

    /* 2. rejected there, and the local list has alice: in */
    ms = call(PPPC_AUTH_PAP, "alice", "wonderland");
    CHECK(ms > 0);
    CHECK_EQ_I(F.seen, 2);
    CHECK(logged("login \"alice\" (PAP): RADIUS rejected, local list accepted\n"));
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_REJECT_LOCAL_OK);

    /* 3. rejected there and here: the call ends, as a wrong password does */
    ms = call(PPPC_AUTH_PAP, "zed", "nothing");
    CHECK_EQ_I(ms, -1);
    run_ms(2000);
    CHECK_EQ_I(F.seen, 3);
    CHECK(logged("(PAP): RADIUS rejected, local list rejected\n"));
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_REJECT_LOCAL_BAD);
    {
        const st_call_t *h = status_call(&S.status, 0);
        CHECK(h && h->end == ST_END_AUTH_FAILED);
    }

    /* 4. no answer: asked twice, a second apart, then the local list */
    F.mode = RADSRV_SILENT;
    seen = F.seen;
    ms = call(PPPC_AUTH_PAP, "alice", "wonderland");
    printf("  PAP, RADIUS silent: IP up %.2f s after the answer\n", ms / 1000.0);
    CHECK(ms > 0);
    CHECK_EQ_I(F.seen - seen, 2);
    CHECK(logged("login \"alice\" (PAP): RADIUS did not answer, local list accepted\n"));
    CHECK(logged("RADIUS: no answer from the server after 2 tries"));
    /* the user list was asked only once the server had had its two seconds */
    printf("  RADIUS silent: decided %.2f s after the login was sent\n", (decided_at - sent_at) / 8000.0);
    CHECK(decided_at - sent_at >= 1990L * 8 && decided_at - sent_at <= 2020L * 8);   /* (the loop's 10 ms clock) */
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_SILENT_LOCAL_OK);
    F.mode = RADSRV_ANSWER;

    /* 4a. a server that answers without a Message-Authenticator: its
     * accept for zed is dropped (BlastRADIUS), so zed, whom the list does
     * not know, is refused after the tries ... */
    F.no_ma = 1;
    seen = F.seen;
    ms = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    CHECK_EQ_I(ms, -1);
    run_ms(2000);
    CHECK_EQ_I(F.seen - seen, 2); CHECK_EQ_I(F.answered >= 2, 1);
    CHECK(logged("(PAP): RADIUS did not answer, local list rejected\n"));
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_SILENT_LOCAL_BAD);
    /* ... and let in once the owner allows such a server */
    c.radius_require_ma = 0;
    radsvc_apply(&c);
    CHECK(logged("answers without a Message-Authenticator are taken"));
    ms = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    CHECK(ms > 0);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);
    c.radius_require_ma = 1;
    radsvc_apply(&c);
    F.no_ma = 0;

    /* 5. CHAP-MD5, accepted there (the port offers CHAP; this caller can
     * do nothing else) */
    c.auth = CFG_AUTH_LOGIN;
    srv_reconfigure(&S, &c);
    radsvc_apply(&c);
    ms = call(PPPC_AUTH_CHAP, "zed", "elsewhere");
    CHECK(ms > 0);
    CHECK(logged("login \"zed\" (CHAP): RADIUS accepted\n"));
    v = radsrv_attr(F.last, F.last_n, 60, 0, &vl); CHECK(v && vl == 16);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);

    /* 6. MS-CHAPv2, accepted there: the caller gets the server's
     * authenticator response, MPPE is keyed from the server's keys */
    ms = call(PPPC_AUTH_MSCHAPV2, "zed", "elsewhere");
    CHECK(ms > 0);
    CHECK(logged("login \"zed\" (MS-CHAPv2): RADIUS accepted\n"));
    {
        const uint8_t *chal = radsrv_attr(F.last, F.last_n, 26, 11, &vl);
        const uint8_t *rsp = radsrv_attr(F.last, F.last_n, 26, 25, &vl);
        CHECK(chal && rsp);
        if (chal && rsp) {
            uint8_t want[42], snd[16], rcv[16];
            ppp_mschap2_auth_response((const uint8_t *)"elsewhere", 9, rsp + 26, rsp + 2, chal,
                                      (const uint8_t *)"zed", 3, want);
            CHECK(memcmp(C.ppp.auth_msg, want, 42) == 0);
            ppp_mppe_master_keys((const uint8_t *)"elsewhere", 9, rsp + 26, 16, snd, rcv);
            CHECK_EQ_I(S.dce.ppp.mppe_have, 1);
            CHECK(memcmp(S.dce.ppp.mppe_send, snd, 16) == 0 && memcmp(S.dce.ppp.mppe_recv, rcv, 16) == 0);
        }
    }
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);
    /* ... and rejected there: alice's own password here, with her keys */
    ms = call(PPPC_AUTH_MSCHAPV2, "alice", "wonderland");
    CHECK(ms > 0);
    CHECK(logged("login \"alice\" (MS-CHAPv2): RADIUS rejected, local list accepted\n"));
    CHECK(memcmp(C.ppp.auth_msg, "S=", 2) == 0);
    hang_up();

    /* 6a. an accept for a service other than PPP (RFC 2865 5.6) is a
     * reject: a login meant for a router's console does not get PPP, and the
     * local list is asked as after any reject */
    {
        static const int types[] = { 1, 4, 6, 258, 2 };
        char want[80];
        unsigned i;
        for (i = 0; i < sizeof types / sizeof types[0]; i++) {
            F.service = types[i];
            log_n = 0; logbuf[0] = 0;
            ms = call(PPPC_AUTH_CHAP, "zed", "elsewhere");
            if (types[i] == 2) {
                CHECK(ms > 0);
                CHECK(!logged("Service-Type"));
            } else {
                CHECK_EQ_I(ms, -1);
                snprintf(want, sizeof want, types[i] > 255 ? "with an unknown Service-Type" : "with Service-Type %d", types[i]);
                CHECK(logged(want));
                CHECK(logged("(CHAP): RADIUS rejected, local list rejected\n"));
            }
            hang_up();
            CHECK_EQ_I(last_login(), types[i] == 2 ? ST_LOGIN_RADIUS_OK : ST_LOGIN_REJECT_LOCAL_BAD);
        }
        F.service = 0;
    }

    /* 6b. the server requires encryption for the user
     * (MS-MPPE-Encryption-Policy 2). A login that makes no keys, or a
     * caller that does not encrypt, is refused, and the log and the call
     * list say why. Allowed (1), or no word of it, changes nothing. */
    {
        static const struct { int policy, types; unsigned auth; int no_keys, in; const char *log; } t[] = {
            { 1, 6, PPPC_AUTH_MSCHAPV2, 0, 1, "login \"zed\" (MS-CHAPv2): RADIUS accepted\n" },
            { 2, 4, PPPC_AUTH_CHAP, 0, 0, "(CHAP): RADIUS accepted; the server requires encryption for this user,"
                                          " and this login gives no keys for it: refused\n" },
            { 2, 4, PPPC_AUTH_MSCHAPV2, 1, 0, "(MS-CHAPv2): RADIUS accepted; the server requires encryption for this user,"
                                              " and this login gives no keys for it: refused\n" },
            { 2, 4, PPPC_AUTH_MSCHAPV2, 0, 0, "(MS-CHAPv2): RADIUS accepted; the server requires encryption for this user\n" },
        };
        unsigned i;
        for (i = 0; i < sizeof t / sizeof t[0]; i++) {
            const st_call_t *h;
            F.policy = t[i].policy; F.types = t[i].types; F.no_keys = t[i].no_keys;
            log_n = 0; logbuf[0] = 0;
            ms = call(t[i].auth, "zed", "elsewhere");
            CHECK_EQ_I(ms > 0, t[i].in);
            CHECK(logged(t[i].log));
            hang_up();
            CHECK_EQ_I(last_login(), ST_LOGIN_RADIUS_OK);
            h = status_call(&S.status, 0);
            CHECK_EQ_I(h && h->end == ST_END_ENCRYPTION, !t[i].in);
        }
        F.policy = F.types = F.no_keys = 0;
    }

    eap_calls(&c);

    /* 7. RADIUS turned off: the server is not asked */
    c.radius_on = 0;
    srv_reconfigure(&S, &c);
    radsvc_apply(&c);
    CHECK(logged("RADIUS off"));
    seen = F.seen;
    ms = call(PPPC_AUTH_CHAP, "alice", "wonderland");
    CHECK(ms > 0);
    CHECK_EQ_I(F.seen, seen);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_LOCAL_OK);
    /* and a user only the server knows cannot get in */
    ms = call(PPPC_AUTH_CHAP, "zed", "elsewhere");
    CHECK_EQ_I(ms, -1);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_LOCAL_BAD);

    /* 8. a WebTV port's box: its built-in login never goes to the server */
    c.radius_on = 1;
    c.service = CFG_SERVICE_WEBTV;
    srv_reconfigure(&S, &c);
    radsvc_apply(&c);
    seen = F.seen;
    ms = call(PPPC_AUTH_PAP, "anybox", "anything");
    CHECK(ms > 0);
    CHECK_EQ_I(F.seen, seen);
    hang_up();
    CHECK_EQ_I(last_login(), ST_LOGIN_LOCAL_OK);

    /* A pre-answer call check is not a PPP login. Reject and timeout
     * must never fall back to a local account or the previous tunnel. */
    {
        static const radsrv_user_t numbers[] = { { "5554444", "" } };
        int i;
        base_cfg(&c, CFG_AUTH_LOGIN); c.logins |= CFG_LOGIN_PAP;
        c.n_services = 1; strcpy(c.services[0].number, "5554444");
        c.services[0].mode = CFG_SVC_RADIUS;
        F.users = numbers; F.n_users = 1;
        srv_reconfigure(&S, &c); radsvc_apply(&c);
        for (i = 0; i < 8; i++) {
            F.mode = i == 3 ? RADSRV_REJECT : i == 4 ? RADSRV_SILENT : RADSRV_ANSWER;
            F.tunnel = i < 3 ? i : 0;
            F.service = i == 5 ? 6 : i == 6 ? 2 : i == 7 ? 10 : 0;     /* Administrative; Framed; Call Check */
            hook = 1; run_ms(400); dial("5554444"); run_ms(5500);
            CHECK_EQ_I(S.tel.state, i < 2 || i > 5 ? TEL_ANSWERED : TEL_BUSY);
            v = radsrv_attr(F.last, F.last_n, 6, 0, &vl); CHECK(v && vl == 4 && v[3] == 10);
            if (i == 1) {
                CHECK_EQ_I(S.link, SRV_LINK_L2TP);
                CHECK_EQ_I(S.cfg.lns, 0xc000022cu);
                CHECK(!strcmp(S.cfg.tunnel_secret, "sample"));
            }
            hang_up();
            CHECK(!S.cfg.lns && !S.cfg.tunnel_secret[0]);
        }
        {
            static const radsrv_user_t remote[] = { { "5554444", "" }, { "remote", "sample" } };
            F.users = remote; F.n_users = 2;
            F.mode = RADSRV_ANSWER; F.tunnel = 3; F.service = 0;
            CHECK_EQ_I(call_number("5554444", PPPC_AUTH_CHAP, "remote", "sample"), -2);
            CHECK(S.dce.raw && S.cfg.lns == 0xc000022cu && !srv_ip_up(&S));
            hang_up();
            CHECK(!S.cfg.lns && !S.cfg.tunnel_secret[0]);
            /* the same accept for another service opens no tunnel */
            F.login_service = 6;
            CHECK_EQ_I(call_number("5554444", PPPC_AUTH_CHAP, "remote", "sample"), -1);
            CHECK(!S.cfg.lns);
            hang_up();
            F.login_service = 0;
        }
        F.mode = RADSRV_ANSWER; F.tunnel = 0;
        strcpy(c.realm, "example.net"); c.lns = 0xc0000202u;
        srv_reconfigure(&S, &c);
        seen = F.seen;
        CHECK_EQ_I(call(PPPC_AUTH_CHAP, "alice@EXAMPLE.net", "test-only"), -2);
        CHECK_EQ_I(F.seen, seen);
        CHECK(S.dce.raw && !srv_ip_up(&S) && !srv_login_pending(&S));
        hang_up();
        CHECK_EQ_I(call(PPPC_AUTH_CHAP, "alice@other.net", "test-only"), -1);
        CHECK(F.seen > seen);
        hang_up();
    }
    radsvc_stop();
    close(F.fd);
}

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
/* one more attribute for the next accepts */
static void say32(int t, uint32_t v)
{
    F.extra[F.extra_n] = (uint8_t)t; F.extra[F.extra_n + 1] = 6;
    put32(F.extra + F.extra_n + 2, v);
    F.extra_n += 6;
}

/* port 2's client logs in with PAP and the RADIUS server lets it in */
static void second_port(const char *user, const char *pass)
{
    ppp_config_t pc;
    ppp_login_t l;
    ppp_t *p = &S2.dce.ppp;
    ppp_config_default(&pc);
    pc.auth = PPP_AUTH_PAP;
    ppp_init(p, &pc);
    memset(&l, 0, sizeof l);
    l.method = PPP_AUTH_PAP; l.serial = 1; l.user = (const uint8_t *)user; l.ulen = strlen(user);
    l.value = (const uint8_t *)pass; l.vlen = strlen(pass);
    S2.in_call = 1;
    p->phase = PPP_PHASE_AUTHENTICATE; p->auth_proto = PPP_AUTH_PAP;
    p->login_wait = 1; p->login_serial = 1; p->login_ulen = (uint8_t)l.ulen; memcpy(p->login_user, user, l.ulen);
    CHECK_EQ_I(S2.login_fn(S2.login_ctx, &S2, &l), PPP_CHECK_PENDING);
    run_ms(60);
    CHECK_EQ_I(srv_login_how(&S2), ST_LOGIN_RADIUS_OK);
}

static void acct_calls(void)
{
    static const uint8_t cls[] = { 25, 6, 'g', 0, 1, 2, 25, 3, 7 }, short_limit[] = { 27, 5, 0, 0, 9 };
    uint8_t ip[60];
    cfg_t c;
    long ms, t0, quick, runs;
    size_t vl;
    const uint8_t *v, *w;
    char id1[25] = "", id2[25] = "";
    int n, i;

    memset(&F, 0, sizeof F); memset(&G, 0, sizeof G);
    F.secret = G.secret = "testing123"; F.users = users; F.n_users = 2;
    CHECK_EQ_I(radsrv_open(&F), 0);
    G.fd = radsrv_socket(&G.port);
    CHECK(G.fd >= 0);
    base_cfg(&c, CFG_AUTH_LOGIN); c.logins |= CFG_LOGIN_PAP;
    c.radius_acct_port = G.port;
    line_init();
    srv_init(&S, &c, 77, lan_rx, NULL); srv_init(&S2, &c, 78, lan_rx, NULL);
    srv_set_clock(&S, 1700000000u);
    radsvc_attach(&S, 0); radsvc_attach(&S2, 1);
    radsvc_apply(&c);
    run_ms(200);
    log_n = 0; logbuf[0] = 0;

    /* off, as it comes: nothing is reported */
    CHECK_EQ_I(c.radius_acct, 0);
    quick = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    CHECK(quick > 0);
    hang_up();
    CHECK_EQ_I(G.seen, 0);

    /* on: a start when the IP is up, interim records, a stop */
    c.radius_acct = 1;
    radsvc_apply(&c);
    F.extra[0] = 1; F.extra[1] = 5; memcpy(F.extra + 2, "Zed", 3);
    memcpy(F.extra + 5, cls, sizeof cls); F.extra_n = 5 + sizeof cls;
    say32(85, 5);                       /* under the least there may be: 60 s */
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);
    run_ms(1100);
    CHECK_EQ_I(G.seen, 1); CHECK_EQ_I(radacct_num(&G, 0, 40), 1);
    CHECK_EQ_I(radacct_num(&G, 0, 45), 1); CHECK_EQ_I(radacct_num(&G, 0, 8), c.ppp_peer);
    CHECK_EQ_I(radacct_num(&G, 0, 61), 0); CHECK_EQ_I(radacct_num(&G, 0, 6), 2); CHECK_EQ_I(radacct_num(&G, 0, 7), 1);
    CHECK(radacct_num(&G, 0, 55) > 1700000000);
    v = radsrv_attr(G.rec[0].p, G.rec[0].n, 1, 0, &vl); CHECK(v && vl == 3 && memcmp(v, "Zed", 3) == 0);
    v = radsrv_attr(G.rec[0].p, G.rec[0].n, 30, 0, &vl); CHECK(v && vl == 7 && memcmp(v, "5551234", 7) == 0);
    CHECK(G.rec[0].n > sizeof cls && memcmp(G.rec[0].p + G.rec[0].n - sizeof cls, cls, sizeof cls) == 0);
    v = radsrv_attr(G.rec[0].p, G.rec[0].n, 44, 0, &vl); CHECK(v && vl == 24);
    if (v && vl == 24) memcpy(id1, v, 24);
    memset(ip, 0, sizeof ip); ip[0] = 0x45; ip[3] = sizeof ip; ip[8] = 64; ip[9] = 17;
    put32(ip + 12, c.ppp_peer); put32(ip + 16, 0x0A000001u);
    for (i = 0; i < 3; i++) CHECK_EQ_I(caller_send_ip(&C, ip, sizeof ip), 0);
    put32(ip + 16, c.ppp_peer); put32(ip + 12, 0x0A000001u);
    CHECK_EQ_I(srv_send_ip(&S, ip, sizeof ip), 0);
    {
        /* a packet that is too big is an error, one without a client is not */
        static uint8_t big[1600] = { 0x45 };
        const uint64_t was = S.status.tx_errors;
        const uint8_t phase = S.dce.ppp.phase;
        CHECK_EQ_I(srv_send_ip(&S, big, sizeof big), PPP_ERR_SIZE); CHECK_EQ_I(S.status.tx_errors, was + 1);
        S.dce.ppp.phase = PPP_PHASE_AUTHENTICATE;
        CHECK_EQ_I(srv_send_ip(&S, ip, sizeof ip), PPP_ERR_DOWN); CHECK_EQ_I(S.status.tx_errors, was + 1);
        S.dce.ppp.phase = phase;
    }
    run_ms(2000);
    S.status.rx_octets += 2ull << 32;
    run_ms(54000); CHECK_EQ_I(G.seen, 1);
    run_ms(6000); CHECK_EQ_I(G.seen, 2); CHECK_EQ_I(radacct_num(&G, 1, 40), 3);
    CHECK(radacct_num(&G, 1, 46) >= 60 && radacct_num(&G, 1, 46) <= 61); CHECK_EQ_I(radacct_num(&G, 1, 49), -1);
    pppc_close(&C.ppp);                 /* the client ends its PPP */
    run_ms(4000);
    CHECK_EQ_I(G.seen, 3); CHECK_EQ_I(radacct_num(&G, 2, 40), 2); CHECK_EQ_I(radacct_num(&G, 2, 49), 1);
    CHECK_EQ_I(radacct_num(&G, 2, 42), 180); CHECK_EQ_I(radacct_num(&G, 2, 52), 2); CHECK_EQ_I(radacct_num(&G, 2, 47), 3);
    CHECK_EQ_I(radacct_num(&G, 2, 43), 60); CHECK_EQ_I(radacct_num(&G, 2, 53), 0); CHECK_EQ_I(radacct_num(&G, 2, 48), 1);
    v = radsrv_attr(G.rec[2].p, G.rec[2].n, 44, 0, &vl); CHECK(v && vl == 24 && memcmp(v, id1, 24) == 0);
    CHECK(G.rec[2].n > sizeof cls && memcmp(G.rec[2].p + G.rec[2].n - sizeof cls, cls, sizeof cls) == 0);
    hang_up();
    CHECK_EQ_I(G.seen, 3);

    /* the interval set here goes before the accept's; the client's line is
     * gone; the local list's user; another session, another name */
    c.radius_acct_every = 2; radsvc_apply(&c);
    CHECK(call(PPPC_AUTH_PAP, "alice", "wonderland") > 0);
    /* packets that pass before the start has gone out count too */
    CHECK_EQ_I(srv_send_ip(&S, ip, sizeof ip), 0);
    put32(ip + 12, c.ppp_peer); put32(ip + 16, 0x0A000001u);
    CHECK_EQ_I(caller_send_ip(&C, ip, sizeof ip), 0);
    put32(ip + 16, c.ppp_peer); put32(ip + 12, 0x0A000001u);
    run_ms(70000);
    CHECK_EQ_I(G.seen, 4); CHECK_EQ_I(radacct_num(&G, 3, 45), 2);
    v = radsrv_attr(G.rec[3].p, G.rec[3].n, 1, 0, &vl); CHECK(v && vl == 5 && memcmp(v, "alice", 5) == 0);
    v = radsrv_attr(G.rec[3].p, G.rec[3].n, 25, 0, &vl); CHECK(!v);
    v = radsrv_attr(G.rec[3].p, G.rec[3].n, 44, 0, &vl); CHECK(v && vl == 24 && memcmp(v, id1, 16) == 0 && memcmp(v, id1, 24) != 0);
    runs = svc_runs; run_ms(40000); CHECK_EQ_I(svc_runs, runs);     /* nothing due, nothing called */
    run_ms(15000);
    CHECK_EQ_I(G.seen, 5);
    hang_up();
    CHECK_EQ_I(G.seen, 6); CHECK_EQ_I(radacct_num(&G, 5, 49), 2);
    CHECK_EQ_I(radacct_num(&G, 5, 47), 1); CHECK_EQ_I(radacct_num(&G, 5, 48), 1); CHECK_EQ_I(radacct_num(&G, 5, 43), 60);
    c.radius_acct_every = 0; radsvc_apply(&c);

    /* Session-Timeout, from the login on */
    F.extra_n = 0; say32(27, 20);
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);
    run_ms(15000); CHECK_EQ_I(S.in_call, 1);
    run_ms(9000); CHECK_EQ_I(S.in_call, 0);
    CHECK_EQ_I(radacct_num(&G, G.seen - 1, 49), 5);
    CHECK(radacct_num(&G, G.seen - 1, 46) >= 15 && radacct_num(&G, G.seen - 1, 46) <= 22);
    hang_up();
    { const st_call_t *h = status_call(&S.status, 0); CHECK(h && h->tel_result == ST_TEL_SESSION_LIMIT); }

    /* Idle-Timeout, shorter than the start of the call took: counted from
     * the login, and from the last packet */
    F.extra_n = 0; say32(28, 4);
    ms = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    CHECK(ms > 4000);
    run_ms(2500); CHECK_EQ_I(srv_send_ip(&S, ip, sizeof ip), 0);
    run_ms(2800); CHECK_EQ_I(S.in_call, 1);
    run_ms(5000); CHECK_EQ_I(S.in_call, 0);
    CHECK_EQ_I(radacct_num(&G, G.seen - 1, 49), 4);
    hang_up();

    /* the next call has no limit of the last one's; ended from the web page */
    F.extra_n = 0;
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);
    run_ms(25000); CHECK_EQ_I(S.in_call, 1);
    CHECK_EQ_I(srv_operator_hangup(&S), 1);
    run_ms(5000);
    CHECK_EQ_I(radacct_num(&G, G.seen - 1, 40), 2); CHECK_EQ_I(radacct_num(&G, G.seen - 1, 49), 6);
    hang_up();
    n = G.seen; runs = svc_runs; run_ms(3000); CHECK_EQ_I(G.seen, n); CHECK_EQ_I(svc_runs, runs);

    /* a login that fails has no session */
    CHECK_EQ_I(call(PPPC_AUTH_PAP, "zed", "nothing"), -1);
    hang_up();
    CHECK_EQ_I(G.seen, n);

    /* a dead accounting server: the call comes up as fast, stays, ends, and
     * the next one too; once it is back it gets every record, a session's
     * start before its stop */
    G.mode = RADSRV_SILENT;
    ms = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    CHECK(ms > 0 && ms < quick + 1500);
    run_ms(2000);
    t0 = now; hang_up(); CHECK_EQ_I(S.tel.state, TEL_ONHOOK); CHECK(now - t0 <= 1000L * 8);
    ms = call(PPPC_AUTH_PAP, "zed", "elsewhere");
    CHECK(ms > 0 && ms < quick + 1500);
    run_ms(1100); hang_up();
    G.mode = RADSRV_ANSWER; n = G.seen;
    run_ms(65000);
    CHECK_EQ_I(G.seen - n, 4);
    {
        int first, k;
        for (i = n; i < G.seen; i++) {
            v = radsrv_attr(G.rec[i].p, G.rec[i].n, 44, 0, &vl);
            if (radacct_num(&G, i, 40) != 2) continue;
            for (k = n, first = -1; k < i; k++) {
                w = radsrv_attr(G.rec[k].p, G.rec[k].n, 44, 0, &vl);
                if (v && w && memcmp(v, w, 24) == 0 && radacct_num(&G, k, 40) == 1) first = k;
            }
            CHECK(first >= 0);
        }
    }
    n = G.seen; run_ms(65000); CHECK_EQ_I(G.seen, n);

    /* Framed-IP-Address: the port's own, or the server's choice; another one
     * has no route here and is refused */
    {
        static const struct { uint32_t ip; int in; } t[] = {
            { 0xFFFFFFFEu, 1 }, { 0xFFFFFFFFu, 1 }, { 0, 1 }, { 0x0A000005u, 0 } };
        for (i = 0; i < 4; i++) {
            F.extra_n = 0; say32(8, t[i].ip ? t[i].ip : c.ppp_peer);
            log_n = 0; logbuf[0] = 0;
            CHECK_EQ_I(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0, t[i].in);
            CHECK_EQ_I(logged("with Framed-IP-Address 10.0.0.5: this port's client gets"), !t[i].in);
            hang_up();
            CHECK_EQ_I(last_login(), t[i].in ? ST_LOGIN_RADIUS_OK : ST_LOGIN_REJECT_LOCAL_BAD);
        }
    }
    /* an attribute of a wrong length: RFC 2865 section 5 */
    F.extra_n = sizeof short_limit; memcpy(F.extra, short_limit, sizeof short_limit);
    CHECK_EQ_I(call(PPPC_AUTH_PAP, "zed", "elsewhere"), -1);
    CHECK(logged("with attribute 27 of a wrong length"));
    hang_up();

    /* Port-Limit: with the user on port 2 already, one more call is over a
     * limit of 1, not of 2; another user's call does not count */
    F.extra_n = 0;
    second_port("zed", "elsewhere");
    say32(62, 1);
    CHECK_EQ_I(call(PPPC_AUTH_PAP, "zed", "elsewhere"), -1);
    CHECK(logged("this would be call 2 of the user, and Port-Limit is 1"));
    hang_up();
    F.extra_n = 0; say32(62, 2);
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);
    hang_up();
    F.extra_n = 0; say32(62, 1);
    CHECK(call(PPPC_AUTH_PAP, "alice", "not-the-local-one") > 0);
    hang_up();
    S2.in_call = 0; run_ms(20);
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);     /* port 2's call is over */

    /* the program ends during a call: its stop goes out. The names of the
     * next run are not this one's */
    run_ms(1100);
    radsvc_stop(); radacct_poll(&G);
    CHECK_EQ_I(radacct_num(&G, G.seen - 1, 40), 2); CHECK_EQ_I(radacct_num(&G, G.seen - 1, 49), 7);
    hang_up();
    radsvc_apply(&c);
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);
    run_ms(1100);
    v = radsrv_attr(G.rec[G.seen - 1].p, G.rec[G.seen - 1].n, 44, 0, &vl); CHECK(v && vl == 24);
    if (v && vl == 24) memcpy(id2, v, 24);
    CHECK(memcmp(id1, id2, 16) != 0);

    /* a client that starts its PPP anew and logs in again in the same call:
     * the session ends and another begins */
    n = G.seen;
    {
        pppc_config_t pc = C.ppp.cfg;
        pppc_init(&C.ppp, &pc); pppc_start(&C.ppp);
    }
    run_ms(15000);
    CHECK_EQ_I(G.seen - n, 2); CHECK_EQ_I(radacct_num(&G, n, 40), 2); CHECK_EQ_I(radacct_num(&G, n + 1, 40), 1);
    v = radsrv_attr(G.rec[n + 1].p, G.rec[n + 1].n, 44, 0, &vl); CHECK(v && memcmp(v, id2, 24) != 0);

    /* settings saved during the call are in force once the line is free, here
     * with accounting off: the call's stop still goes out */
    n = G.seen;
    modem_on = 0; hook = 0; c_tx = 0;
    for (i = 0; i < 80000 && (S.in_call || S.tel.state != TEL_ONHOOK); i++) (void)srv_tick(&S, 0, 0xFF);
    CHECK_EQ_I(S.in_call, 0);
    c.radius_acct = 0; radsvc_apply(&c); radacct_poll(&G);
    CHECK_EQ_I(G.seen, n + 1); CHECK_EQ_I(radacct_num(&G, G.seen - 1, 40), 2);
    hang_up();
    CHECK_EQ_I(G.seen, n + 1);

    /* a stop that waits for its start's answer goes out before another secret is in force */
    c.radius_acct = 1; radsvc_apply(&c);
    CHECK(call(PPPC_AUTH_PAP, "zed", "elsewhere") > 0);
    G.mode = RADSRV_SILENT; n = G.seen;
    run_ms(1100);
    hang_up();
    radacct_poll(&G); n = G.seen;
    strcpy(c.radius_secret, "another");
    radsvc_apply(&c); radacct_poll(&G);
    CHECK_EQ_I(G.seen, n + 1); CHECK_EQ_I(radacct_num(&G, G.seen - 1, 40), 2);
    G.mode = RADSRV_ANSWER;

    CHECK(G.seen < RADACCT_KEEP); CHECK_EQ_I(G.bad, 0);
    radsvc_stop();
    close(F.fd); close(G.fd);
    printf("  accounting: %d records\n", G.seen);
}

int main(void)
{
    test_calls();
    printf("%s", logbuf);           /* the first part's log; the second starts it anew */
    acct_calls();
    printf("%s", logbuf);           /* what the daemon would have logged */
    T_REPORT("radsvc");
}
