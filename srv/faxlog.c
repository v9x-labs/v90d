/* See faxlog.h. Ours; written for this project. */
#include <string.h>
#include "faxlog.h"
#include "zone.h"

#define COUNT(a) (sizeof (a) / sizeof *(a))
#define OURS 0x80u                      /* in fax_event_t.what */

/* T.30's facsimile control fields (5.3.6.1, A.4) without X, the bit that
 * says who sends it; a caller that wants to poll has 0x81 to 0x88 */
enum {
    C_DIS = 0x01, C_DTC = 0x81, C_DCS = 0x41, C_TSI = 0x42, C_SUB = 0x43, C_NSS = 0x44, C_SID = 0x45, C_CTC = 0x48,
    C_CFR = 0x21, C_FTT = 0x22, C_MCF = 0x31, C_RTN = 0x32, C_RTP = 0x33, C_PIN = 0x34, C_PIP = 0x35, C_ERR = 0x38,
    C_PPR = 0x3D, C_CRP = 0x58, C_DCN = 0x5F, C_PPS = 0x7D, C_EOR = 0x73
};
static const struct { uint8_t fcf; char name[5]; const char *what; } code[] = {
    { C_DIS, "DIS", "what the called side can do" }, { 0x02, "CSI", "the called side's number" }, { 0x04, "NSF", NULL },
    { C_DTC, "DTC", "the sender asks to receive" }, { 0x82, "CIG", NULL }, { 0x84, "NSC", NULL }, { 0x83, "PWD", NULL }, { 0x85, "SEP", NULL },
    { C_DCS, "DCS", "the sender's choice" }, { C_TSI, "TSI", "the sender's number" }, { C_SUB, "SUB", "subaddress" },
    { C_SID, "SID", "the sender's identity" }, { C_NSS, "NSS", "of the maker's own" },
    { C_CFR, "CFR", "the line is good" }, { C_FTT, "FTT", "the line is not good enough" },
    { 0x71, "EOM", "end of page, all is agreed on anew" }, { 0x72, "MPS", "end of page, more follow" }, { 0x74, "EOP", "end of the last page" },
    { 0x79, "EOM", "with a call for the operator" }, { 0x7A, "MPS", "with a call for the operator" }, { 0x7C, "EOP", "with a call for the operator" },
    { C_PPS, "PPS", "end of a block" }, { C_EOR, "EOR", "gives the missing frames up" }, { 0x76, "RR", NULL },
    { C_MCF, "MCF", "page confirmed" }, { C_RTN, "RTN", "page refused" }, { C_RTP, "RTP", "page confirmed, train again" },
    { C_PIN, "PIN", NULL }, { C_PIP, "PIP", NULL }, { 0x37, "RNR", NULL }, { C_ERR, "ERR", NULL },
    { C_PPR, "PPR", "frames asked for again" }, { C_CTC, "CTC", "the sender goes on slower" }, { 0x23, "CTR", NULL },
    { C_CRP, "CRP", "the last one again, please" }, { C_DCN, "DCN", "disconnect" }
};
static int code_of(unsigned fcf)
{
    unsigned i;
    if (fcf < 0x81 || fcf > 0x8F) fcf &= 0x7F;
    for (i = 0; i < COUNT(code); i++) if (code[i].fcf == fcf) return (int)i;
    return -1;
}
/* bits of an information field turned round: octets whose first bit on the
 * line is their highest */
static uint8_t rev8(uint8_t x)
{
    x = (uint8_t)((x & 0x55) << 1 | (x >> 1 & 0x55));
    x = (uint8_t)((x & 0x33) << 2 | (x >> 2 & 0x33));
    return (uint8_t)(x << 4 | x >> 4);
}

/* ---- collecting ---- */

static void up(uint16_t *n) { if (*n < 0xFFFF) ++*n; }
static void up8(uint8_t *n) { if (*n < 0xFF) ++*n; }

void faxlog_begin(faxlog_t *l, fax_rec_t *r)
{
    memset(l, 0, sizeof *l);
    memset(r, 0, sizeof *r);
    l->how.snr10 = -1;
    r->min_snr10 = -1;
}

int faxlog_is_answer(int fcf)
{
    fcf &= 0x7F;
    return (fcf >= C_MCF && fcf <= C_PIP) || fcf == C_ERR;
}

static void note(fax_rec_t *r, const v90mfax_event *e, int value)
{
    uint32_t n = r->n_events++;
    fax_event_t *v = &r->ev[n < FAX_EVENTS ? n : FAX_EV_HEAD + (n - FAX_EV_HEAD) % (FAX_EVENTS - FAX_EV_HEAD)];
    v->ms = (uint32_t)e->ms;
    v->what = (uint8_t)((unsigned)e->type | (e->tx ? OURS : 0u));
    v->fcf = (uint8_t)e->fcf;
    v->value = (uint16_t)(value < 0 ? 0 : value > 0xFFFF ? 0xFFFF : value);
}

/* the last digit is sent first, unused places are spaces (5.3.6.2.4) */
static void ident(fax_ident_t *d, const v90mfax_event *e)
{
    int i = e->fif_len > (int)sizeof d->s ? (int)sizeof d->s : e->fif_len;
    d->n = 0;
    while (i-- > 0) if (d->n || e->fif[i] != ' ') d->s[d->n++] = e->fif[i];
    while (d->n && d->s[d->n - 1] == ' ') d->n--;
}
static void keep(fax_fif_t *d, const v90mfax_event *e)
{
    int n = e->fif_len > 255 ? 255 : e->fif_len;
    d->n = (uint8_t)n;
    if (n) memcpy(d->s, e->fif, (size_t)(n > FAX_FIF ? FAX_FIF : n));
}

/* the rate that is tried or used now */
static void speed(faxlog_t *l, fax_rec_t *r, const v90mfax_event *e)
{
    int n = r->n_speeds < FAX_SPEEDS ? r->n_speeds : FAX_SPEEDS;
    fax_speed_t *last = n ? &r->speed[n - 1] : NULL, *v = &r->speed[n < FAX_SPEEDS ? n : FAX_SPEEDS - 1];
    if (e->bitrate <= 0 || (last && last->rate == e->bitrate && last->mod == e->modulation)) return;
    v->ms = (uint32_t)e->ms;
    v->rate = (uint16_t)e->bitrate;
    v->mod = (uint8_t)e->modulation;
    v->why = (uint8_t)l->why;
    l->why = FAX_WHY_SENDER;
    up(&r->n_speeds);
}

static void frame(faxlog_t *l, fax_rec_t *r, const v90mfax_event *e)
{
    int f = e->fcf & 0x7F, value = 0;
    v90mfax_caps c;
    c.size = sizeof c;
    if (f == C_CRP) up(&r->crps);
    if (e->tx) {
        if (f == C_DIS) keep(&r->dis, e);
        r->waiting = f == C_CFR;
        if (f == C_CFR) l->why = FAX_WHY_SENDER;
        if (f == C_MCF && l->pps) { up8(&l->how.blocks); l->pps = 0; }
        if (f == C_FTT) { up(&r->failed); l->why = FAX_WHY_TRAINING; }
        if (f == C_RTN || f == C_RTP) l->why = FAX_WHY_ERRORS;
        if (f == C_PPR) {
            value = e->value;
            l->pps = 0;
            up8(&l->how.pprs);
            l->how.frames = (uint16_t)(l->how.frames + value > 0xFFFF ? 0xFFFF : l->how.frames + value);
        }
    } else {
        r->heard = 1;
        r->open = 0;
        if (e->fcf == C_DTC) keep(&r->dtc, e);
        else if (e->fcf < 0x81 || e->fcf > 0x8F) switch (f) {
        case C_TSI: ident(&r->tsi, e); break;
        case C_SUB: ident(&r->sub, e); break;
        case C_SID: ident(&r->sid, e); break;
        case C_NSS: keep(&r->nss, e); break;
        case C_DCS:
            keep(&r->dcs, e);
            if (v90mfax_read_caps(&c, e->fif, e->fif_len, 1) == V90MFAX_OK) value = c.bitrate;
            break;
        case C_PPS:
            value = e->fif_len ? rev8(e->fif[0]) : 0;
            l->pps = 1;
            break;
        case C_CTC: up8(&l->how.ctcs); l->why = FAX_WHY_ERRORS; break;
        case C_EOR: up8(&l->how.eors); up8(&l->how.blocks); l->pps = 0; break;
        case C_DCN: r->dcn = 1; break;
        default: break;
        }
    }
    note(r, e, value);
}

static void signal_over(faxlog_t *l, uint32_t ms)
{
    if (l->on) l->how.ms += ms - l->from;
    l->on = 0;
}

void faxlog_event(faxlog_t *l, fax_rec_t *r, const v90mfax_event *e)
{
    switch (e->type) {
    case V90MFAX_EV_TONE: note(r, e, e->value); return;
    case V90MFAX_EV_FRAME: frame(l, r, e); return;
    case V90MFAX_EV_BAD_FRAME: up(&r->damaged); note(r, e, 0); return;
    case V90MFAX_EV_REPEAT:
        up(&r->repeats);
        /* the same block once more: it is counted already */
        if ((e->fcf & 0x7F) == C_PPS) l->pps = 0;
        if ((e->fcf & 0x7F) == C_EOR && l->how.eors) { l->how.eors--; l->how.blocks--; }
        return;
    case V90MFAX_EV_TIMEOUT: up(&r->late); note(r, e, 0); return;
    case V90MFAX_EV_NO_RTC: l->how.no_end = 1; note(r, e, 0); return;
    case V90MFAX_EV_TCF:
        if (e->tx) return;
        up(&r->trains);
        if (r->signals) up(&r->retrains);
        speed(l, r, e);
        note(r, e, e->value);
        return;
    case V90MFAX_EV_SIGNAL:
        if (e->tx) return;
        r->waiting = 0;
        if (e->value > 0) {
            r->signals = r->open = 1;
            speed(l, r, e);
            l->on = 1; l->from = (uint32_t)e->ms;
            l->how.rate = (uint16_t)e->bitrate; l->how.mod = (uint8_t)e->modulation;
            note(r, e, e->bitrate);
            return;
        }
        signal_over(l, (uint32_t)e->ms);
        if (e->value < 0) { note(r, e, 0); return; }
        if (e->snr_db10 >= 0) {
            l->how.snr10 = (int16_t)e->snr_db10;
            if (r->min_snr10 < 0 || e->snr_db10 < r->min_snr10) r->min_snr10 = (int16_t)e->snr_db10;
        }
        if (e->rx_level > 0) {
            l->how.level = (uint16_t)e->rx_level;
            if (!r->min_level || e->rx_level < r->min_level) r->min_level = (uint16_t)e->rx_level;
        }
        return;
    default: return;
    }
}

void faxlog_cut(faxlog_t *l, uint32_t ms) { signal_over(l, ms); }

void faxlog_page(faxlog_t *l, fax_how_t *how)
{
    *how = l->how;
    memset(&l->how, 0, sizeof l->how);
    l->how.snr10 = -1;
}

void faxlog_count(fax_totals_t *t, const fax_t *f, int kept)
{
    t->calls++;
    t->pages += f->good;
    if (f->flags & FAX_CUT) t->full++;
    else if (f->flags & FAX_OVER) t->over++;
    else if (f->end == V90MFAX_DONE && (f->flags & FAX_NO_END)) t->no_end++;
    else if (f->end < COUNT(t->end)) t->end[f->end]++;
    if (kept) t->faxes++; else t->none = *f;
}

/* ---- in words ---- */

const char *faxlog_mod(int mod)
{
    return mod == V90MFAX_V27TER ? "V.27ter" : mod == V90MFAX_V29 ? "V.29" : mod == V90MFAX_V17 ? "V.17" : mod == V90MFAX_V34 ? "V.34" : "?";
}

const fax_speed_t *faxlog_speed(const fax_rec_t *r)
{
    return r->n_speeds ? &r->speed[(r->n_speeds < FAX_SPEEDS ? r->n_speeds : FAX_SPEEDS) - 1] : NULL;
}

int faxlog_dbm0(int level)
{
    /* 0 dBm0 is 15770 (G.711), half a dB below it 14888; 29205 is 10^(-1/20) in Q15 */
    int v = 14888, d = 0;
    while (d > -70 && level < v) { v = (v * 29205 + 16384) >> 15; d--; }
    return d;
}

static const struct { const char *name, *cause; } ends[V90MFAX_PAGE_LOST + 1] = {
    [V90MFAX_DONE] =           { "Complete", "the last page (EOP) was confirmed" },
    [V90MFAX_RUNNING] =        { "Receiving", "" },
    [V90MFAX_NO_ANSWER] =      { "Nobody there", "nothing was heard" },
    [V90MFAX_NOT_FAX] =        { "No fax machine", "no DCS came for our DIS in 35 s (T1)" },
    [V90MFAX_INCOMPATIBLE] =   { "Not compatible", "the DCS asked for what our DIS does not offer" },
    [V90MFAX_TRAIN_FAILED] =   { "The line is too bad", "no rate passed the training check" },
    [V90MFAX_NO_REPLY] =       { "The sender stopped answering", "no answer after three tries" },
    [V90MFAX_PAGE_REJECTED] =  { "A page was refused", "a page was not confirmed (RTN or ERR), and did not come again" },
    [V90MFAX_FAR_DISCONNECT] = { "The sender hung up early", "DCN came before the end of the document" },
    [V90MFAX_LOST] =           { "The line was lost", "no command came in time (T2, 6 s)" },
    [V90MFAX_STOPPED] =        { "Ended here", "we sent DCN" },
    [V90MFAX_PROTOCOL] =       { "Protocol error", "an answer that T.30 does not allow" },
    [V90MFAX_PAGE_LOST] =      { "A page is missing", "the call ended in order, but not every page was good" }
};
const char *faxlog_end(int end) { return end >= 0 && end < (int)COUNT(ends) ? ends[end].name : "Not complete"; }
const char *faxlog_result(const fax_t *f)
{
    if (f->state == FAX_RECEIVING) return "Receiving";
    return f->flags & FAX_CUT ? "No room for the next page" : f->flags & FAX_OVER ? "Too many pages"
         : f->end == V90MFAX_DONE && (f->flags & FAX_NO_END) ? "Incomplete" : faxlog_end(f->end);
}

static const char *phase(const fax_rec_t *r)
{
    if (r->cut && r->open) return "within a page or just after its signal (phase C)";
    if (!r->heard) return "before anything was heard of the sender (phase B)";
    switch (r->phase) {
    case V90MFAX_PH_TRAIN: return "in the training (phase B)";
    case V90MFAX_PH_PAGE:  return "within a page (phase C)";
    case V90MFAX_PH_BETWEEN: return r->waiting ? "while waiting for a page (phase C)" : "after a page's signal (phase D)";
    default: return "while agreeing on how to send (phase B)";
    }
}

static void put_id(sbuf_t *b, const fax_ident_t *d)
{
    int i;
    for (i = 0; i < d->n && i < (int)sizeof d->s; i++) {
        if (d->s[i] >= 0x20 && d->s[i] < 0x7F) sb_putc(b, (char)d->s[i]);
        else { sb_puts(b, "<0x"); sb_hex2(b, d->s[i]); sb_putc(b, '>'); }
    }
}
static void put_n(sbuf_t *b, const char *before, uint32_t n) { sb_puts(b, before); sb_u64(b, n); }
static void put_s(sbuf_t *b, uint32_t ms) { sb_u64(b, ms / 1000); sb_putc(b, '.'); sb_u64(b, ms / 100 % 10); }
static void put_list(sbuf_t *b, unsigned set, const char *const *name, unsigned n)
{
    unsigned i, any = 0;
    for (i = 0; i < n; i++) if (set >> i & 1u) { if (any++) sb_puts(b, ", "); sb_puts(b, name[i]); }
}
static void put_rate(sbuf_t *b, int mod, unsigned rate) { sb_puts(b, faxlog_mod(mod)); sb_putc(b, ' '); sb_u64(b, rate); }

static const char *const coding_name[] = { "MH", "MR", "MMR", "JBIG", "JPEG", "T.43", "T.44" };
static const char *resolution(const fax_page_t *p)
{
    return p->yres == 3850 ? "standard" : p->yres == 7700 ? "fine" : p->yres == 15400 ? "superfine" : "?";
}

/* a DIS, DTC or DCS */
static void put_caps(sbuf_t *b, const fax_fif_t *f, int dcs)
{
    static const char *const res[] = { "standard", "fine", "superfine", "300 dpi", "400 dpi", "100 dpi" };
    static const char *const mods[] = { "V.27ter", "V.29", "V.17" };
    v90mfax_caps c;
    c.size = sizeof c;
    if (v90mfax_read_caps(&c, f->s, f->n > FAX_FIF ? FAX_FIF : f->n, dcs) != V90MFAX_OK) { sb_puts(b, "not received"); return; }
    if (c.rates) put_list(b, c.rates, mods, COUNT(mods)); else sb_puts(b, "a rate we do not know");
    if (c.bitrate) { sb_puts(b, dcs ? " " : ", up to "); sb_u64(b, (unsigned)c.bitrate); sb_puts(b, " bit/s"); }
    if (c.ecm) { put_n(b, "; error correction, frames of ", (unsigned)c.ecm_frame); } else sb_puts(b, "; no error correction");
    sb_puts(b, ";\n    "); put_list(b, c.codings, coding_name, COUNT(coding_name));
    sb_puts(b, "; "); put_list(b, c.resolutions, res, COUNT(res));
    put_n(b, dcs ? "; " : "; up to ", (unsigned)c.width); sb_puts(b, " pixels wide, ");
    if (c.length_mm) { sb_u64(b, (unsigned)c.length_mm); sb_puts(b, " mm long"); } else sb_puts(b, "any length");
    if (!c.ecm || !dcs) { put_n(b, "; ", (unsigned)c.scan_ms); sb_puts(b, " ms a row at least"); }
}

static void put_event(sbuf_t *b, const fax_event_t *e)
{
    int ours = (e->what & OURS) != 0, k;
    sb_puts(b, "  "); put_s(b, e->ms);
    sb_puts(b, ours ? "  sent      " : "  received  ");
    switch (e->what & 0x7F) {
    case V90MFAX_EV_TONE: sb_puts(b, e->value == 2100 ? "CED tone" : "CNG tone"); break;
    case V90MFAX_EV_BAD_FRAME: sb_puts(b, "a frame with errors"); break;
    case V90MFAX_EV_TIMEOUT: sb_puts(b, "nothing in time"); break;
    case V90MFAX_EV_NO_RTC: sb_puts(b, "a page without its end mark (RTC)"); break;
    case V90MFAX_EV_TCF: put_n(b, "TCF: ", e->value); sb_puts(b, " ms of 1500 without an error"); break;
    case V90MFAX_EV_SIGNAL:
        if (e->value) { put_n(b, "page signal, ", e->value); sb_puts(b, " bit/s"); }
        else sb_puts(b, "page signal, its training failed");
        break;
    default:
        k = code_of(e->fcf);
        if (k < 0) { sb_puts(b, "0x"); sb_hex2(b, e->fcf); sb_puts(b, ", not known"); break; }
        sb_puts(b, code[k].name);
        if (!ours && code[k].fcf == C_DIS) { sb_puts(b, ": perhaps our own, come back"); break; }
        if (code[k].fcf == C_PPS) {
            int q = e->value ? code_of(e->value) : -1;
            sb_putc(b, '-'); sb_puts(b, q >= 0 ? code[q].name : e->value ? "?" : "NULL");
        }
        if (code[k].what) { sb_puts(b, ": "); sb_puts(b, code[k].what); }
        if (code[k].fcf == C_DCS && e->value) { put_n(b, ", ", e->value); sb_puts(b, " bit/s"); }
        if (code[k].fcf == C_PPR) put_n(b, ", ", e->value);
        break;
    }
    sb_putc(b, '\n');
}

static void put_page(sbuf_t *b, const fax_page_t *p, unsigned n)
{
    const fax_how_t *h = &p->how;
    int k = h->answer ? code_of(h->answer) : -1;
    put_n(b, "  Page ", n); put_n(b, ": ", p->width);
    if (p->rows >= 0) put_n(b, " by ", (uint32_t)p->rows);
    sb_puts(b, ", "); sb_puts(b, resolution(p)); sb_puts(b, ", "); sb_puts(b, p->coding < COUNT(coding_name) ? coding_name[p->coding] : "?");
    if (p->rows >= 0) put_n(b, ", bad rows ", (uint32_t)p->bad);
    if (h->no_end) sb_puts(b, ", incomplete (no end mark)");
    put_n(b, ", ", p->octets); sb_puts(b, " octets");
    if (h->rate) { sb_puts(b, ", "); put_s(b, h->ms); sb_puts(b, " s at "); put_rate(b, h->mod, h->rate); }
    if (h->level) { sb_puts(b, ", level "); sb_i32(b, faxlog_dbm0(h->level)); sb_puts(b, " dBm0"); }
    if (h->snr10 >= 0) { sb_puts(b, ", SNR "); sb_fix1(b, h->snr10); sb_puts(b, " dB"); }
    sb_puts(b, ", answer "); sb_puts(b, k >= 0 ? code[k].name : p->state == FAX_PAGE_OPEN ? "not yet" : "none");
    if (h->again & FAX_AGAIN_MAYBE) sb_puts(b, ", perhaps the page before once more");
    else if (h->again) { put_n(b, ", sent again ", h->again); sb_puts(b, h->again > 1 ? " times" : " time"); }
    if (h->blocks) {
        put_n(b, "\n    blocks ", h->blocks); put_n(b, ", PPR ", h->pprs); put_n(b, ", frames asked for again ", h->frames);
        put_n(b, ", CTC ", h->ctcs); put_n(b, ", EOR ", h->eors);
    }
    sb_putc(b, '\n');
}

#define TAIL 4800                       /* the timeline: FAX_EVENTS lines of 70 */
int faxlog_text(const faxstore_t *s, const fax_t *f, char *buf, size_t cap)
{
    static const char *const why[] = { "the sender's choice", "the training failed", "too many errors" };
    const fax_rec_t *r = &f->rec;
    const fax_page_t *p;
    uint32_t i, k, n;
    sbuf_t b;
    if (cap < 8192) return -1;
    sb_init(&b, buf, cap);
    sb_puts(&b, "Fax"); if (f->id) put_n(&b, " ", f->id);
    put_n(&b, ", line ", f->port);
    if (f->time) { sb_puts(&b, ", "); sb_local(&b, f->time, ' ', 1); }
    sb_puts(&b, "\nFrom (TSI): "); if (r->tsi.n) put_id(&b, &r->tsi); else sb_puts(&b, "no number given");
    if (r->sub.n) { sb_puts(&b, "\nSubaddress (SUB): "); put_id(&b, &r->sub); }
    if (r->sid.n) { sb_puts(&b, "\nSender's identity (SID): "); put_id(&b, &r->sid); }
    if (r->nss.n) {
        /* the high bit of these goes first (5.3.6.2.7) */
        sb_puts(&b, "\nMaker's own frame (NSS), hexadecimal:");
        for (i = 0; i < r->nss.n && i < FAX_FIF; i++) { sb_putc(&b, ' '); sb_hex2(&b, rev8(r->nss.s[i])); }
        if (r->nss.n > FAX_FIF) { put_n(&b, " ... (", r->nss.n); sb_puts(&b, " octets)"); }
    }
    sb_puts(&b, "\nResult: "); sb_puts(&b, faxlog_result(f));
    if (f->state != FAX_RECEIVING) {
        put_n(&b, " after ", f->seconds); sb_puts(&b, " s");
        if (f->end != V90MFAX_DONE) {
            sb_puts(&b, "\nCause: ");
            sb_puts(&b, f->flags & FAX_CUT ? "the memory was full, and the page was not confirmed"
                        : f->flags & FAX_OVER ? "the next page was more than a fax may have, and was not confirmed" : r->cut ? "the line was hung up"
                        : f->end < COUNT(ends) ? ends[f->end].cause : "?");
            sb_puts(&b, ", "); sb_puts(&b, phase(r));
        } else if (f->flags & FAX_NO_END) sb_puts(&b, "\nCause: the signal of a page stopped before its end mark (RTC)");
        put_n(&b, "\nPages: ", f->n_pages); put_n(&b, ", ", f->good); sb_puts(&b, " confirmed");
    }
    sb_puts(&b, "\n\nOffered by us (DIS): "); put_caps(&b, &r->dis, 0);
    if (r->dtc.n) { sb_puts(&b, "\nOffered by the sender (DTC): "); put_caps(&b, &r->dtc, 0); }
    sb_puts(&b, "\nChosen by the sender (DCS): "); put_caps(&b, &r->dcs, 1);
    sb_puts(&b, "\n\nTrainings: "); sb_u64(&b, r->trains); put_n(&b, ", failed ", r->failed); put_n(&b, ", after the first page ", r->retrains);
    put_n(&b, "\nCommands that came again: ", r->repeats); put_n(&b, ", asked for again (CRP): ", r->crps);
    put_n(&b, "\nFrames with errors: ", r->damaged); put_n(&b, ", waits in vain: ", r->late);
    sb_puts(&b, "\nLowest level: "); if (r->min_level) { sb_i32(&b, faxlog_dbm0(r->min_level)); sb_puts(&b, " dBm0"); } else sb_putc(&b, '-');
    sb_puts(&b, ", lowest SNR: "); if (r->min_snr10 >= 0) { sb_fix1(&b, r->min_snr10); sb_puts(&b, " dB"); } else sb_putc(&b, '-');
    sb_puts(&b, "\n\nSpeeds (seconds after the answer)\n");
    n = r->n_speeds < FAX_SPEEDS ? r->n_speeds : FAX_SPEEDS;
    for (i = 0; i < n; i++) {
        const fax_speed_t *v = &r->speed[i];
        if (i == FAX_SPEEDS - 1 && r->n_speeds > FAX_SPEEDS) { put_n(&b, "  ... ", r->n_speeds - FAX_SPEEDS); sb_puts(&b, " not kept\n"); }
        sb_puts(&b, "  "); put_s(&b, v->ms); sb_puts(&b, "  "); put_rate(&b, v->mod, v->rate); sb_puts(&b, " bit/s: ");
        sb_puts(&b, i ? why[v->why < COUNT(why) ? v->why : 0] : "the first"); sb_putc(&b, '\n');
    }
    if (!n) sb_puts(&b, "  none was tried\n");
    if (f->n_pages) sb_puts(&b, "\nPages\n");
    for (k = 1; s && (p = fax_page(s, f, (int)k)) != NULL; k++) {
        if (b.len + TAIL + 400 > cap) { put_n(&b, "  ... ", f->n_pages - k + 1); sb_puts(&b, " more\n"); break; }
        put_page(&b, p, k);
    }
    sb_puts(&b, "\nTimeline (seconds after the answer)\n");
    n = r->n_events;
    for (i = 0; i < n && i < FAX_EVENTS; i++) {
        k = i;
        if (n > FAX_EVENTS && i >= FAX_EV_HEAD) {
            if (i == FAX_EV_HEAD) { put_n(&b, "  ... ", n - FAX_EVENTS); sb_puts(&b, " not kept\n"); }
            k = FAX_EV_HEAD + (n - FAX_EV_HEAD + i - FAX_EV_HEAD) % (FAX_EVENTS - FAX_EV_HEAD);
        }
        put_event(&b, &r->ev[k]);
    }
    return sb_end(&b);
}

void faxlog_line(const fax_t *f, int n, char *buf, size_t cap)
{
    const fax_rec_t *r = &f->rec;
    const fax_speed_t *v = faxlog_speed(r);
    sbuf_t b;
    sb_init(&b, buf, cap);
    if (!n) {
        sb_puts(&b, "fax from "); if (r->tsi.n) put_id(&b, &r->tsi); else sb_puts(&b, "a sender without a number");
        put_n(&b, ": ", f->good); sb_puts(&b, f->good == 1 ? " page confirmed, " : " pages confirmed, "); sb_puts(&b, faxlog_result(f));
        if (v) {
            sb_puts(&b, "; "); put_rate(&b, r->speed[0].mod, r->speed[0].rate);
            if (r->n_speeds > 1) { sb_puts(&b, " to "); put_rate(&b, v->mod, v->rate); }
            sb_puts(&b, " bit/s"); if (f->ecm) sb_puts(&b, ", error correction");
        }
        if (r->min_snr10 >= 0) { sb_puts(&b, ", SNR "); sb_fix1(&b, r->min_snr10); sb_puts(&b, " dB"); }
    } else if (f->end != V90MFAX_DONE || r->failed || r->retrains || r->repeats || r->crps || r->late || r->damaged) {
        sb_puts(&b, "fax: "); if (f->end != V90MFAX_DONE) { sb_puts(&b, "ended "); sb_puts(&b, phase(r)); sb_puts(&b, "; "); }
        put_n(&b, "trainings ", r->trains); put_n(&b, ", failed ", r->failed); put_n(&b, "; commands again ", r->repeats);
        put_n(&b, ", CRP ", r->crps); put_n(&b, ", frames with errors ", r->damaged); put_n(&b, ", waits in vain ", r->late);
    }
    (void)sb_end(&b);
}
