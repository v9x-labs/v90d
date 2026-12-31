/* A call to the fax number (faxcall.h). Ours; written for this project. */
#include <string.h>
#include "faxcall.h"

void faxcall_init(faxcall_t *c, faxstore_t *store, void *memory, int port)
{
    memset(c, 0, sizeof *c);
    c->store = store; c->fax = memory; c->port = port;
}

/* The page under way cannot be kept. v90mfax_stop inside page_end, or
 * before it, is what keeps the library from confirming the page. */
static void refuse(faxcall_t *c, int why)
{
    c->lost = why;
    v90mfax_stop(c->fax);
}

static void page_begin(void *user, const v90mfax_page *p)
{
    faxcall_t *c = user;
    int same = p->reserved[V90MFAX_PAGE_AGAIN];
    uint8_t before = c->again & 0x7F;
    if (c->lost) return;
    c->again = same == V90MFAX_NEXT_PAGE ? 0 : (uint8_t)((before < 0x7F ? before + 1 : before) | (same == V90MFAX_MAYBE_SAME ? FAX_AGAIN_MAYBE : 0));
    if (!c->f && !(c->f = fax_begin(c->store, c->port, c->time))) { refuse(c, FAX_CUT); return; }
    if (same == V90MFAX_SAME_PAGE) fax_page_drop(c->store, c->f);
    if (c->f->n_pages >= c->max_pages) refuse(c, FAX_OVER);
    else if (fax_page_begin(c->store, c->f, p)) refuse(c, FAX_CUT);
}

static void page_write(void *user, const uint8_t *b, int n)
{
    faxcall_t *c = user;
    if (c->lost) return;
    if (fax_write(c->store, c->f, b, (size_t)n)) {
        fax_page_drop(c->store, c->f);
        refuse(c, FAX_CUT);
    }
}

static void page_end(void *user, int good, long rows, long bad)
{
    faxcall_t *c = user;
    if (c->lost) v90mfax_stop(c->fax);
    else { fax_page_end(c->store, c->f, good, rows, bad); c->closing = 1; }
}

/* how the page came, once our answer to it is known or none will be */
static void page_how(faxcall_t *c, int answer)
{
    fax_page_t *p = c->f ? fax_last_page(c->store, c->f) : NULL;
    if (p && !c->lost) {
        faxlog_page(&c->log, &p->how);
        p->how.answer = (uint8_t)answer;
        p->how.again = c->again;
    }
    c->closing = 0;
}

static void on_event(void *user, const v90mfax_event *e)
{
    faxcall_t *c = user;
    faxlog_event(&c->log, &c->last.rec, e);
    if (c->closing && e->type == V90MFAX_EV_FRAME && e->tx && faxlog_is_answer(e->fcf)) page_how(c, e->fcf & 0x7F);
    if (c->setup) c->event(c, e);
}

/* what there is to look at: the store's page (or NULL) and, when more than 0
 * octets, the block being collected behind it. The page's number, 0: none */
static int live(const faxcall_t *c, const fax_page_t **q, v90mfax_page *p, const uint8_t **block, size_t *n)
{
    int at = c->f ? c->f->n_pages : 0;
    *q = at ? fax_page(c->store, c->f, at) : NULL;
    *n = 0;
    if (!c->running) return 0;
    if (!c->lost && v90mfax_get_block(c->fax, p, block, n)) {
        if (!*q || (*q)->state != FAX_PAGE_OPEN) { *q = NULL; at++; }
        return at;
    }
    if (!*q) return 0;
    memset(p, 0, sizeof *p);
    p->width = (*q)->width; p->xres = (*q)->xres; p->yres = (*q)->yres; p->coding = (*q)->coding;
    return at;
}

int faxcall_live(const faxcall_t *c, v90mfax_page *p, uint32_t *octets)
{
    const fax_page_t *q; const uint8_t *b; size_t n;
    int at = live(c, &q, p, &b, &n);
    *octets = (q ? q->octets : 0) + (uint32_t)n;
    return at;
}

size_t faxcall_live_read(const faxcall_t *c, size_t from, uint8_t *out, size_t cap)
{
    const fax_page_t *q; const uint8_t *b; size_t n, k = 0, had; v90mfax_page p;
    if (!live(c, &q, &p, &b, &n)) return 0;
    had = q ? q->octets : 0;
    if (from < had) { k = fax_read(c->store, q, (uint32_t)from, out, cap); from += k; }
    if (from < had || from - had >= n) return k;
    n -= from - had;
    if (n > cap - k) n = cap - k;
    memcpy(out + k, b + (from - had), n);
    return k + n;
}

#define DIS_AFTER 600           /* samples between our V.8 menu and DIS: 75 ms, T.30 Figure F.5-10 */

int faxcall_begin(faxcall_t *c, const char *id, int max_rate, int max_pages, int tx_level, uint32_t time, int since)
{
    v90mfax_cfg cfg;
    size_t n = strlen(id);
    v90mfax_cfg_default(&cfg);
    cfg.resolutions = V90MFAX_RES_FINE | V90MFAX_RES_SFINE;
    cfg.reserved[V90MFAX_CFG_MAX_RATE] = c->setup && c->max_rate < max_rate ? c->max_rate : max_rate;
    if (since >= 0) {
        /* the fax machine's samples come one block late */
        int left = DIS_AFTER - since - FAXCALL_BLOCK;
        cfg.reserved[V90MFAX_CFG_AFTER_V8] = left > 1 ? left : 1;
    }
    cfg.tx_level = tx_level < 1 ? 1 : tx_level > 11000 ? 11000 : tx_level;
    if (n >= sizeof cfg.id) n = sizeof cfg.id - 1;
    memcpy(cfg.id, id, n); cfg.id[n] = 0;
    cfg.user = c;
    cfg.page_begin = page_begin; cfg.write = page_write; cfg.page_end = page_end;
    if (c->setup) c->setup(c, &cfg);
    if (v90mfax_init(c->fax, &cfg) || v90mfax_on_event(c->fax, on_event)) return -1;
    memset(&c->last, 0, sizeof c->last);
    c->last.state = FAX_RECEIVING;
    c->last.port = (uint8_t)c->port; c->last.time = time;
    c->last.first = c->last.last = FAX_NONE;
    faxlog_begin(&c->log, &c->last.rec);
    c->closing = 0; c->again = 0;
    memset(&c->st, 0, sizeof c->st);
    c->st.size = sizeof c->st;
    c->st.ended = V90MFAX_RUNNING;
    c->running = 1;
    c->max_pages = max_pages;
    c->lost = c->n = c->page = 0;
    c->octets = 0;
    c->blocks = 0;
    c->time = time;
    c->f = NULL;
    c->kept = 0;
    memset(c->tx, 0, sizeof c->tx);
    return 0;
}

static void finish(faxcall_t *c, int why)
{
    size_t i;
    int kept = 0;
    fax_t *l = &c->last;
    const fax_page_t *page = c->f ? fax_last_page(c->store, c->f) : NULL;
    c->running = 0;
    c->st.ended = why;
    faxlog_cut(&c->log, c->blocks * (FAXCALL_BLOCK / 8));
    if (c->closing || (page && page->state == FAX_PAGE_OPEN)) page_how(c, 0);
    l->state = FAX_KEPT;
    l->end = (uint8_t)why;
    l->seconds = (uint16_t)(c->blocks / (8000 / FAXCALL_BLOCK));
    l->bitrate = (uint16_t)c->st.bitrate;
    l->ecm = c->st.ecm != 0;
    l->good = (uint8_t)c->st.pages;
    /* the number came over the line: printable ASCII only */
    for (i = 0; i + 1 < sizeof l->from && c->st.far_id[i]; i++)
        l->from[i] = c->st.far_id[i] >= 0x20 && c->st.far_id[i] < 0x7f ? c->st.far_id[i] : '?';
    l->from[i] = 0;
    l->flags |= (uint8_t)c->lost;
    if (c->f && fax_no_end(c->store, c->f)) l->flags |= FAX_NO_END;
    if (c->f) {
        c->f->bitrate = l->bitrate;
        c->f->ecm = l->ecm;
        c->f->good = l->good;
        memcpy(c->f->from, l->from, sizeof l->from);
        c->f->flags |= l->flags;
        c->f->rec = l->rec;
        fax_end(c->store, c->f, c->blocks / (8000 / FAXCALL_BLOCK), (v90mfax_end)why);
        kept = c->f->state == FAX_KEPT;
        if (kept) c->kept = c->f->id;
        c->f = NULL;
    }
    if (c->totals) faxlog_count(c->totals, l, kept);
    if (c->store) c->store->seq++;
}

int faxcall_tick(faxcall_t *c, int16_t rx, int16_t *tx)
{
    if (!c->running) { *tx = 0; return 0; }
    *tx = c->tx[c->n];
    c->rx[c->n] = rx;
    if (++c->n < FAXCALL_BLOCK) return 1;
    c->n = 0;
    v90mfax_run(c->fax, c->rx, c->tx, FAXCALL_BLOCK);
    v90mfax_get_status(c->fax, &c->st);
    if (++c->blocks == FAXCALL_MAX_S * (8000u / FAXCALL_BLOCK)) v90mfax_stop(c->fax);
    if (c->st.ended == V90MFAX_RUNNING) {
        v90mfax_page p; uint32_t octets;
        int page = faxcall_live(c, &p, &octets);
        c->last.rec.phase = (uint8_t)c->st.reserved[V90MFAX_ST_PHASE];
        if (page != c->page || octets < c->octets) c->view++;
        c->page = page; c->octets = octets;
        return 1;
    }
    finish(c, c->st.ended);
    return 0;
}

void faxcall_stop(faxcall_t *c)
{
    if (c->running) v90mfax_stop(c->fax);
}

void faxcall_gone(faxcall_t *c)
{
    if (!c->running) return;
    c->last.rec.cut = 1;
    finish(c, V90MFAX_LOST);
}
