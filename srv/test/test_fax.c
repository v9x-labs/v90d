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
#include "v8call.h"
#include "caller.h"
#include "tools/rec.h"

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
static long muted;                  /* it is not heard for so many samples more */
static caller_t modem; static int data_on;      /* a data modem is on the line; 2: one with a line of its own (V.92) */
static uint8_t own_rx = 0xFF;       /* what that one sends */
static int hurt_trains, trains;     /* the first hurt_trains tries of a rate meet noise */
static long hurt_page;              /* so much of a page signal, samples, meets noise */
static long max_ms;
static uint32_t rnd = 1;
static long loud_at, gap;           /* the last sample of ours that was not silence; the first pause of 20 ms or more in a fax call */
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
    if (data_on == 2 && S.tel.state == TEL_ANSWERED) rx = own_rx;
    if (!hook) rx = 0xFF;
    if (ph == V90MFAX_PH_TRAIN && was != ph) trains++;
    was = ph;
    if (ph == V90MFAX_PH_TRAIN && trains <= hurt_trains) bad = 1;
    if (ph == V90MFAX_PH_PAGE && hurt_page > 0) { bad = 1; hurt_page--; }
    if (bad) { int v = v90m_g711_decode(0, rx) + noise(9000); rx = v90m_g711_encode(0, (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v)); }
    s_tx = srv_tick(&S, hook, rx);
    if (now % 80 == 0) fax_count_step(&store);
    if (now % 8000 == 0) look();
    if (abs(v90m_g711_decode(0, s_tx)) > 100) {
        if (gap < 0 && S.fax_call && now - loud_at > 160) gap = now - loud_at;
        loud_at = now;
    }
    x = (int16_t)lround(crx);
    if (calling) {
        v90mfax_run(snd, &x, &y, 1); c_tx = early ? carrier_off_early(y) : y;
        if (muted > 0) { muted--; c_tx = 0; }
    } else if (data_on == 2 && S.tel.state == TEL_ANSWERED) own_rx = caller_tick_v92(&modem, s_tx);
    else c_tx = data_on == 1 && S.tel.state == TEL_ANSWERED ? caller_tick_pcm(&modem, x, s_tx) : tone;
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

/* ---- a fax on the port's own number, [line] fax_detect ---- */
#define OWN "5551234"
#define V8_FAX (V8_MOD_V34HD | V8_MOD_V17 | V8_MOD_V29 | V8_MOD_V27TER)
static uint32_t heard;                  /* a hash of what the caller was sent */
static long switched;                   /* samples from the answer until the call was a fax */
static long listened;                   /* samples from the answer on with a fax machine listened for */
static v8call_t v8c;
static double (*sound)(long t);         /* what the caller sends, t samples from the answer; before it t < 0 */
static long rung[10];                   /* by the number of rings: the samples from the first one to the answer */
static diagcap_t recorder;
static uint8_t rec_mem[DIAGCAP_BYTES];

/* calls the own number and lets ms pass after the answer, or until the call
 * is a fax; ringing: the sending machine is on the line before the answer */
static void own(const cfg_t *c, int ringing, int v8, long ms)
{
    long i; int early;
    srv_reconfigure(&S, c);
    dial(OWN);
    for (i = 0; i < 5 * FS && S.tel.state != TEL_CONNECTING; i++) step(0);
    calling = ringing; early = S.fax_listen; listened = 0;
    for (i = 0; i < 40 * FS && S.tel.state != TEL_ANSWERED; i++) step(sound && rung[c->rings] ? sound(i - rung[c->rings]) : 0);
    CHECK_EQ_I(S.tel.state, TEL_ANSWERED); CHECK_EQ_I(S.fax_listen, early);
    rung[c->rings] = i;
    calling = !v8 && !sound && !data_on; heard = 2166136261u; switched = gap = -1;
    for (i = 0; i < ms * 8 && S.tel.state == TEL_ANSWERED && !S.fax_call; i++) {
        int16_t y = 0;
        if (v8) v8call_tick(&v8c, v90m_g711_decode(0, s_tx), &y);
        step(v8 ? y : sound ? sound(i) : 0); listened += S.fax_listen;
        heard = (heard ^ s_tx) * 16777619u;
    }
    if (S.fax_call) switched = i;
}
/* the call became a fax: its pages, and one line of history */
static void is_fax(int why, const char *name)
{
    const fax_t *f; const st_call_t *h; const callspec_t *sp; long i;
    CHECK(S.fax_call && fc.running && !S.in_call);
    if (!S.fax_call) { printf("  %s: data\n", name); hang_up(); return; }
    /* the sender begins to listen now, and its own calling tone is not wanted */
    muted = calling ? 0 : 12000; calling = 1;
    for (i = 0; i < 240L * FS && (v90mfax_ended(snd) == V90MFAX_RUNNING || S.tel.state == TEL_ANSWERED); i++) step(0);
    CHECK_EQ_I(v90mfax_ended(snd), V90MFAX_DONE);
    hang_up(); run_ms(300);
    f = fax_nth(&store, 0); CHECK(f && !fax_nth(&store, 1) && f->n_pages == 1 && f->end == V90MFAX_DONE);
    if (f) check_page(f, 1, 0, ROWS);
    h = status_call(&S.status, 0); CHECK(h && !status_call(&S.status, 1));
    if (!h) return;
    CHECK(h->modulation == ST_MOD_FAX && h->fax_why == why && f && h->fax == f->id && h->end == ST_END_CALLER_HANGUP);
    CHECK(!strcmp(h->dialed, OWN) && !h->neg.valid && !h->report.valid && h->login == ST_LOGIN_NONE);
    CHECK(!srv_spec(&S, &sp) && !srv_recording_done(&S) && recorder.state == DIAGCAP_EMPTY);
    printf("  %s: a fax %ld ms after the answer\n", name, switched / 8);
}
static void is_data(const char *name)
{
    CHECK(!S.fax_call && !fc.running && switched < 0);
    hang_up();
    CHECK(status_call(&S.status, 0) && status_call(&S.status, 0)->modulation != ST_MOD_FAX && !fax_nth(&store, 0));
    printf("  %s: data\n", name);
}
/* CNG: the first burst at from, another every 3.5 s; it ends at stop, the
 * burst under way with it if cut (V.25, Figure 1: it may) */
static struct { long from, stop; int cut; } cng;
static double calling_fax(long t)
{
    long k = t - cng.from;
    if (k < 0 || k % 28000 >= 4000 || (cng.cut ? t : t - k % 28000) >= cng.stop) return 0;
    return 2000 * sin(2 * M_PI * 1100 * (double)k / FS);
}
/* T.30's flags at 300 bit/s, 1650 and 1850 Hz, 1 s of them after 6 s */
static double flags(long t)
{
    static double ph;
    int b = (int)(t * 300 / FS % 8);
    ph += 2 * M_PI * (b == 0 || b == 7 ? 1850 : 1650) / FS;
    return t >= 6 * FS && t < 7 * FS ? 2000 * sin(ph) : 0;
}
/* V.25's calling tone, 1300 Hz, 0.6 s on and 1.75 s off */
static double calling_tone(long t) { return t >= 0 && t % 18800 < 4800 ? 2000 * sin(2 * M_PI * 1300 * (double)t / FS) : 0; }
static double nothing(long t) { (void)t; return 0; }
/* callers that wait for the carrier of a slow modem and answer it with theirs */
static double steady_980(long t) { return t > 16 * FS ? 2000 * sin(2 * M_PI * 980 * (double)t / FS) : 0; }
static double steady_1270(long t) { return t > 6 * FS ? 2000 * sin(2 * M_PI * 1270 * (double)t / FS) : 0; }
/* one that sends both calling tones, V.25's last */
static double both_tones(long t) { return t >= 1200 && t < 5200 ? 2000 * sin(2 * M_PI * 1100 * (double)t / FS) : t > 8000 && t < 13000 ? calling_tone((t - 8000) % 4800) : 0; }
/* a line's recording, from the answer on */
static uint8_t taped[4 << 20]; static rec_t tape;
static double recorded(long t) { return t >= 0 && t < tape.n ? rec_heard(&tape, t, 0) : 0; }
static void v8_caller(int function, unsigned modes)
{
    v8_menu_t m; memset(&m, 0, sizeof m);
    m.call_function = (uint8_t)function; m.modes = (uint16_t)modes; m.n_mod_octets = 3;
    v8call_init(&v8c, FS, 1500, &m);
}
static void prepare(cfg_t *c)
{
    setup(c); c->fax_detect = CFG_FAXDET_ON; c->opts |= CFG_OPT(CFG_OPT_STARTUP_REC);
    diagcap_init(&recorder, rec_mem); srv_set_recorder(&S, &recorder);
    sender(V90MFAX_RATES_ALL, 1, V90MFAX_MH, 1);
}
/* the same caller with the setting on and off: not a sample differs */
static void unchanged(const char *name, double (*fn)(long), int v8, int v23, long ms)
{
    uint32_t of[2]; int rec[2], k;
    sound = fn;
    for (k = 0; k < 2; k++) {
        cfg_t c;
        prepare(&c); c.fax_detect = k ? CFG_FAXDET_OFF : CFG_FAXDET_ON; c.v23 = v23; if (v8) v8_caller(V8_CALLF_DATA, 0x141a);
        own(&c, 0, v8, ms); of[k] = heard; rec[k] = (int)recorder.state; is_data(name);
    }
    CHECK_EQ_I(of[0], of[1]); CHECK_EQ_I(rec[0], rec[1]);
    sound = NULL;
}
/* the same with a whole modem that calls, up to data mode and a second of it;
 * v23: V.23 is offered too */
static void connects(const char *name, const caller_cfg_t *cc, int conn, int v23)
{
    uint32_t of[2]; int k; long i;
    for (k = 0; k < 2; k++) {
        cfg_t c;
        prepare(&c); c.fax_detect = k ? CFG_FAXDET_OFF : CFG_FAXDET_ON; c.v23 = v23;
        caller_init(&modem, cc); data_on = cc->v92 ? 2 : 1; own_rx = 0xFF;
        own(&c, 0, 0, 5000);
        for (i = 0; i < 60 * FS && S.in_call && dce_now(&S.dce)->state == DCE_TRAINING; i++) { step(0); listened += S.fax_listen; heard = (heard ^ s_tx) * 16777619u; }
        CHECK(S.in_call && dce_now(&S.dce)->state != DCE_TRAINING);
        for (i = 0; i < FS; i++) { step(0); heard = (heard ^ s_tx) * 16777619u; }
        CHECK(!S.fax_listen);
        dce_get_status(&S.dce, &S.ds); CHECK_EQ_I(S.ds.conn, conn);
        if (!k) printf("  listened for %ld ms:", listened / 8); else CHECK_EQ_I(listened, 0);
        of[k] = heard; data_on = 0; is_data(name);
    }
    CHECK_EQ_I(of[0], of[1]);
}
/* A terminal without V.8: silent until it has heard the mark of its modulation
 * for wait blocks of 20 ms, which it answers with its own */
static struct { double mark, own, ph; int wait, n, blocks; double re, im, all; } term;
static double terminal(long t)
{
    double x = v90m_g711_decode(0, s_tx), a = 2 * M_PI * term.mark * (double)(t % FS) / FS;
    if (t <= 0) { term.n = term.blocks = 0; term.re = term.im = term.all = 0; }
    if (term.blocks >= term.wait) { term.ph += 2 * M_PI * term.own / FS; return 2000 * sin(term.ph); }
    term.re += x * cos(a); term.im += x * sin(a); term.all += x * x;
    if (++term.n == 160) {
        term.blocks = term.all > 160.0 * 200 * 200 && term.re * term.re + term.im * term.im > 0.8 * term.all * 80 ? term.blocks + 1 : 0;
        term.n = 0; term.re = term.im = term.all = 0;
    }
    return 0;
}
/* it connects, with the setting on and off, V.23 offered or not; ms: from the answer to data mode,
 * at most, with it on, or 0: it is too slow then and is taken for a fax machine */
static void answers(const char *name, int v23, double mark, double reply, int wait, int conn, long ms)
{
    int k;
    for (k = 0; k < 2; k++) {
        cfg_t c; long i;
        prepare(&c); c.fax_detect = k ? CFG_FAXDET_OFF : CFG_FAXDET_ON; c.v23 = v23;
        memset(&term, 0, sizeof term); term.mark = mark; term.own = reply; term.wait = wait; sound = terminal;
        own(&c, 0, 0, 1000);
        for (i = 8000; i < 60 * FS && S.in_call && dce_now(&S.dce)->state == DCE_TRAINING; i++) step(terminal(i));
        if (!k && !ms) { switched = i; sound = NULL; CHECK(i >= (24 + v23) * 8000L && i < (25 + v23) * 8000L); is_fax(ST_FAX_SILENT, name); continue; }
        CHECK(S.in_call && dce_now(&S.dce)->state != DCE_TRAINING);
        dce_get_status(&S.dce, &S.ds); CHECK_EQ_I(S.ds.conn, conn);
        CHECK(k || i <= ms * 8);
        printf("  setting %s, data mode %ld ms after the answer:", k ? "off" : "on", i / 8);
        sound = NULL; is_data(name);
    }
}
/* A call that the computer on the serial port answers after ms of ringing.
 * fax: with a fax class on. Up to the fax, data mode or end ms */
static void hosted(const cfg_t *c, long ms, int fax, long end)
{
    long i, k = 0;
    srv_reconfigure(&S, c); srv_set_host(&S, 1); dial(OWN);
    for (i = 0; i < 5 * FS && srv_host(&S) != SRV_HOST_CALLING; i++) step(0);
    CHECK_EQ_I(srv_host(&S), SRV_HOST_CALLING);
    for (i = 0; i < ms * 8; i++, k++) step(sound ? sound(k) : 0);
    srv_host_fax(&S, fax ? &fc : NULL, 1);
    CHECK_EQ_I(srv_host_answer(&S, NULL, NULL), 0);
    for (i = 0; i < FS && S.tel.state != TEL_ANSWERED; i++, k++) step(sound ? sound(k) : 0);
    CHECK_EQ_I(S.tel.state, TEL_ANSWERED); CHECK_EQ_I(S.fax_listen, fax);
    cng.stop = k + 260 * 8;             /* a fax machine is silent once it hears our answer tone */
    heard = 2166136261u; switched = gap = -1;
    for (i = 0; i < end * 8 && S.tel.state == TEL_ANSWERED && !S.fax_call && (!data_on || dce_now(&S.dce)->state == DCE_TRAINING); i++, k++) {
        step(sound ? sound(k) : 0);
        heard = (heard ^ s_tx) * 16777619u;
    }
    if (S.fax_call) switched = i;
}
static void by_computer(void)
{
    cfg_t c; caller_cfg_t cc; uint32_t of[2]; int k;
    /* the calling tone comes while it rings, and is over when the computer answers */
    for (k = 0; k < 2; k++) {
        prepare(&c); c.fax_detect = k ? CFG_FAXDET_ON : CFG_FAXDET_OFF; cng.from = 4000; cng.stop = 1L << 30; cng.cut = 1; sound = calling_fax;
        hosted(&c, 3000 + 5000 * k, 1, 40000); sound = NULL;
        CHECK(switched >= 5190 * 8 && switched <= 5300 * 8);
        is_fax(ST_FAX_HOST, k ? "the computer answers at the third ring" : "the computer answers at the second ring");
        srv_host_fax(&S, NULL, 0); srv_set_host(&S, 0);
    }
    /* a silent caller, with V.23 offered */
    prepare(&c); c.fax_detect = CFG_FAXDET_OFF; c.v23 = 1; sound = nothing;
    hosted(&c, 3000, 1, 40000); sound = NULL;
    CHECK(switched >= 25000 * 8 && switched < 26000 * 8);
    is_fax(ST_FAX_HOST, "the computer answers a silent caller, V.23 offered"); srv_host_fax(&S, NULL, 0); srv_set_host(&S, 0);
    /* without a fax class nothing is listened for once it has answered */
    prepare(&c); cng.from = 4000; cng.stop = 1L << 30; sound = calling_fax;
    hosted(&c, 3000, 0, 30000); sound = NULL; is_data("the computer answers without a fax class"); srv_set_host(&S, 0);
    /* it goes away while it rings: the box answers, and the setting is off */
    prepare(&c); c.fax_detect = CFG_FAXDET_OFF; c.rings = 1; cng.from = 4000; cng.stop = 1L << 30; sound = calling_fax;
    srv_reconfigure(&S, &c); srv_set_host(&S, 1); dial(OWN);
    { long i, n = 0;
      for (i = 0; i < 5 * FS && srv_host(&S) != SRV_HOST_CALLING; i++) step(0);
      for (i = 0; i < 2 * FS; i++) step(calling_fax(n++));
      srv_set_host(&S, 0); switched = -1;
      for (i = 0; i < 20 * FS && S.tel.state != TEL_ANSWERED; i++) step(calling_fax(n++));
      CHECK(S.tel.state == TEL_ANSWERED && !S.fax_listen); run_ms(14000); }
    sound = NULL; is_data("the computer goes away, the setting is off");
    /* data calls that it answers: not a sample differs with a fax class on */
    for (k = 0; k < 6; k++) {
        static const char *const name[] = { "V.90, the computer answers", "V.34, the computer answers", "V.92, the computer answers" };
        static const int conn[] = { V90M_CONN_V90, V90M_CONN_V34, V90M_CONN_V92 };
        prepare(&c); c.v23 = 1; caller_cfg_default(&cc);
        cc.v90 = k / 2 == 0; cc.v34 = k / 2 == 1; cc.v92 = k / 2 == 2;
        caller_init(&modem, &cc); data_on = cc.v92 ? 2 : 1; own_rx = 0xFF;
        hosted(&c, 3000, k & 1, 60000);
        CHECK(S.in_call && dce_now(&S.dce)->state != DCE_TRAINING); dce_get_status(&S.dce, &S.ds); CHECK_EQ_I(S.ds.conn, conn[k / 2]);
        of[k & 1] = heard; data_on = 0; is_data(name[k / 2]); srv_host_fax(&S, NULL, 0); srv_set_host(&S, 0);
        if (k & 1) CHECK_EQ_I(of[0], of[1]);
    }
}
/* a fax machine that stops its calling tone at our answer tone, which begins
 * 200 ms after the answer; from, stop: ms from the answer */
static void stops(const char *name, int rings, long from, long stop, int cut, int why, long least, long most)
{
    cfg_t c; const fax_t *f; long ring;
    sound = nothing;
    if (!rung[rings]) { prepare(&c); c.rings = rings; own(&c, 0, 0, 100); hang_up(); }
    prepare(&c); c.rings = rings;
    cng.from = from * 8; cng.stop = stop * 8; cng.cut = cut; sound = calling_fax;
    ring = rung[rings]; CHECK(-cng.from < ring);
    own(&c, 0, 0, 40000); sound = NULL;
    CHECK_EQ_I(rung[rings], ring);
    is_fax(why, name);
    CHECK(switched >= least * 8 && switched <= most * 8);
    /* T.30, Figure 6a: DIS after our answer tone, and no second one */
    CHECK(gap >= 560 && gap <= 640);
    if ((f = fax_nth(&store, 0)) != NULL) { read_log(f); CHECK(!says("CED tone")); }
}
/* the three values, with and without V.23, for a fax machine that calls; and a
 * box without a fax number, where nothing is listened for */
static void automatic(void)
{
    static const char *const name[] = { "automatic", "automatic, V.23 offered", "on", "on, V.23 offered", "off", "off, V.23 offered" };
    cfg_t c; int k;
    for (k = 0; k < 6; k++) {
        prepare(&c); c.fax_detect = k / 2; c.v23 = k & 1;
        own(&c, 1, 0, 14000);
        if (k == 0 || k == 2 || k == 3) is_fax(ST_FAX_CNG, name[k]);
        else { CHECK_EQ_I(listened, 0); is_data(name[k]); }
    }
    prepare(&c); c.fax_detect = CFG_FAXDET_AUTO; memset(c.fax_number, 0, sizeof c.fax_number);
    own(&c, 1, 0, 14000); CHECK_EQ_I(listened, 0); is_data("automatic, no fax number");
}
static void detect(void)
{
    cfg_t c; int i;
    static const unsigned menus[] = { V8_FAX, V8_FAX | V8_MOD_V34, V8_FAX | V8_MOD_V21, V8_MOD_V17 | V8_MOD_V29 | V8_MOD_V27TER, V8_MOD_V29 | V8_MOD_V27TER };
    prepare(&c); own(&c, 0, 0, 14000); is_fax(ST_FAX_CNG, "the calling tone from the answer");
    prepare(&c); own(&c, 1, 0, 14000); is_fax(ST_FAX_CNG, "the calling tone from the ringing");
    prepare(&c); c.rings = 3; own(&c, 1, 0, 14000); is_fax(ST_FAX_CNG, "the calling tone during three rings");
    prepare(&c); memset(c.line_number, 0, sizeof c.line_number); own(&c, 0, 0, 14000); is_fax(ST_FAX_CNG, "a port for any number");
    for (i = 0; i < (int)(sizeof menus / sizeof menus[0]); i++) {
        const fax_t *f;
        prepare(&c); v8_caller(4, menus[i]); own(&c, 0, 1, 14000); CHECK(switched > 0);
        /* the menu exchange was whole: our JM for a fax, without V.34, and the caller's CJ */
        CHECK(v8c.got_jm == 1 && v8c.jm.call_function == 4 && v8c.state >= V8C_POST);
        CHECK_EQ_I(v8c.jm.modes, menus[i] & (V8_MOD_V17 | V8_MOD_V29 | V8_MOD_V27TER));
        is_fax(ST_FAX_V8, "a V.8 menu");
        /* T.30, Figure F.5-10: DIS 75 ms +-5 after the menu, and no second CED */
        CHECK(gap >= 560 && gap <= 640);
        printf("    DIS %ld samples after the menu\n", gap);
        if ((f = fax_nth(&store, 0)) != NULL) { read_log(f); CHECK(!says("CED tone")); }
    }
    /* the function counts, not the modulations: a data caller that names only a fax's */
    prepare(&c); v8_caller(V8_CALLF_DATA, V8_MOD_V29 | V8_MOD_V27TER); own(&c, 0, 1, 14000); is_data("a data menu with a fax's modulations");
    prepare(&c); c.fax_max = 9600; v8_caller(4, V8_FAX); own(&c, 0, 1, 14000);
    CHECK_EQ_I(v8c.jm.modes, V8_MOD_V29 | V8_MOD_V27TER); is_fax(ST_FAX_V8, "a V.8 menu, 9600 at most");
    /* the fax number is as before */
    prepare(&c); srv_reconfigure(&S, &c); CHECK_EQ_I(call(FAXNUM, 240), 0); hang_up();
    CHECK(status_call(&S.status, 0)->modulation == ST_MOD_FAX && status_call(&S.status, 0)->fax_why == ST_FAX_NUMBER);
    /* where it has no effect */
    prepare(&c); c.fax_detect = CFG_FAXDET_OFF; own(&c, 1, 0, 14000); is_data("a fax machine, the setting off");
    prepare(&c); memset(c.fax_number, 0, sizeof c.fax_number); own(&c, 1, 0, 14000); is_data("a fax machine, no fax number");
    prepare(&c); srv_set_fax(&S, NULL); own(&c, 1, 0, 14000); is_data("a fax machine, no store");
    prepare(&c); fax_init(&store, mem, FAX_ROOM - FAX_PIECE, dec); own(&c, 1, 0, 14000); is_data("a fax machine, no room");
    prepare(&c); c.service = CFG_SERVICE_WEBTV; own(&c, 1, 0, 14000); is_data("a fax machine, a WebTV port");
    prepare(&c); own(&c, 0, 0, 1000); fax_init(&store, mem, FAX_ROOM - FAX_PIECE, dec);
    for (i = 0; i < 13 * FS; i++) step(0);
    is_data("a fax machine, the room gone since the answer");
    /* a call the computer on the serial port answers */
    prepare(&c); srv_reconfigure(&S, &c); srv_set_host(&S, 1); dial(OWN);
    for (i = 0; i < 20 * FS && !(srv_host(&S) == SRV_HOST_CALLING && srv_host_ringing(&S)); i++) step(0);
    calling = 1; for (i = 0; i < 6 * FS; i++) step(0);
    CHECK_EQ_I(srv_host_answer(&S, NULL, NULL), 0);
    for (i = 0; i < 14 * FS; i++) step(0);
    CHECK_EQ_I(srv_host(&S), SRV_HOST_UP); is_data("a fax machine, the computer's call"); srv_set_host(&S, 0);
    /* it goes away while the call rings: the box answers, and hears the fax */
    prepare(&c); srv_reconfigure(&S, &c); srv_set_host(&S, 1); dial(OWN);
    for (i = 0; i < 20 * FS && srv_host(&S) != SRV_HOST_CALLING; i++) step(0);
    srv_set_host(&S, 0);
    for (i = 0; i < 20 * FS && S.tel.state != TEL_ANSWERED; i++) step(0);
    calling = 1; for (i = 0; i < 14 * FS && !S.fax_call; i++) step(0);
    is_fax(ST_FAX_CNG, "the computer went away");
}
static void callers(void)
{
    cfg_t c; caller_cfg_t cc; int i;
    /* the calling tone as it can meet our answer tone, 200 ms after the answer */
    stops("a burst cut short 270 ms on", 1, 70, 340, 1, ST_FAX_CNG, 5190, 5300);
    stops("a burst cut short 110 ms on", 1, 190, 300, 1, ST_FAX_CNG, 5190, 5300);
    stops("a burst from before the answer, cut", 1, -150, 300, 1, ST_FAX_CNG, 5190, 5300);
    stops("a burst that is not cut", 1, 190, 800, 0, ST_FAX_CNG, 5190, 5300);
    stops("one burst before the answer", 1, -2000, 300, 1, ST_FAX_CNG, 5190, 5300);
    stops("two bursts before the answer", 3, -5000, 300, 1, ST_FAX_CNG, 5190, 5300);
    stops("no burst, our answer tone was first", 1, 400, 300, 1, ST_FAX_SILENT, 24000, 25000);
    sound = calling_fax; cng.from = 1000; cng.stop = 1 << 30; prepare(&c); own(&c, 0, 0, 40000); sound = NULL; is_fax(ST_FAX_CNG, "a calling tone that goes on");
    sound = calling_fax; cng.from = 48000; prepare(&c); own(&c, 0, 0, 40000); sound = NULL;
    CHECK(switched > 52000 && switched < 53000); is_fax(ST_FAX_CNG, "a calling tone after our answer tone");
    sound = flags; prepare(&c); own(&c, 0, 0, 40000); sound = NULL; CHECK(switched > 49000 && switched < 52000); is_fax(ST_FAX_FLAGS, "T.30's flags");
    /* V.23 offered as well: its turn comes before the silence is long enough */
    sound = nothing; prepare(&c); c.v23 = 1; own(&c, 0, 0, 40000); sound = NULL;
    CHECK(switched >= 25000 * 8 && switched < 26000 * 8); is_fax(ST_FAX_SILENT, "a silent caller, V.23 offered");
    /* no modem is left to try after the answer tone */
    sound = nothing; prepare(&c); c.modulations = CFG_MOD_V34; c.bell103 = 0; own(&c, 0, 0, 40000); CHECK(switched > 0 && switched < 5400 * 8); is_fax(ST_FAX_SILENT, "a silent caller, only V.34 offered");
    prepare(&c); c.modulations = CFG_MOD_V34; own(&c, 0, 0, 40000); sound = NULL; CHECK(switched >= 24000 * 8 && switched < 25000 * 8); is_fax(ST_FAX_SILENT, "a silent caller, V.34 and Bell 103 offered");
    /* data calls */
    unchanged("a silent caller", nothing, 0, 0, 23500);
    unchanged("the calling tone of a data modem", calling_tone, 0, 0, 16000);
    unchanged("both calling tones", both_tones, 0, 0, 16000);
    unchanged("a V.8 data caller", NULL, 1, 0, 16000);
    unchanged("V.21", steady_980, 0, 0, 20000);
    unchanged("Bell 103", steady_1270, 0, 0, 12000);
    unchanged("a V.8 data caller, V.23 offered", NULL, 1, 1, 16000);
    unchanged("Bell 103, V.23 offered", steady_1270, 0, 1, 12000);
    for (i = 0; i < 2; i++) {
        caller_cfg_default(&cc); cc.v92 = 1; connects("V.92", &cc, V90M_CONN_V92, i);
        caller_cfg_default(&cc); cc.v90 = 1; connects("V.90", &cc, V90M_CONN_V90, i);
        caller_cfg_default(&cc); cc.v34 = 1; connects("V.34", &cc, V90M_CONN_V34, i);
        caller_cfg_default(&cc); cc.v32 = 1; connects("V.32bis", &cc, V90M_CONN_V32BIS, i);
        caller_cfg_default(&cc); cc.use_v8 = 0; connects("V.22bis", &cc, V90M_CONN_V22BIS, i);
        caller_cfg_default(&cc); cc.use_v8 = 0; cc.allow2400 = 0; connects("V.22", &cc, V90M_CONN_V22, i);
        caller_cfg_default(&cc); cc.modes = V8_MOD_V21; connects("V.21 with V.8", &cc, V90M_CONN_V21, i);
    }
    answers("V.23, answers our mark after 0.2 s", 1, 1300, 390, 10, V90M_CONN_V23, 17000);
    answers("V.23, answers our mark after 2 s", 1, 1300, 390, 100, V90M_CONN_V23, 17000);
    answers("V.23, answers our mark after 4 s", 1, 1300, 390, 200, V90M_CONN_V23, 0);
    answers("V.21 without V.8, V.23 offered", 1, 1650, 980, 10, V90M_CONN_V21, 20000);
    answers("V.21, answers our mark after 0.2 s", 0, 1650, 980, 10, V90M_CONN_V21, 15500);
    answers("V.21, answers our mark after 2 s", 0, 1650, 980, 100, V90M_CONN_V21, 17500);
    answers("V.21, answers our mark after 8 s", 0, 1650, 980, 400, V90M_CONN_V21, 23500);
    answers("V.21, answers our mark after 11 s", 0, 1650, 980, 550, V90M_CONN_V21, 0);
    answers("Bell 103, answers our mark after 0.2 s", 0, 2225, 1270, 10, V90M_CONN_BELL103, 12000);
    answers("Bell 103, answers our mark after 2 s", 0, 2225, 1270, 100, V90M_CONN_BELL103, 14000);
}
/* the caller is a recording of a line; the sender goes on when the call is a fax */
static void played(const char *path)
{
    cfg_t c; long len = rec_read("test_fax", path, taped, sizeof taped);
    CHECK(len > 0);
    if (len <= 0) return;
    rec_open(&tape, taped, len);
    sound = recorded; prepare(&c); own(&c, 0, 0, 40000); sound = NULL;
    is_fax(ST_FAX_CNG, path); CHECK(switched <= 5300 * 8 && gap >= 560 && gap <= 640);
}

/* argument: one part of the test alone, 1 to 8, or the recording of a fax
 * machine that calls; a second one: the logs are printed */
int main(int argc, char **argv)
{
    int one = argc > 1 ? atoi(argv[1]) : 0;
    show_logs = argc > 2;
    if (argc > 1 && !one) { played(argv[1]); T_REPORT("test_fax, a recording"); }
    if (!one || one == 7) callers();
    if (!one || one == 8) by_computer();
    if (!one || one == 1) rates(0);
    if (!one || one == 2) rates(1);
    if (!one || one == 3) { refused(0); refused(1); without_end(); full(0); full(1); }
    if (!one || one == 4) { places(); too_many(0); too_many(1); endings(); }
    if (!one || one == 5) nameless();
    if (!one || one == 6) { detect(); automatic(); }
    printf("  the longest call: %ld ms\n", max_ms);
    v90mfax_destroy(snd); v90mfax_enc_destroy(tx.enc); free(dec); free(fc.fax);
    T_REPORT("test_fax");
}
