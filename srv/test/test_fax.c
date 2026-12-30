/* Whole fax calls through the server: hook switch, DTMF dialling, a sending
 * fax machine (the library's own), G.711 mu-law with noise and echo between
 * them, and what the store and the call history then have. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "srv.h"
#include "channel.h"
#include "../faxcall.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define FS 8000
#define FAXNUM "5550100"
#define ROWS 220                    /* a page of these tests; 1728 pixels wide */

static srv_t S;
static faxstore_t store;
static uint8_t mem[FAX_STORE_MAX];
static faxcall_t fc;
static fax_totals_t totals;
static v90mfax_dec_t *dec;
static channel_t CH;
static int hook;
static uint8_t s_tx = 0xFF;
static double c_tx;
static long now;

/* ---- the sending machine: pages of ROWS rows, each page another pattern ---- */
static v90mfax_t *snd;
static struct {
    int pages, coding, yres, row, page, qn, qp, begun, resent;
    v90mfax_enc_t *enc;
    uint8_t q[V90MFAX_ROW_MAX];
} tx;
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
    /* the library would rather send MH than MR without error correction; an
     * older machine that sends MR does not ask */
    if (want && tx.coding == V90MFAX_MR && want->coding == V90MFAX_MH) return 0;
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
        if (tx.row > ROWS) return 0;
        row_of(tx.page, tx.row, r);
        tx.qn = tx.row < ROWS ? v90mfax_enc_row(tx.enc, r, tx.q, sizeof tx.q) : v90mfax_enc_end(tx.enc, tx.q, sizeof tx.q);
        tx.qp = 0; tx.row++;
    }
    if (max > tx.qn - tx.qp) max = tx.qn - tx.qp;
    memcpy(b, tx.q + tx.qp, (size_t)max); tx.qp += max;
    return max;
}
static const char *sender_id = "+1 555 0199";
static void sender(unsigned rates, int ecm, int coding, int pages)
{
    v90mfax_cfg c;
    v90mfax_cfg_default(&c);
    c.calling = 1; c.rates = rates; c.ecm = ecm;
    c.codings = 1u << V90MFAX_MH | 1u << V90MFAX_MR | (ecm ? 1u << V90MFAX_MMR : 0);
    strcpy(c.id, sender_id);
    c.next_page = next_page; c.peek_page = peek_page; c.read = read_page; c.rewind = rewind_page;
    v90mfax_enc_destroy(tx.enc); memset(&tx, 0, sizeof tx);
    tx.pages = pages; tx.coding = coding; tx.yres = 7700;
    v90mfax_destroy(snd);
    snd = v90mfax_create(&c, NULL);
    CHECK(snd != NULL);
}

/* ---- the line ---- */
static int calling;                 /* the sending machine is on the line */
static int hurt_trains, trains;     /* the first hurt_trains tries of a rate meet noise */
static long hurt_page;              /* so much of a page signal, samples, meets noise */
static long max_ms;
static uint32_t rnd = 1;
static int noise(int peak) { rnd = rnd * 1664525u + 1013904223u; return (int)(rnd >> 8) % (2 * peak + 1) - peak; }

/* a browser on the Fax page: once a second it asks for what has come of the
 * page since, and begins anew when the view is another one */
static struct { size_t n; uint8_t b[FAX_STORE_MAX]; } seen_of[4];      /* by page */
static long ahead;                  /* the most octets seen that the store did not have yet */
static int  views, live_wrong;
static int  told;                   /* during page 1: 1 SNR, 2 level, 4 rows, 8 frames */
static void look(void)
{
    static uint32_t view; static int at_page;
    v90mfax_page p; uint32_t len; size_t k; int n = faxcall_live(&fc, &p, &len);
    const fax_page_t *q = n && fc.f ? fax_page(&store, fc.f, n) : NULL;
    if (!n) return;
    if (fc.st.reserved[V90MFAX_ST_PHASE] == V90MFAX_PH_PAGE && n == 1) {
        if (fc.st.snr_db10 > 0) told |= 1;
        if (fc.st.rx_level > 0) told |= 2;
        if (fc.st.reserved[V90MFAX_ST_ROWS] > 0) told |= 4;
        if (fc.st.reserved[V90MFAX_ST_FRAMES] > 0) told |= 8;
    }
    if (n > 3 || p.width != 1728 || p.coding != tx.coding || p.yres != tx.yres) { live_wrong++; return; }
    if (fc.view != view || !views) { views++; view = fc.view; seen_of[n].n = 0; }
    else if (n != at_page) live_wrong++;
    at_page = n;
    while ((k = faxcall_live_read(&fc, seen_of[n].n, seen_of[n].b + seen_of[n].n, 1000)) > 0) seen_of[n].n += k;
    if (seen_of[n].n != len) live_wrong++;
    if ((long)len - (q ? (long)q->octets : 0) > ahead) ahead = (long)len - (q ? (long)q->octets : 0);
}
/* what the browser had of page n is how the kept page begins, most of it */
static void check_seen(const fax_t *f, int n, int kept)
{
    static uint8_t b[FAX_STORE_MAX];
    size_t k = fax_read(&store, fax_page(&store, f, kept), 0, b, sizeof b);
    CHECK_EQ_I(live_wrong, 0);
    CHECK(seen_of[n].n > k / 2 && seen_of[n].n <= k && !memcmp(b, seen_of[n].b, seen_of[n].n));
}

/* A sender whose carrier goes off 36 bits (7.5 ms at 4800) before the end of a page: its
 * samples wait 100 ms, and at the end of a signal of more than 4 s the last
 * 17.5 ms are taken out, 10 ms of them V.27ter's ones after the data */
static int early;
static int16_t carrier_off_early(int16_t y)
{
    static int16_t late[800];
    static long at, sound; static int quiet;
    int16_t out = late[at % 800];
    int i;
    late[at++ % 800] = y;
    sound++;
    quiet = y ? 0 : quiet + 1;
    if (quiet == 20) {                  /* 2.5 ms of zeros: the signal is over */
        if (sound > 4 * FS) for (i = 1; i <= 160; i++) late[(at - i) % 800] = 0;
        sound = 0;
    }
    return out;
}

static void step(double tone)
{
    static int was;
    double crx; uint8_t rx; int16_t x, y;
    int ph = fc.running ? fc.st.reserved[V90MFAX_ST_PHASE] : 0, bad = 0;
    channel_tick(&CH, s_tx, hook ? c_tx : 0.0, &crx, &rx);
    if (!hook) rx = 0xFF;
    if (ph == V90MFAX_PH_TRAIN && was != ph) trains++;
    was = ph;
    if (ph == V90MFAX_PH_TRAIN && trains <= hurt_trains) bad = 1;
    if (ph == V90MFAX_PH_PAGE && hurt_page > 0) { bad = 1; hurt_page--; }
    if (bad) { int v = v90m_g711_decode(0, rx) + noise(9000); rx = v90m_g711_encode(0, (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v)); }
    s_tx = srv_tick(&S, hook, rx);
    if (now % 80 == 0) fax_count_step(&store);
    if (now % 8000 == 0) look();
    x = (int16_t)lround(crx);
    if (calling) { v90mfax_run(snd, &x, &y, 1); c_tx = early ? carrier_off_early(y) : y; } else c_tx = tone;
    now++;
}
static void run_ms(long ms) { long i; for (i = 0; i < ms * 8; i++) step(0); }

static void setup(cfg_t *c)
{
    static const double one[1] = { 1.0 };
    static double *fmem;
    channel_cfg cc;
    memset(&cc, 0, sizeof cc);
    cc.ds_noise_dbfs = cc.us_noise_dbfs = -60; cc.ds_taps = one; cc.ds_ntaps = 1; cc.us_taps = one; cc.us_ntaps = 1;
    cc.echo_gain = 0.15; cc.echo_delay = 21; cc.full_scale = 32124.0; cc.seed = 3;
    channel_init(&CH, &cc);
    hook = calling = 0; s_tx = 0xFF; c_tx = 0; now = 0; hurt_trains = trains = 0; hurt_page = 0;
    memset(seen_of, 0, sizeof seen_of); ahead = 0; views = live_wrong = told = 0;
    cfg_default(c);
    strcpy(c->line_number, "5551234"); strcpy(c->fax_number, FAXNUM); strcpy(c->admin_password, "x");
    if (!fmem) { fmem = malloc(v90mfax_size()); dec = malloc(v90mfax_dec_size()); }
    fax_init(&store, mem, sizeof mem, dec);
    faxcall_init(&fc, &store, fmem, 1);
    memset(&totals, 0, sizeof totals); fc.totals = &totals;
    srv_init(&S, c, 41, NULL, NULL);
    srv_set_fax(&S, &fc);
    srv_set_clock(&S, 1800000000u);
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
/* dials and lets the sender run; 0 when the call is over at both ends */
static int call(const char *num, long max_s)
{
    long i, from;
    dial(num);
    for (i = 0; i < 40000L * 8 && S.tel.state != TEL_ANSWERED && S.tel.state != TEL_BUSY && S.tel.state != TEL_INTERCEPT; i++) step(0);
    if (S.tel.state != TEL_ANSWERED) return -1;
    calling = 1; from = now;
    for (i = 0; i < max_s * FS && (v90mfax_ended(snd) == V90MFAX_RUNNING || S.tel.state == TEL_ANSWERED); i++) step(0);
    if ((now - from) / 8 > max_ms) max_ms = (now - from) / 8;
    return v90mfax_ended(snd) == V90MFAX_RUNNING || S.tel.state == TEL_ANSWERED ? 1 : 0;
}
static void hang_up(void) { calling = 0; hook = 0; run_ms(700); CHECK_EQ_I(S.status.line, ST_LINE_IDLE); }

/* the rows of a kept page against the ones sent */
static int seen, unlike, rows_bad, cur_page;
static void on_row(void *u, const uint8_t *r, int bad)
{
    uint8_t w[216];
    (void)u; row_of(cur_page, seen++, w);
    if (bad) rows_bad++; else if (memcmp(w, r, 216)) unlike++;
}
static void check_page(const fax_t *f, int n, int page, int rows)
{
    const fax_page_t *p = f ? fax_page(&store, f, n) : NULL;
    uint8_t b[500]; size_t k; uint32_t at = 0; v90mfax_dec_t *d;
    CHECK(p != NULL);
    if (!p) return;
    seen = unlike = rows_bad = 0; cur_page = page;
    d = v90mfax_dec_create(p->coding, p->width, on_row, NULL);
    while ((k = fax_read(&store, p, at, b, sizeof b)) > 0) { v90mfax_dec_write(d, b, k); at += (uint32_t)k; }
    v90mfax_dec_end(d, NULL); v90mfax_dec_destroy(d);
    CHECK_EQ_I(seen, rows); CHECK_EQ_I(unlike + rows_bad, 0);
}

static int sent_ok(void)
{
    v90mfax_status st; st.size = sizeof st;
    v90mfax_get_status(snd, &st);
    return st.pages;
}

/* the log of a fax, or of the last call */
static char text[40000];
static int show_logs;                   /* they are printed */
static int says(const char *z) { return strstr(text, z) != NULL; }
static void read_log(const fax_t *f)
{
    text[0] = 0;
    CHECK(faxlog_text(&store, f, text, sizeof text) > 0);
    if (show_logs) puts(text);
}
static int how_many(const char *z)
{
    const char *p = text; int n = 0;
    while ((p = strstr(p, z)) != NULL) { n++; p++; }
    return n;
}

/* ---- the tests ---- */
static void rates(int ecm)
{
    static const struct { unsigned rates; int max, hurt, want; const char *name; } m[] = {
        { V90MFAX_V27TER, 2400, 0, 2400, "V.27ter" }, { V90MFAX_V27TER, 14400, 0, 4800, "V.27ter" },
        { V90MFAX_V27TER | V90MFAX_V29, 14400, 1, 7200, "V.29" }, { V90MFAX_V27TER | V90MFAX_V29, 9600, 0, 9600, "V.29" },
        { V90MFAX_RATES_ALL, 14400, 3, 7200, "V.17" }, { V90MFAX_RATES_ALL, 14400, 2, 9600, "V.17" },
        { V90MFAX_RATES_ALL, 14400, 1, 12000, "V.17" }, { V90MFAX_RATES_ALL, 14400, 0, 14400, "V.17" },
        { V90MFAX_RATES_ALL, 9600, 0, 9600, "V.29, the setting" }, { V90MFAX_RATES_ALL, 4800, 0, 4800, "V.27ter, the setting" },
        { V90MFAX_RATES_ALL, 2400, 0, 2400, "V.27ter, the setting" },
    };
    size_t i; int coding;
    for (i = 0; i < sizeof m / sizeof m[0]; i++) for (coding = 0; coding < (ecm ? 3 : 2); coding++) {
        cfg_t c; const fax_t *f; const st_call_t *h; int k, before = t_fails;
        if (coding != (int)(i % (ecm ? 3 : 2)) && m[i].hurt) continue;
        setup(&c); c.fax_max = m[i].max; srv_reconfigure(&S, &c);
        sender(m[i].rates, ecm, coding, 2);
        hurt_trains = m[i].hurt;
        CHECK_EQ_I(call(FAXNUM, 240), 0);
        CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
        hang_up(); run_ms(300);
        f = fax_nth(&store, 0);
        CHECK(f && !fax_nth(&store, 1));
        if (!f) continue;
        CHECK_EQ_I(f->state, FAX_KEPT); CHECK_EQ_I(f->end, V90MFAX_DONE); CHECK_EQ_I(f->n_pages, 2);
        CHECK_EQ_I(f->ecm, ecm); CHECK_EQ_I(f->bitrate, m[i].want); CHECK_EQ_I(f->port, 1);
        CHECK(f->time > 1800000000u && f->seconds > 5); CHECK(!strcmp(f->from, "+1 555 0199"));
        for (k = 1; k <= 2; k++) {
            const fax_page_t *p = fax_page(&store, f, k);
            CHECK_EQ_I(p->state, FAX_PAGE_GOOD); CHECK_EQ_I(p->rows, ROWS); CHECK_EQ_I(p->bad, 0);
            CHECK_EQ_I(p->coding, coding); CHECK_EQ_I(p->yres, 7700);
            check_page(f, k, k - 1, ROWS); check_seen(f, k, k);
        }
        /* the record: a failed training each for the hurt ones, and a step down after it */
        {
            const fax_rec_t *r = &f->rec; char z[80];
            CHECK_EQ_I(r->failed, m[i].hurt); CHECK_EQ_I(r->trains, m[i].hurt + 1); CHECK_EQ_I(r->retrains, 0);
            CHECK(r->n_speeds >= 1 && r->n_speeds <= m[i].hurt + 1 && faxlog_speed(r)->rate == m[i].want);
            for (k = 1; k < r->n_speeds; k++) CHECK(r->speed[k].why == FAX_WHY_TRAINING && r->speed[k].rate < r->speed[k-1].rate);
            CHECK(!r->crps && !r->late && !r->repeats && r->min_snr10 > 200 && r->min_level > 100 && r->dcn && f->good == 2);
            for (k = 1; k <= 2; k++) {
                const fax_page_t *p = fax_page(&store, f, k); const fax_how_t *h = &p->how;
                long ms = (long)p->octets * 8000 / m[i].want;
                CHECK(h->rate == m[i].want && h->answer == 0x31 && !h->again && h->snr10 > 200 && h->level > 100);
                CHECK((long)h->ms > ms - 100 && (long)h->ms < ms * 5 / 4 + 1500);
                CHECK(ecm ? h->blocks == 1 && !h->pprs && !h->frames && !h->eors && !h->ctcs : !h->blocks);
            }
            read_log(f);
            CHECK(says("From (TSI): +1 555 0199\n") && says("Result: Complete after") && !says("Cause:") && !says("Offered by the sender"));
            CHECK(says("CED tone") && says("sent      DIS") && says("received  TSI") && says("sent      CFR") && says("received  DCN"));
            CHECK_EQ_I(how_many("sent      FTT"), m[i].hurt); CHECK_EQ_I(how_many(": the training failed\n"), r->n_speeds - 1);
            CHECK_EQ_I(how_many("answer MCF"), 2);
            snprintf(z, sizeof z, "Chosen by the sender (DCS): %s %d bit/s; %s", faxlog_mod(faxlog_speed(r)->mod), m[i].want, ecm ? "error correction, frames of" : "no error correction");
            CHECK(says(z));
        }
        CHECK_EQ_I(told, ecm ? 1 | 2 | 8 : 1 | 2 | 4);
        CHECK_EQ_I(views, 2);
        if (ecm) CHECK(ahead > 1000); else CHECK_EQ_I(ahead, 0);
        h = status_call(&S.status, 0);
        CHECK(h && h->modulation == ST_MOD_FAX && h->up_bps == (uint32_t)m[i].want && h->end == ST_END_CALLER_HANGUP && h->fax == f->id);
        CHECK(h && h->tel_result == ST_TEL_ANSWERED && !h->neg.valid && !strcmp(h->dialed, FAXNUM) && h->duration_s > 5);
        printf("  %-20s %5d bit/s, %s, %s: %s\n", m[i].name, f->bitrate, coding == 0 ? "MH" : coding == 1 ? "MR" : "MMR",
               ecm ? "error correction" : "none", t_fails == before ? "2 pages" : "FAILED");
    }
}

/* a page that comes with many bad rows is refused, and sent again */
static void refused(int ecm)
{
    cfg_t c; const fax_t *f; int i, good = 0, n = 0;
    setup(&c); sender(V90MFAX_RATES_ALL, ecm, V90MFAX_MH, 1);
    hurt_page = ecm ? 4000 : 14000;
    CHECK_EQ_I(call(FAXNUM, 300), 0);
    hang_up(); run_ms(300);
    f = fax_nth(&store, 0);
    CHECK(f != NULL);
    if (!f) return;
    for (i = 1; i <= f->n_pages; i++) { const fax_page_t *p = fax_page(&store, f, i); n++; if (p->state == FAX_PAGE_GOOD) { good++; check_page(f, i, 0, ROWS); } }
    CHECK_EQ_I(good, 1); check_seen(f, n, n);
    read_log(f);
    if (ecm) {
        const fax_how_t *h = &fax_page(&store, f, 1)->how;
        CHECK(h->pprs >= 1 && h->frames >= 1 && h->blocks == 1 && h->answer == 0x31 && says("frames asked for again") && says("PPR: frames asked for again, "));
        CHECK_EQ_I(f->rec.retrains, 0);
    } else {
        CHECK(f->rec.retrains >= 1 && how_many("sent      RTN") == 1 && says("after the first page 1\n"));
        CHECK(fax_page(&store, f, n)->how.answer == 0x31 && (fax_page(&store, f, n)->how.again & 0x7F) == 1 && says("sent again 1 time"));
    }
    if (!ecm) CHECK(views > 1);
    CHECK_EQ_I(sent_ok(), 1);
    if (ecm) CHECK_EQ_I(n, 1); else CHECK(tx.resent >= 1);
    printf("  a damaged page, %s: sent again %d times, %d kept, %d of them good, at %d bit/s\n", ecm ? "error correction" : "none", tx.resent, n, good, f->bitrate);
}

/* two pages whose signal ends without the end mark are kept, and marked */
static void without_end(void)
{
    cfg_t c; const fax_t *f; int i;
    setup(&c); sender(V90MFAX_V27TER, 0, V90MFAX_MH, 2);
    early = 1;
    CHECK_EQ_I(call(FAXNUM, 300), 0);
    hang_up(); run_ms(300);
    early = 0;
    f = fax_nth(&store, 0);
    CHECK(f && f->n_pages == 2 && f->end == V90MFAX_DONE);
    if (!f) return;
    for (i = 1; i <= f->n_pages; i++) {
        const fax_page_t *p = fax_page(&store, f, i);
        CHECK(p->state == FAX_PAGE_GOOD && p->how.no_end == 1 && p->rows == ROWS && !p->bad);
        printf("  a page without its end mark: %ld rows, %ld bad\n", (long)p->rows, (long)p->bad);
    }
    CHECK(!strcmp(faxlog_result(f), "Incomplete") && totals.no_end == 1 && !totals.end[V90MFAX_DONE]);
    {
        char z[400];
        faxlog_line(f, 0, z, sizeof z); CHECK(strstr(z, "2 pages confirmed, Incomplete; ") != NULL);
    }
    read_log(f);
    CHECK_EQ_I(how_many("Result: Incomplete after "), 1); CHECK_EQ_I(how_many("Complete"), 0);
    CHECK_EQ_I(how_many("incomplete (no end mark)"), 2); CHECK_EQ_I(how_many("received  a page without its end mark (RTC)\n"), 2);
    CHECK_EQ_I(sent_ok(), 2);
    /* the mark is the page's, not the next call's */
    setup(&c); sender(V90MFAX_V27TER, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 300), 0);
    hang_up(); run_ms(300);
    f = fax_nth(&store, 0);
    CHECK(f && f->n_pages == 1 && !fax_page(&store, f, 1)->how.no_end);
    if (f) CHECK(!strcmp(faxlog_result(f), "Complete"));
}

/* what nobody fetched fills the store: the page is not confirmed */
static void full(int ecm)
{
    cfg_t c; fax_t *f; const fax_t *g; v90mfax_page p; uint8_t b[4096]; uint32_t old, left; int i;
    setup(&c);
    memset(&p, 0, sizeof p); p.width = 1728; p.xres = 8031; p.yres = 7700;
    memset(b, 0x5A, sizeof b);
    fax_init(&store, mem, FAX_ROOM + 40 * FAX_PIECE, dec);
    f = fax_begin(&store, 2, 1); fax_page_begin(&store, f, &p);
    for (i = 0; i < 39; i++) CHECK_EQ_I(fax_write(&store, f, b, sizeof b), 0);
    fax_page_end(&store, f, 1, 10, 0); fax_end(&store, f, 1, V90MFAX_DONE); old = f->id;
    /* enough for the call to be taken, and then the other line's fax takes it */
    sender(V90MFAX_RATES_ALL, ecm, V90MFAX_MH, 3);
    dial(FAXNUM);
    for (i = 0; i < 40000 * 8 && S.tel.state != TEL_ANSWERED; i++) step(0);
    CHECK_EQ_I(S.tel.state, TEL_ANSWERED);
    f = fax_begin(&store, 2, 1); fax_page_begin(&store, f, &p);
    left = store.free - 6;
    for (i = 0; i < (int)left; i++) CHECK_EQ_I(fax_write(&store, f, b, sizeof b), 0);
    fax_page_end(&store, f, 1, 10, 0); fax_end(&store, f, 1, V90MFAX_DONE);
    calling = 1;
    for (i = 0; i < 240 * FS && (v90mfax_ended(snd) == V90MFAX_RUNNING || S.tel.state == TEL_ANSWERED); i++) step(0);
    CHECK(v90mfax_ended(snd) != V90MFAX_RUNNING && v90mfax_ended(snd) != V90MFAX_DONE);
    hang_up();
    CHECK(fax_by_id(&store, old) && fax_page(&store, fax_by_id(&store, old), 1)->octets == 39 * 4096);
    CHECK(fax_by_id(&store, f->id) == f);
    /* the sending machine holds exactly the pages that are here for confirmed */
    g = fax_nth(&store, 0); if (g == f) g = NULL;
    for (i = 0; g && i < g->n_pages; i++) { CHECK_EQ_I(fax_page(&store, g, i + 1)->state, FAX_PAGE_GOOD); check_page(g, i + 1, i, ROWS); }
    CHECK_EQ_I(sent_ok(), g ? g->n_pages : 0); CHECK(sent_ok() < 3);
    if (g) CHECK(g->flags & FAX_CUT);
    printf("  no room, %s: %d of 3 pages confirmed and %d kept, the sender's end %d\n", ecm ? "error correction" : "none", sent_ok(), g ? g->n_pages : 0, v90mfax_ended(snd));
    /* the next caller hears busy tone; once a fax is fetched there is room */
    sender(V90MFAX_RATES_ALL, ecm, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 240), -1); CHECK_EQ_I(S.tel.state, TEL_BUSY);
    hang_up(); CHECK(status_call(&S.status, 0)->tel_result == ST_TEL_BUSY);
    fax_flag(&store, old, FAX_FETCHED);
    sender(V90MFAX_RATES_ALL, ecm, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 240), 0); CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
    hang_up();
    CHECK(fax_by_id(&store, f->id) == f);
}

/* every place for a fax is taken and memory is left: busy tone, and the next
 * call is taken once one fax was deleted */
static void places(void)
{
    cfg_t c; fax_t *f; v90mfax_page p; int i;
    setup(&c);
    memset(&p, 0, sizeof p); p.width = 1728; p.xres = 8031; p.yres = 7700;
    for (i = 0; i < FAX_FAXES; i++) {
        f = fax_begin(&store, 2, 1); CHECK_EQ_I(fax_page_begin(&store, f, &p), 0); CHECK_EQ_I(fax_write(&store, f, (const uint8_t *)"page", 4), 0);
        fax_page_end(&store, f, 1, 1, 0); fax_end(&store, f, 1, V90MFAX_DONE);
    }
    sender(V90MFAX_RATES_ALL, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 240), -1); CHECK_EQ_I(S.tel.state, TEL_BUSY);
    printf("  no place for a fax: the sender's end %d, line state %d\n", v90mfax_ended(snd), (int)S.tel.state);
    hang_up();
    CHECK_EQ_I(fax_delete(&store, fax_nth(&store, 3)->id), 0);
    sender(V90MFAX_RATES_ALL, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 240), 0); CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
    hang_up();
}

/* more pages than a fax may have: those before stay, the next is not
 * confirmed, and the result names the reason */
static void too_many(int ecm)
{
    cfg_t c; const fax_t *f; char z[200]; int i;
    setup(&c); c.fax_pages = 2; srv_reconfigure(&S, &c);
    sender(V90MFAX_RATES_ALL, ecm, V90MFAX_MH, 2);
    CHECK_EQ_I(call(FAXNUM, 240), 0); CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE); hang_up();
    f = fax_nth(&store, 0); CHECK(f && f->n_pages == 2 && !(f->flags & FAX_OVER) && f->end == V90MFAX_DONE);
    sender(V90MFAX_RATES_ALL, ecm, V90MFAX_MH, 3);
    CHECK_EQ_I(call(FAXNUM, 240), 0); CHECK(v90mfax_ended(snd) != V90MFAX_DONE); hang_up();
    f = fax_nth(&store, 0);
    CHECK(f && f->n_pages == 2 && f->good == 2 && (f->flags & (FAX_OVER | FAX_CUT)) == FAX_OVER);
    if (!f) return;
    for (i = 0; i < 2; i++) { CHECK_EQ_I(fax_page(&store, f, i + 1)->state, FAX_PAGE_GOOD); check_page(f, i + 1, i, ROWS); }
    CHECK_EQ_I(sent_ok(), 2);
    read_log(f); CHECK(says("Result: Too many pages after ") && says("Cause: the next page was more than a fax may have, and was not confirmed") && says("Pages: 2, 2 confirmed") && !says("memory"));
    faxlog_line(f, 0, z, sizeof z); CHECK(strstr(z, "2 pages confirmed, Too many pages") != NULL);
    CHECK(totals.over == 1 && !totals.full && totals.calls == 2 && totals.end[V90MFAX_DONE] == 1);
    printf("  a page too many, %s: 2 of 3 confirmed, the sender's end %d\n", ecm ? "error correction" : "none", v90mfax_ended(snd));
}

static void endings(void)
{
    cfg_t c; const fax_t *f; long i;
    /* no fax number: dialled in vain */
    setup(&c); memset(c.fax_number, 0, sizeof c.fax_number); srv_reconfigure(&S, &c);
    sender(V90MFAX_RATES_ALL, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 60), -1); CHECK_EQ_I(S.tel.state, TEL_INTERCEPT); hang_up();
    /* no store: the same */
    setup(&c); srv_set_fax(&S, NULL);
    CHECK_EQ_I(call(FAXNUM, 60), -1); CHECK_EQ_I(S.tel.state, TEL_INTERCEPT); hang_up();
    /* a port that takes any number, and one with a pattern for it */
    setup(&c); c.line_number[0] = 0; memset(c.line_number, 0, sizeof c.line_number); srv_reconfigure(&S, &c);
    sender(V90MFAX_RATES_ALL, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 120), 0); hang_up(); CHECK(fax_nth(&store, 0) != NULL);
    setup(&c); c.n_services = 1; strcpy(c.services[0].number, "_555XXXX"); c.services[0].mode = CFG_SVC_PPP; strcpy(c.services[0].name, "P"); srv_reconfigure(&S, &c);
    sender(V90MFAX_RATES_ALL, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 120), 0); hang_up(); CHECK(fax_nth(&store, 0) != NULL);
    CHECK_EQ_I(srv_port_service(&S), CFG_SERVICE_INTERNET);
    /* the caller hangs up in the middle of the second page */
    setup(&c); sender(V90MFAX_V27TER, 0, V90MFAX_MH, 2);
    dial(FAXNUM);
    for (i = 0; i < 40000L * 8 && S.tel.state != TEL_ANSWERED; i++) step(0);
    calling = 1;
    for (i = 0; i < 200L * FS && !(fc.f && fc.f->n_pages == 2 && fax_page(&store, fc.f, 2)->octets > 1000); i++) step(0);
    CHECK_EQ_I(S.status.line, ST_LINE_CONNECTED); CHECK_EQ_I(S.status.modulation, ST_MOD_FAX); CHECK(srv_can_hangup(&S));
    hang_up();
    CHECK(!fc.running);
    f = fax_nth(&store, 0);
    CHECK(f && f->state == FAX_KEPT && f->end == V90MFAX_LOST && f->n_pages == 2);
    if (f) { CHECK_EQ_I(fax_page(&store, f, 1)->state, FAX_PAGE_GOOD); CHECK_EQ_I(fax_page(&store, f, 2)->state, FAX_PAGE_REFUSED); }
    CHECK_EQ_I(status_call(&S.status, 0)->end, ST_END_CALLER_HANGUP);
    if (f) {
        const fax_how_t *h = &fax_page(&store, f, 2)->how;
        CHECK(f->rec.cut && h->answer == 0 && h->ms > 1000);
        read_log(f); CHECK(says("Cause: the line was hung up, within a page or just after its signal (phase C)\n") && says("Pages: 2, 1 confirmed") && says("answer none"));
    }
    CHECK(totals.calls == 1 && totals.faxes == 1 && totals.pages == 1 && totals.end[V90MFAX_LOST] == 1 && totals.none.state == FAX_FREE);
    /* hung up from the page */
    sender(V90MFAX_V27TER, 0, V90MFAX_MH, 3);
    dial(FAXNUM);
    for (i = 0; i < 40000L * 8 && S.tel.state != TEL_ANSWERED; i++) step(0);
    calling = 1;
    for (i = 0; i < 200L * FS && !(fc.f && fax_page(&store, fc.f, 1)->octets > 1000); i++) step(0);
    CHECK_EQ_I(srv_operator_hangup(&S), 1); CHECK(!srv_can_hangup(&S));
    for (i = 0; i < 90L * FS && S.tel.state == TEL_ANSWERED; i++) step(0);
    CHECK(S.tel.state != TEL_ANSWERED);
    printf("  hung up from the page: over after %ld ms\n", i / 8);
    hang_up(); CHECK_EQ_I(status_call(&S.status, 0)->end, ST_END_OPERATOR);
    /* nobody there: a silent caller */
    setup(&c); dial(FAXNUM);
    for (i = 0; i < 120L * FS && !(i > 30L * FS && S.tel.state != TEL_ANSWERED); i++) step(0);
    CHECK(S.tel.state == TEL_ENDED); hang_up();
    CHECK(totals.calls == 1 && !totals.faxes && totals.none.state == FAX_KEPT && totals.none.end == fc.st.ended);
    read_log(&totals.none); CHECK(says("no number given") && says("before anything was heard") && how_many("sent      DIS") > 3);
    faxlog_line(&totals.none, 0, text, 200); CHECK(!strncmp(text, "fax from a sender without a number: 0 pages confirmed, ", 55));
    faxlog_line(&totals.none, 1, text, 200); CHECK(!strncmp(text, "fax: ended before anything was heard", 36));
    CHECK(!fax_nth(&store, 0)); CHECK_EQ_I(status_call(&S.status, 0)->end, ST_END_TRAIN_FAILED); CHECK_EQ_I(status_call(&S.status, 0)->fax, 0);
    /* the line still takes a modem's call */
    dial("5551234");
    for (i = 0; i < 40000L * 8 && S.tel.state != TEL_ANSWERED; i++) step(0);
    run_ms(100); CHECK(S.in_call && !S.fax_call && S.dce.line.modem != NULL);
    CHECK_EQ_I(S.status.modulation, ST_MOD_NONE); hang_up();
    CHECK(status_call(&S.status, 0)->neg.valid); CHECK(status_call(&S.status, 0)->modulation == ST_MOD_NONE);
}

/* a sending machine without a number */
static void nameless(void)
{
    cfg_t c; const fax_t *f; char z[200];
    setup(&c); sender_id = ""; sender(V90MFAX_V27TER | V90MFAX_V29, 0, V90MFAX_MH, 1);
    CHECK_EQ_I(call(FAXNUM, 240), 0); hang_up();
    sender_id = "+1 555 0199";
    f = fax_nth(&store, 0);
    CHECK(f && f->end == V90MFAX_DONE && !f->from[0]);
    if (!f) return;
    read_log(f); CHECK(says("From (TSI): no number given\n") && !says("TSI: "));
    faxlog_line(f, 0, z, sizeof z);
    CHECK(!strncmp(z, "fax from a sender without a number: 1 page confirmed, Complete; V.29 9600 bit/s, SNR ", 85));
    faxlog_line(f, 1, z, sizeof z); CHECK(!z[0]);
}

/* argument: one part of the test alone, 1 to 5; a second one: the logs are printed */
int main(int argc, char **argv)
{
    int one = argc > 1 ? atoi(argv[1]) : 0;
    show_logs = argc > 2;
    if (!one || one == 1) rates(0);
    if (!one || one == 2) rates(1);
    if (!one || one == 3) { refused(0); refused(1); without_end(); full(0); full(1); }
    if (!one || one == 4) { places(); too_many(0); too_many(1); endings(); }
    if (!one || one == 5) nameless();
    printf("  the longest call: %ld ms\n", max_ms);
    v90mfax_destroy(snd); v90mfax_enc_destroy(tx.enc); free(dec); free(fc.fax);
    T_REPORT("test_fax");
}
