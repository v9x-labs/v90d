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

static srv_t S[2];
static cfg_t C;
int n_ports = 2, loop_changed;
uint32_t loop_ms;
static wake_t W;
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

static void go(void)
{
    int p, k;
    for (p = 0; p < 2; p++) {
        for (k = 0; k < 80; k++) {
            client_sample(p);
            P[p].hear = v90m_g711_decode(0, srv_tick_lin(&S[p], P[p].off, P[p].off ? P[p].say : 0));
        }
        client_block(p);
    }
    loop_ms += 10;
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
    C.multilink = 1; C.auth = CFG_AUTH_LOGIN; C.logins = CFG_LOGIN_PAP; C.v42 = 0; C.deflate = C.mppc = C.bsd = 0;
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

/* The device of the connection has the client's MRRU from the first line on
 * and until the last one is gone, whichever that is. */
static void test_mtu(void)
{
    uint8_t p[1500];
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

int main(void)
{
    test_join(V90M_MOD_V34, V90M_MOD_V34);
    test_join(V90M_MOD_V34, V90M_MOD_V32BIS);
    test_mtu();
    test_memory();
    test_apart();
    test_again();
    test_radius();
    F.port = 0; setup(0);
    T_REPORT("test_multilink");
}
