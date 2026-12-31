/* The daemon's side of the received faxes (srv/faxsvc.c): when its memory is
 * there, and what the web server gets: the JSON, the list, a page's octets,
 * the file, delete. The faxes are written into the store as a call does. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "test.h"
#include "waketest.h"
#include "daemon.h"
#include "faxsvc.h"
#include "faxlog.h"

srv_t S[PORTS];
int   n_ports = 2;
static int warned;
uint32_t loop_ms;
void logf_(int level, const char *fmt, ...) { (void)fmt; if (level <= CFG_LOG_WARN) warned++; }

static unsigned long spare_kib = 65536;
static int asked;
static unsigned long available(void) { asked++; return spare_kib; }

static char buf[HTTPD_BODY_MAX];
static int has(const char *z) { return strstr(buf, z) != NULL; }
static int json(void) { return faxsvc_http.json(NULL, buf, sizeof buf); }
static size_t list(size_t cap)
{
    size_t n;
    memset(buf, 1, sizeof buf);
    n = faxsvc_list(buf, cap);
    CHECK(n < cap);
    if (cap < sizeof buf) CHECK(buf[cap] == 1);
    buf[n] = 0;
    return n;
}

static const cfg_t *pc;                             /* set: the clock runs */
/* a fax of n pages, octets each, as srv/faxcall.c writes one */
static uint32_t put(int port, const char *from, int n, size_t octets, v90mfax_end why)
{
    static uint8_t d[70000];
    v90mfax_page p;
    faxstore_t *s = S[0].fax->store;
    fax_t *f;
    size_t i;
    if (pc) faxsvc_send(pc, loop_ms, 0);            /* called every second during a call */
    f = fax_begin(s, port, 1767225599u);            /* 2025-12-31 23:59:59 */
    if (!f) return 0;
    for (i = 0; i < sizeof d; i++) d[i] = (uint8_t)(i * 5u + 1u);
    memset(&p, 0, sizeof p);
    p.width = 1728; p.xres = 8040; p.yres = 3850; p.coding = V90MFAX_MH;
    while (n--) {
        if (fax_page_begin(s, f, &p) || fax_write(s, f, d, octets)) return 0;
        fax_page_end(s, f, 1, 1143, 2);
    }
    snprintf(f->from, sizeof f->from, "%s", from);
    f->bitrate = 9600;
    if (why != V90MFAX_RUNNING) fax_end(s, f, 61, why);
    return f->id;
}

/* ---- the record of a call and its log, from events ---- */
static fax_rec_t R;
static int ev_rate = 9600;
static faxlog_t L;
static void ev(int type, int ours, int fcf, const void *fif, int n, int value, unsigned long ms)
{
    v90mfax_event e;
    memset(&e, 0, sizeof e);
    e.size = sizeof e; e.type = type; e.tx = ours; e.fcf = fcf; e.fif = fif; e.fif_len = n; e.value = value; e.ms = ms;
    e.snr_db10 = e.rx_level = -1; e.bitrate = ev_rate; e.modulation = V90MFAX_V29;
    faxlog_event(&L, &R, &e);
}
static int plain(void)
{
    const char *z;
    for (z = buf; *z; z++) if ((*z < 0x20 && *z != '\n') || *z > 0x7e) return 0;
    return 1;
}
static void records(void)
{
    static fax_t f;
    static const uint8_t dis[4] = { 0x00, 0xCE, 0xB9, 0x01 }, nss[3] = { 0xAD, 0x00, 0x80 }, nul[1] = { 0 };
    uint8_t id[20], all[256];
    char one[200];
    fax_how_t how;
    int i;
    for (i = 0; i < 256; i++) all[i] = (uint8_t)i;
    memset(&f, 0, sizeof f); f.state = FAX_KEPT; f.end = V90MFAX_LOST; f.first = f.last = FAX_NONE; f.port = 1;

    for (i = 0; i <= V90MFAX_PAGE_LOST; i++) CHECK(faxlog_end(i) && faxlog_end(i)[0]);
    /* nothing was heard */
    faxlog_begin(&L, &R); f.rec = R;
    CHECK(faxlog_text(NULL, &f, buf, sizeof buf) > 0 && has("no number given") && has("before anything was heard"));
    CHECK(has("Chosen by the sender (DCS): not received") && has("none was tried") && !has("Offered by the sender"));
    CHECK_EQ_I(faxlog_text(NULL, &f, buf, 8191), -1);

    /* our own DIS comes back: the sender did not offer it. A DTC is its offer */
    ev(V90MFAX_EV_FRAME, 1, 0x01, dis, 4, 0, 100);
    ev(V90MFAX_EV_FRAME, 0, 0x01, dis, 4, 0, 300); f.rec = R;
    CHECK(faxlog_text(NULL, &f, buf, sizeof buf) > 0 && !has("Offered by the sender") && has("perhaps our own"));
    ev(V90MFAX_EV_FRAME, 0, 0x81, dis, 4, 0, 400); f.rec = R;
    CHECK(faxlog_text(NULL, &f, buf, sizeof buf) > 0 && has("Offered by the sender (DTC): V.27ter, V.29"));

    /* numbers of any octets, the last one first; a country code's bits turned round */
    faxlog_begin(&L, &R);
    memset(id, ' ', sizeof id); memcpy(id, "\"\n>b<\x80\x00" "1", 8);
    ev(V90MFAX_EV_FRAME, 0, 0x42, id, 20, 0, 1000);
    ev(V90MFAX_EV_FRAME, 0, 0xC3, "21", 2, 0, 1100);
    ev(V90MFAX_EV_FRAME, 0, 0x45, all, 256, 0, 1200);
    ev(V90MFAX_EV_FRAME, 0, 0x44, nss, 3, 0, 1300); f.rec = R;
    CHECK(faxlog_text(NULL, &f, buf, sizeof buf) > 0 && plain());
    CHECK(has("From (TSI): 1<0x00><0x80><b><0x0a>\"\n"));
    CHECK(has("Subaddress (SUB): 12\n") && has("hexadecimal: b5 00 01\n"));
    faxlog_line(&f, 0, one, sizeof one);
    CHECK(strstr(one, "fax from 1<0x00>") == one && !strchr(one, '\n') && !strchr(one, '\x80'));
    faxlog_line(&f, 1, one, 20); CHECK(strlen(one) < 20);

    /* every code there is, with fields of every length */
    faxlog_begin(&L, &R);
    for (i = 0; i < 4 * 256; i++) ev(V90MFAX_EV_FRAME, i & 256, i & 255, i % 3 ? all : NULL, i % 3 ? i % 257 : 0, i, (unsigned long)i * 100u);
    f.rec = R;
    CHECK(faxlog_text(NULL, &f, buf, sizeof buf) > 0 && plain() && has("  ... 960 not kept\n") && has("  102.3  "));
    CHECK(has("  3.9  ") && !has("  4.0  ") && !has("  99.9  ") && has("  100.0  "));
    {   /* in the order of time */
        const char *z = strstr(buf, "\nTimeline"); double at, was = -1; int k = 0;
        for (z = z ? strchr(z + 1, '\n') : NULL; z && z[1]; z = strchr(z + 1, '\n'))
            if (sscanf(z + 1, "%lf  %*[sr]e", &at) == 1) { CHECK(at > was); was = at; k++; }
        CHECK_EQ_I(k, FAX_EVENTS);
    }

    /* why the speed changed: FTT, then the sender by itself, RTN, CTC */
    faxlog_begin(&L, &R);
    {
        static const struct { int ours, fcf, why; } s[5] = { { 1, 0x21, 0 }, { 1, 0x22, FAX_WHY_TRAINING }, { 1, 0x21, FAX_WHY_SENDER }, { 1, 0x32, FAX_WHY_ERRORS }, { 0, 0x48, FAX_WHY_ERRORS } };
        for (i = 0; i < 5; i++) { ev(V90MFAX_EV_FRAME, s[i].ours, s[i].fcf, NULL, 0, 0, 1); ev_rate -= 1000; ev(V90MFAX_EV_TCF, 0, 0, NULL, 0, 1500, 2); CHECK_EQ_I(R.speed[i].why, s[i].why); }
        CHECK(R.n_speeds == 5 && R.trains == 5 && R.failed == 1);
        ev_rate = 9600;
    }

    /* blocks: PPS, PPR, the frames again, a PPS whose MCF was lost, EOR */
    faxlog_begin(&L, &R);
    ev(V90MFAX_EV_FRAME, 0, 0x7D, nul, 1, 0, 1); ev(V90MFAX_EV_FRAME, 1, 0x3D, NULL, 0, 17, 2);
    ev(V90MFAX_EV_FRAME, 0, 0x7D, nul, 1, 0, 3); ev(V90MFAX_EV_FRAME, 1, 0x31, NULL, 0, 0, 4);
    ev(V90MFAX_EV_FRAME, 0, 0x7D, nul, 1, 0, 5); ev(V90MFAX_EV_REPEAT, 0, 0x7D, NULL, 0, 0, 5); ev(V90MFAX_EV_FRAME, 1, 0x31, NULL, 0, 0, 6);
    ev(V90MFAX_EV_FRAME, 0, 0x48, NULL, 0, 0, 7);
    ev(V90MFAX_EV_FRAME, 0, 0x7D, nul, 1, 0, 8); ev(V90MFAX_EV_FRAME, 1, 0x3D, NULL, 0, 3, 9);
    ev(V90MFAX_EV_FRAME, 0, 0x73, nul, 1, 0, 10); ev(V90MFAX_EV_FRAME, 1, 0x38, NULL, 0, 0, 11);
    faxlog_page(&L, &how);
    CHECK_EQ_I(how.blocks, 2); CHECK_EQ_I(how.pprs, 2); CHECK_EQ_I(how.frames, 20); CHECK_EQ_I(how.ctcs, 1); CHECK_EQ_I(how.eors, 1);
    CHECK_EQ_I(R.repeats, 1);
    faxlog_page(&L, &how); CHECK(!how.blocks && !how.frames && how.snr10 == -1);

    /* more changes of rate than are kept */
    for (i = 0; i < 40; i++) {
        v90mfax_event e; memset(&e, 0, sizeof e); e.size = sizeof e; e.type = V90MFAX_EV_TCF; e.modulation = V90MFAX_V29; e.bitrate = i & 1 ? 7200 : 9600; e.ms = 1000; e.snr_db10 = -1;
        faxlog_event(&L, &R, &e);
    }
    f.rec = R;
    CHECK(R.n_speeds == 40 && faxlog_text(NULL, &f, buf, sizeof buf) > 0 && has("  ... 32 not kept\n"));
    CHECK(!strcmp(faxlog_mod(99), "?") && faxlog_dbm0(15770) == 0 && faxlog_dbm0(1577) == -20 && faxlog_dbm0(0) == -70);

    /* the largest one there can be: 100 pages, all of the worst */
    {
        faxstore_t *s = S[0].fax->store;
        fax_t *g; uint32_t k = put(1, "x", FAX_CALL_PAGES, 9, V90MFAX_PAGE_REJECTED);
        int n, a;
        CHECK(k != 0);
        if (!(g = fax_by_id(s, k))) return;
        faxlog_begin(&L, &R);
        for (i = 0; i < 90; i++) ev(V90MFAX_EV_FRAME, 1, 0x3D, all, 256, 65535, 4000000000ul);
        for (i = 0x42; i < 0x46; i++) { memset(id, 0x80, 20); ev(V90MFAX_EV_FRAME, 0, i, id, 20, 0, 4000000000ul); }
        for (i = 0; i < FAX_PAGES; i++) memset(&s->page[i].how, 0xFF, sizeof s->page[i].how);
        g->rec = R;
        n = faxsvc_http.log(NULL, k, buf, sizeof buf);
        CHECK(n > 0 && plain() && has("Page 1:") && has("Timeline"));
        printf("  the longest log: %d of %d octets\n", n, HTTPD_BODY_MAX);
        /* less room: whole pages, how many are missing, and all of the timeline */
        for (a = 8192; a < n + 6000 && a < HTTPD_BODY_MAX; a += 97) {
            memset(buf, 1, sizeof buf);
            n = faxsvc_http.log(NULL, k, buf, (size_t)a);
            CHECK(n > 0 && n < a && buf[a] == 1 && has("Timeline") && plain() && buf[n - 1] == '\n');
        }
        CHECK(faxsvc_http.log(NULL, k, buf, 8192) > 0 && has(" more\n"));
        for (i = 0; i < FAX_PAGES; i++) memset(&s->page[i].how, 0, sizeof s->page[i].how);
        CHECK_EQ_I(faxsvc_http.act(NULL, k, HTTPD_FAX_DELETE), 0);
    }
}

/* what goes by itself: too old, or sent; the box's clock plays no part */
static void send_wait(wake_t *w) { faxsvc_send_wait(pc, 0, w); }
static void pass(const cfg_t *c, uint32_t s)
{
    static wake_t w;
    for (pc = c; s--;) { loop_ms += 1000; if (wake_step(&w, send_wait, loop_ms)) faxsvc_send(c, loop_ms, 0); }
}
static void cleaning(cfg_t *c)
{
    static uint8_t got[1000];
    faxstore_t *s = S[0].fax->store;
    uint32_t a, b, d;
    int i;
    while (fax_nth(s, 0)) CHECK_EQ_I(fax_delete(s, fax_nth(s, 0)->id), 0);
    loop_ms = 0xFFFFFFFFu - 1800000u;             /* the milliseconds wrap within the first hour */
    faxsvc_send(c, loop_ms, 0);
    /* no limit: it stays */
    a = put(1, "", 1, 100, V90MFAX_DONE); pass(c, 100 * 3600); CHECK(faxsvc_kept(a));
    fax_delete(s, a);
    /* two hours, from the end of the call, fetched or not */
    c->fax_keep = 2;
    a = put(1, "", 1, 100, V90MFAX_DONE); pass(c, 3600); b = put(2, "", 1, 100, V90MFAX_LOST);
    d = put(1, "", 1, 100, V90MFAX_RUNNING);
    pass(c, 3599); CHECK(faxsvc_kept(a)); pass(c, 1); CHECK(!faxsvc_kept(a) && faxsvc_kept(b));
    pass(c, 3600); CHECK(!faxsvc_kept(b) && faxsvc_kept(d));
    pass(c, 7200); CHECK(faxsvc_kept(d));       /* still coming: its time begins at its end */
    fax_end(s, fax_by_id(s, d), 1, V90MFAX_DONE);
    pass(c, 7199); CHECK(faxsvc_kept(d));
    /* being sent, then being downloaded: afterwards */
    s->busy = d; pass(c, 100); CHECK(faxsvc_kept(d));
    CHECK(faxsvc_http.tiff(NULL, d, 0, NULL, 0) > 0); s->busy = 0;
    for (i = 0; i < 5; i++) { pass(c, 50); CHECK(faxsvc_http.tiff(NULL, d, 0, got, sizeof got) > 0); }
    pass(c, 59); CHECK(faxsvc_kept(d)); pass(c, 1); CHECK(!faxsvc_kept(d));
    CHECK_EQ_I(faxsvc_http.tiff(NULL, d, 0, got, sizeof got), 0);
    /* every place taken by faxes nobody fetched: busy, until their time is over */
    for (i = 0; i < FAX_FAXES; i++) CHECK(put(1, "", 1, 100, V90MFAX_DONE));
    CHECK_EQ_I(fax_room(s), 0); pass(c, 7199); CHECK_EQ_I(fax_room(s), 0);
    pass(c, 1); CHECK(fax_room(s) >= FAX_ROOM && !fax_nth(s, 0));
    /* sent: only then, and only when asked for; one that failed or was downloaded stays */
    c->fax_keep = 0;
    a = put(1, "", 1, 100, V90MFAX_DONE); b = put(1, "", 1, 100, V90MFAX_DONE); d = put(1, "", 1, 100, V90MFAX_DONE);
    fax_flag(s, a, FAX_POSTED | FAX_FETCHED); fax_flag(s, b, FAX_FETCHED); fax_flag(s, d, FAX_FAILED);
    pass(c, 10); CHECK(faxsvc_kept(a));
    c->fax_post_delete = 1; pass(c, 1); CHECK(!faxsvc_kept(a) && faxsvc_kept(b) && faxsvc_kept(d));
    /* both: the one that cannot be sent goes by its age */
    c->fax_keep = 1; pass(c, 3600); CHECK(!fax_nth(s, 0)); CHECK_EQ_I(fax_used(s), 0);
    c->fax_keep = c->fax_post_delete = 0;
}

int main(void)
{
    static cfg_t c;
    static uint8_t got[200000];
    uint32_t a, b, open;
    size_t n, k;
    int end, i;

    cfg_default(&c);
    /* no number: no memory, and nothing to show but that */
    faxsvc_apply(&c, available); faxsvc_step();
    CHECK(!S[0].fax && !S[1].fax && !asked);
    CHECK(json() > 0 && has("\"size\":0"));
    CHECK(list(sizeof buf) > 0 && has("id=faxes") && has("off"));
    CHECK_EQ_I(faxsvc_http.data(NULL, 1, 1, 0, got, sizeof got, &end), -1);
    CHECK(faxsvc_http.tiff(NULL, 1, 0, NULL, 0) == 0 && faxsvc_http.act(NULL, 1, HTTPD_FAX_DELETE) == -1);
    CHECK_EQ_I(faxsvc_unfetched(), 0);

    /* a number, and too little memory: said once, asked again after a while */
    strcpy(c.fax_number, "329");
    spare_kib = 6000;
    for (i = 0; i < 100; i++) faxsvc_apply(&c, available);
    CHECK(!S[0].fax && asked == 1 && warned == 1);
    CHECK(list(sizeof buf) > 0 && has("memory"));
    spare_kib = 65536;
    for (i = 0; i < 3001; i++) { loop_ms += 10; faxsvc_apply(&c, available); }
    CHECK(S[0].fax && S[1].fax && S[0].fax != S[1].fax && S[0].fax->store == S[1].fax->store);
    if (!S[0].fax) T_REPORT("test_faxsvc");
    CHECK(S[0].fax->port == 1 && S[1].fax->port == 2 && asked == 3);
    CHECK(json() > 0 && has("\"size\":6291456") && has("\"faxes\":[]") && has("\"calls\":[]"));
    CHECK(list(sizeof buf) > 0 && has("No faxes"));

    a = put(1, "+1 555 <b>\"\\", 2, 70000, V90MFAX_DONE);
    b = put(2, "", 1, 10, V90MFAX_LOST);
    CHECK(a && b && a != b);
    CHECK_EQ_I(faxsvc_unfetched(), 2);
    CHECK(json() > 0);
    CHECK(has("\"from\":\"+1 555 \\u003cb\\u003e\\\"\\\\\""));
    CHECK(has("\"pages\":[[0,1728,8040,3850,1143,2,2,70000,0],[0,1728,8040,3850,1143,2,2,70000,0]]"));
    CHECK(list(sizeof buf) > 0 && !has("Incomplete") && !has("end mark"));
    /* the second page came without its end mark */
    {
        faxstore_t *s = S[0].fax->store;
        fax_page_t *p = fax_last_page(s, fax_by_id(s, a));
        p->how.no_end = 1;
        fax_by_id(s, a)->flags |= FAX_NO_END;
        CHECK(json() > 0 && has("1143,2,2,70000,0],[0,1728,8040,3850,1143,2,2,70000,1]]"));
        CHECK(list(sizeof buf) > 0 && has("<td>Incomplete<small>") && has("Pages without their end mark: 1</small>"));
        p->how.no_end = 0;
        fax_by_id(s, a)->flags &= (uint8_t)~FAX_NO_END;
    }
    CHECK(list(sizeof buf) > 0);
    CHECK(has("2025-12-31 23:59:59") && has("+1 555 &lt;b&gt;&quot;\\") && !has("<b>\""));
    CHECK(has("Line 1") && has("Line 2") && has("The line was lost") && has("9600"));
    CHECK(has("/fax/tiff?id=1") && has("action=/fax/delete"));
    CHECK(strstr(buf, "Line 2") < strstr(buf, "Line 1"));       /* the newest first */

    /* a page's octets in pieces, its end told with the last */
    for (n = 0, end = 0, i = 0; !end && i < 10; i++, n += k)
        k = (size_t)faxsvc_http.data(NULL, a, 2, (uint32_t)n, got + n, 30000, &end);
    CHECK(end && n == 70000 && got[0] == 1 && got[69999] == (uint8_t)(69999u * 5u + 1u));
    CHECK_EQ_I(faxsvc_http.data(NULL, a, 3, 0, got, sizeof got, &end), -1);
    CHECK_EQ_I(faxsvc_http.data(NULL, a, 0, 0, got, sizeof got, &end), -1);
    CHECK_EQ_I(faxsvc_http.data(NULL, 99, 1, 0, got, sizeof got, &end), -1);

    n = faxsvc_http.tiff(NULL, a, 0, NULL, 0);
    CHECK(n > 140000 && n < 141000);
    CHECK(faxsvc_http.tiff(NULL, a, 0, got, sizeof got) == n && !memcmp(got, "II*", 4));
    CHECK_EQ_I(faxsvc_http.act(NULL, a, HTTPD_FAX_DONE), 0);
    CHECK_EQ_I(faxsvc_unfetched(), 1);
    CHECK(list(sizeof buf) > 0 && has("Downloaded"));

    /* sent on: nothing is said of it without an address; what failed can be sent again */
    CHECK(!has("Waiting") && !has("Send again"));
    CHECK_EQ_I(faxsvc_http.act(NULL, a, HTTPD_FAX_POST), -1);
    strcpy(c.fax_post_url, "ftp://127.0.0.1:1/in");
    faxsvc_send(&c, 1000, 0);
    CHECK(list(sizeof buf) > 0 && has("Waiting to be sent") && !has("Send again"));
    fax_flag(S[0].fax->store, a, FAX_FAILED);
    CHECK(list(sizeof buf) > 0 && has("<small>Failed</small>") && has("formaction=/fax/post>Send again<"));
    CHECK_EQ_I(faxsvc_http.act(NULL, a, HTTPD_FAX_POST), 0);
    CHECK(list(sizeof buf) > 0 && !has("Send again"));
    fax_flag(S[0].fax->store, a, FAX_FAILED | FAX_POSTED);
    c.fax_post_url[0] = 0;
    faxsvc_send(&c, 1010, 0);
    CHECK(list(sizeof buf) > 0 && has("<small>Sent</small>") && !has("Send again"));

    /* one that is still coming can be looked at, not deleted */
    open = put(1, "", 1, 100, V90MFAX_RUNNING);
    CHECK(open && faxsvc_http.data(NULL, open, 1, 0, got, sizeof got, &end) == 100);
    CHECK(faxsvc_http.act(NULL, open, HTTPD_FAX_DELETE) == -1 && faxsvc_http.tiff(NULL, open, 0, NULL, 0) == 0);
    CHECK_EQ_I(faxsvc_unfetched(), 2);
    CHECK(list(sizeof buf) > 0 && has("Receiving"));
    fax_end(S[0].fax->store, fax_by_id(S[0].fax->store, open), 1, V90MFAX_DONE);
    CHECK_EQ_I(faxsvc_http.act(NULL, open, HTTPD_FAX_DELETE), 0);

    /* a call that is taken shows before its first page does */
    CHECK_EQ_I(faxcall_begin(S[1].fax, "329", 14400, 100, 1000, 0, -1), 0);
    CHECK(json() > 0 && has("\"calls\":[{\"port\":2,") && has("\"page\":0"));
    CHECK_EQ_I(faxsvc_http.live(NULL, 1, S[1].fax->view, 0, got, sizeof got), -1);
    CHECK_EQ_I(faxsvc_http.live(NULL, 2, S[1].fax->view + 1, 0, got, sizeof got), -1);
    CHECK_EQ_I(faxsvc_http.live(NULL, 3, S[1].fax->view, 0, got, sizeof got), -1);
    CHECK_EQ_I(faxsvc_http.live(NULL, 2, S[1].fax->view, 0, got, sizeof got), 0);
    strcpy(S[1].fax->st.far_id, "1\n2\x80");
    S[1].fax->f = fax_begin(S[1].fax->store, 2, 1);
    { v90mfax_page p; memset(&p, 0, sizeof p); p.width = 1728; p.xres = 8031; p.yres = 7700; p.coding = V90MFAX_MR; CHECK_EQ_I(fax_page_begin(S[1].fax->store, S[1].fax->f, &p), 0); }
    CHECK_EQ_I(fax_write(S[1].fax->store, S[1].fax->f, (const uint8_t *)"coded", 5), 0);
    CHECK(json() > 0 && has("\"page\":1,\"form\":[1,1728,8031,7700],\"from\":\"1?2?\"}"));
    CHECK_EQ_I(faxsvc_http.live(NULL, 2, S[1].fax->view, 1, got, sizeof got), 4); CHECK(!memcmp(got, "oded", 4));
    CHECK(faxsvc_http.log(NULL, S[1].fax->f->id, buf, sizeof buf) > 0 && has("Result: Receiving\n") && has("answer not yet") && !has("SNR 0"));
    CHECK(json() > 0 && has("\"rows\":0") && has("\"trains\":0"));
    { uint32_t id = S[1].fax->f->id; faxcall_gone(S[1].fax); CHECK_EQ_I(faxsvc_http.act(NULL, id, HTTPD_FAX_DELETE), 0); }

    records();
    /* the totals, and a call that left no page */
    CHECK_EQ_I(faxsvc_http.log(NULL, 0, buf, sizeof buf), -1); CHECK_EQ_I(faxsvc_http.log(NULL, 999, buf, sizeof buf), -1);
    CHECK_EQ_I(faxcall_begin(S[0].fax, "1", 14400, 100, 1000, 1767225599u, -1), 0);
    n = (size_t)S[0].fax->store->seq;
    faxcall_gone(S[0].fax);
    CHECK(S[0].fax->store->seq != n);   /* the page asks for the list again */
    CHECK(list(sizeof buf) > 0 && has("2 calls, 1 fax, 0 pages confirmed<br>Not complete: 2 x The line was lost") && has("href=\"/fax/log?id=0\"") && has("data-pop href=\"/fax/log?id=1\""));
    CHECK(faxsvc_http.log(NULL, 0, buf, sizeof buf) > 0 && has("Fax, line 1, 2025-12-31 23:59:59 UTC\n") && has("the line was hung up"));

    /* no number any more: the faxes stay until they are deleted */
    c.fax_number[0] = 0;
    faxsvc_apply(&c, available);
    CHECK(S[0].fax && json() > 0 && has("\"id\":2,"));
    CHECK_EQ_I(faxsvc_http.act(NULL, a, HTTPD_FAX_DELETE), 0);
    CHECK_EQ_I(faxsvc_http.act(NULL, b, HTTPD_FAX_DELETE), 0);
    faxsvc_apply(&c, available);
    CHECK(!S[0].fax && !S[1].fax);

    /* full-call recording shares the half: another store, but not while a fax is there */
    strcpy(c.fax_number, "329"); spare_kib = 12000;
    CHECK_EQ_I(faxsvc_size(), 0);
    faxsvc_apply(&c, available); CHECK_EQ_I(faxsvc_size(), 6000u * 1024u);
    a = put(1, "", 1, 100, V90MFAX_DONE); c.diag_full = 1;
    faxsvc_apply(&c, available); CHECK(faxsvc_kept(a)); CHECK_EQ_I(faxsvc_size(), 6000u * 1024u);
    CHECK_EQ_I(faxsvc_http.act(NULL, a, HTTPD_FAX_DELETE), 0);
    faxsvc_apply(&c, available); CHECK_EQ_I(faxsvc_size(), 3000u * 1024u);
    c.diag_full = 0;
    faxsvc_apply(&c, available); CHECK_EQ_I(faxsvc_size(), 6000u * 1024u);
    spare_kib = 65536;

    /* as many faxes, and as many pages, as are kept: all of it fits */
    faxsvc_apply(&c, available);
    CHECK(S[0].fax != NULL);
    for (i = 0; i < FAX_FAXES; i++) CHECK(put(1, "<<<<<<<<<<<<<<<<<<<<", i < FAX_FAXES - 1 ? 8 : 8, 9, V90MFAX_PAGE_REJECTED));
    CHECK(json() > 0 && has("]}\n") && has("\"id\":38,") && has("\"id\":7,"));
    /* the numbers go on from the store before, whose last fax was 6 */
    CHECK(faxsvc_kept(7) && faxsvc_kept(38) && !faxsvc_kept(6) && !faxsvc_kept(39));
    printf("  the largest JSON: %d of %d octets\n", (int)strlen(buf), HTTPD_BODY_MAX);
    n = list(sizeof buf - 6000);
    CHECK(has("id=7>") && has("</section>"));
    printf("  the longest list: %d of %d octets\n", (int)n, HTTPD_BODY_MAX - 6000);
    /* less room: whole rows only, and how many are missing */
    CHECK(list(5000) > 0 && has("</section>") && has("more"));
    for (i = 0; i < 2000; i += 7) list((size_t)i + 1);

    cleaning(&c);
    faxsvc_release();
    CHECK(!S[0].fax && !S[1].fax && faxsvc_unfetched() == 0);
    T_REPORT("test_faxsvc");
}
