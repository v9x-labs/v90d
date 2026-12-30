/* See faxsvc.h. Ours; written for this project. */
#define _GNU_SOURCE                     /* MAP_ANONYMOUS */
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include "daemon.h"
#include "faxpost.h"
#include "faxsvc.h"
#include "zone.h"

typedef char pages_agree[CFG_FAX_PAGES_MAX == FAX_CALL_PAGES ? 1 : -1];
#define READ_S 60                       /* a fax asked for so lately is being downloaded */
#define RETRY_MS 30000u                 /* until memory is asked for again */

/* what is mapped: this, then the row counter, a fax machine for each port,
 * and the store */
typedef struct {
    faxstore_t store;
    faxcall_t  call[PORTS];
} mem_t;
static mem_t *m;                        /* NULL: no faxes */
static size_t m_size, store_size;       /* store_size: the limit for the pages */
static int    m_shared;                 /* it leaves a full-call recording its part */
static uint32_t last_id;     /* numbers go on in the next store: the calls of earlier faxes are still listed */
static int    retry, wanted;            /* retry: there was no memory, asked again at retry_ms */
static uint32_t retry_ms;
static fax_totals_t totals;             /* they outlive the memory */
static secs_t  up_c = { 1, 0 };         /* seconds since the start, from 1 */
static uint32_t up_s(void) { return secs_count(&up_c, loop_ms); }

static size_t up(size_t n) { return (n + 15u) & ~(size_t)15u; }

static void give_back(void)
{
    int i;
    if (m) faxpost_stop(&m->store);
    for (i = 0; i < n_ports; i++) srv_set_fax(&S[i], NULL);
    if (m) { last_id = m->store.last_id; (void)munmap(m, m_size); }
    m = NULL;
    m_size = store_size = 0;
}

void faxsvc_apply(const cfg_t *c, unsigned long (*available)(void))
{
    size_t dec = up(v90mfax_dec_size()), one = up(v90mfax_size()), head = up(sizeof(mem_t)) + dec + (size_t)n_ports * one;
    uint8_t *p;
    int i;
    wanted = c->fax_number[0] != 0;
    if (!wanted) {
        retry = 0;
        if (m && !fax_nth(&m->store, 0)) give_back();
        return;
    }
    if (m && m_shared != c->diag_full && !fax_nth(&m->store, 0)) give_back();
    if (m) return;
    if (retry && (int32_t)(loop_ms - retry_ms) < 0) return;
    retry = 0;
    m_shared = c->diag_full;
    store_size = fax_budget(available(), m_shared);
    p = store_size ? mmap(NULL, head + store_size + FAX_SPARE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
    if (p == MAP_FAILED) {
        store_size = 0;
        retry = 1; retry_ms = loop_ms + RETRY_MS;
        logf_(CFG_LOG_WARN, "fax: not enough free memory, the fax number does not answer");
        return;
    }
    m = (mem_t *)(void *)p;
    m_size = head + store_size + FAX_SPARE;
    fax_init(&m->store, p + head, store_size + FAX_SPARE, (v90mfax_dec_t *)(void *)(p + up(sizeof(mem_t))));
    fax_spare(&m->store, FAX_SPARE);
    m->store.last_id = last_id;
    for (i = 0; i < n_ports; i++) {
        faxcall_init(&m->call[i], &m->store, p + up(sizeof(mem_t)) + dec + (size_t)i * one, i + 1);
        m->call[i].totals = &totals;
        srv_set_fax(&S[i], &m->call[i]);
    }
    logf_(CFG_LOG_INFO, "fax: %s answers on every line; %u KB for the pages, %lu KB of memory stay available", c->fax_number,
          (unsigned)(store_size / 1024), available());
}

size_t faxsvc_size(void) { return m ? store_size : 0; }
size_t faxsvc_taken(void) { return m ? m_size : 0; }

void faxsvc_apply_wait(wake_t *w) { if (retry) wake_at(w, retry_ms); }

void faxsvc_step(void) { if (m) fax_count_step(&m->store); }
static int receiving(void)
{
    int i;
    for (i = 0; m && i < n_ports; i++) if (m->call[i].running) return 1;
    return 0;
}
void faxsvc_step_wait(wake_t *w)
{
    if (m && fax_counting(&m->store)) wake_in(w, WAKE_BLOCK_MS);
    else if (receiving()) wake_in(w, 100);      /* a page may begin */
}

static void clean(const cfg_t *c)
{
    int i;
    for (i = 0; i < FAX_FAXES; i++) {
        const fax_t *f = &m->store.fax[i];
        uint32_t id = f->id;
        int old = c->fax_keep && up_s() - f->ended >= (uint32_t)c->fax_keep * 3600u;
        if (f->state != FAX_KEPT || (!old && !(c->fax_post_delete && (f->flags & FAX_POSTED)))) continue;
        if (f->read && up_s() - f->read < READ_S) continue;
        if (!fax_delete(&m->store, id))
            logf_(CFG_LOG_INFO, "fax: fax %lu deleted, %s", (unsigned long)id, old ? "it was kept as long as is set" : "the server has it");
    }
}

void faxsvc_send(const cfg_t *c, uint32_t now_ms, int lines_free)
{
    if (m) m->store.now_s = up_s();
    faxpost_poll(c, m ? &m->store : NULL, now_ms, lines_free);
    if (m) clean(c);
}
void faxsvc_send_wait(const cfg_t *c, int lines_free, wake_t *w)
{
    if (!m) return;
    /* the store's seconds go on during a call: its end is noted in them */
    if (receiving() || ((c->fax_keep || c->fax_post_delete) && fax_nth(&m->store, 0))) wake_in(w, 1000);
    faxpost_wait(&m->store, lines_free, w);
}
void faxsvc_stop(void) { faxpost_stop(m ? &m->store : NULL); }
int  faxsvc_unfetched(void) { return m ? fax_unfetched(&m->store) : 0; }
void faxsvc_release(void) { give_back(); retry = 0; }

/* ---- what the web server gets ---- */

static void text(sbuf_t *b, const char *z)
{
    sb_putc(b, '"');
    for (; *z; z++) {
        if (*z < 0x20 || *z > 0x7e) sb_putc(b, '?');
        else if (*z == '<' || *z == '>' || *z == '&') { sb_puts(b, "\\u00"); sb_hex2(b, (unsigned char)*z); }
        else { if (*z == '"' || *z == '\\') sb_putc(b, '\\'); sb_putc(b, *z); }
    }
    sb_putc(b, '"');
}

static void num(sbuf_t *b, const char *key, long v)
{
    sb_puts(b, ",\""); sb_puts(b, key); sb_puts(b, "\":"); sb_i32(b, (int32_t)v);
}

static int json(void *ctx, char *buf, size_t cap)
{
    sbuf_t b;
    const fax_t *f;
    int i, k, any = 0;
    (void)ctx;
    sb_init(&b, buf, cap);
    sb_puts(&b, "{\"on\":"); sb_putc(&b, m && wanted ? '1' : '0');
    num(&b, "seq", m ? (long)(m->store.seq & 0x7fffffffu) : 0);
    num(&b, "used", m ? (long)fax_used(&m->store) : 0);
    num(&b, "size", (long)store_size);
    sb_puts(&b, ",\"calls\":[");
    for (i = 0; m && i < n_ports; i++) {
        const faxcall_t *c = &m->call[i];
        const fax_speed_t *v;
        v90mfax_page p; uint32_t octets; int at;
        if (!c->running) continue;
        if (any++) sb_putc(&b, ',');
        sb_puts(&b, "{\"port\":"); sb_u64(&b, (unsigned)c->port);
        num(&b, "phase", c->st.reserved[V90MFAX_ST_PHASE]);
        num(&b, "rate", c->st.bitrate);
        num(&b, "ecm", c->st.ecm);
        v = faxlog_speed(&c->last.rec);
        if (v && v->rate == c->st.bitrate) num(&b, "mod", v->mod);
        num(&b, "snr10", c->st.snr_db10);
        if (c->st.rx_level > 0) num(&b, "dbm0", faxlog_dbm0(c->st.rx_level));
        num(&b, "rows", c->st.reserved[V90MFAX_ST_ROWS]);
        num(&b, "badrows", c->st.reserved[V90MFAX_ST_BAD_ROWS]);
        num(&b, "trains", c->last.rec.trains);
        num(&b, "failed", c->last.rec.failed);
        num(&b, "frames", c->st.reserved[V90MFAX_ST_FRAMES]);
        num(&b, "bad", c->st.reserved[V90MFAX_ST_BAD_FRAMES]);
        num(&b, "s", (long)(c->blocks / (8000 / FAXCALL_BLOCK)));
        num(&b, "view", (long)(c->view & 0x7fffffffu));
        /* the page coming in: coding, pixels across, pixels a metre across and down */
        num(&b, "page", at = faxcall_live(c, &p, &octets));
        if (at) {
            const int32_t form[4] = { p.coding, p.width, p.xres, p.yres };
            sb_puts(&b, ",\"form\":");
            for (k = 0; k < 4; k++) { sb_putc(&b, k ? ',' : '['); sb_i32(&b, form[k]); }
            sb_putc(&b, ']');
        }
        sb_puts(&b, ",\"from\":"); text(&b, c->st.far_id);
        sb_putc(&b, '}');
    }
    /* a page: coding, pixels across, pixels a metre across and down, rows, bad rows, FAX_PAGE_*, octets,
     * 1 when it came without its end mark */
    sb_puts(&b, "],\"faxes\":[");
    for (i = 0; m && (f = fax_nth(&m->store, i)) != NULL; i++) {
        const fax_page_t *p;
        sb_puts(&b, i ? ",{\"id\":" : "{\"id\":"); sb_u64(&b, f->id);
        num(&b, "port", f->port);
        num(&b, "state", f->state);
        num(&b, "flags", f->flags);
        sb_puts(&b, ",\"from\":"); text(&b, f->from);
        sb_puts(&b, ",\"pages\":[");
        for (k = 1; (p = fax_page(&m->store, f, k)) != NULL; k++) {
            const int32_t v[9] = { p->coding, p->width, p->xres, p->yres, p->rows, p->bad, p->state, (int32_t)p->octets, p->how.no_end };
            int j;
            for (j = 0; j < 9; j++) { sb_puts(&b, j ? "," : k > 1 ? ",[" : "["); sb_i32(&b, v[j]); }
            sb_putc(&b, ']');
        }
        sb_puts(&b, "]}");
    }
    sb_puts(&b, "]}\n");
    return sb_end(&b);
}

static int data(void *ctx, uint32_t id, int page, uint32_t from, uint8_t *buf, size_t cap, int *end)
{
    fax_t *f = m ? fax_by_id(&m->store, id) : NULL;
    const fax_page_t *p = f && page > 0 ? fax_page(&m->store, f, page) : NULL;
    size_t n;
    (void)ctx;
    if (!p) return -1;
    f->read = up_s();
    n = fax_read(&m->store, p, from, buf, cap);
    *end = p->state != FAX_PAGE_OPEN && from + n >= p->octets;
    return (int)n;
}

static int live(void *ctx, int port, uint32_t view, uint32_t from, uint8_t *buf, size_t cap)
{
    (void)ctx;
    if (!m || port < 1 || port > n_ports || !m->call[port - 1].running || (m->call[port - 1].view & 0x7fffffffu) != view) return -1;
    return (int)faxcall_live_read(&m->call[port - 1], from, buf, cap);
}

static size_t tiff(void *ctx, uint32_t id, size_t from, uint8_t *buf, size_t cap)
{
    fax_t *f = m ? fax_by_id(&m->store, id) : NULL;
    (void)ctx;
    if (!f) return 0;
    f->read = up_s();
    return buf ? fax_tiff_read(&m->store, f, from, buf, cap) : fax_tiff_size(&m->store, f);
}

static int act(void *ctx, uint32_t id, int what)
{
    const fax_t *f = m ? fax_by_id(&m->store, id) : NULL;
    (void)ctx;
    if (!f || f->state != FAX_KEPT) return -1;
    if (what == HTTPD_FAX_POST) return faxpost_again(&m->store, id);
    if (what == HTTPD_FAX_DELETE) return fax_delete(&m->store, id);
    fax_flag(&m->store, id, FAX_FETCHED);
    return 0;
}

int faxsvc_kept(uint32_t id) { return m && fax_by_id(&m->store, id) != NULL; }

static int log_(void *ctx, uint32_t id, char *buf, size_t cap)
{
    fax_t *f = m && id ? fax_by_id(&m->store, id) : NULL, now;
    int i;
    (void)ctx;
    if (!id && totals.none.state != FAX_FREE) return faxlog_text(NULL, &totals.none, buf, cap);
    if (!f) return -1;
    /* the record of a fax that is still coming is the call's */
    for (i = 0; f->state == FAX_RECEIVING && i < n_ports; i++) {
        const faxcall_t *c = &m->call[i];
        if (!c->running || c->f != f) continue;
        now = *f;
        now.rec = c->last.rec;
        return faxlog_text(&m->store, &now, buf, cap);
    }
    return faxlog_text(&m->store, f, buf, cap);
}

const httpd_fax_t faxsvc_http = { json, data, live, tiff, act, log_, NULL };

/* the calls since the start, and how those that were not complete ended */
static void put_totals(sbuf_t *b)
{
    unsigned i, any = 0;
    if (!totals.calls) return;
    sb_puts(b, "<p>Since the start: "); sb_u64(b, totals.calls); sb_puts(b, totals.calls > 1 ? " calls, " : " call, ");
    sb_u64(b, totals.faxes); sb_puts(b, totals.faxes == 1 ? " fax, " : " faxes, ");
    sb_u64(b, totals.pages); sb_puts(b, totals.pages == 1 ? " page confirmed" : " pages confirmed");
    for (i = 0; i < 2 + sizeof totals.end / sizeof totals.end[0]; i++) {
        uint32_t n = i > 1 ? totals.end[i - 2] : i ? totals.over : totals.full;
        if (!n || (i > 1 && i - 2 == V90MFAX_DONE)) continue;
        sb_puts(b, any++ ? ", " : "<br>Not complete: "); sb_u64(b, n);
        sb_puts(b, " x "); sb_puts(b, i > 1 ? faxlog_end((int)i - 2) : i ? "Too many pages" : "No room for the next page");
    }
    if (totals.no_end) {
        sb_puts(b, any ? ", " : "<br>Not complete: "); sb_u64(b, totals.no_end); sb_puts(b, " x No end mark on a page");
    }
    if (totals.none.state != FAX_FREE) sb_puts(b, "<br><a data-pop href=\"/fax/log?id=0\">Log of the last call without a page</a>");
    sb_puts(b, "</p>\n");
}

static void row(sbuf_t *b, const fax_t *f)
{
    char sent[200];
    int cut = fax_no_end(&m->store, f);
    sb_puts(b, "<tr><td>");
    if (f->time) sb_local(b, f->time, ' ', 0); else sb_puts(b, "Time not known");
    sb_puts(b, "<small>Line "); sb_u64(b, f->port); sb_puts(b, "</small></td><td>");
    if (f->from[0]) sb_html(b, f->from, sizeof f->from, 0); else sb_putc(b, '-');
    sb_puts(b, "</td><td>"); sb_u64(b, f->n_pages);
    sb_puts(b, "</td><td>"); sb_puts(b, faxlog_result(f));
    if (f->state == FAX_KEPT) {
        const fax_speed_t *v = faxlog_speed(&f->rec);
        sb_puts(b, "<small>");
        if (v) { sb_puts(b, faxlog_mod(v->mod)); sb_putc(b, ' '); }
        sb_u64(b, f->bitrate);
        sb_puts(b, f->ecm ? " bit/s, error correction</small>" : " bit/s</small>");
    }
    if (cut) { sb_puts(b, "<small>Pages without their end mark: "); sb_u64(b, (unsigned)cut); sb_puts(b, "</small>"); }
    if ((f->flags & (FAX_FETCHED | FAX_POSTED)) == FAX_FETCHED) sb_puts(b, "<small>Downloaded</small>");
    if (faxpost_state(f, loop_ms, sent, sizeof sent)[0]) { sb_puts(b, "<small>"); sb_html(b, sent, sizeof sent, 0); sb_puts(b, "</small>"); }
    sb_puts(b, "</td><td><button type=button data-fax="); sb_u64(b, f->id);
    sb_puts(b, " hidden>View</button> <a data-pop href=\"/fax/log?id="); sb_u64(b, f->id); sb_puts(b, "\">Log</a>");
    if (f->state == FAX_KEPT) {
        sb_puts(b, " <a href=/fax/tiff?id="); sb_u64(b, f->id);
        sb_puts(b, ">TIFF</a><form method=post action=/fax/delete><input type=hidden name=id value="); sb_u64(b, f->id);
        sb_puts(b, "><button>Delete</button>");
        if (f->flags & FAX_FAILED) sb_puts(b, " <button formaction=/fax/post>Send again</button>");
        sb_puts(b, "</form>");
    }
    sb_puts(b, "</td></tr>\n");
}

size_t faxsvc_list(char *buf, size_t cap)
{
    static const char tail[] = "</tbody></table><p>... and 32 more</p></section>\n";
    sbuf_t b;
    const fax_t *f;
    int i, left = 0;
    if (cap < 2000) return 0;           /* the head, the totals and the tail */
    sb_init(&b, buf, cap - sizeof tail);
    sb_puts(&b, "<section id=faxes data-seq="); sb_u64(&b, m ? m->store.seq & 0x7fffffffu : 0);
    sb_puts(&b, "><h2>Received Faxes<span class=state>");
    if (m) {
        sb_u64(&b, fax_used(&m->store) / 1024); sb_puts(&b, " of "); sb_u64(&b, store_size / 1024); sb_puts(&b, " KB used");
    } else sb_puts(&b, wanted ? "no memory" : "off");
    sb_puts(&b, "</span></h2>\n");
    if (!m) {
        sb_puts(&b, wanted ? "<p>The box has too little free memory just now: the fax number does not answer.</p></section>\n"
                           : "<p>Faxes are off. Set a fax number below.</p></section>\n");
        return b.len;
    }
    sb_puts(&b, "<progress max="); sb_u64(&b, store_size); sb_puts(&b, " value="); sb_u64(&b, fax_used(&m->store));
    sb_puts(&b, "></progress>\n");
    put_totals(&b);
    if (!fax_nth(&m->store, 0)) {
        sb_puts(&b, "<p>No faxes.</p></section>\n");
        return b.len;
    }
    sb_puts(&b, "<table class=list><thead><tr><th>Received (");
    sb_puts(&b, zone_word());
    sb_puts(&b, ")</th><th>From</th><th>Pages</th><th>Result</th><th></th></tr></thead><tbody>\n");
    for (i = 0; (f = fax_nth(&m->store, i)) != NULL; i++) {
        size_t before = b.len;
        if (!left) row(&b, f);
        if (b.ovf) { b.len = before; b.ovf = 0; left = 1; }
        else if (left) left++;
    }
    b.cap = cap;
    sb_puts(&b, "</tbody></table>");
    if (left) { sb_puts(&b, "<p>... and "); sb_u64(&b, (unsigned)left); sb_puts(&b, " more</p>"); }
    sb_puts(&b, "</section>\n");
    return b.len;
}
