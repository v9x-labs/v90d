/* Service class 2.0 on a phone port's serial port (class2.h): the commands,
 * and whole calls. A small fax program on a TCP connection receives the pages
 * that a sending fax machine (the library's own) sends over a simulated phone
 * line, with the server between them. */
#define _GNU_SOURCE
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

/* a filter on a TCP socket takes a right that a user may not have: no filter here */
#include <linux/filter.h>
static int set_opt(int fd, int level, int opt, const void *v, socklen_t n)
{
    return level == SOL_SOCKET && opt == SO_ATTACH_FILTER ? 0 : setsockopt(fd, level, opt, v, n);
}
/* the memory that the ports take from the system: how often, and when there is none */
#include <sys/mman.h>
static int maps, no_map;
static void *map(void *a, size_t n, int prot, int flags, int fd, off_t off)
{
    maps++;
    return no_map ? MAP_FAILED : mmap(a, n, prot, flags, fd, off);
}
#define setsockopt set_opt
#define mmap map
#include "../comhost.c"
#include "../sersvc.c"
#undef mmap
#undef setsockopt
#include "test.h"
#include "waketest.h"
#include "caller.h"
#include "channel.h"
#include "v8call.h"

/* ---- the commands, on a modem of their own ---- */
static dialout_t M;
static dce_t M_dce;
static char said[2000];
static size_t said_n;
static void hear(void *ctx, const uint8_t *b, size_t n)
{
    (void)ctx;
    if (said_n + n < sizeof said) { memcpy(said + said_n, b, n); said_n += n; }
    said[said_n] = 0;
}
static int nobody(void *ctx) { (void)ctx; return -1; }
static void nothing(void *ctx) { (void)ctx; }
static size_t no_octets(void *ctx, const uint8_t *b, size_t n) { (void)ctx; (void)b; (void)n; return 0; }
static int no_memory, held;             /* +FCLASS=2.0's memory: there is none; it is in use */
static void *some_memory(void *ctx, int take)
{
    static uint8_t *b;
    (void)ctx;
    if (!take) { CHECK(held); held = 0; return NULL; }
    if (no_memory) return NULL;
    CHECK(!held); held = 1;
    free(b);
    return b = malloc(class2_memory());
}
static size_t no_room(void *ctx) { (void)ctx; return 0; }
static const dialout_line_t no_line = { nobody, nothing, no_octets, some_memory, no_room };

/* a command line, and exactly what comes back */
static int says(const char *cmd, const char *want)
{
    said_n = 0; said[0] = 0;
    (void)dialout_host(&M, (const uint8_t *)cmd, strlen(cmd));
    (void)dialout_host(&M, (const uint8_t *)"\r", 1);
    if (!strcmp(said, want)) return 1;
    printf("  %s: \"%s\", not \"%s\"\n", cmd, said, want);
    return 0;
}
#define OK_ "\r\nOK\r\n"
#define ERR_ "\r\nERROR\r\n"
#define L_(x) "\r\n" x "\r\n"

static void commands(void)
{
    static const char list[] = L_("(0-3),(0-5),(0-2),(0-2),(0,1),(0),(0),(0-7),(0)") OK_;
    /* a setting, its test answer, its first value, one to set and what is read then, one that is refused */
    static const struct { const char *name, *may, *first, *set, *now, *bad; } t[] = {
        { "FNR", "(0,1),(0,1),(0,1),(0,1)", "0,0,0,0", "1,1,1,1", "1,1,1,1", "2" },
        { "FAP", "(0,1),(0,1),(0,1)", "0,0,0", "1,,1", "1,0,1", "0,0,0,0" },
        { "FCR", "(0,1)", "1", "0", "0", "2" },
        { "FPS", "(1-3)", "1", "2", "2", "4" },
        { "FCQ", "(0,1),(0)", "1,0", "0,0", "0,0", "2,0" },
        { "FRQ", "(0-64),(0-FF)", "0,0", "5f,a", "5F,A", "65" },
        { "FAA", "(0,1)", "0", "1", "1", "2" },
        { "FCT", "(1-FF)", "1E", "3C", "3C", "0" },
        { "FBO", "(0,1)", "0", "1", "1", "2" },
        { "FBU", "(0)", "0", "0", "0", "1" },
        { "FND", "(0,1)", "0", "1", "1", "2" },
        { "FIT", "(0-FF),(0)", "0,0", "FF", "FF,0", "100" },
        { "FLO", "(0-2)", "2", "1", "1", "3" },
        { "FPP", "(0)", "0", "0", "0", "1" },
        { "FLP", "(0)", "0", "0", "0", "1" }, { "FSP", "(0)", "0", "0", "0", "1" }, { "FIE", "(0)", "0", "0", "0", "1" },
        { "FRY", "(0)", "0", "0", "0", "1" }, { "FEA", "(0)", "0", "0", "0", "1" }, { "FMS", "(0)", "0", "0", "0", "1" },
        { "FFC", "(0),(0),(0),(0)", "0,0,0,0", "0,0,0,0", "0,0,0,0", "0,1" },
    };
    char a[100], b[100];
    size_t i;
    printf("  commands\n");
    dialout_init_port(&M, &no_line, &M_dce, hear, NULL, NULL);
    CHECK(says("ATE0", "ATE0\r\n" OK_));
    CHECK(says("AT+FCLASS?", L_("0") OK_));
    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        snprintf(a, sizeof a, "AT+%s=?", t[i].name); snprintf(b, sizeof b, L_("%s") OK_, t[i].may); CHECK(says(a, b));
        snprintf(a, sizeof a, "AT+%s?", t[i].name); snprintf(b, sizeof b, L_("%s") OK_, t[i].first); CHECK(says(a, b));
        snprintf(a, sizeof a, "AT+%s=%s", t[i].name, t[i].bad); CHECK(says(a, ERR_));
        snprintf(a, sizeof a, "AT+%s=%s", t[i].name, t[i].set); CHECK(says(a, OK_));
        snprintf(a, sizeof a, "AT+%s=x", t[i].name); CHECK(says(a, ERR_));
        snprintf(a, sizeof a, "AT+%s?", t[i].name); snprintf(b, sizeof b, L_("%s") OK_, t[i].now); CHECK(says(a, b));
        snprintf(a, sizeof a, "AT+%s", t[i].name); CHECK(says(a, ERR_));
    }
    /* what the port can do, and what a call may use of it: a value left out stays, and +FCC sets both */
    CHECK(says("AT+FCC=?", list)); CHECK(says("AT+FIS=?", list));
    CHECK(says("AT+FCC?", L_("3,5,2,2,1,0,0,0,0") OK_)); CHECK(says("AT+FIS?", L_("3,5,2,2,1,0,0,0,0") OK_));
    CHECK(says("AT+FIS=1,3", OK_)); CHECK(says("AT+FIS?;+FCC?", L_("1,3,2,2,1,0,0,0,0") L_("3,5,2,2,1,0,0,0,0") OK_));
    CHECK(says("AT+FCC=,1,0,,0,0,0,7,0", OK_)); CHECK(says("AT+FIS?", L_("3,1,0,2,0,0,0,7,0") OK_));
    CHECK(says("AT+FCC=4", ERR_)); CHECK(says("AT+FCC=0,0,0,0,2", ERR_)); CHECK(says("AT+FCC=0,0,0,0,0,1", ERR_));
    CHECK(says("AT+FCC?", L_("3,1,0,2,0,0,0,7,0") OK_));
    /* read only */
    CHECK(says("AT+FCS?;+FHS?;+FBS?", L_("0,0,0,0,0,0,0,0,0") L_("00") L_("1000,4000") OK_));
    CHECK(says("AT+FCS=0", ERR_)); CHECK(says("AT+FHS=0", ERR_)); CHECK(says("AT+FBS=1", ERR_));
    /* the number: 20 digits, + and spaces */
    CHECK(says("AT+FLI=?", L_("(20,2B,30-39)") OK_)); CHECK(says("AT+FPI=?", L_("(20,2B,30-39)") OK_));
    CHECK(says("AT+FLI=\"+1 555 0100\";+FPI=\"7\"", OK_));
    CHECK(says("AT+FLI?;+FPI?", L_("\"+1 555 0100\"") L_("\"7\"") OK_));
    CHECK(says("AT+FLI=\"012345678901234567890\"", ERR_)); CHECK(says("AT+FLI=\"5;5\"", ERR_)); CHECK(says("AT+FLI=\"5", ERR_)); CHECK(says("AT+FLI=5", ERR_));
    CHECK(says("AT+FLI?", L_("\"+1 555 0100\"") OK_));
    CHECK(says("AT+FLI=\"01234567890123456789\"", OK_)); CHECK(says("AT+FLI=\"\"", OK_)); CHECK(says("AT+FLI?", L_("\"\"") OK_));
    /* all of them back */
    CHECK(says("AT+FLI=\"1\";+FIP=0;+FLI?;+FNR?;+FCT?;+FIS?", L_("\"\"") L_("0,0,0,0") L_("1E") L_("3,5,2,2,1,0,0,0,0") OK_)); CHECK(says("AT+FIP", OK_)); CHECK(says("AT+FIP=1", ERR_));
    /* who made it, by the older names too */
    CHECK(says("AT+FMI?;+GMI?;+GMI", L_("v90d") L_("v90d") L_("v90d") OK_)); CHECK(says("AT+FMM?", L_("phone port") OK_));
    CHECK(says("AT+FMR?", said)); CHECK(strstr(said, "libv90modem ") != NULL);
    /* without a call */
    CHECK(says("AT+FKS", OK_)); CHECK(says("AT+FDR", ERR_)); CHECK(says("AT+FDT", ERR_)); CHECK(says("AT+FNONE", ERR_)); CHECK(says("AT+F", ERR_));
}

/* +FCLASS, and what turns it off */
static void class_(void)
{
    static const char *const bad[] = { "AT+FCLASS=1", "AT+FCLASS=1.0", "AT+FCLASS=2", "AT+FCLASS=2.1", "AT+FCLASS=2.00", "AT+FCLASS=" };
    static const char *const off[] = { "ATZ", "ATH", "AT+FCLASS=0", "AT+FKS" };
    size_t i;
    printf("  the class\n");
    dialout_init_port(&M, &no_line, &M_dce, hear, NULL, NULL);
    CHECK(says("ATE0&W", "ATE0&W\r\n" OK_));
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) CHECK(says(bad[i], ERR_));
    CHECK(says("AT+FCLASS=?", L_("0,2.0") OK_));
    no_memory = 1; CHECK(says("AT+FCLASS=2.0", ERR_)); CHECK(says("AT+FCLASS?", L_("0") OK_)); no_memory = 0;
    CHECK(says("AT+FCLASS=2.0;+FNR=1,1,1,1", OK_)); CHECK(says("AT+FCLASS?", L_("2.0") OK_) && held);
    for (i = 0; i < sizeof off / sizeof off[0]; i++) {
        CHECK(says("AT+FCLASS=2.0;+FCLASS?", L_("2.0") OK_)); CHECK(says(off[i], OK_)); CHECK(says("AT+FCLASS?;+FNR?", L_("0") L_("1,1,1,1") OK_)); CHECK(!held);
    }
    CHECK(says("AT+FCLASS=2.0", OK_)); dialout_dtr(&M, 0); dialout_dtr(&M, 1); CHECK(says("AT+FCLASS?", L_("0") OK_));
}

/* what a fax program sends before it waits for calls */
static void setup(void)
{
    printf("  a program's set-up\n");
    dialout_init_port(&M, &no_line, &M_dce, hear, NULL, NULL);
    CHECK(says("ATE0", "ATE0\r\n" OK_));
    CHECK(says("ATV1Q0S0=0S8=2S7=60&C1&D2", OK_));
    CHECK(says("AT+FCLASS=2.0", OK_)); CHECK(says("AT+FLO=2", OK_)); CHECK(says("AT+FPP=0", OK_)); CHECK(says("AT+FBO=0", OK_)); CHECK(says("AT+FCT=1E", OK_));
    CHECK(says("AT+FNR=1,1,1,1", OK_)); CHECK(says("AT+FIE=0", OK_)); CHECK(says("AT+FCC=3,5,2,2,1,0,0,0,0", OK_)); CHECK(says("AT+FCQ=0,0", OK_)); CHECK(says("AT+FCR=1", OK_));
    CHECK(says("AT+FLI=\"+1 555 0100\"", OK_));
}

/* ---- the little of main.c that sersvc.c uses ---- */
srv_t S[PORTS];
int n_ports = PORTS;
uint32_t loop_ms;
int loop_changed;
static wake_t w_ser;
const char *lan_if = "lo";
static char logged[4000];
void logf_(int level, const char *fmt, ...)
{
    size_t n = strlen(logged);
    va_list ap;
    (void)level;
    if (n + 200 > sizeof logged) n = 0;
    va_start(ap, fmt); vsnprintf(logged + n, 200, fmt, ap); va_end(ap);
}

/* ---- the two phone lines, each with a sending machine and, at the port's other end, a computer.
 * Z is the one that the names below stand for ---- */
#define FS 8000
typedef struct {
    int used;
    v90mfax_t *snd;
    struct {
        int pages, coding, yres, row, page, qn, qp, begun, resent;
        v90mfax_enc_t *enc;
        uint8_t q[V90MFAX_ROW_MAX];
    } tx;
    channel_t CH;
    int hook, on_line;              /* on_line: who is on it */
    uint8_t s_tx;
    double c_tx;
    int host, skipping;
    uint8_t got[400000]; size_t got_n, at;      /* what the computer has read; how much of it is dealt with */
} line_t;
static line_t lines[PORTS], *Z = lines;
#define snd     (Z->snd)
#define tx      (Z->tx)
#define CH      (Z->CH)
#define hook    (Z->hook)
#define on_line (Z->on_line)
#define s_tx    (Z->s_tx)
#define c_tx    (Z->c_tx)
#define host    (Z->host)
#define got     (Z->got)
#define got_n   (Z->got_n)
#define at      (Z->at)
#define PORT    ((int)(Z - lines))

/* ---- the sending machine: pages of `rows` rows, each page another pattern ---- */
static int rows = 220;
static void row_of(int page, int y, uint8_t *r)
{
    int i;
    for (i = 0; i < 216; i++) r[i] = (uint8_t)((y / 4 + i * (page + 1)) % 7 == 0 ? 0x7E : (y + i) % 29 == 0 ? 0x10 : 0);
}
static void rewind_page(void *u)
{
    (void)u; tx.resent++;
    tx.row = tx.qn = tx.qp = 0;
    v90mfax_enc_destroy(tx.enc); tx.enc = v90mfax_enc_create(tx.coding, 1728, tx.yres);
}
static void fill(v90mfax_page *p)
{
    memset(p, 0, sizeof *p);
    p->width = 1728; p->xres = 8031; p->yres = tx.yres; p->coding = tx.coding;
}
static int next_page(void *u, v90mfax_page *p, const v90mfax_page *want)
{
    /* it sends MR if the far end has it, and does not ask */
    if (want && tx.coding == V90MFAX_MR && want->coding == V90MFAX_MH && want->yres == tx.yres) return 0;
    if (want) { tx.coding = want->coding; tx.yres = want->yres; }
    else if (tx.begun >= tx.pages) return 0;
    else tx.page = tx.begun++;
    fill(p); rewind_page(u); tx.resent--;
    return 1;
}
static int peek_page(void *u, v90mfax_page *p) { (void)u; fill(p); return tx.begun < tx.pages; }
static int read_page(void *u, uint8_t *b, int max)
{
    uint8_t r[216];
    (void)u;
    while (tx.qp == tx.qn) {
        if (tx.row > rows) return 0;
        row_of(tx.page, tx.row, r);
        tx.qn = tx.row < rows ? v90mfax_enc_row(tx.enc, r, tx.q, sizeof tx.q) : v90mfax_enc_end(tx.enc, tx.q, sizeof tx.q);
        tx.qp = 0; tx.row++;
    }
    if (max > tx.qn - tx.qp) max = tx.qn - tx.qp;
    memcpy(b, tx.q + tx.qp, (size_t)max); tx.qp += max;
    return max;
}
static void sender(unsigned rates, int coding, int pages)
{
    v90mfax_cfg c;
    v90mfax_cfg_default(&c);
    c.calling = 1; c.rates = rates;
    c.codings = 1u << V90MFAX_MH | 1u << V90MFAX_MR | 1u << V90MFAX_MMR;
    strcpy(c.id, "+1 555 0199");
    c.next_page = next_page; c.peek_page = peek_page; c.read = read_page; c.rewind = rewind_page;
    v90mfax_enc_destroy(tx.enc); memset(&tx, 0, sizeof tx);
    tx.pages = pages; tx.coding = coding; tx.yres = 7700;
    v90mfax_destroy(snd);
    snd = v90mfax_create(&c, NULL);
    CHECK(snd != NULL);
}

/* ---- the phone line, the serial port and the computer ---- */
enum { QUIET, FAX, V8_FAX_MENU, MODEM };
static caller_t C;
static v8call_t v8c;
static uint32_t now_ms;
static long sub;
static int reading = 1;

static void raw_out(void *ctx, const uint8_t *oct, size_t n)
{
    uint32_t a; int on;
    if (srv_link(ctx, &a, &on) == SRV_LINK_HOST) sersvc_from_modem(ctx, oct, n);
}
static void ip_out(void *ctx, const uint8_t *p, size_t n) { (void)ctx; (void)p; (void)n; }

/* telnet's commands out of what the server sends */
static void host_read(void)
{
    static uint8_t b[4096];
    ssize_t n, i;
    while ((n = recv(host, b, sizeof b, MSG_DONTWAIT)) > 0)
        for (i = 0; i < n; i++)
            if (skip(&Z->skipping, b[i]) && got_n + 1 < sizeof got) { got[got_n++] = b[i]; got[got_n] = 0; }
}
static void line_step(double tone)
{
    double crx; uint8_t rx; int16_t x, y = 0;
    channel_tick(&CH, s_tx, hook ? c_tx : 0.0, &crx, &rx);
    s_tx = srv_tick(&S[PORT], hook, hook ? rx : 0xFF);
    x = (int16_t)lround(crx);
    switch (on_line) {
    case FAX: v90mfax_run(snd, &x, &y, 1); c_tx = y; break;
    case V8_FAX_MENU: v8call_tick(&v8c, x, &y); c_tx = y; break;
    case MODEM: c_tx = caller_tick_pcm(&C, x, s_tx); break;
    default: c_tx = tone;
    }
}
/* one sample on both lines; the tone is for Z's */
static void step(double tone)
{
    line_t *now = Z;
    for (Z = lines; Z < lines + PORTS; Z++) if (Z->used) line_step(Z == now ? tone : 0);
    if (++sub % 80 == 0) {
        now_ms += 10;
        loop_ms = now_ms;
        if (wake_step(&w_ser, sersvc_wait, now_ms)) sersvc_poll(now_ms);
        for (Z = lines; Z < lines + PORTS; Z++) if (host >= 0 && reading) host_read();
    }
    Z = now;
}
static void run_ms(long ms) { long i; for (i = 0; i < ms * 8; i++) step(0); }
static void dial(void)
{
    static const char num[] = "5551234", keys[] = "123A456B789C*0#D";
    static const double rowf[4] = { 697, 770, 852, 941 }, colf[4] = { 1209, 1336, 1477, 1633 };
    const char *d;
    on_line = QUIET; hook = 1; run_ms(400);
    for (d = num; *d; d++) {
        int idx = (int)(strchr(keys, *d) - keys), i;
        for (i = 0; i < 70 * 8; i++)
            step(2500 * sin(2 * 3.14159265358979 * rowf[idx / 4] * i / FS) + 2500 * sin(2 * 3.14159265358979 * colf[idx % 4] * i / FS));
        run_ms(70);
    }
}
static void hang_up(void) { on_line = QUIET; hook = 0; c_tx = 0; run_ms(1000); }

/* ---- the fax program ---- */
static uint16_t tcp_port;
static void computer(int on)
{
    static const uint8_t will[] = { TN_IAC, TN_WILL, TN_COMPORT, TN_IAC, TN_WILL, TN_BINARY, TN_IAC, TN_DO, TN_BINARY };
    struct sockaddr_in sa;
    if (!on) { close(host); host = -1; run_ms(50); return; }
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)(tcp_port + PORT)); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    host = socket(AF_INET, SOCK_STREAM, 0);
    CHECK((setsockopt)(host, IPPROTO_TCP, TCP_NODELAY, &(int){ 1 }, sizeof(int)) == 0);
    CHECK(connect(host, (struct sockaddr *)&sa, sizeof sa) == 0);
    CHECK_EQ_I(send(host, will, sizeof will, 0), sizeof will);
    run_ms(50);
    got_n = at = 0; got[0] = 0;
}
static void put(const char *s) { CHECK_EQ_I(send(host, s, strlen(s), MSG_NOSIGNAL), strlen(s)); }
/* the next line that is not empty, waited for */
static const char *next_line(long ms)
{
    static char l[200];
    for (;; ms -= 10) {
        size_t i, n = 0;
        while (at < got_n && (got[at] == '\r' || got[at] == '\n')) at++;
        for (i = at; i < got_n && got[i] != '\r'; i++) ;
        if (i < got_n) {
            for (; at < i; at++) if (n + 1 < sizeof l) l[n++] = (char)got[at];
            l[n] = 0; at++;
            if (at < got_n && got[at] == '\n') at++;
            return l;
        }
        if (ms <= 0) return "(nothing)";
        run_ms(10);
    }
}
/* the lines that come next, up to '|' each; "*" at the end of one: anything */
static int comes(const char *lines, long ms)
{
    while (*lines) {
        size_t n = strcspn(lines, "|");
        const char *l = next_line(ms);
        int ok = n && lines[n - 1] == '*' ? !strncmp(l, lines, n - 1) : strlen(l) == n && !strncmp(l, lines, n);
        if (!ok) { printf("  \"%s\" came, not \"%.*s\"\n", l, (int)n, lines); return 0; }
        lines += n; if (*lines) lines++;
    }
    return 1;
}
static int cmd(const char *c, const char *lines, long ms) { at = got_n; put(c); put("\r"); return comes(lines, ms); }

static uint8_t page[200000]; static size_t page_n;
static int marks_lost, marks_empty, level;      /* DLE O, DLE DC2 and the last DLE digit of the page */
/* the data after CONNECT up to DLE ETX; stop: so many octets are enough. 1: the end was there */
static int data(size_t stop, long ms)
{
    static int dle;
    if (!page_n) dle = 0;
    for (;; ms -= 10) {
        for (; at < got_n; at++) {
            uint8_t c = got[at];
            if (!dle) { if (c == 0x10) { dle = 1; continue; } }
            else {
                dle = 0;
                if (c == 3) { at++; return 1; }
                if (c == 'O') marks_lost++;
                else if (c == 0x12) marks_empty++;
                else if (c >= '0' && c <= '9') level = c - '0';
                if (c != 0x10) continue;
            }
            if (page_n < sizeof page) page[page_n++] = c;
            if (stop && page_n >= stop) { at++; return 0; }
        }
        if (ms <= 0) return 0;
        run_ms(10);
    }
}
static void page_begins(void) { page_n = 0; marks_lost = marks_empty = 0; level = -1; }
/* the page is this one of the sender's, row by row */
static int seen, wrong, unread, of_page;
static void check_row(void *u, const uint8_t *r, int bad)
{
    uint8_t want[216];
    (void)u;
    row_of(of_page, seen++, want);
    unread += bad; wrong += memcmp(r, want, 216) != 0;
}
static void is_page(int n, int coding, int turned)
{
    v90mfax_dec_t *d = v90mfax_dec_create(coding, 1728, check_row, NULL);
    char want[60]; size_t i; int k;
    seen = wrong = unread = 0; of_page = n;
    for (i = 0; turned && i < page_n; i++) { uint8_t v = 0; for (k = 0; k < 8; k++) v |= (uint8_t)((page[i] >> k & 1) << (7 - k)); page[i] = v; }
    v90mfax_dec_write(d, page, page_n);
    CHECK_EQ_I(v90mfax_dec_end(d, NULL), rows); v90mfax_dec_destroy(d);
    CHECK_EQ_I(seen, rows); CHECK_EQ_I(wrong, 0); CHECK_EQ_I(unread, 0);
    CHECK_EQ_I(marks_lost, 0);
    /* and that is what the port says of it */
    snprintf(want, sizeof want, "+FPS:1,%X,0,0,0", (unsigned)rows);
    CHECK(comes(want, 9000));
}

static const char ready[] = "AT+FCLASS=2.0;+FNR=1,1,1,1;+FLI=\"+1 555 0100\";+FIS=3,5,0,2,1,0,0,0,0";
/* the program is there, and the phone rings */
static void rings(const char *more)
{
    computer(1);
    CHECK(cmd("ATE0", "ATE0|OK", 100));
    CHECK(cmd(ready, "OK", 100));
    if (*more) CHECK(cmd(more, "OK", 100));
    CHECK(P[PORT].fax != NULL);
    at = got_n; dial(); CHECK(comes("RING", 5000));
}
/* the fax machine calls, the program answers; the call is up to the first DCS */
static void answered(const char *fcs, const char *more)
{
    rings(more);
    put("ATA\r"); run_ms(200); on_line = FAX;
    CHECK(comes("+FCO|+FTI:\"+1 555 0199\"", 60000)); CHECK(comes(fcs, 1000)); CHECK(comes("OK", 100));
    CHECK_EQ_I(S[PORT].status.serial.mode, 5);
}
static void over(const char *fhs)
{
    char b[8];
    CHECK(comes(fhs, 40000)); CHECK(comes("OK", 100));
    memcpy(b, fhs + 5, 3); b[3] = 0;
    CHECK(cmd("AT+FCLASS?", "0|OK", 100)); CHECK(cmd("AT+FHS?", b[0] == ':' ? b + 1 : b, 100));
    /* its memory is given back, and nothing of it is the server's own fax */
    CHECK(P[PORT].fax == NULL && S[PORT].fax_now == NULL && srv_host(&S[PORT]) == SRV_HOST_NONE);
    run_ms(1000);                           /* the sender ends its DCN */
    hang_up();
    CHECK(status_call(&S[PORT].status, 0)->modulation == ST_MOD_FAX && status_call(&S[PORT].status, 0)->fax_why == ST_FAX_HOST && !status_call(&S[PORT].status, 0)->fax);
    computer(0);
}

/* pages in one document; turned: +FBO=1, each octet's bits the other way round */
static void pages(const char *name, unsigned rates, int coding, int n, int turned, const char *fcs)
{
    int i;
    printf("  %s\n", name);
    sender(rates, coding, n);
    answered(fcs, turned ? "AT+FBO=1" : "");
    for (i = 0; i < n; i++) {
        CHECK(cmd("AT+FDR", "CONNECT", 20000));
        page_begins(); run_ms(300); CHECK_EQ_I(at, got_n);      /* nothing before the program asks for it */
        put("\x12");
        CHECK(data(0, 60000));
        is_page(i, coding, turned);
        CHECK(comes(i + 1 < n ? "+FET:0|OK" : "+FET:2|OK", 100));
    }
    at = got_n; put("AT+FDR\r"); over("+FHS:00");
    CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE); CHECK_EQ_I(tx.resent, 0);
    CHECK(strstr(logged, "fax from +1 555 0199: ") && strstr(logged, "Complete"));
    CHECK_EQ_I(status_call(&S[PORT].status, 0)->end, ST_END_CALLER_HANGUP);
}

/* the program does not take a page: the sender trains again and repeats it */
static void refused(void)
{
    printf("  a page refused by the program\n");
    sender(V90MFAX_V27TER | V90MFAX_V29, V90MFAX_MH, 2);
    answered("+FCS:1,3,0,2,0,0,0,0,0", "");
    CHECK(cmd("AT+FDR", "CONNECT", 20000)); page_begins(); put("\x12"); CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:0|OK", 100));
    CHECK(cmd("AT+FPS?;+FPS=2", "1|OK", 100));
    CHECK(cmd("AT+FDR", "+FTI:\"+1 555 0199\"|+FCS:*|CONNECT", 30000)); CHECK_EQ_I(tx.resent, 1);
    page_begins(); put("\x12"); CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:0|OK", 100));
    CHECK(cmd("AT+FDR", "CONNECT", 20000)); page_begins(); put("\x12"); CHECK(data(0, 60000)); is_page(1, V90MFAX_MH, 0); CHECK(comes("+FET:2|OK", 100));
    at = got_n; put("AT+FDR\r"); over("+FHS:00"); CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
}

/* DC3, DC1 and "?", and a program that is late with every command and with its DC2 */
static void slow(void)
{
    printf("  a slow program\n");
    sender(V90MFAX_RATES_ALL, V90MFAX_MR, 2);
    answered("+FCS:1,5,0,2,1,0,0,0,0", "");
    run_ms(5000); CHECK(cmd("AT+FDR", "CONNECT", 20000));
    page_begins(); run_ms(2000); put("\x12"); data(300, 20000);
    put("\x13"); run_ms(200); while (at < got_n) data(0, 0);
    { size_t n = got_n; run_ms(1000); CHECK_EQ_I(got_n, n); }
    put("?"); run_ms(50); data(0, 0); CHECK(level >= 0);
    put("\x11"); CHECK(data(0, 60000)); CHECK(marks_empty == 1);
    is_page(0, V90MFAX_MR, 0); CHECK(comes("+FET:0|OK", 100));
    run_ms(6000);
    /* its DC2 is there before CONNECT is */
    at = got_n; put("AT+FDR\r\x12"); CHECK(comes("CONNECT", 20000)); page_begins(); CHECK(data(0, 60000));
    is_page(1, V90MFAX_MR, 0); CHECK(comes("+FET:2|OK", 100));
    at = got_n; put("AT+FDR\r"); over("+FHS:00"); CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
}

/* more than the port holds for a program that has stopped the data */
static void overrun(void)
{
    char want[40];
    printf("  a program that stops the data for too long\n");
    rows = 2000;
    sender(V90MFAX_RATES_ALL, V90MFAX_MH, 1);
    answered("+FCS:1,5,0,2,0,0,0,0,0", "AT+FCT=FF");
    CHECK(cmd("AT+FDR", "CONNECT", 20000));
    page_begins(); put("\x12"); data(300, 20000);
    put("\x13"); run_ms(16000); put("?"); run_ms(50); while (at < got_n) data(0, 0);
    CHECK_EQ_I(level, 9);
    put("\x11"); CHECK(data(0, 60000)); CHECK_EQ_I(marks_lost, 1);
    snprintf(want, sizeof want, "+FPS:2,%X,0,0,*", (unsigned)rows); CHECK(comes(want, 9000)); CHECK(comes("+FET:2|ERROR", 100));
    at = got_n; put("AT+FKS\r"); over("+FHS:02");
    rows = 220;
}

/* the ways a call ends too soon */
static void ends(void)
{
    static const uint8_t dtr_off[] = { TN_IAC, TN_SB, TN_COMPORT, 5, 9, TN_IAC, TN_SE };
    int i;
    for (i = 0; i < 8; i++) {
        static const char *const name[] = { "CAN in a page", "the caller hangs up in a page", "DTR off in a page", "the program goes in a page",
                                            "no command in +FCT", "+FKS between pages", "a key while answering", "nobody but silence" };
        printf("  %s\n", name[i]);
        if (i >= 6) {
            rings(""); put("ATA\r"); run_ms(2000);
            if (i == 6) { put("x"); over("+FHS:02"); } else { CHECK_EQ_I(at, got_n); over("+FHS:01"); }
            continue;
        }
        sender(V90MFAX_V27TER, V90MFAX_MH, 2);
        answered("+FCS:1,1,0,2,0,0,0,0,0", i == 4 ? "AT+FCT=4" : "");
        if (i == 4) { over("+FHS:02"); continue; }
        CHECK(cmd("AT+FDR", "CONNECT", 20000)); page_begins(); put("\x12");
        if (i == 5) { CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:0|OK", 100)); at = got_n; put("AT+FKS\r"); over("+FHS:02"); continue; }
        data(500, 20000);
        if (i == 0) { put("\x18"); CHECK(data(0, 200)); over("+FHS:02"); }
        if (i == 1) { hook = 0; on_line = QUIET; CHECK(data(0, 3000)); over("+FHS:90"); }
        if (i == 2) { CHECK_EQ_I(send(host, dtr_off, sizeof dtr_off, 0), sizeof dtr_off); CHECK(data(0, 200)); over("+FHS:02"); }
        if (i == 3) {
            computer(0); run_ms(20000);
            CHECK(P[PORT].fax == NULL && S[PORT].fax_now == NULL && P[PORT].modem.state == DIALOUT_IDLE && S[PORT].tel.state != TEL_ANSWERED);
            hang_up(); computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT+FCLASS?", "0|OK", 100)); computer(0);
        }
    }
}

/* +FAA=1: the port finds out who calls */
static void adaptive(void)
{
    static const char all[] = "AT+FCLASS=2.0;+FNR=1,1,1,1;+FAA=1;+MR=0";
    int i;
    for (i = 0; i < 3; i++) {
        static const char *const name[] = { "+FAA=1, a calling tone", "+FAA=1, a fax machine's V.8 menu", "+FAA=1, a modem" };
        printf("  %s\n", name[i]);
        sender(V90MFAX_RATES_ALL, V90MFAX_MH, 1);
        rings(all); put("ATA\r"); run_ms(100);
        CHECK(S[PORT].in_call && S[PORT].fax_listen > 0);
        if (i == 0) on_line = FAX;
        if (i == 1) {
            v8_menu_t m; long k; memset(&m, 0, sizeof m);
            m.call_function = 4; m.modes = V8_MOD_V17 | V8_MOD_V29 | V8_MOD_V27TER; m.n_mod_octets = 3;
            v8call_init(&v8c, FS, 1500, &m); on_line = V8_FAX_MENU;
            for (k = 0; k < 14 * FS && !S[PORT].fax_now; k++) step(0);
            CHECK(v8c.got_jm == 1 && v8c.jm.call_function == 4); on_line = FAX;
        }
        if (i == 2) {
            caller_cfg_t cc; caller_cfg_default(&cc); cc.v90 = 0; caller_init(&C, &cc); on_line = MODEM;
            CHECK(comes("+FDM|CONNECT *", 45000));
            CHECK_EQ_I(P[PORT].modem.state, DIALOUT_ONLINE); CHECK(P[PORT].fax == NULL && S[PORT].in_call && !S[PORT].fax_listen);
            hang_up(); CHECK(comes("NO CARRIER", 15000)); CHECK(cmd("AT+FCLASS?", "0|OK", 100));
            computer(0);
            continue;
        }
        CHECK(comes("+FCO|+FTI:*|+FCS:1,5,0,2,0,0,0,0,0|OK", 60000));
        CHECK(cmd("AT+FDR", "CONNECT", 20000)); page_begins(); put("\x12"); CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:2|OK", 100));
        at = got_n; put("AT+FDR\r"); over("+FHS:00");
    }
}

/* what the settings let the sender do, and what the program is told */
static void limits(void)
{
    printf("  9600 bit/s, standard resolution and MH at most; no reports\n");
    sender(V90MFAX_RATES_ALL, V90MFAX_MR, 1);
    rings("AT+FIS=0,3,0,2,0;+FNR=0,0,0,0"); put("ATA\r"); run_ms(200); on_line = FAX;
    CHECK(comes("+FCO|OK", 60000)); CHECK(cmd("AT+FCS?", "0,3,0,2,0,0,0,0,0|OK", 100));
    CHECK(cmd("AT+FDR", "CONNECT", 20000)); page_begins(); put("\x12"); CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:2|OK", 100));
    at = got_n; put("AT+FDR\r"); over("+FHS:00");
    /* no fax may be received */
    rings("AT+FCR=0"); CHECK(cmd("ATA", "ERROR", 100)); CHECK_EQ_I(srv_host(&S[PORT]), SRV_HOST_CALLING);
    hang_up(); CHECK(cmd("ATA", "ERROR", 100)); CHECK(cmd("AT+FCR=1", "OK", 100)); CHECK(cmd("ATA", "NO CARRIER", 100)); computer(0);
}

/* the port answers by itself (S0); the program goes while nobody calls */
static void by_itself(void)
{
    printf("  S0=1, and with +FCR=0\n");
    sender(V90MFAX_RATES_ALL, V90MFAX_MH, 1);
    rings("ATS0=1"); run_ms(200); on_line = FAX;
    CHECK(comes("+FCO|+FTI:\"+1 555 0199\"|+FCS:1,5,0,2,0,0,0,0,0|OK", 60000));
    CHECK(cmd("AT+FDR", "CONNECT", 20000)); page_begins(); put("\x12"); CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:2|OK", 100));
    at = got_n; put("AT+FDR\r"); over("+FHS:00");
    rings("ATS0=1+FCR=0"); run_ms(8000);
    CHECK_EQ_I(srv_host(&S[PORT]), SRV_HOST_CALLING); CHECK(S[PORT].fax_now == NULL);
    hang_up(); computer(0);
    printf("  the program goes with nobody calling\n");
    computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT&D0+FCLASS=2.0", "OK", 100)); CHECK(P[PORT].fax != NULL);
    computer(0); CHECK(P[PORT].fax == NULL);
}

/* a fax on each port at the same time; the memory for both was taken before */
static void both(void)
{
    int k, had = maps;
    printf("  a fax on each port at once\n");
    lines[1].used = 1;
#define EACH for (k = 0, Z = lines; k < PORTS; k++, Z++)
    EACH { sender(V90MFAX_RATES_ALL, V90MFAX_MH, 1); rings(""); }
    EACH { put("ATA\r"); }
    Z = lines; run_ms(200);
    EACH on_line = FAX;
    EACH CHECK(comes("+FCO|+FTI:\"+1 555 0199\"|+FCS:1,5,0,2,0,0,0,0,0|OK", 60000));
    CHECK(P[0].fax != P[1].fax);
    EACH { at = got_n; put("AT+FDR\r"); }
    EACH CHECK(comes("CONNECT", 20000));
    EACH put("\x12");
    EACH { page_begins(); CHECK(data(0, 60000)); is_page(0, V90MFAX_MH, 0); CHECK(comes("+FET:2|OK", 100)); }
    EACH { at = got_n; put("AT+FDR\r"); }
    EACH { over("+FHS:00"); CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE); }
#undef EACH
    Z = lines; lines[1].used = 0;
    CHECK_EQ_I(maps, had);
}

/* the class turned on and off without a call, after one: nothing for the log */
static void no_call(void)
{
    printf("  no call\n");
    CHECK(P[0].mem && ((faxcall_t *)P[0].mem)->blocks);
    logged[0] = 0;
    computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT+FCLASS=2.0", "OK", 100)); CHECK(cmd("AT+FCLASS=0", "OK", 100));
    CHECK(!strstr(logged, "fax from"));
    computer(0);
}

static int logs(const char *what)
{
    const char *p = logged; int n = 0;
    while ((p = strstr(p, what)) != NULL) { n++; p++; }
    return n;
}
static int open_on(uint16_t port)
{
    struct sockaddr_in sa; int fd = socket(AF_INET, SOCK_STREAM, 0), r;
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(port); sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    r = connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0;
    close(fd); run_ms(50);
    return r;
}
static unsigned long spare_kib = 10000;
static unsigned long spare(void) { return spare_kib; }
/* the memory comes with the port's setting, and goes with it; without it class 2.0 is refused */
static void reserved(cfg_t c)
{
    static const struct { int no_map; unsigned long kib; } none[2] = { { 1, 10000 }, { 0, 500 } };
    int i, had;
    printf("  the memory of a fax call\n");
    for (i = 0; i < 2; i++) {
        c.serial_port = c.port2.serial_port = 0; sersvc_apply(&c); sersvc_reserve(spare);
        CHECK(!P[0].mem && !P[1].mem);
        no_map = none[i].no_map; spare_kib = none[i].kib; logged[0] = 0;
        c.serial_port = tcp_port; sersvc_apply(&c); sersvc_reserve(spare);
        CHECK(!P[0].mem);
        CHECK(strstr(logged, "port 1 as a serial port: not enough free memory, AT+FCLASS=2.0 is an error") != NULL);
        had = maps; sersvc_reserve(spare); CHECK_EQ_I(maps, had);       /* not every 10 ms */
        computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT+FCLASS=2.0", "ERROR", 100)); CHECK(cmd("AT+FCLASS?", "0|OK", 100));
        no_map = 0; spare_kib = 10000;
        for (int k = 0; k < 4000; k++) { loop_ms += 10; sersvc_reserve(spare); }
        CHECK(P[0].mem && !P[1].mem); CHECK_EQ_I(maps, had + 1);
        CHECK(cmd("AT+FCLASS=2.0", "OK", 100)); CHECK_EQ_I(maps, had + 1);
        computer(0);
    }
}

/* A port that is switched on during a call: sersvc_waits() stands for every
 * look at the memory while a line is in use, sersvc_reserve() for the first
 * one with all lines on hook. */
static void waiting(cfg_t c)
{
    static const char says[] = "port 1 as a serial port: TCP port ";
    char want[100];
    printf("  switched on during a call\n");
    c.serial_port = c.port2.serial_port = 0; sersvc_apply(&c); sersvc_reserve(spare); run_ms(50);
    c.port2.serial_port = tcp_port + 1; sersvc_apply(&c); sersvc_reserve(spare); run_ms(50);
    CHECK(P[1].tcp.fd >= 0 && !P[0].mem);
    logged[0] = 0;
    c.serial_port = tcp_port; sersvc_apply(&c); sersvc_waits(); run_ms(50); sersvc_waits(); sersvc_apply(&c); sersvc_waits();
    snprintf(want, sizeof want, "%s%u starts when the lines are free", says, tcp_port);
    CHECK_EQ_I(logs(want), 1);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_WAITING); CHECK_EQ_I(S[0].status.serial.tcp_port, tcp_port);
    CHECK(!open_on(tcp_port) && !P[0].mem);
    CHECK_EQ_I(S[1].status.serial.state, ST_SER_LISTENING); CHECK(open_on((uint16_t)(tcp_port + 1)));
    /* another number while it waits, then off, then on again */
    c.serial_port = tcp_port + 2; sersvc_apply(&c); sersvc_waits(); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.tcp_port, tcp_port + 2); CHECK_EQ_I(logs("starts when the lines are free"), 2);
    c.serial_port = 0; sersvc_apply(&c); sersvc_waits(); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_OFF);
    sersvc_reserve(spare); run_ms(50);
    CHECK(!P[0].mem && P[0].tcp.fd < 0); CHECK_EQ_I(S[0].status.serial.state, ST_SER_OFF);
    c.serial_port = tcp_port; sersvc_apply(&c); sersvc_waits(); CHECK(P[0].tcp.fd < 0);
    /* the lines are free */
    sersvc_reserve(spare); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_LISTENING); CHECK(P[0].mem != NULL);
    computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT+FCLASS=2.0", "OK", 100)); computer(0);
    /* a port that is on: another number and off work at once, and it has its memory still */
    c.serial_port = tcp_port + 2; sersvc_apply(&c); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_LISTENING); CHECK(open_on((uint16_t)(tcp_port + 2)) && !open_on(tcp_port));
    c.serial_port = 0; sersvc_apply(&c); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_OFF); CHECK(!open_on((uint16_t)(tcp_port + 2)));
    c.serial_port = tcp_port; sersvc_apply(&c); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_LISTENING);
    computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT+FCLASS=2.0", "OK", 100)); computer(0);
    /* too little memory: it does not wait for that; off and on again, the memory is asked for anew */
    c.serial_port = 0; sersvc_apply(&c); sersvc_reserve(spare); CHECK(!P[0].mem);
    spare_kib = 500; logged[0] = 0;
    c.serial_port = tcp_port; sersvc_apply(&c); sersvc_waits(); CHECK(P[0].tcp.fd < 0); sersvc_reserve(spare); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_LISTENING); CHECK_EQ_I(logs("not enough free memory"), 1);
    computer(1); CHECK(cmd("ATE0", "ATE0|OK", 100)); CHECK(cmd("AT+FCLASS=2.0", "ERROR", 100)); computer(0);
    spare_kib = 10000;
    c.serial_port = 0; sersvc_apply(&c); c.serial_port = tcp_port; sersvc_apply(&c); CHECK(P[0].tcp.fd < 0);
    sersvc_reserve(spare); run_ms(50);
    CHECK_EQ_I(S[0].status.serial.state, ST_SER_LISTENING); CHECK(P[0].mem != NULL);
}

int main(void)
{
    static const double one[1] = { 1.0 };
    channel_cfg cc;
    cfg_t c;
    int k;
    signal(SIGPIPE, SIG_IGN);               /* as the daemon does */
    setvbuf(stdout, NULL, _IOLBF, 0);
    commands(); class_(); setup();

    memset(&cc, 0, sizeof cc);
    cc.ds_noise_dbfs = cc.us_noise_dbfs = -60; cc.ds_taps = one; cc.ds_ntaps = 1; cc.us_taps = one; cc.us_ntaps = 1;
    cc.echo_gain = 0.15; cc.echo_delay = 21; cc.full_scale = 32124.0; cc.seed = 3;
    cfg_default(&c);
    strcpy(c.line_number, "5551234");
    for (k = 0; k < PORTS; k++) {
        Z = lines + k;
        channel_init(&CH, &cc);
        host = -1; s_tx = 0xFF;
        srv_init(&S[k], &c, 5 + (uint32_t)k, ip_out, &S[k]); srv_set_raw(&S[k], raw_out);
    }
    Z = lines; Z->used = 1;
    tcp_port = (uint16_t)(20000 + getpid() % 20000);
    c.serial_port = tcp_port; c.port2.serial_port = tcp_port + 1;
    sersvc_init(); sersvc_apply(&c); sersvc_reserve(spare);
    CHECK(P[0].tcp.fd >= 0 && P[1].tcp.fd >= 0); CHECK_EQ_I(maps, 2);
    both();
    pages("one page", V90MFAX_RATES_ALL, V90MFAX_MH, 1, 0, "+FCS:1,5,0,2,0,0,0,0,0");
    pages("three pages", V90MFAX_RATES_ALL, V90MFAX_MR, 3, 0, "+FCS:1,5,0,2,1,0,0,0,0");
    pages("the bits the other way round", V90MFAX_V27TER | V90MFAX_V29, V90MFAX_MH, 1, 1, "+FCS:1,3,0,2,0,0,0,0,0");
    refused(); slow(); overrun(); ends(); adaptive(); limits(); by_itself(); no_call();
    CHECK_EQ_I(maps, 2);
    reserved(c);
    waiting(c);
    sersvc_stop();
    T_REPORT("class2");
}
