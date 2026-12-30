/* A fax through the real daemon, in a private network namespace (run through
 * `unshare -Urn`, see the Makefile): v90d with a socket pair as its telephone
 * line, a sending fax machine (the library's own) on the other end, and the
 * web server asked while the page comes and after.
 *
 *   ns_fax PATH-TO-v90d SCRATCH-DIR */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include "test.h"
#include "config.h"
#include "v90mfax.h"
#include "v90modem.h"

#define FS 8000
#define BLK 80
#define ROWS 600
#define LOGIN "Authorization: Basic YWRtaW46cHcxMjM=\r\n"      /* admin, pw123 */
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static int line_fd, hook, dead, calling;
static uint8_t from_box[BLK];
static v90mfax_t *snd;
static v90mfax_enc_t *enc;
static uint8_t q[V90MFAX_ROW_MAX];
static int row, qn, qp, begun;

static void rewind_page(void *u) { (void)u; row = qn = qp = 0; v90mfax_enc_destroy(enc); enc = v90mfax_enc_create(V90MFAX_MH, 1728, 3850); }
static int next_page(void *u, v90mfax_page *p, const v90mfax_page *want)
{
    if (want || begun++) return 0;
    memset(p, 0, sizeof *p);
    p->width = 1728; p->xres = 8031; p->yres = 3850; p->coding = V90MFAX_MH;
    rewind_page(u);
    return 1;
}
static int read_page(void *u, uint8_t *b, int max)
{
    uint8_t r[216]; int i;
    (void)u;
    while (qp == qn) {
        if (row > ROWS) return 0;
        for (i = 0; i < 216; i++) r[i] = (uint8_t)((row / 4 + i) % 7 == 0 ? 0x7E : 0);
        qn = row < ROWS ? v90mfax_enc_row(enc, r, q, sizeof q) : v90mfax_enc_end(enc, q, sizeof q);
        qp = 0; row++;
    }
    if (max > qn - qp) max = qn - qp;
    memcpy(b, q + qp, (size_t)max); qp += max;
    return max;
}

static int xfer(uint8_t *b, size_t n, int wr)
{
    size_t d = 0;
    while (d < n) {
        ssize_t r = wr ? write(line_fd, b + d, n - d) : read(line_fd, b + d, n - d);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; return -1; }
        d += (size_t)r;
    }
    return 0;
}
/* 10 ms of the line; f1, f2: a dialling tone pair, Hz, 0 for none */
static void block(double f1, double f2)
{
    static long t;
    int16_t in[BLK], out[BLK]; uint8_t o[1 + BLK]; int i;
    for (i = 0; i < BLK; i++, t++) {
        in[i] = v90m_g711_decode(0, from_box[i]);
        out[i] = f1 > 0 ? (int16_t)(2500 * sin(2 * M_PI * f1 * (double)t / FS) + 2500 * sin(2 * M_PI * f2 * (double)t / FS)) : 0;
    }
    if (calling) v90mfax_run(snd, in, out, BLK);
    o[0] = (uint8_t)hook;
    for (i = 0; i < BLK; i++) o[1 + i] = hook ? v90m_g711_encode(0, out[i]) : 0xFF;
    if (!dead && (xfer(o, sizeof o, 1) || xfer(from_box, BLK, 0))) dead = 1;
}
static void run_ms(int ms) { for (; ms > 0; ms -= 10) block(0, 0); }
static void dial(const char *num)
{
    static const char keys[] = "123A456B789C*0#D";
    static const double rowf[4] = { 697, 770, 852, 941 }, colf[4] = { 1209, 1336, 1477, 1633 };
    int i, k;
    for (; *num; num++) {
        k = (int)(strchr(keys, *num) - keys);
        for (i = 0; i < 7; i++) block(rowf[k / 4], colf[k % 4]);
        run_ms(70);
    }
}

static char resp[200000];
static int http(const char *req)
{
    struct sockaddr_in sa; int fd = socket(AF_INET, SOCK_STREAM, 0), i; size_t got = 0;
    memset(&sa, 0, sizeof sa); sa.sin_family = AF_INET; sa.sin_port = htons(8080); sa.sin_addr.s_addr = htonl(0x7F000001);
    resp[0] = 0;
    if (fd < 0 || connect(fd, (struct sockaddr *)(void *)&sa, sizeof sa) < 0) { if (fd >= 0) close(fd); return -1; }
    if (write(fd, req, strlen(req)) != (ssize_t)strlen(req)) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    for (i = 0; i < 1000 && !dead; i++) {
        ssize_t r = read(fd, resp + got, sizeof resp - 1 - got);
        if (r == 0) break;
        if (r > 0) got += (size_t)r;
        block(0, 0);
    }
    resp[got] = 0; close(fd);
    return (int)got;
}
static int get(const char *path)
{
    char r[200];
    snprintf(r, sizeof r, "GET %s HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n" LOGIN "\r\n", path);
    return http(r);
}
static int post(const char *path, const char *body)
{
    char r[400];
    snprintf(r, sizeof r, "POST %s HTTP/1.0\r\nHost: 127.0.0.1:8080\r\nOrigin: http://127.0.0.1:8080\r\n" LOGIN
             "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: %d\r\n\r\n%s", path, (int)strlen(body), body);
    return http(r);
}
static int has(const char *z) { return strstr(resp, z) != NULL; }

int main(int argc, char **argv)
{
    char conf[300], path[60], err[CFG_ERR_MAX]; const char *b; cfg_t c; v90mfax_cfg fc; int sv[2], s, i, n, st, ecm, live = 0; pid_t pid; struct ifreq ifr; struct rlimit lim;
    if (argc < 3) return 2;
    setvbuf(stdout, NULL, _IOLBF, 0);
    s = socket(AF_INET, SOCK_DGRAM, 0);
    memset(&ifr, 0, sizeof ifr); strcpy(ifr.ifr_name, "lo");
    ioctl(s, SIOCGIFFLAGS, &ifr); ifr.ifr_flags |= IFF_UP;
    CHECK_EQ_I(ioctl(s, SIOCSIFFLAGS, &ifr), 0);
    close(s);
    snprintf(conf, sizeof conf, "%s/ns_fax.conf", argv[2]);
    cfg_default(&c);
    strcpy(c.line_number, "5551234"); strcpy(c.fax_number, "329"); strcpy(c.admin_password, "pw123"); c.rings = 1; c.status_port = 8080;
    c.auth = CFG_AUTH_LOGIN; c.n_users = 1; strcpy(c.users[0].name, "alice"); strcpy(c.users[0].secret, "wonderland");
    i = cfg_save(&c, conf, err, sizeof err); if (i != CFG_OK) printf("  %s\n", err);
    CHECK_EQ_I(i, CFG_OK);
    CHECK_EQ_I(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    pid = fork();
    if (pid == 0) {
        close(sv[0]);
        if (sv[1] != 3) { dup2(sv[1], 3); close(sv[1]); }
        /* an ordinary user may lock less memory than the daemon needs: it runs unlocked */
        lim.rlim_cur = lim.rlim_max = 0; (void)setrlimit(RLIMIT_MEMLOCK, &lim);
        execl(argv[1], "v90d", "-c", conf, "-l", "fd:3", "-i", "lo", "-t", "ppp0", "-A", "", "-N", "/bin/false", "-D", "", (char *)NULL);
        _exit(127);
    }
    close(sv[1]); line_fd = sv[0];
    signal(SIGPIPE, SIG_IGN);
    memset(from_box, 0xFF, sizeof from_box);

    run_ms(2500);
    CHECK(http("GET /fax.json HTTP/1.0\r\nHost: 127.0.0.1:8080\r\n\r\n") > 0 && !has("\"faxes\""));     /* nobody logged in */
    CHECK(get("/fax") > 0 && has(" 200 ") && has("No faxes") && has("value=\"329\""));
    CHECK(get("/fax.json") > 0 && has("\"on\":1") && has("\"calls\":[]"));

    for (ecm = 0; ecm < 2; ecm++) {
        v90mfax_cfg_default(&fc);
        fc.calling = 1; fc.ecm = ecm; fc.rates = V90MFAX_V27TER | V90MFAX_V29; fc.codings = 1u << V90MFAX_MH;
        fc.next_page = next_page; fc.read = read_page; fc.rewind = rewind_page;
        strcpy(fc.id, "+1 555 0199");
        v90mfax_destroy(snd); snd = v90mfax_create(&fc, NULL); begun = live = 0;
        CHECK(snd != NULL);
        hook = 1; run_ms(500); dial("329"); run_ms(5300);
        calling = 1;
        for (i = 0; i < 12000 && v90mfax_ended(snd) == V90MFAX_RUNNING && !dead; i++) {
            block(0, 0);
            /* some of the page is there before all of it is */
            if (live || i % 100 || get("/fax.json") <= 0 || (b = strstr(resp, "\"view\":")) == NULL || !has("\"page\":1,\"form\":[0,1728,8031,3850]")) continue;
            CHECK(has("\"rate\":9600") && has("+1 555 0199") && has(ecm ? "\"ecm\":1" : "\"ecm\":0"));
            snprintf(path, sizeof path, "/fax/live?port=1&view=%ld&from=0", strtol(b + 7, NULL, 10));
            n = get(path); b = strstr(resp, "\r\n\r\n");
            live = has(" 200 ") && b && n - (b + 4 - resp) > 500;
            CHECK(get("/status.json") > 0 && has("\"modulation\":\"fax\""));
        }
        CHECK(live && !dead);
        CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
        run_ms(500); calling = 0; hook = 0; run_ms(1500);
        CHECK(get("/fax.json") > 0 && has("\"calls\":[]") && has("[[0,1728,8031,3850,600,0,2,"));
        CHECK(get("/fax") > 0 && has("+1 555 0199") && has("Complete"));
        snprintf(path, sizeof path, "<a href=\"/fax/log?id=%d\" data-pop>", ecm + 1);
        CHECK(get("/calls") > 0 && has("Fax") && has(path));
        CHECK(get("/") > 0 && has(path));
        snprintf(path, sizeof path, "/fax/tiff?id=%d", ecm + 1);
        CHECK(get(path) > 20000 && (b = strstr(resp, "\r\n\r\n")) != NULL && !memcmp(b + 4, "II*", 4));
        run_ms(100);
        CHECK(get("/fax.json") > 0 && has("\"flags\":2"));
        snprintf(path, sizeof path, "id=%d", ecm + 1);
        CHECK(post("/fax/delete", path) > 0 && has(" 303 "));
        CHECK(get("/fax.json") > 0 && has("\"faxes\":[]"));
    }

    kill(pid, SIGTERM);
    for (i = 0; i < 400 && !dead; i++) block(0, 0);
    close(line_fd);
    CHECK_EQ_I(waitpid(pid, &st, 0), pid);
    CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0);
    unlink(conf);
    v90mfax_destroy(snd); v90mfax_enc_destroy(enc);
    T_REPORT("ns_fax");
}
