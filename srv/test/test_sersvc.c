/* A phone port as a modem on a serial port (sersvc.h): a computer on a TCP
 * connection of its own and a simulated caller on the phone line, with the
 * whole server between them. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <linux/filter.h>
#include <math.h>
#include <net/if.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/wait.h>

/* a filter on a TCP socket takes CAP_NET_ADMIN on newer kernels. Without it
 * the filter is left out: comhost_allows alone decides then */
static int may_filter;
static int set_opt(int fd, int level, int opt, const void *v, socklen_t n)
{
    if (level == SOL_SOCKET && opt == SO_ATTACH_FILTER && !may_filter) return 0;
    return setsockopt(fd, level, opt, v, n);
}
#define setsockopt set_opt
#include "../comhost.c"
#include "../sersvc.c"
#undef setsockopt
#include "test.h"
#include "waketest.h"
#include "caller.h"
#include "channel.h"
#include "mnpcaller.h"
#include "v90modem.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define FS 8000

/* the little of main.c that these use */
srv_t S[PORTS];
int n_ports = PORTS;
const char *lan_if = "lo";
static int n_lost;
void logf_(int level, const char *fmt, ...)
{
    char m[200];
    va_list ap;
    (void)level;
    va_start(ap, fmt); vsnprintf(m, sizeof m, fmt, ap); va_end(ap);
    n_lost += strstr(m, "octets lost") != NULL;
    printf("    log: %s\n", m);
}

/* the phone line of port 1 */
static caller_t C;
static channel_t CH;
static int hook, modem_on;
static mnpcaller_t M;
static int mnp_on;
static uint8_t s_tx = 0xFF;
static double c_tx;
static uint32_t now_ms;
static wake_t w_ser, w_call;
static long sub;
static uint8_t cli[4096]; static size_t cli_n;
static uint8_t cli_say[4096]; static size_t cli_say_n, cli_say_at;

/* the computer */
static int host = -1, reading = 1;
static char got[65536]; static size_t got_n;
static int ri, dcd, ri_seen;

static void raw_out(void *ctx, const uint8_t *oct, size_t n)
{
    uint32_t a; int on;
    if (srv_link(ctx, &a, &on) == SRV_LINK_HOST) sersvc_from_modem(ctx, oct, n);
}
static void ip_out(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }
static void cli_rx(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    if (cli_n + n < sizeof cli) { memcpy(cli + cli_n, b, n); cli_n += n; cli[cli_n] = 0; }
}
static size_t cli_tx(void *ctx, uint8_t *b, size_t max)
{
    size_t n = cli_say_n - cli_say_at;
    (void)ctx;
    if (n > max) n = max;
    memcpy(b, cli_say + cli_say_at, n); cli_say_at += n;
    return n;
}

/* what the box sent: the data into got[], the modem state into dcd and ri */
static void host_read(int fd)
{
    static uint8_t b[4096], sb[8];
    static int st, sn;
    ssize_t n, i;
    while ((n = recv(fd, b, sizeof b, MSG_DONTWAIT)) > 0)
        for (i = 0; i < n; i++) {
            uint8_t c = b[i];
            switch (st) {
            case 0: if (c == TN_IAC) st = 1; else if (got_n + 1 < sizeof got) { got[got_n++] = (char)c; got[got_n] = 0; } break;
            case 1: if (c == TN_SB) { st = 3; sn = 0; } else if (c == TN_IAC) { got[got_n++] = (char)c; st = 0; } else st = 2; break;
            case 2: st = 0; break;
            case 3: if (c == TN_IAC) st = 4; else if (sn < 8) sb[sn++] = c; break;
            default:
                st = c == TN_SE ? 0 : 3;
                if (!st && sn == 3 && sb[0] == TN_COMPORT && sb[1] == 107) {
                    dcd = !!(sb[2] & RFC2217_MS_DCD); ri = !!(sb[2] & RFC2217_MS_RI); ri_seen |= ri;
                }
            }
        }
}

/* a modem on a phone port that is called: port, or -1 for none; it is joined
 * to the box's codewords without a line between */
static struct { int port; v90m_t *m; v90m_async_t *a; int16_t hear, say; } A = { -1, NULL, NULL, 0, 0 };
static int  a_get(void *u) { return v90m_async_getbit(u); }
static void a_put(void *u, int b) { v90m_async_putbit(u, b); }
static int a_v90;                       /* the modem that answers: V.90, as the analogue modem */
static void answers(int port)
{
    v90m_cfg c; int err;
    A.a = v90m_async_create(&err);
    v90m_cfg_default(&c);
    c.role = V90M_ROLE_ANSWER; c.modulations = a_v90 ? V90M_MOD_V90 | V90M_MOD_V34 | V90M_MOD_V22 : V90M_MOD_V32BIS | V90M_MOD_V22;
    c.getbit = a_get; c.putbit = a_put; c.user = A.a;
    A.m = v90m_create(&c, &err);
    CHECK(A.m && A.a);
    if (a_v90) CHECK_EQ_I(v90m_set_v90_sides(A.m, V90M_V90_ANALOG), V90M_OK);
    A.hear = A.say = 0; A.port = port;
}
static void a_hangs_up(void)
{
    A.port = -1;
    if (A.m) v90m_destroy(A.m);
    if (A.a) v90m_async_destroy(A.a);
    A.m = NULL; A.a = NULL;
}
static void port_tick(int k, int off, uint8_t rx, uint8_t *tx)
{
    if (A.port == k) {
        v90m_process_linear(A.m, &A.hear, &A.say, 1);
        off = 1; rx = v90m_g711_encode(0, A.say);
    }
    *tx = srv_tick(&S[k], off, rx);
    if (A.port == k) A.hear = v90m_g711_decode(0, *tx);
}

static void step(double tone)
{
    uint8_t other;
    double crx; uint8_t rx; int16_t x;
    channel_tick(&CH, s_tx, hook ? c_tx : 0.0, &crx, &rx);
    port_tick(0, hook, hook ? rx : 0xFF, &s_tx);
    port_tick(1, 0, 0xFF, &other);
    x = (int16_t)lround(crx);
    c_tx = modem_on ? caller_tick_pcm(&C, x, s_tx) : tone;
    if (mnp_on && sub % 8 == 0) mnpcaller_tick(&M);
    if (++sub % 80) return;
    now_ms += 10;
    if (wake_step(&w_ser, sersvc_wait, now_ms)) sersvc_poll(now_ms);
    if (wake_step(&w_call, callsvc_wait, now_ms)) callsvc_poll(now_ms);
    if (host >= 0 && reading) host_read(host);
}
static void run_ms(int ms) { long i; for (i = 0; i < (long)ms * 8; i++) step(0); }
/* until the computer has seen this text */
static int see(const char *text, int ms)
{
    for (; ms > 0; ms -= 10) { if (strstr(got, text)) return 1; run_ms(10); }
    return 0;
}
static void clear(void) { got_n = 0; got[0] = 0; }
static void type(const char *s)
{
    clear();
    CHECK_EQ_I(send(host, s, strlen(s), MSG_NOSIGNAL), strlen(s));
}

static void dial(const char *num)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double rowf[4] = { 697, 770, 852, 941 }, colf[4] = { 1209, 1336, 1477, 1633 };
    hook = 1; run_ms(400);
    for (; *num; num++) {
        int idx = (int)(strchr(keys, *num) - keys), i;
        for (i = 0; i < 70 * 8; i++)
            step(2500 * sin(2 * M_PI * rowf[idx / 4] * i / FS) + 2500 * sin(2 * M_PI * colf[idx % 4] * i / FS));
        run_ms(70);
    }
}
static void hang_up(void)
{
    if (modem_on) caller_hangup(&C);
    modem_on = mnp_on = 0; hook = 0; c_tx = 0;
    run_ms(800);
}
static void caller_modem(int v90)
{
    caller_cfg_t cc;
    caller_cfg_default(&cc);
    cc.v90 = v90; cc.raw_rx = cli_rx; cc.raw_tx = cli_tx;
    cli_n = cli_say_n = cli_say_at = 0;
    caller_init(&C, &cc);
    modem_on = 1;
}

static uint16_t tcp_port;
static uint32_t src_ip = INADDR_LOOPBACK;    /* the computer's own address */
static int dial_in(uint16_t port)
{
    struct sockaddr_in sa;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(src_ip);
    CHECK(bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0);
    sa.sin_port = htons(port); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0);
    return fd;
}
static int filter_works(void)
{
    struct sock_filter all = BPF_STMT(BPF_RET | BPF_K, 0xFFFFFFFFu);
    struct sock_fprog prog = { 1, &all };
    int fd = socket(AF_INET, SOCK_STREAM, 0), r = setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof prog);
    close(fd);
    return r == 0;
}
/* a user and network namespace of its own, with its loopback up */
static int own_net(void)
{
    struct ifreq r;
    int fd, ok;
    if (unshare(CLONE_NEWUSER | CLONE_NEWNET) < 0) return 0;
    memset(&r, 0, sizeof r);
    strcpy(r.ifr_name, "lo"); r.ifr_flags = IFF_UP;
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    ok = ioctl(fd, SIOCSIFFLAGS, &r) == 0;
    close(fd);
    return ok;
}
/* Where this user may set no filter: in a namespace of its own it may. Some
 * systems (Ubuntu with AppArmor) let it make one and then give it no rights
 * there, not even to a loopback, and there is no way back out: a child
 * tries first. */
static void private_net(void)
{
    int st = 1;
    pid_t pid;
    if ((may_filter = filter_works())) return;
    fflush(stdout);
    if ((pid = fork()) == 0) _exit(!own_net());
    if (pid < 0 || waitpid(pid, &st, 0) != pid || st) { printf("  no filter on a socket here: without it\n"); return; }
    CHECK(own_net());
    may_filter = filter_works();
}
/* a computer whose SYN gets neither an answer nor a reset */
static int no_answer(uint32_t ip)
{
    struct sockaddr_in sa;
    struct tcp_info ti;
    socklen_t n = sizeof ti;
    int r, fd;
    if (!may_filter) return 1;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    memset(&sa, 0, sizeof sa); memset(&ti, 0, sizeof ti);
    sa.sin_family = AF_INET; sa.sin_addr.s_addr = htonl(ip);
    CHECK(bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0);
    sa.sin_port = htons(tcp_port); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    r = connect(fd, (struct sockaddr *)&sa, sizeof sa) < 0 && errno == EINPROGRESS;
    usleep(20000); run_ms(50);
    r = r && getsockopt(fd, IPPROTO_TCP, TCP_INFO, &ti, &n) == 0 && ti.tcpi_state == TCP_SYN_SENT;
    close(fd);
    return r && P[0].h.fd < 0;
}
/* a computer that takes the com port option and is binary, as a serial port driver is */
static void host_on(void)
{
    static const uint8_t will[] = { TN_IAC, TN_WILL, TN_COMPORT, TN_IAC, TN_WILL, TN_BINARY, TN_IAC, TN_DO, TN_BINARY };
    host = dial_in(tcp_port);
    dcd = ri = ri_seen = 0;
    CHECK_EQ_I(send(host, will, sizeof will, 0), sizeof will);
    run_ms(50);
    clear();
}
static void host_off(void) { close(host); host = -1; run_ms(50); }
static int link_kind(void) { uint32_t a; int on; return srv_link(&S[0], &a, &on); }

static void test_commands(void)
{
    char b[64]; int two; ssize_t n;
    printf("  commands:\n");
    host_on();
    type("AT\r"); CHECK(see("OK", 100));
    type("ATI3\r"); CHECK(see("phone port", 100));
    type("ATDT5551234\r"); CHECK(see("ERROR", 100));
    type("AT+MS?\r"); CHECK(see("+MS: V92,", 100));      /* all the port's settings allow */
    type("ATA\r"); CHECK(see("NO CARRIER", 100));
    type("ATS0=1\r"); CHECK(see("OK", 100));
    /* a second computer is told so and closed */
    two = dial_in(tcp_port);
    run_ms(50);
    n = recv(two, b, sizeof b - 1, 0); b[n > 0 ? n : 0] = 0;
    CHECK(strstr(b, "in use") != NULL);
    CHECK_EQ_I(recv(two, b, sizeof b, 0), 0);
    close(two);
    host_off();
    /* the next one has the settings as they were, or as &W left them */
    host_on();
    type("ATS0?\r"); CHECK(see("000", 100));
    type("ATS7=77&W\r"); CHECK(see("OK", 100));
    host_off();
    host_on();
    type("ATS7?\r"); CHECK(see("077", 100));
    type("AT&F&W\r"); CHECK(see("OK", 100));
    host_off();
}

/* serial_allow, and what the status page is told */
static void test_allowed(void)
{
    const st_serial_t *s = &S[0].status.serial;
    static const uint8_t line[] = { TN_IAC, TN_SB, TN_COMPORT, 1, 0, 0, 0x25, 0x80, TN_IAC, TN_SE,
                                    TN_IAC, TN_SB, TN_COMPORT, 2, 7, TN_IAC, TN_SE };
    cfg_t c = S[0].cfg;
    int i, on = 1;
    printf("  the allowed computer, and the status:\n");
    c.serial_port = tcp_port; c.port2.serial_port = tcp_port + 1;
    run_ms(50);
    CHECK_EQ_I(s->state, ST_SER_LISTENING); CHECK_EQ_I(s->tcp_port, tcp_port);
    host_on();
    CHECK_EQ_I(send(host, line, sizeof line, 0), sizeof line);
    type("AT\r"); CHECK(see("OK", 100));
    run_ms(20);
    CHECK_EQ_I(s->state, ST_SER_CONNECTED); CHECK_EQ_I(s->host, INADDR_LOOPBACK);
    CHECK_EQ_I(s->baud, 9600); CHECK_EQ_I(s->data_bits, 7); CHECK_EQ_I(s->from_host, 3);
    CHECK_EQ_I(s->to_host, 10); CHECK_EQ_I(s->mode, 0); CHECK_EQ_I(s->dtr, 1); CHECK_EQ_I(s->dcd, 0);
    run_ms(3000);
    CHECK(s->since_s >= 3 && s->since_s <= 4);
    /* another subnet alone: this computer is dropped, as it has no call, and refused */
    c.serial_allow[0].addr = 0x7F000002; c.serial_allow[0].mask = 0xFFFFFFFEu;
    sersvc_apply(&c);
    run_ms(50);
    CHECK_EQ_I(s->state, ST_SER_LISTENING);
    host_off();
    /* 127.0.0.2 and .3 are in it, 127.0.0.1 is not */
    src_ip = 0x7F000003; host_on(); type("AT\r"); CHECK(see("OK", 100)); CHECK_EQ_I(s->host, 0x7F000003); host_off();
    src_ip = INADDR_LOOPBACK;
    CHECK(no_answer(INADDR_LOOPBACK)); CHECK(no_answer(0x7F000004));
    c.serial_allow[1].addr = INADDR_LOOPBACK; c.serial_allow[1].mask = 0xFFFFFFFFu;
    sersvc_apply(&c);
    host_on(); type("AT\r"); CHECK(see("OK", 100)); host_off();
    /* 16 entries: each of them, and not the addresses beside them */
    for (i = 0; i < CFG_NETS_MAX; i++) { c.serial_allow[i].addr = 0x7F00000A + (uint32_t)i; c.serial_allow[i].mask = 0xFFFFFFFFu; }
    sersvc_apply(&c);
    for (i = 0; i < CFG_NETS_MAX; i++) { src_ip = 0x7F00000A + (uint32_t)i; host_on(); CHECK_EQ_I(s->host, src_ip); host_off(); }
    src_ip = INADDR_LOOPBACK;
    CHECK(no_answer(0x7F000009)); CHECK(no_answer(0x7F00000A + CFG_NETS_MAX));
    /* a filter that cannot be changed: the listener is closed, and opened anew */
    if (may_filter) CHECK(setsockopt(P[0].tcp.fd, SOL_SOCKET, SO_LOCK_FILTER, &on, sizeof on) == 0);
    memset(c.serial_allow, 0, sizeof c.serial_allow);
    c.serial_allow[0].addr = 0x7F000005; c.serial_allow[0].mask = 0xFFFFFFFFu;
    sersvc_apply(&c);
    if (may_filter) CHECK(P[0].tcp.fd < 0 && P[1].tcp.fd >= 0);
    run_ms(50);
    CHECK(P[0].tcp.fd >= 0); CHECK(no_answer(INADDR_LOOPBACK));
    src_ip = 0x7F000005; host_on(); CHECK_EQ_I(s->host, src_ip); host_off(); src_ip = INADDR_LOOPBACK;
    /* an empty list is the subnet of the LAN interface (lo here: 127.0.0.0/8) */
    memset(c.serial_allow, 0, sizeof c.serial_allow);
    sersvc_apply(&c);
    CHECK_EQ_I(comhost_allows(c.serial_allow, 0x7F010203), 1); CHECK_EQ_I(comhost_allows(c.serial_allow, 0x08080808), 0);
    /* the interface loses its address: nobody, and who is there without a call goes */
    host_on(); run_ms(1500); CHECK_EQ_I(s->state, ST_SER_CONNECTED);
    lan_if = "none0"; sersvc_address(); run_ms(50);
    CHECK_EQ_I(s->state, ST_SER_LISTENING);
    CHECK_EQ_I(comhost_allows(c.serial_allow, INADDR_LOOPBACK), 0);
    host_off();
    CHECK(no_answer(INADDR_LOOPBACK));
    /* and has one again */
    lan_if = "lo"; sersvc_address(); run_ms(50);
    host_on(); CHECK_EQ_I(s->state, ST_SER_CONNECTED); host_off();
}

/* a purge takes the data of a queue and leaves telnet's commands whole, also
 * when the queue begins inside one */
static void test_purge(void)
{
    static uint8_t q[64];
    static comhost_t h;
    static const uint8_t in[] = { 'a', 255, 255, 'b', 255, 250, 44, 107, 255, 255, 255, 240, 'c', 255, 253, 1, 'd' },
                         cmds[] = { 255, 250, 44, 107, 255, 255, 255, 240, 255, 253, 1 };
    size_t k, i;
    printf("  purge:\n");
    for (k = 0; k < sizeof in; k++) {
        int st = 0;
        memset(&h, 0, sizeof h); h.q = q; h.cap = sizeof q;
        for (i = 0; i < k; i++) (void)skip(&st, in[i]);
        h.cut = st; h.n = sizeof in - k; memcpy(q, in + k, h.n);
        drop_data(&h);
        for (i = 0; i < h.n; i++) (void)skip(&st, q[i]);
        CHECK_EQ_I(st, 0);
        if (k == 0) CHECK(h.n == sizeof cmds && memcmp(q, cmds, sizeof cmds) == 0);
    }
}

/* the computer's commands take from the port's settings: V.22bis alone, no
 * error control, in a call from a modem that could do more */
static void test_narrowed(void)
{
    static int slot;
    cfg_t c = S[0].cfg, was = c;
    printf("  +MS=V22B, no error control:\n");
    /* x2 is on: a call that may use it takes the one place for such a call,
     * and gives it back where the computer's settings leave x2 out */
    c.x2 = 1; srv_reconfigure(&S[0], &c); srv_set_heavy_slot(&S[0], &slot);
    host_on();
    type("AT+MS=V22B;+ES=1,0,1;+MR=1;+ER=1;+DR=1\r"); CHECK(see("OK", 100));
    dial("5551234");
    CHECK(see("RING", 5000));
    type("ATA\r\n"); run_ms(100);
    CHECK_EQ_I(S[0].dce.cfg.modulations & (V90M_MOD_V92 | V90M_MOD_V90 | V90M_MOD_V34 | V90M_MOD_V32BIS), 0);
    CHECK(S[0].dce.cfg.modulations & V90M_MOD_V22);
    CHECK_EQ_I(S[0].dce.cfg.modulations & (V90M_MOD_X2 | V90M_MOD_K56), 0);
    CHECK_EQ_I(S[0].cfg.x2, 1); CHECK_EQ_I(S[0].heavy_held, 0); CHECK_EQ_I(slot, 0);
    caller_modem(0);
    CHECK(see("CONNECT ", 45000));
    run_ms(100);
    printf("    the computer saw: %s", got);
    CHECK(strstr(got, "+MCR: V22B") != NULL && strstr(got, "+ER: NONE") != NULL && strstr(got, "+DR: NONE") != NULL);
    CHECK(strstr(got, "LAPM") == NULL);
    host_off();
    run_ms(500);
    hang_up();
    run_ms(1000);
    CHECK_EQ_I(slot, 0);
    srv_set_heavy_slot(&S[0], NULL); srv_reconfigure(&S[0], &was);
}

/* a caller that asks for MNP: class 5 is told where it is in use, and only there */
static void test_mnp(int offer, int comp)
{
    static uint8_t text[1024];
    cfg_t c = S[0].cfg, was = c;
    int i, five = offer && comp;
    printf("  MNP, class 5 %s, compression %s:\n", offer ? "offered" : "not offered", comp ? "on" : "off");
    c.mnp = 1; c.v42bis = comp;
    srv_reconfigure(&S[0], &c);
    host_on();
    type("AT+MR=1;+ER=1;+DR=1\r"); CHECK(see("OK", 100));
    dial("5551234");
    CHECK(see("RING", 5000));
    type("ATA\r\n"); run_ms(100);
    caller_modem(0);
    mnpcaller_start(&M, &C, 3, offer); mnp_on = 1;
    CHECK(see("CONNECT ", 45000)); run_ms(1100);
    printf("    the computer saw: %s", got);
    CHECK(strstr(got, "+ER: ALT\r") != NULL);
    CHECK(strstr(got, five ? "+DR: MNP5\r" : "+DR: NONE\r") != NULL);
    CHECK(strstr(got, five ? "CONNECT 2400/ARQ/V22BIS/MNP/MNP5\r" : "CONNECT 2400/ARQ/V22BIS/MNP\r") != NULL);
    {
        static char page[STATUS_JSON_MAX];
        CHECK(status_render_json(&S[0].status, page, sizeof page) > 0);
        CHECK(strstr(page, five ? "\"error_control\":\"mnp\",\"modem_compression\":\"mnp5\"" : "\"error_control\":\"mnp\",\"modem_compression\":\"none\"") != NULL);
    }
    for (i = 0; i < (int)sizeof text; i++) text[i] = (uint8_t)"class five "[i % 11];
    clear(); mnpcaller_say(&M, text, sizeof text);
    CHECK_EQ_I(send(host, text, sizeof text, 0), sizeof text);
    for (i = 0; i < 2000 && (got_n < sizeof text || M.got_n < sizeof text); i++) run_ms(10);
    CHECK(got_n == sizeof text && memcmp(got, text, sizeof text) == 0);
    CHECK(M.got_n == sizeof text && memcmp(M.got, text, sizeof text) == 0);
    hang_up(); run_ms(1000);
    CHECK_EQ_I(status_call(&S[0].status, 0)->neg.link.protocol, ST_V42_MNP);
    CHECK_EQ_I(status_call(&S[0].status, 0)->neg.link.algorithm, five ? ST_MODEM_MNP5 : ST_MODEM_NONE);
    type("ATI6\r"); run_ms(100); CHECK(strstr(got, five ? "Data compression MNP 5\r" : "Data compression None\r") != NULL);
    host_off();
    srv_reconfigure(&S[0], &was);
}

static void test_nobody(void)
{
    printf("  nobody connected: the box answers:\n");
    dial("5551234");
    run_ms(8000);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED);
    CHECK_EQ_I(link_kind(), SATURN_NONE);
    CHECK(S[0].dce.cfg.raw_rx == NULL);
    hang_up();
}

static void test_call(int v90)
{
    int i, bad = 0, pauses = 0, dark = 0;
    printf("  a call, %s:\n", v90 ? "V.90" : "V.22bis");
    host_on();
    dial("5551234");
    CHECK(see("RING", 5000));
    run_ms(100);
    CHECK_EQ_I(ri, 1); CHECK_EQ_I(dcd, 0);
    for (i = 0; i < 700; i++) {             /* the settings say one ring: nobody but the computer answers */
        run_ms(10);
        pauses += !ri; dark += !S[0].status.serial.ri;
    }
    CHECK(pauses > 100); CHECK_EQ_I(dark, 0);       /* the page's RI is lit between the rings too */
    CHECK_EQ_I(S[0].tel.state, TEL_CONNECTING);
    CHECK_EQ_I(S[0].host, SRV_HOST_CALLING);
    type("ATA\r");
    run_ms(100);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED);
    CHECK_EQ_I(link_kind(), SRV_LINK_HOST);
    CHECK_EQ_I(ri, 0);
    /* the port's own modulations, 56k among them */
    CHECK((S[0].dce.cfg.modulations & (V90M_MOD_V90 | V90M_MOD_V92 | V90M_MOD_V34)) == (V90M_MOD_V90 | V90M_MOD_V92 | V90M_MOD_V34));
    CHECK(S[0].dce.cfg.raw_rx && S[0].dce.cfg.raw_ec && !S[0].dce.cfg.ppp_detect);
    caller_modem(v90);
    CHECK(see("CONNECT ", 45000));
    run_ms(200);
    printf("    the computer saw: %s", strstr(got, "CONNECT ") ? strstr(got, "CONNECT ") : "-\n");
    CHECK(strstr(got, v90 ? "/ARQ/V90/LAPM" : "/ARQ/V22BIS/LAPM") != NULL);
    CHECK_EQ_I(dcd, 1);
    /* every octet value both ways, IAC among them */
    clear(); cli_n = 0;
    {
        uint8_t up[512]; size_t n = 0;
        for (i = 0; i < 256; i++) { cli_say[i] = (uint8_t)i; up[n++] = (uint8_t)i; if (i == TN_IAC) up[n++] = TN_IAC; }
        CHECK_EQ_I(send(host, up, n, 0), n);
        cli_say_at = 0; cli_say_n = 256;
    }
    for (i = 0; i < 1500 && (cli_n < 256 || got_n < 256); i++) run_ms(10);
    CHECK_EQ_I(cli_n, 256); CHECK_EQ_I(got_n, 256);
    for (i = 0; i < 256; i++) bad += cli[i] != i || (uint8_t)got[i] != i;
    CHECK_EQ_I(bad, 0);
}

static void test_escape_and_ath(void)
{
    printf("  +++, ATO, ATH:\n");
    {   /* its IP is no longer allowed: the computer keeps its call */
        cfg_t c = S[0].cfg;
        c.serial_port = tcp_port; c.port2.serial_port = tcp_port + 1;
        c.serial_allow[0].addr = 0x0A000001; c.serial_allow[0].mask = 0xFFFFFFFFu;
        sersvc_apply(&c);
        run_ms(1500);
        CHECK(P[0].h.fd >= 0 && P[0].modem.state == DIALOUT_ONLINE);
        clear(); cli_n = 0; cli_say_at = 0; cli_say_n = 4; memcpy(cli_say, "down", 4);
        CHECK_EQ_I(send(host, "up", 2, 0), 2);
        CHECK(see("down", 3000)); run_ms(1000); CHECK(cli_n == 2 && memcmp(cli, "up", 2) == 0);
        CHECK_EQ_I(S[0].status.serial.ri, 0);
        memset(c.serial_allow, 0, sizeof c.serial_allow);
        sersvc_apply(&c);
    }
    run_ms(1200); type("+++"); run_ms(1200);
    CHECK(strstr(got, "OK") != NULL);
    CHECK_EQ_I(dcd, 1);
    type("ATI6\r"); CHECK(see("Current call", 100));
    type("ATO\r"); CHECK(see("CONNECT", 100));
    clear(); cli_say_at = 0; cli_say_n = 5; memcpy(cli_say, "hello", 5);
    CHECK(see("hello", 3000));
    run_ms(1200); type("+++"); run_ms(1200);
    type("ATH\r");
    CHECK(see("OK", 12000));
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED);
    CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_NONE);
    run_ms(50);
    CHECK_EQ_I(dcd, 0);
    hang_up();
    CHECK_EQ_I(status_call(&S[0].status, 0)->end, ST_END_LOCAL);
    type("ATI6\r"); CHECK(see("Last call", 100));
}

/* more than the computer reads. Returns the number of losses: one ends when the
 * queue has been empty, which also happens when the kernel gives the socket
 * more room while the computer reads nothing */
static int flood(void)
{
    static uint8_t b[4000];
    int i, in = 0, n = 0, bad = 0;
    memset(b, 'x', sizeof b);
    for (i = 0; i < 4000; i++) {
        uint64_t had = P[0].h.to_host;
        sersvc_from_modem(&S[0], b, sizeof b);
        if (P[0].h.to_host - had < sizeof b) {
            n += !in; in = 1;
            bad += P[0].h.n > OUTQ || P[0].h.n <= OUTQ - 32;    /* lost with room in the queue */
        }
        sersvc_poll(now_ms);
        if (!P[0].h.n) in = 0;
    }
    CHECK_EQ_I(bad, 0);
    return n;
}

/* the computer stops reading: nothing waits, port 2's computer is served,
 * and the call goes on */
static void test_not_reading(void)
{
    static uint8_t b[4000];
    int i, n1, two, lost = n_lost;
    printf("  a computer that does not read:\n");
    two = dial_in((uint16_t)(tcp_port + 1));
    run_ms(50);
    reading = 0;
    n1 = flood();
    CHECK(n1 >= 1); CHECK_EQ_I(n_lost, lost + n1);          /* one line in the log for each loss */
    {
        ssize_t n;
        CHECK_EQ_I(send(two, "AT\r", 3, 0), 3);
        run_ms(100);
        n = recv(two, b, sizeof b - 1, 0); b[n > 0 ? n : 0] = 0;
        CHECK(n > 4 && memcmp(b + n - 4, "OK\r\n", 4) == 0);
    }
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED);
    CHECK_EQ_I(S[0].dce.line.now.state, DCE_ONLINE);
    close(two);
    /* it reads all and stops again: another loss, another line */
    reading = 1;
    for (i = 0; i < 100 && P[0].h.n; i++) { run_ms(10); clear(); }
    CHECK_EQ_I(P[0].h.n, 0);
    reading = 0; lost = n_lost;
    n1 = flood();
    CHECK(n1 >= 1); CHECK_EQ_I(n_lost, lost + n1);
    reading = 1;
    for (i = 0; i < 100 && P[0].h.n; i++) { run_ms(10); clear(); }
    CHECK_EQ_I(P[0].h.n, 0);
    clear(); cli_say_at = 0; cli_say_n = 5; memcpy(cli_say, "again", 5);
    CHECK(see("again", 3000));
}

static void test_ends(void)
{
    static const uint8_t dtr_off[] = { TN_IAC, TN_SB, TN_COMPORT, 5, 9, TN_IAC, TN_SE };
    int i;
    printf("  S0, and the caller hangs up:\n");
    type("ATS0=2\r"); CHECK(see("OK", 100));
    dial("5551234");
    CHECK(see("RING", 5000));
    CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_CALLING);
    for (i = 0; i < 800 && srv_host(&S[0]) != SRV_HOST_UP; i++) run_ms(10);
    CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_UP);
    caller_modem(0);
    CHECK(see("CONNECT", 45000));
    clear();
    hang_up();
    CHECK(see("NO CARRIER", 1000));
    CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_NONE);

    printf("  the caller gives up while it rings:\n");
    type("ATS0=0\r"); CHECK(see("OK", 100));
    dial("5551234");
    CHECK(see("RING", 5000));
    hang_up();
    CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_NONE);
    CHECK_EQ_I(status_call(&S[0].status, 0)->tel_result, ST_TEL_ABANDONED);
    type("ATA\r"); CHECK(see("NO CARRIER", 100));

    printf("  DTR off:\n");
    dial("5551234");
    CHECK(see("RING", 5000));
    type("ATA\r"); run_ms(50);
    caller_modem(0);
    CHECK(see("CONNECT", 45000));
    CHECK_EQ_I(send(host, dtr_off, sizeof dtr_off, 0), sizeof dtr_off);
    for (i = 0; i < 1200 && S[0].tel.state == TEL_ANSWERED; i++) run_ms(10);
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED);
    hang_up();
    host_off();

    printf("  the computer goes during a call:\n");
    host_on();
    dial("5551234");
    CHECK(see("RING", 5000));
    type("ATA\r"); run_ms(50);
    caller_modem(0);
    CHECK(see("CONNECT", 45000));
    host_off();
    for (i = 0; i < 1200 && S[0].tel.state == TEL_ANSWERED; i++) run_ms(10);
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED);
    hang_up();
    CHECK_EQ_I(P[0].modem.state, DIALOUT_IDLE);

    printf("  the computer goes in the block it answered in:\n");
    host_on();
    dial("5551234");
    CHECK(see("RING", 5000));
    CHECK_EQ_I(srv_host_answer(&S[0], NULL, NULL), 0);
    srv_host_hangup(&S[0]);
    run_ms(50);
    CHECK_EQ_I(S[0].tel.state, TEL_ENDED);
    hang_up();

    printf("  the computer goes while it rings: the box answers:\n");
    dial("5551234");
    CHECK(see("RING", 5000));
    host_off();
    run_ms(4000);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED);
    CHECK_EQ_I(link_kind(), SATURN_NONE);
    CHECK(S[0].dce.cfg.raw_rx == NULL);
    hang_up();
}

static void test_other_numbers(void)
{
    cfg_t c = S[0].cfg;
    printf("  numbers that are not the computer's:\n");
    c.n_services = 2;
    strcpy(c.services[0].number, "5550001"); strcpy(c.services[0].host, "h.example");
    strcpy(c.services[0].name, "x"); c.services[0].port = 23; c.services[0].mode = CFG_SVC_TELNET;
    strcpy(c.services[1].number, "5550002"); strcpy(c.services[1].name, "y"); c.services[1].mode = CFG_SVC_PPP;
    srv_reconfigure(&S[0], &c);
    host_on();
    dial("8002273425"); run_ms(8000);
    CHECK_EQ_I(link_kind(), SRV_LINK_BBS);
    hang_up();
    dial("5550001"); run_ms(8000);
    CHECK_EQ_I(link_kind(), SRV_LINK_SVC);
    hang_up();
    dial("5550002"); run_ms(8000);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED);
    CHECK_EQ_I(link_kind(), SATURN_NONE);
    hang_up();
    CHECK_EQ_I(got_n, 0);                   /* the computer heard nothing of them */
    host_off();
}

/* a call to num: LISTED_* */
enum { LISTED_BOX, LISTED_RINGS, LISTED_WRONG, LISTED_BUSY };
static int call_to(const char *num)
{
    int r;
    dial(num);
    run_ms(12000);                          /* the settings say one ring */
    r = S[0].tel.state == TEL_ANSWERED ? LISTED_BOX : S[0].tel.state == TEL_CONNECTING ? LISTED_RINGS :
        S[0].tel.state == TEL_BUSY ? LISTED_BUSY : LISTED_WRONG;
    if (r == LISTED_RINGS) CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_CALLING);
    else CHECK_EQ_I(srv_host(&S[0]), SRV_HOST_NONE);
    return r;
}

static int known(const char *dialed) { return cfg_svc_number_begins("5557007", dialed); }

/* serial_numbers: which calls are the computer's, with the serial port off,
 * on with nobody connected, and with a computer */
static void test_numbers(void)
{
    /* what a call gets with the port off, and on */
    static const struct { const char *num; int off, on; const char *what; } t[] = {
        { "5550100", LISTED_WRONG, LISTED_RINGS, "a listed number" },
        { "5557123", LISTED_WRONG, LISTED_RINGS, "a pattern" },
        { "5557300", LISTED_WRONG, LISTED_WRONG, "a number not listed" },
        { "5551234", LISTED_BOX, LISTED_BOX, "the port's own number, not listed" },
        { "5557001", LISTED_BOX, LISTED_BOX, "a service's number under the pattern" },
        { "5557002", LISTED_WRONG, LISTED_WRONG, "the other port's number under the pattern" },
        { "5557007", LISTED_BOX, LISTED_BOX, "a number of the downloaded list under the pattern" },
        { "5558005", LISTED_BOX, LISTED_RINGS, "a listed number under a service's pattern" },
        { "8002273425", LISTED_BOX, LISTED_BOX, "a board" },
        { "7712", LISTED_WRONG, LISTED_RINGS, "a pattern with a dot at its end" },
        { "5559", LISTED_WRONG, LISTED_RINGS, "a number that begins another" },
    };
    cfg_t c = S[0].cfg, was = c;
    int i, mode;
    printf("  serial_numbers:\n");
    CHECK(cfg_parse_numbers("5550100, _5557[0-2]XX, 5558005, _77., _5559, 55591", c.serial_numbers, (char[CFG_NUMS_WHY]){ 0 }) == 0);
    c.svc_netstalgia = 1;
    strcpy(c.port2.line_number, "5557002");
    c.n_services = 2;
    memset(c.services, 0, sizeof c.services);
    strcpy(c.services[0].number, "5557001"); strcpy(c.services[0].name, "x"); c.services[0].mode = CFG_SVC_PPP;
    strcpy(c.services[1].number, "_5558XXX"); strcpy(c.services[1].name, "y"); c.services[1].mode = CFG_SVC_PPP;
    srv_set_svc_lookup(&S[0], known);
    for (mode = 0; mode < 3; mode++) {      /* off; on; on with a computer */
        c.serial_port = mode ? tcp_port : 0;
        srv_reconfigure(&S[0], &c); sersvc_apply(&c);
        if (mode == 2) host_on();
        for (i = 0; i < (int)(sizeof t / sizeof *t); i++) {
            int want = mode ? t[i].on : t[i].off, is;
            clear();
            is = call_to(t[i].num);
            CHECK_EQ_I(is, want);
            if (is != want) printf("    mode %d, %s (%s): %d\n", mode, t[i].num, t[i].what, is);
            if (mode == 2) CHECK_EQ_I(strstr(got, "RING") != NULL, t[i].on == LISTED_RINGS);
            hang_up();
        }
    }
    CHECK_EQ_I(status_call(&S[0].status, 0)->tel_result, ST_TEL_ABANDONED);

    printf("    answered, by its AT commands:\n");
    clear();
    dial("5557123");
    CHECK(see("RING", 5000));
    type("ATA\r"); run_ms(100);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED); CHECK_EQ_I(link_kind(), SRV_LINK_HOST);
    caller_modem(0);
    CHECK(see("CONNECT", 45000));
    hang_up();
    CHECK(see("NO CARRIER", 1000));

    printf("    a computer that goes and comes back while it rings:\n");
    clear();
    dial("5550100");
    CHECK(see("RING", 5000));
    host_off();
    run_ms(10000);
    CHECK_EQ_I(S[0].tel.state, TEL_CONNECTING);
    host_on();
    CHECK(see("RING", 7000));
    type("ATA\r"); run_ms(100);
    CHECK_EQ_I(S[0].tel.state, TEL_ANSWERED); CHECK_EQ_I(link_kind(), SRV_LINK_HOST);
    hang_up();

    printf("    the port's own number listed, and a port that takes any number:\n");
    CHECK(cfg_parse_numbers("_555XXXX", c.serial_numbers, (char[CFG_NUMS_WHY]){ 0 }) == 0);
    srv_reconfigure(&S[0], &c);
    CHECK_EQ_I(call_to("5551234"), LISTED_RINGS); hang_up();
    c.line_number[0] = 0;
    srv_reconfigure(&S[0], &c);
    CHECK_EQ_I(call_to("5550100"), LISTED_RINGS); hang_up();
    CHECK_EQ_I(call_to("5550100#"), LISTED_RINGS); hang_up();
    CHECK_EQ_I(call_to("6660100"), LISTED_BOX); hang_up();
    CHECK_EQ_I(call_to("5557001"), LISTED_BOX); hang_up();
    host_off();
    CHECK_EQ_I(call_to("5550100"), LISTED_RINGS); hang_up();

    printf("    the time service, a fax, and the ports of game consoles and WebTV boxes:\n");
    CHECK(cfg_parse_numbers("_X.", c.serial_numbers, (char[CFG_NUMS_WHY]){ 0 }) == 0);
    srv_reconfigure(&S[0], &c);
    CHECK_EQ_I(call_to("5550100"), LISTED_RINGS); hang_up();
    CHECK_EQ_I(call_to(SRV_ACTS), LISTED_BOX); hang_up();
    {   /* no room in the store: the fax number's busy tone, not the computer's ringing */
        static faxstore_t store;
        static faxcall_t fax;
        fax.store = &store;
        strcpy(c.fax_number, "5550200");
        srv_set_fax(&S[0], &fax); srv_reconfigure(&S[0], &c);
        CHECK_EQ_I(call_to("5550200"), LISTED_BUSY); hang_up();
        srv_set_fax(&S[0], NULL); c.fax_number[0] = 0;
    }
    c.service = CFG_SERVICE_WEBTV; srv_reconfigure(&S[0], &c);
    CHECK_EQ_I(call_to("5550100"), LISTED_RINGS); hang_up();
    CHECK_EQ_I(call_to(SRV_WEBTV), LISTED_BOX); hang_up();
    c.service = CFG_SERVICE_SATURN; srv_reconfigure(&S[0], &c);
    CHECK_EQ_I(call_to("5550100"), LISTED_RINGS); hang_up();
    srv_set_svc_lookup(&S[0], NULL);
    srv_reconfigure(&S[0], &was); sersvc_apply(&was);
}

/* how dialling ends (tel_cfg.more) */
static void test_dialling(void)
{
    static const struct { const char *dialed; int more; } t[] = {
        { "5550", 1 }, { "5550100", 2 }, { "6", 0 }, { "57", 1 }, { "571", 3 }, { "5712", 3 },
        { "5558", 1 }, { "5558005", 2 },    /* under a service's pattern of seven digits, listed itself */
        { "5558006", 2 }, { "5559", 3 }, { "55591", 2 },        /* a pattern, and a number that goes on */
        { "444", 3 }, { "4441", 1 }, { "44412", 2 },            /* a service's pattern, and a listed number that goes on */
        { "333", 2 },                       /* a service's own number ends it, as among services */
    };
    cfg_t c = S[0].cfg, was = c;
    size_t i;
    printf("  dialling to them:\n");
    CHECK(cfg_parse_numbers("5550100, _57., 5558005, _5559, 55591, 44412, 33312", c.serial_numbers, (char[CFG_NUMS_WHY]){ 0 }) == 0);
    c.serial_port = tcp_port;
    c.n_services = 3;
    memset(c.services, 0, sizeof c.services);
    strcpy(c.services[0].number, "_5558XXX"); strcpy(c.services[0].name, "x"); c.services[0].mode = CFG_SVC_PPP;
    strcpy(c.services[1].number, "_444"); strcpy(c.services[1].name, "y"); c.services[1].mode = CFG_SVC_PPP;
    strcpy(c.services[2].number, "333"); strcpy(c.services[2].name, "z"); c.services[2].mode = CFG_SVC_PPP;
    srv_reconfigure(&S[0], &c);
    for (i = 0; i < sizeof t / sizeof *t; i++) {
        int m = S[0].tel.cfg.more(S[0].tel.cfg.more_ctx, t[i].dialed);
        CHECK_EQ_I(m, t[i].more);
        if (m != t[i].more) printf("    %s\n", t[i].dialed);
    }
    c.serial_port = 0;
    srv_reconfigure(&S[0], &c);
    CHECK_EQ_I(S[0].tel.cfg.more(S[0].tel.cfg.more_ctx, "5550"), 0);
    CHECK_EQ_I(S[0].tel.cfg.more(S[0].tel.cfg.more_ctx, "444"), 2);
    srv_reconfigure(&S[0], &was);
}

/* the call a computer on port 1 makes to port k (0, 1), and its data */
static void call_out(int k, const char *cmd)
{
    const st_serial_t *s = &S[0].status.serial;
    const st_call_t *h;
    char b[64]; int i, n = 0;
    printf("  the computer on port 1 calls port %d:\n", k + 1);
    type(cmd); run_ms(100);
    CHECK_EQ_I(S[k].tel.state, TEL_RINGOUT); CHECK_EQ_I(S[!k].tel.state, TEL_ONHOOK);
    CHECK_EQ_I(s->mode, 5); CHECK_EQ_I(s->ri, 0);
    run_ms(3000);
    CHECK(strstr(got, "RING") == NULL);         /* it calls, nobody calls it */
    answers(k); run_ms(200);
    CHECK_EQ_I(S[k].tel.state, TEL_ANSWERED); CHECK_EQ_I(S[k].dce.cfg.originate, 1);
    CHECK_EQ_I(S[k].link, SRV_LINK_HOST); CHECK_EQ_I(s->mode, 5);
    CHECK(see("CONNECT ", 45000));
    printf("    the computer saw: %s", strstr(got, "CONNECT ") ? strstr(got, "CONNECT ") : "-\n");
    if (a_v90) {        /* CONNECT has our receive rate, +MRR the transmit rate first; the modem A has no V.42 */
        char want[48];
        CHECK_EQ_I(S[k].dce.line.now.modulation, V90M_CONN_V90);
        CHECK(S[k].dce.line.now.bitrate > 33600); CHECK(S[k].dce.line.now.rx_bitrate <= 33600);
        snprintf(want, sizeof want, "+MRR: %d,%d\r", S[k].dce.line.now.bitrate, S[k].dce.line.now.rx_bitrate);
        CHECK(strstr(got, want) != NULL);
        snprintf(want, sizeof want, "CONNECT %d/V90\r", S[k].dce.line.now.rx_bitrate);
        CHECK(strstr(got, want) != NULL);
    }
    run_ms(20); CHECK_EQ_I(s->mode, 2);
    run_ms(1000); clear();
    CHECK_EQ_I(send(host, "to the modem", 12, 0), 12);
    CHECK_EQ_I(v90m_async_write(A.a, (const uint8_t *)"to the computer", 15), 15);
    CHECK(see("to the computer", 3000));
    for (i = 0; i < 300 && n < 12; i++) { run_ms(10); n += (int)v90m_async_read(A.a, (uint8_t *)b + n, sizeof b - 1 - (size_t)n); }
    b[n] = 0; CHECK(strstr(b, "to the modem") != NULL);
    clear(); a_hangs_up(); run_ms(1000);
    /* before it comes what a line with no modem decodes to, zeros too */
    CHECK(got_n >= 14 && !memcmp(got + got_n - 14, "\r\nNO CARRIER\r\n", 14));
    h = status_call(&S[k].status, 0);
    CHECK(h && h->outgoing && h->tel_result == ST_TEL_ANSWERED);
    CHECK_EQ_I(P[0].on, 0); CHECK_EQ_I(P[0].call, 0);
}

static void test_calls_out(void)
{
    static srv_t *both[2] = { &S[0], &S[1] };
    const st_serial_t *s2 = &S[1].status.serial;
    cfg_t c = S[0].cfg;
    int two, i; char *p;
    host_on();
    c.call_on = 1; c.call_rings = 2;
    strcpy(c.call_number[0], "5550101"); strcpy(c.call_number[1], "5550102");
    callsvc_init(both, 2); callsvc_apply(&c);
    printf("  a box that cannot ring, a number that is nobody's:\n");
    type("ATD5550102\r"); CHECK(see("ERROR", 100));
    callsvc_line(0, 1, 0); callsvc_line(1, 1, 0);
    type("ATD5550103\r"); CHECK(see("ERROR", 100));
    two = dial_in((uint16_t)(tcp_port + 1)); run_ms(50);
    type("AT+MS=V32B;+ES=1\r"); CHECK(see("OK", 100));
    call_out(1, "ATDT555-0102\r");
    /* the other port's own computer has nothing of that call */
    CHECK_EQ_I(s2->state, ST_SER_CONNECTED); CHECK_EQ_I(s2->mode, 0); CHECK_EQ_I(s2->from_host, 0); CHECK_EQ_I(s2->to_host, 0);
    call_out(0, "ATD5550101\r");
    type("AT+MS=V92;+MR=1\r"); CHECK(see("OK", 100));
    a_v90 = 1; call_out(1, "ATD5550102\r"); a_v90 = 0;
    type("AT+MS=V32B;+MR=0\r"); CHECK(see("OK", 100));

    printf("  no answer, busy, a key, S7, the computer goes:\n");
    type("ATD5550102\r"); CHECK(see("NO ANSWER", 20000));
    answers(1); run_ms(500);
    type("ATD5550102\r"); CHECK(see("BUSY", 200));
    a_hangs_up(); run_ms(1000);
    type("ATD5550102\r"); run_ms(1000); CHECK_EQ_I(S[1].tel.state, TEL_RINGOUT);
    type(" "); CHECK(see("NO CARRIER", 200)); run_ms(500); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    type("ATS7=3D5550102\r"); CHECK(see("NO CARRIER", 3200)); run_ms(500); CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK);
    type("ATS7=50D5550102\r"); run_ms(1000);
    host_off(); run_ms(500);
    CHECK_EQ_I(S[1].tel.state, TEL_ONHOOK); CHECK_EQ_I(P[0].modem.state, DIALOUT_IDLE); CHECK_EQ_I(P[0].on, 0);

    printf("  caller ID:\n");
    for (i = 0; i < 2; i++) srv_set_clock(&S[i], 1798448700u);      /* 28 December 2026, 09:05 UTC */
    host_on();
    type("AT+VCID=3\r"); CHECK(see("ERROR", 100));
    type("AT+VCID=?\r"); CHECK(see("+VCID: (0-2)", 100));
    type("AT+VCID=1;+VCID?\r"); CHECK(see("+VCID: 1", 100));
    clear(); dial("5551234");
    CHECK(see("NMBR = 5550101\r\n", 5000));
    printf("    the computer saw: %s", got);
    p = strstr(got, "RING"); CHECK(p && strstr(p, "DATE = 1228\r\nTIME = 0905\r\n") != NULL);
    run_ms(7000);
    p = strstr(got, "NMBR"); CHECK(p && strstr(p, "RING") != NULL && strstr(p + 1, "NMBR") == NULL);    /* once a call */
    hang_up(); run_ms(9000);
    type("AT+VCID=2\r"); clear(); dial("5551234");
    CHECK(see("MESG = 80", 5000)); hang_up(); run_ms(9000);
    type("AT+VCID=0\r"); clear(); dial("5551234");
    CHECK(see("RING", 5000)); run_ms(500); CHECK(strstr(got, "MESG") == NULL && strstr(got, "NMBR") == NULL);
    hang_up(); run_ms(1000);
    close(two); host_off(); run_ms(100);
}

int main(void)
{
    static const double one[1] = { 1.0 };
    channel_cfg cc;
    cfg_t c;
    int k;
    signal(SIGPIPE, SIG_IGN);               /* as the daemon does */
    setvbuf(stdout, NULL, _IOLBF, 0);
    private_net();
    if (!may_filter) printf("  (no right to filter here: the ignored SYN is not tried)\n");
    memset(&cc, 0, sizeof cc);
    cc.ds_noise_dbfs = cc.us_noise_dbfs = -60; cc.ds_taps = one; cc.ds_ntaps = 1; cc.us_taps = one; cc.us_ntaps = 1;
    cc.echo_gain = 0.15; cc.echo_delay = 21; cc.full_scale = 32124.0; cc.seed = 3;
    channel_init(&CH, &cc);
    cfg_default(&c);
    strcpy(c.line_number, "5551234");
    for (k = 0; k < PORTS; k++) { srv_init(&S[k], &c, 5 + (uint32_t)k, ip_out, &S[k]); srv_set_raw(&S[k], raw_out); }
    tcp_port = (uint16_t)(20000 + getpid() % 20000);
    c.serial_port = tcp_port; c.port2.serial_port = tcp_port + 1;

    sersvc_init();
    sersvc_poll(0);                         /* off: nothing listens */
    CHECK(P[0].tcp.fd < 0 && P[1].tcp.fd < 0);
    sersvc_apply(&c);
    CHECK(P[0].tcp.fd >= 0 && P[1].tcp.fd >= 0);
    test_commands();
    test_allowed();
    test_purge();
    test_nobody();
    test_narrowed();
    test_mnp(1, 1); test_mnp(1, 0); test_mnp(0, 1);
    test_call(1);
    test_not_reading();
    test_escape_and_ath();
    host_off();
    test_call(0);
    hang_up();
    test_ends();
    test_other_numbers();
    test_numbers();
    test_dialling();
    sersvc_apply(&c);
    test_calls_out();
    /* turned off: the connection closed, the listener too */
    host_on();
    c.serial_port = 0;
    sersvc_apply(&c);
    CHECK(P[0].h.fd < 0 && P[0].tcp.fd < 0 && P[1].tcp.fd >= 0);
    close(host);
    sersvc_stop();
    T_REPORT("sersvc");
}
