/* Multilink on the two ports (RFC 1990): a client with two modems dials
 * both, its logins join in one connection, and lines go and come back. The
 * modems are libv90modem's, joined to the ports without a line between. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "waketest.h"
#include "srv.h"
#include "radsvc.h"
#include "radsrv.h"
#include "mlclient.h"
#include "callsvc.h"
#include "callback.h"
#include "bap.h"

/* line p rings: the modem picks up and answers */
static void client_answer(int p, unsigned mods) { client_modem(p, V90M_ROLE_ANSWER, mods); }

static srv_t S[2];
static cfg_t C;
int n_ports = 2, loop_changed;
uint32_t loop_ms;
static wake_t W, w_back, w_bap, w_call;
static char said[300];
static void on_log(int port, const char *t) { snprintf(said, sizeof said, "%d:%s", port + 1, t); }
static int seen;                        /* of the ports, as port_state() of the daemon */
void logf_(int level, const char *fmt, ...) { (void)level; (void)fmt; }
static radsrv_t F;
static radacct_t G;

static int c_ip, c_bad, c_last, s_ip, s_bad, s_last;

/* packet k, 24 to 1500 octets made from k */
static size_t mkp(uint32_t k, uint8_t *p)
{
    size_t n = 24 + k * 2654435761u % 1477, i;
    for (i = 0; i < n; i++) p[i] = (uint8_t)(i * 31 + k * 7);
    p[0] = 0x45; p[4] = (uint8_t)(k >> 8); p[5] = (uint8_t)k; p[9] = 17;
    return n;
}
static void got(const uint8_t *p, size_t n, int *count, int *bad, int *last)
{
    uint8_t w[1600]; int k = p[4] << 8 | p[5];
    if (mkp((uint32_t)k, w) != n || memcmp(w, p, n) != 0 || k <= *last) ++*bad;
    *last = k; ++*count;
}
static void arrived(const uint8_t *p, size_t n) { got(p, n, &c_ip, &c_bad, &c_last); }
static void from_client(void *ctx, const uint8_t *p, size_t n) { (void)ctx; got(p, n, &s_ip, &s_bad, &s_last); }

/* ---- the ports ---- */
/* the ports' network devices as netsvc.c has them: dev[p] is port p's */
static struct { int mtu, set; } net[2];
static int swaps, dev[2];
static void swapped(void) { int t = dev[0]; dev[0] = dev[1]; dev[1] = t; swaps++; srv_swap_address(&S[0], &S[1]); }
static void mtu(void *ctx)
{
    int d = dev[(srv_t *)ctx == &S[1]], m = srv_call_mtu(ctx);
    if (net[d].mtu != m) { net[d].mtu = m; net[d].set++; }
}

static int rung[2];     /* samples of ringing on the port */
static void go(void)
{
    int p, k;
    for (p = 0; p < 2; p++) {
        for (k = 0; k < 80; k++) {
            client_sample(p);
            P[p].hear = v90m_g711_decode(0, srv_tick_lin(&S[p], P[p].off, P[p].off ? P[p].say : 0));
            rung[p] += !!(srv_line(&S[p]) & RINGOUT_RING);
        }
        client_block(p);
    }
    loop_ms += 10;
    if (wake_step(&w_back, callback_wait, loop_ms)) callback_poll(loop_ms);
    if (wake_step(&w_bap, bap_wait, loop_ms)) bap_poll(loop_ms);
    if (wake_step(&w_call, callsvc_wait, loop_ms)) callsvc_poll(loop_ms);
    if (!F.port) return;
    radsrv_poll(&F); radacct_poll(&G);
    for (p = k = 0; p < 2; p++) k = k << 6 | (int)S[p].tel.state << 2 | !!S[p].in_call << 1 | !!srv_ip_up(&S[p]);
    /* asked only after a change, as the daemon's loop does */
    if (loop_changed || W.n || W.timed || k != seen) {
        loop_changed = 0; seen = k;
        if (wake_step(&W, radsvc_wait, loop_ms)) radsvc_poll(loop_ms);
    }
}
static void go_ms(int ms) { for (; ms > 0; ms -= 10) go(); }

static void setup(int two)
{
    int i;
    /* what the calls before hold goes back */
    if (P[0].off || P[1].off) { P[0].off = P[1].off = 0; go_ms(500); }
    client_reset();
    c_ip = c_bad = s_ip = s_bad = swaps = 0; c_last = s_last = -1;
    dev[0] = 0; dev[1] = 1;
    cfg_default(&C);
    C.multilink = 1; C.auth = CFG_AUTH_LOGIN; C.logins = CFG_LOGIN_PAP; C.v42 = 0; C.deflate = C.mppc = 0;
    C.n_users = 2; strcpy(C.users[0].name, "alice"); strcpy(C.users[0].secret, "pw"); C.users[0].two_links = (uint8_t)two;
    strcpy(C.users[1].name, "bob"); strcpy(C.users[1].secret, "pw"); C.users[1].two_links = 1;
    C.ppp_peer = 0x0a404002u; C.port2.ppp_peer = 0x0a404003u;
    for (i = 0; i < 2; i++) {
        cfg_t v; cfg_for_port(&C, i, &v);
        srv_init(&S[i], &v, 7u + (uint32_t)i, from_client, NULL);
        srv_set_rx_linear(&S[i], 1);
        srv_set_mtu_fn(&S[i], mtu, &S[i]);
        net[i].mtu = srv_call_mtu(&S[i]); net[i].set = 0;
    }
    if (F.port) {
        strcpy(C.users[0].name, "carol");       /* alice is the server's alone */
        C.radius_on = C.radius_acct = 1; C.radius_addr = 0x7f000001u; C.radius_port = F.port; C.radius_acct_port = G.port;
        strcpy(C.radius_secret, "testing123");
        for (i = 0; i < 2; i++) { cfg_t v; cfg_for_port(&C, i, &v); srv_reconfigure(&S[i], &v); radsvc_attach(&S[i], i); }
        radsvc_apply(&C);
    }
    srv_set_pair(&S[0], &S[1], (const uint8_t *)"\x02\0\0\0\0\x09", swapped);
    {
        srv_t *both[2] = { &S[0], &S[1] };
        callsvc_init(both, 2); callsvc_apply(&C);
        callback_init(both, 2); callback_apply();
        bap_init(both, 2); bap_on_log(on_log);
        said[0] = 0;
    }
    go_ms(100);
}

static void call(int p, unsigned mods)
{
    int i;
    client_dial(p, mods, "5550123");
    for (i = 0; i < 6000 && S[p].status.line != ST_LINE_CONNECTED; i++) go();
    CHECK_EQ_I(S[p].status.line, ST_LINE_CONNECTED);
    go_ms(4000);
}
static void hang_up(int p) { P[p].off = 0; go_ms(500); }

/* packets a to b both ways, each of the client's in as many pieces as it
 * has lines up; port: the one the server's go to */
static int lose = -1;    /* the packet whose last piece the line loses */
static void traffic(int port, int a, int b)
{
    const int all = b - a - (lose >= a && lose < b);
    static uint8_t w[1700]; int to = a, i, k, idle = 0;
    s_ip = c_ip = 0;
    for (k = a; k < b; k++) {
        size_t n = mkp((uint32_t)k, w);
        client_send(w, n, k == lose);
        for (i = 0; i < 100; i++) {
            while (to < b) { n = mkp((uint32_t)to, w); if (srv_send_ip(&S[port], w, n) != 0) break; to++; }
            go();
            if (s_ip >= k - a) break;
        }
    }
    while (idle++ < 3000 && (s_ip < all || c_ip < b - a)) go();
    CHECK_EQ_I(s_ip, all); CHECK_EQ_I(s_bad, 0); CHECK_EQ_I(c_ip, b - a); CHECK_EQ_I(c_bad, 0);
}
static ppp_status_t *status(int p) { static ppp_status_t st; ppp_get_status(&S[p].dce.ppp, &st); return &st; }

/* what the page of lines says of port p's part in the connection */
static void shown(int p, int lines)
{
    const status_t *st = &S[p].status;
    go_ms(1000);    /* the figures are read once a second */
    CHECK_EQ_I(st->ml_lines, lines);
    CHECK_EQ_I(st->ml_down_bps, (lines & 1 ? S[0].status.down_bps : 0) + (lines & 2 ? S[1].status.down_bps : 0));
    CHECK_EQ_I(st->ml_up_bps, (lines & 1 ? S[0].status.up_bps : 0) + (lines & 2 ? S[1].status.up_bps : 0));
}

static void test_join(unsigned m1, unsigned m2)
{
    uint32_t t;
    int a, b;
    setup(1);
    call(0, m1);
    CHECK(L[0].login == 2 && L[0].ip == 0x0a404002u); CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(status(0)->multilink, 1); shown(0, 0);
    call(1, m2);
    CHECK(L[1].login == 2 && !L[1].network && !L[1].ended); CHECK_EQ_I(status(0)->links, 2); CHECK_EQ_I(status(1)->links, 2);
    CHECK_EQ_I(srv_ip_up(&S[1]), 1); shown(0, 3); shown(1, 3);
    t = loop_ms; traffic(0, 0, 60);
    a = L[0].frags; b = L[1].frags;
    CHECK(net[0].set == 0 && net[1].set == 0);
    printf("  %u and %u bit/s: 60 packets each way in %.1f s, %d and %d fragments\n", S[0].status.down_bps, S[1].status.down_bps, (loop_ms - t) / 1000.0, a, b);
    CHECK(a > 10 && b > 10);
    /* a second line that carries nothing of its own is not idle */
    CHECK(S[1].tel.idle_s < 5);
    /* a piece that is lost costs its packet and does not hold up those after it */
    CHECK_EQ_I(status(0)->counters.mp_lost, 0);
    lose = 62; traffic(0, 60, 64); traffic(0, 64, 70); lose = -1;
    CHECK_EQ_I(status(0)->counters.mp_lost, 1);
    /* the first line goes: the second has the address, the first is free */
    hang_up(0);
    CHECK_EQ_I(swaps, 1); CHECK_EQ_I(status(1)->links, 1);
    CHECK_EQ_I(S[1].cfg.ppp_peer, 0x0a404002u); CHECK_EQ_I(S[0].cfg.ppp_peer, 0x0a404003u);
    traffic(1, 70, 80);
    CHECK_EQ_I(S[1].with_call, 1); shown(0, 0); shown(1, 2);
    /* it comes back, then the second goes */
    call(0, m1); CHECK(S[1].with_call == 2 && S[0].with_call == 1); CHECK_EQ_I(status(0)->links, 2); CHECK(!L[0].network); shown(0, 3); shown(1, 3);
    traffic(1, 80, 110); CHECK(L[0].frags > 0);
    hang_up(1); CHECK_EQ_I(swaps, 2); CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(S[0].cfg.ppp_peer, 0x0a404002u); shown(0, 1); shown(1, 0);
    traffic(0, 110, 120);
    /* and the second again, which leaves the first with everything */
    call(1, m2); CHECK_EQ_I(status(1)->links, 2);
    hang_up(1); CHECK_EQ_I(swaps, 2); traffic(0, 120, 130);
    hang_up(0); CHECK_EQ_I(swaps, 2);
    /* each of the ended calls names the other line, a later one alone does not */
    CHECK_EQ_I(status_call(&S[0].status, 0)->ml_line, 2); CHECK_EQ_I(status_call(&S[0].status, 1)->ml_line, 2);
    CHECK_EQ_I(status_call(&S[1].status, 0)->ml_line, 1); CHECK_EQ_I(status_call(&S[1].status, 1)->ml_line, 1);
    call(0, m1); hang_up(0); CHECK_EQ_I(status_call(&S[0].status, 0)->ml_line, 0);
}

static void settings(void);
/* The device of the connection has the client's MRRU from the first line on
 * and until the last one is gone, whichever that is. */
static void test_mtu(void)
{
    uint8_t p[1500];
    int i;
    setup(1);
    CHECK(net[0].mtu == 1500 && net[1].mtu == 1500);
    /* a line whose own MRU is less: long packets go in fragments */
    K.mru = 576;
    call(0, V90M_MOD_V34); CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(status(0)->peer_mru, 576);
    CHECK_EQ_I(net[0].mtu, 1500);
    traffic(0, 0, 20); CHECK(L[0].frags > 10);
    call(1, V90M_MOD_V34); CHECK_EQ_I(status(0)->links, 2); traffic(0, 20, 40);
    CHECK(net[0].set == 0 && net[1].set == 0);
    /* a packet for the address of the second line has nobody to go to */
    CHECK_EQ_I(srv_send_ip(&S[1], p, mkp(41, p)), PPP_ERR_DOWN);

    setup(1);
    K.mrru = 1400;
    call(0, V90M_MOD_V34); CHECK_EQ_I(net[0].mtu, 1400);
    call(1, V90M_MOD_V34); CHECK_EQ_I(status(1)->links, 2);
    hang_up(1);
    call(1, V90M_MOD_V34); CHECK_EQ_I(status(1)->links, 2);
    hang_up(0); CHECK_EQ_I(swaps, 1); CHECK_EQ_I(dev[1], 0);
    call(0, V90M_MOD_V34); CHECK_EQ_I(status(0)->links, 2);
    CHECK_EQ_I(net[0].mtu, 1400); CHECK_EQ_I(net[0].set, 1);
    CHECK_EQ_I(net[1].mtu, 1500); CHECK_EQ_I(net[1].set, 0);
    hang_up(0); hang_up(1);
    CHECK_EQ_I(net[0].mtu, 1500); CHECK_EQ_I(net[0].set, 2); CHECK_EQ_I(net[1].set, 0);

    /* on a port that may encrypt, MPPE's octets fit on top of 1500 with an MRRU of 1614 and not with 1500 */
    for (i = 0; i < 2; i++) {
        setup(1); C.logins = CFG_LOGIN_PAP | CFG_LOGIN_MSCHAPV2; C.mppe = CFG_MPPE_REQUEST; settings();
        net[0].mtu = srv_call_mtu(&S[0]); CHECK_EQ_I(net[0].mtu, 1496);
        K.mrru = i ? 1500 : PPP_MAX_MRRU; K.pap = 1;
        call(0, V90M_MOD_V34); CHECK_EQ_I(net[0].mtu, i ? 1496 : 1500); CHECK_EQ_I(S[0].dce.ppp.b->cfg.mss_max, i ? 1456 : 1460);
        call(1, V90M_MOD_V34); CHECK_EQ_I(status(1)->links, 2); traffic(0, 0, 20);
        CHECK_EQ_I(net[0].mtu, i ? 1496 : 1500); CHECK_EQ_I(S[0].dce.ppp.b->cfg.mss_max, i ? 1456 : 1460);
        hang_up(0); hang_up(1); CHECK_EQ_I(net[0].mtu, 1496);
    }
}

static void *no_memory(size_t n) { (void)n; return NULL; }
static int kept(void) { return (S[0].dce.ppp.own.mp.kept != NULL) + (S[1].dce.ppp.own.mp.kept != NULL); }

/* The second line needs memory: refused without it, and the first call goes
 * on. It goes back whichever line is the last, and with the line alone. */
static void test_memory(void)
{
    int last;
    setup(1);
    call(0, V90M_MOD_V34); traffic(0, 0, 10); CHECK_EQ_I(kept(), 0);
    S[0].dce.ppp.b->cfg.mp_get = no_memory;
    call(1, V90M_MOD_V34);
    CHECK(L[1].login == 2 && L[1].ended && !L[1].network); CHECK_EQ_I(S[1].ds.ppp_end, PPP_END_MEMORY);
    CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(srv_ip_up(&S[0]), 1);
    hang_up(1); traffic(0, 10, 30); CHECK_EQ_I(swaps, 0);
    S[0].dce.ppp.b->cfg.mp_get = malloc;
    call(1, V90M_MOD_V34); CHECK_EQ_I(status(1)->links, 2); CHECK_EQ_I(kept(), 1); traffic(0, 30, 40);
    hang_up(0); hang_up(1); CHECK_EQ_I(kept(), 0);
    for (last = 0; last < 2; last++) {
        setup(1);
        call(0, V90M_MOD_V34); call(1, V90M_MOD_V34); CHECK_EQ_I(kept(), 1);
        hang_up(!last); CHECK_EQ_I(S[last].dce.ppp.own.mp.kept != NULL, 1); CHECK(S[!last].dce.ppp.own.mp.kept == NULL);
        hang_up(last); CHECK_EQ_I(kept(), 0);
    }
}

static void test_apart(void)
{
    cfg_t v;
    /* one link for the user: the same computer's second line is hung up */
    setup(0); call(0, V90M_MOD_V34); call(1, V90M_MOD_V34);
    CHECK(L[1].login == 2 && L[1].ended && !L[1].network); CHECK_EQ_I(S[1].ds.ppp_end, PPP_END_LINKS);
    CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(srv_ip_up(&S[0]), 1); CHECK_EQ_I(swaps, 0);
    /* another computer, or another user: a connection of its own */
    setup(1); call(0, V90M_MOD_V34); K.disc = 2; call(1, V90M_MOD_V34);
    CHECK(L[1].network && L[1].ip == 0x0a404003u); CHECK_EQ_I(status(1)->links, 1);
    setup(1); call(0, V90M_MOD_V34); K.user = "bob"; call(1, V90M_MOD_V34);
    CHECK(L[1].network && L[1].ip == 0x0a404003u); CHECK_EQ_I(status(1)->links, 1);
    /* off: not offered, and the client's request turned down */
    setup(1);
    C.multilink = 0;
    cfg_for_port(&C, 0, &v); srv_reconfigure(&S[0], &v);
    K.multilink = 0; call(0, V90M_MOD_V34); CHECK_EQ_I(status(0)->multilink, 0); CHECK_EQ_I(status(0)->ip_up, 1);
}

/* an accept's Port-Limit, 0 none, and Framed-IP-Address */
/* the client starts LCP again on line p, and logs in as user */
static void again(int p, const char *user)
{
    static const uint8_t o[] = { 5, 6, 1, 2, 3, 9 };
    K.user = user;
    L[p].asked = L[p].acked = L[p].login = L[p].network = 0; L[p].ip = 0;
    put_cp(p, PPP_PROTO_LCP, PPP_CONF_REQ, 90, o, 6);
    go_ms(8000);
}
static void test_again(void)
{
    int i;
    /* another user on the line that the connection began on: the
     * connection keeps its address, the new one has the other */
    setup(1); call(0, V90M_MOD_V34); call(1, V90M_MOD_V34);
    CHECK_EQ_I(status(0)->links, 2); CHECK_EQ_I(status(0)->peer_ip, 0x0a404002);
    again(0, "bob");
    CHECK_EQ_I(swaps, 1);
    CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(srv_ip_up(&S[0]), 1);
    CHECK_EQ_I(L[0].ip, 0x0a404003); CHECK_EQ_I(status(0)->peer_ip, 0x0a404003);
    CHECK_EQ_I(S[0].cfg.ppp_peer, 0x0a404003); CHECK_EQ_I(dev[0], 1);
    CHECK_EQ_I(status(1)->links, 1); CHECK_EQ_I(srv_ip_up(&S[1]), 1); CHECK_EQ_I(status(1)->peer_ip, 0x0a404002);
    /* a name with other letters than ASCII's has its two lines too */
    setup(1);
    strcpy(C.users[0].name, "j\xc3\xa4n");
    for (i = 0; i < 2; i++) { cfg_t v; cfg_for_port(&C, i, &v); srv_reconfigure(&S[i], &v); }
    K.user = "j\xc3\xa4n"; call(0, V90M_MOD_V34); call(1, V90M_MOD_V34);
    CHECK_EQ_I(status(0)->links, 2);
}

static void accept_says(int links, uint32_t ip)
{
    static const uint8_t a[] = { 8, 6, 0, 0, 0, 0, 62, 6, 0, 0, 0, 0 };
    memcpy(F.extra, a, sizeof a); F.extra_n = links ? 12 : 6;
    F.extra[2] = (uint8_t)(ip >> 24); F.extra[3] = (uint8_t)(ip >> 16); F.extra[4] = (uint8_t)(ip >> 8); F.extra[5] = (uint8_t)ip;
    F.extra[11] = (uint8_t)links;
}
static int same_text(int i, int t, int k, int u)
{
    size_t n, m; const uint8_t *a = radsrv_attr(G.rec[i].p, G.rec[i].n, t, 0, &n), *b = radsrv_attr(G.rec[k].p, G.rec[k].n, u, 0, &m);
    return a && b && n == m && memcmp(a, b, n) == 0;
}

/* the server's Port-Limit says how many lines, and each line has a record
 * of its own: 40 Status-Type, 42 and 43 octets, 44 Session-Id, 50
 * Multi-Session-Id, 51 Link-Count */
static void test_radius(void)
{
    static const radsrv_user_t u[] = { { "alice", "pw" } };
    long long up, down;
    F.secret = G.secret = "testing123"; F.users = u; F.n_users = 1;
    CHECK_EQ_I(radsrv_open(&F), 0); G.fd = radsrv_socket(&G.port); CHECK(G.fd >= 0);
    accept_says(2, 0x0a404002u);
    setup(0); call(0, V90M_MOD_V34); call(1, V90M_MOD_V34);
    CHECK_EQ_I(status(0)->links, 2); CHECK_EQ_I(status(1)->links, 2);
    CHECK_EQ_I(G.seen, 2); CHECK_EQ_I(radacct_num(&G, 0, 40), 1); CHECK_EQ_I(radacct_num(&G, 1, 40), 1);
    CHECK(same_text(0, 50, 0, 44) && same_text(1, 50, 0, 44) && !same_text(1, 44, 0, 44));
    CHECK_EQ_I(radacct_num(&G, 0, 51), 1); CHECK_EQ_I(radacct_num(&G, 1, 51), 2); CHECK_EQ_I(radacct_num(&G, 1, 8), 0x0a404002);
    traffic(0, 0, 40);
    hang_up(0); traffic(1, 40, 50); hang_up(1);
    CHECK_EQ_I(G.seen, 4); CHECK_EQ_I(radacct_num(&G, 2, 40), 2); CHECK_EQ_I(radacct_num(&G, 3, 40), 2);
    CHECK(same_text(2, 50, 0, 44) && same_text(3, 50, 0, 44) && same_text(2, 44, 0, 44) && same_text(3, 44, 1, 44));
    CHECK_EQ_I(radacct_num(&G, 2, 51), 2); CHECK_EQ_I(radacct_num(&G, 3, 51), 2);
    up = radacct_num(&G, 2, 42); down = radacct_num(&G, 2, 43);
    printf("  octets: line 1 %lld in, %lld out; line 2 %lld in, %lld out\n", up, down, radacct_num(&G, 3, 42), radacct_num(&G, 3, 43));
    CHECK(up > 10000 && down > 10000 && up < 100000 && down < 100000 && radacct_num(&G, 3, 42) > 10000 && radacct_num(&G, 3, 43) > 10000 &&
          radacct_num(&G, 3, 42) < 100000 && radacct_num(&G, 3, 43) < 100000);
    /* the packets of the connection, each once: on the line that it was on */
    CHECK_EQ_I(radacct_num(&G, 2, 47), 40); CHECK_EQ_I(radacct_num(&G, 2, 48), 40);
    CHECK_EQ_I(radacct_num(&G, 3, 47), 10); CHECK_EQ_I(radacct_num(&G, 3, 48), 10);
    /* without a Port-Limit one link, whatever address the accept has */
    accept_says(0, 0xfffffffeu);
    setup(0); call(0, V90M_MOD_V34); call(1, V90M_MOD_V34);
    CHECK(L[1].login == 2 && L[1].ended); CHECK_EQ_I(S[1].ds.ppp_end, PPP_END_LINKS); CHECK_EQ_I(status(0)->links, 1);
    /* another computer cannot have the address of the first */
    accept_says(2, 0x0a404002u);
    setup(0); call(0, V90M_MOD_V34); K.disc = 2; call(1, V90M_MOD_V34);
    CHECK(L[1].login != 2); CHECK_EQ_I(status(0)->links, 1);
    /* the lines that an accept allowed are that login's: the next one in the
     * call is a user of the table, who has one */
    accept_says(2, 0xfffffffeu);
    setup(0); K.user = "carol"; call(0, V90M_MOD_V34); K.user = "alice"; call(1, V90M_MOD_V34);
    CHECK_EQ_I(srv_login_how(&S[0]), ST_LOGIN_REJECT_LOCAL_OK); CHECK_EQ_I(srv_login_how(&S[1]), ST_LOGIN_RADIUS_OK);
    CHECK_EQ_I(status(1)->links, 1);
    again(1, "carol");
    CHECK_EQ_I(srv_login_how(&S[1]), ST_LOGIN_REJECT_LOCAL_OK);
    CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(S[1].ds.ppp_end, PPP_END_LINKS);
    radsvc_stop();
}

/* new settings for both ports and the services */
static void settings(void)
{
    int i;
    for (i = 0; i < 2; i++) { cfg_t v; cfg_for_port(&C, i, &v); srv_reconfigure(&S[i], &v); }
    callsvc_apply(&C); callback_apply();
}
/* the client sends a BAP request on line p and waits for what comes back */
static int ask(int p, int type, int id, const char *o, size_t n)
{
    int i, was = B.n;
    B.p[4] = 0xff;
    put_cp(p, PPP_PROTO_BAP, (uint8_t)type, (uint8_t)id, (const uint8_t *)o, n);
    for (i = 0; i < 300 && B.n == was; i++) go();
    CHECK(B.n == was + 1 && B.p[0] == type + 1 && B.p[1] == id);
    return B.p[4];
}
#define LINK "\x01\x05\x00\x38\x04"
static void first_line(void)
{
    K.bap = 1; call(0, V90M_MOD_V34); go_ms(1000);
    CHECK(L[0].login == 2 && B.open); CHECK_EQ_I(status(0)->links, 1);
}

/* the client asks before its second modem dials */
static void test_call_request(void)
{
    static const uint8_t same[] = { PPP_BAP_ACK, 2, 8, 1, 3, 1, 2, 3, '3' }, own[] = { PPP_BAP_ACK, 2, 14, 1, 3, 7, 2, 9, '5', '5', '5', '0', '1', '9', '9' };
    /* a port that takes any number: the one the client has dialled */
    setup(1); C.call_on = 1; settings(); callsvc_line(1, 1, 0); first_line();
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_ACK); CHECK(!memcmp(B.p + 4, same, sizeof same));
    CHECK(!strcmp(said, "1:Call-Request of \"alice\" for line 2: Ack, the number dialled on line 1"));
    /* our own calls stay away until it has come */
    CHECK(callsvc_cannot(1) && strstr(callsvc_cannot(1), "waits")); CHECK_EQ_I(S[1].status.ml_wait, 1);
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_ACK);
    call(1, V90M_MOD_V34); CHECK_EQ_I(status(0)->links, 2); traffic(0, 0, 20);
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 2, LINK, 5), PPP_BAP_FULL_NAK);
    CHECK_EQ_I(ask(0, PPP_BAP_LINK_DROP, 3, "\x05\x04\x00\x02", 4), PPP_BAP_ACK);
    hang_up(1); CHECK_EQ_I(status(0)->links, 1); CHECK(callsvc_cannot(1) == NULL); CHECK_EQ_I(S[1].status.ml_wait, 0);
    /* nobody comes: the line is free again after a minute, and with the call */
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 4, LINK "\x03\x02", 7), PPP_BAP_ACK); CHECK_EQ_I(B.p[3], 5);
    CHECK(callsvc_cannot(1) != NULL); go_ms(58000); CHECK(callsvc_cannot(1) != NULL); go_ms(3000); CHECK(callsvc_cannot(1) == NULL);
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 5, LINK, 5), PPP_BAP_ACK); CHECK(callsvc_cannot(1) != NULL);
    hang_up(0); CHECK(callsvc_cannot(1) == NULL);

    /* the other port has a number of its own, longer or shorter than the one dialled */
    setup(1); strcpy(C.port2.line_number, "5550199"); settings(); first_line();
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_ACK); CHECK(!memcmp(B.p + 4, own, sizeof own));
    CHECK(!strcmp(said, "1:Call-Request of \"alice\" for line 2: Ack, number 5550199"));
    setup(1); strcpy(C.port2.line_number, "19995550199"); settings(); first_line();
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_NAK); CHECK_EQ_I(B.p[3], 5);
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 2, LINK "\x03\x02", 7), PPP_BAP_ACK);

    /* the number is a board's there, or the line is in use, or not for PPP */
    setup(1); strcpy(C.services[0].number, "5550123"); C.services[0].mode = CFG_SVC_RAW; strcpy(C.services[0].host, "10.0.0.9"); C.services[0].port = 23; C.n_services = 1; settings();
    CHECK_EQ_I(srv_takes_login(&S[1], "5550123"), 0); CHECK_EQ_I(srv_takes_login(&S[1], "5550124"), 1);
    setup(1); first_line(); P[1].off = 1; go_ms(300);
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_NAK); CHECK(!strcmp(said, "1:Call-Request of \"alice\" for line 2: Nak, the line is in use"));
    P[1].off = 0;
    setup(1); C.port2.service = CFG_SERVICE_DREAMCAST; settings(); first_line();
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_NAK);
    /* a user who must be called back */
    setup(1); first_line(); C.callback = 1; C.users[0].back = CFG_BACK_REQUIRED; settings();
    CHECK_EQ_I(ask(0, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_REJ); CHECK(callsvc_cannot(1) == NULL || !strstr(callsvc_cannot(1), "waits"));
    /* a user with one line, and a client without option 23 */
    setup(0); K.bap = 1; call(0, V90M_MOD_V34); go_ms(1000); CHECK(L[0].login == 2 && !B.open);
}

static int rings(int p, int ms)
{
    for (rung[p] = 0; ms > 0 && !rung[p]; ms -= 10) go();
    return rung[p] > 0;
}
static void two_numbers(void)
{
    C.call_on = 1; strcpy(C.call_number[0], "5550101"); strcpy(C.call_number[1], "5550102"); settings();
    callsvc_line(0, 1, 0); callsvc_line(1, 1, 0);
}
/* the first link up and a call to line 2 asked for */
#define AT "\x02\x0c\x01\x03\x07\x02\x07" "50102"
static void call_me(int id)
{
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, id, LINK AT, 5 + 12), PPP_BAP_ACK); CHECK_EQ_I(B.p[3], 5);
}

/* the client asks to be called on its second line */
static void test_callback_request(void)
{
    const st_call_t *h;
    int i;
    setup(1); two_numbers(); first_line(); B.status = -1;
    call_me(1); CHECK(!strcmp(said, "1:Callback-Request of \"alice\" for line 2: Ack, at 50102"));
    CHECK(rings(1, 3000));
    /* the request again does not ring twice, another one has to wait */
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, 1, LINK AT, 17), PPP_BAP_ACK);
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, 2, LINK AT, 17), PPP_BAP_NAK); CHECK_EQ_I(ask(0, PPP_BAP_CALL, 3, LINK, 5), PPP_BAP_NAK);
    client_answer(1, V90M_MOD_V34);
    for (i = 0; i < 4000 && B.status < 0; i++) go();
    CHECK_EQ_I(B.status, 0); CHECK_EQ_I(status(0)->links, 2); CHECK(!L[1].network);
    CHECK(!strcmp(said, "2:second line for the client on line 1: joined"));
    traffic(0, 0, 30); CHECK(L[1].frags > 0);
    /* the first line goes and comes back the same way */
    hang_up(0); CHECK_EQ_I(status(1)->links, 1); traffic(1, 30, 40);
    CHECK_EQ_I(ask(1, PPP_BAP_CALLBACK, 9, LINK, 5), PPP_BAP_ACK); CHECK(rings(0, 3000)); B.status = -1;
    client_answer(0, V90M_MOD_V34);
    for (i = 0; i < 4000 && B.status < 0; i++) go();
    CHECK_EQ_I(B.status, 0); CHECK_EQ_I(status(1)->links, 2);
    hang_up(1); hang_up(0);
    h = status_call(&S[1].status, 0);
    CHECK(h && h->outgoing && h->source == ST_SRC_BAP && !strcmp(h->back_user, "alice") && h->ml_line == 1);

    /* nobody answers */
    setup(1); two_numbers(); C.call_rings = 2; settings(); first_line(); B.status = -1;
    call_me(1); go_ms(20000); CHECK_EQ_I(B.status, 19); CHECK_EQ_I(status(0)->links, 1);
    CHECK(!strcmp(said, "2:second line for the client on line 1: no answer"));
    /* the first call ends while the second line rings */
    call_me(2); CHECK(rings(1, 3000)); hang_up(0); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    /* five calls in ten minutes */
    setup(1); two_numbers(); C.call_rings = 1; settings(); first_line();
    for (i = 1; i <= 5; i++) { call_me(i); go_ms(8000); }
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, 6, LINK AT, 17), PPP_BAP_NAK); CHECK(strstr(said, "too many calls"));

    /* who answers is another user, or another computer: hung up */
    for (i = 0; i < 2; i++) {
        int k;
        setup(1); two_numbers(); first_line(); B.status = -1; call_me(1); CHECK(rings(1, 3000));
        if (i) K.disc = 2; else K.user = "bob";
        client_answer(1, V90M_MOD_V34);
        for (k = 0; k < 4000 && B.status < 0; k++) go();
        CHECK_EQ_I(B.status, 255); CHECK_EQ_I(srv_ip_up(&S[1]), 0); CHECK_EQ_I(status(0)->links, 1); CHECK_EQ_I(srv_ip_up(&S[0]), 1);
        CHECK(!strcmp(said, "2:second line for the client on line 1: answered, but did not join"));
    }

    /* never: calling off, a number that has to be the line's and is not */
    setup(1); two_numbers(); C.call_on = 0; settings(); first_line();
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, 1, LINK AT, 17), PPP_BAP_REJ);
    setup(1); two_numbers(); C.callback_number = CFG_BACKNUM_MATCH; settings(); first_line();
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, 1, LINK "\x02\x08\x01\x03\x01\x02\x03" "3", 13), PPP_BAP_REJ);
    CHECK_EQ_I(ask(0, PPP_BAP_CALLBACK, 2, LINK "\x02\x08\x01\x03\x01\x02\x03" "3" AT, 25), PPP_BAP_ACK);
}

/* the client on line p asks to be called on its other line at number */
static int ask_at(int p, int id, const char *number)
{
    char o[40] = LINK "\x02\x00\x01\x03\x07\x02";
    const size_t n = strlen(number);
    o[6] = (char)(7 + n); o[11] = (char)(2 + n); memcpy(o + 12, number, n);
    return ask(p, PPP_BAP_CALLBACK, id, o, 12 + n);
}
static void bap_on(int p, const char *user)
{
    K.user = user; K.bap = 1; memset(&B, 0, sizeof B);
    call(p, V90M_MOD_V34); go_ms(1000); CHECK(L[p].login == 2 && B.open);
}
static void more_numbers(int which)
{
    setup(1); two_numbers(); C.callback_number = which;
    strcpy(C.call_also[0][0], "5550191"); strcpy(C.call_also[1][0], "18005550199"); strcpy(C.call_also[1][1], "5550198"); settings();
}
/* each line has further numbers, and the client's has to be one of its other line's */
static void test_further_numbers(void)
{
    static const struct { const char *number; int fits[2]; } T[] = {
        { "5550101", { 1, 0 } }, { "5550191", { 1, 0 } }, { "555-0191", { 1, 0 } }, { "191", { 1, 0 } }, { "5550102", { 0, 1 } }, { "50102", { 0, 1 } },
        { "18005550199", { 0, 1 } }, { "0199", { 0, 1 } }, { "5550198", { 0, 1 } }, { "3", { 0, 0 } }, { "95550102", { 0, 0 } }, { "", { 0, 0 } } };
    static const int which[] = { CFG_BACKNUM_MATCH, CFG_BACKNUM_LINE };
    unsigned i, k;
    int p;
    for (k = 0; k < 2; k++) {
        more_numbers(which[k]);
        for (i = 0; i < sizeof T / sizeof *T; i++) for (p = 0; p < 2; p++) CHECK_EQ_I(callback_fits(p, T[i].number), T[i].fits[p]);
        for (p = 0; p < 2; p++) {
            more_numbers(which[k]); bap_on(p, "alice");
            CHECK_EQ_I(ask_at(p, 1, p ? "5550102" : "5550191"), PPP_BAP_REJ); CHECK(strstr(said, "the number is not the line's"));
            CHECK_EQ_I(ask_at(p, 2, p ? "5550191" : "5550199"), PPP_BAP_ACK); CHECK(rings(!p, 3000));
        }
    }
    more_numbers(CFG_BACKNUM_SHOW);
    for (i = 0; i < sizeof T / sizeof *T; i++) CHECK(callback_fits(0, T[i].number) && callback_fits(1, T[i].number));
}

/* a callback that was agreed on line p and calls the other one keeps that line, and not its own */
static void test_line_awaited(void)
{
    int p, i;
    for (p = 0; p < 2; p++) {
        more_numbers(CFG_BACKNUM_LINE); C.callback = 1; C.callback_wait = 200; C.users[0].back = CFG_BACK_OPTIONAL; settings();
        K.back = p ? "5550191" : "5550198"; client_dial(p, V90M_MOD_V34, "5550123");
        for (i = 0; i < 6000 && !L[p].ended; i++) go();
        CHECK(L[p].login == 2 && L[p].ended && !L[p].network); hang_up(p); K.back = NULL;
        CHECK_EQ_I(callback_waits(!p), 1); CHECK_EQ_I(callback_waits(p), 0);
        bap_on(p, "bob");
        CHECK_EQ_I(ask(p, PPP_BAP_CALL, 1, LINK, 5), PPP_BAP_NAK); CHECK(strstr(said, "Nak, the line waits for a callback"));
        CHECK_EQ_I(ask_at(p, 2, p ? "5550101" : "5550102"), PPP_BAP_NAK); CHECK(strstr(said, "Nak, the line waits for a callback"));
        hang_up(p); bap_on(!p, "bob");
        CHECK_EQ_I(ask(!p, PPP_BAP_CALL, 3, LINK, 5), PPP_BAP_ACK);
        hang_up(!p); CHECK_EQ_I(callback_cancel(!p), 1); CHECK_EQ_I(callback_waits(!p), 0);
    }
}

int main(void)
{
    test_join(V90M_MOD_V34, V90M_MOD_V34);
    test_join(V90M_MOD_V34, V90M_MOD_V32BIS);
    test_mtu();
    test_memory();
    test_apart();
    test_again();
    test_call_request();
    test_callback_request();
    test_further_numbers();
    test_line_awaited();
    test_radius();
    F.port = 0; setup(0);
    T_REPORT("test_multilink");
}
