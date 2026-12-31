/* The dial-up server without its operating system: see srv.h. */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "srv.h"
#include "ppptext.h"

/* RMS of a tone of 0 dBm0 in 16-bit sample units (mu-law: a sine of
 * +3.17 dBm0 just reaches the top codeword, 32124) */
#define RMS_0DBM0 15770

/* 10 log10(num / den) in 0.1 dB, integer only: for the line level shown on
 * the status page (the same arithmetic as the modem's own probe_db10) */
static int32_t log2q8(int64_t v)
{
    static const uint16_t tab[17] = { 0, 22, 44, 63, 82, 100, 118, 134, 150, 165, 179, 193,
                                      207, 220, 232, 244, 256 };
    int n = 0, i, f;
    int64_t t = v;
    if (v <= 0) return -(64 << 8);
    while (t > 1) { t >>= 1; n++; }
    /* 8 mantissa bits below the leading one */
    t = n >= 8 ? (v >> (n - 8)) & 0xff : (v << (8 - n)) & 0xff;
    i = (int)(t >> 4); f = (int)(t & 15);
    return (n << 8) + tab[i] + (((tab[i + 1] - tab[i]) * f) >> 4);
}

static int db10(int64_t num, int64_t den)
{
    /* 10 log10(2) = 3.0103 dB per octave -> 30.103 tenths; / 256 for Q8 */
    return (int)(((int64_t)(log2q8(num) - log2q8(den)) * 30103) / 256000);
}

int srv_level_rms(int dbm0)
{
    /* 10^(-1/20) in Q15 per dB below 0 dBm0 */
    int32_t v = RMS_0DBM0;
    if (dbm0 > 0) dbm0 = 0;
    for (; dbm0 < 0; dbm0++) v = (v * 29205 + 16384) >> 15;
    return (int)v;
}

static uint8_t silence(const srv_t *s) { return s->sil; }
uint8_t srv_silence(const srv_t *s) { return s->sil; }

/* the port is set up for a game console: config.h, console.h */
static int for_console(const cfg_t *c) { return c->service == CFG_SERVICE_DREAMCAST; }
/* two consoles joined modem to modem: saturn.h */
static int for_link(const cfg_t *c) { return c->service == CFG_SERVICE_SATURN; }
/* every [modem] and [ppp] option applies: an Internet or Archive port, or a
 * BBS call on any port. A console port or a console link runs a fixed set
 * (no V.92, x2, K56flex, PPP compression or encryption) whatever is set. */
static int full_options(const cfg_t *c, int bbs) { return bbs || (!for_console(c) && !for_link(c)); }

static void ip_activity(srv_t *s);
static void raw_from_caller(void *ctx, const uint8_t *oct, size_t n)
{
    srv_t *s = (srv_t *)ctx;
    tel_activity(&s->tel);
    s->status.rx_octets += n;
    if (s->raw_out) s->raw_out(s->ctx, oct, n);
}

void srv_set_raw(srv_t *s, srv_raw_fn raw_out) { s->raw_out = raw_out; }
const char *srv_dialed(const srv_t *s) { return s->tel.dialed; }
void srv_set_svc_lookup(srv_t *s, srv_svc_fn known) { s->svc_known = known; }

void srv_set_protoweb(srv_t *s, int on) { s->protoweb_ok = on != 0; }
void srv_set_entropy(srv_t *s, const uint8_t *b, size_t n)
{
    if (n > sizeof s->entropy) n = sizeof s->entropy;
    memcpy(s->entropy, b, n); s->entropy_n = n;
}
int  srv_protoweb(const srv_t *s) { return s->in_call && s->protoweb; }
int  srv_webtv(const srv_t *s) { return s->in_call && s->webtv; }
int  srv_port_service(const srv_t *s) { return s->lent ? s->lent - 1 : s->cfg.service; }
int  srv_port_dc(const srv_t *s)
{
    return srv_port_service(s) == CFG_SERVICE_DREAMCAST && (s->cfg.dc.server == CFG_DC_LIVE || s->cfg.dc.prefixes);
}

size_t srv_mppe_note(const ppp_counters_t *k, char *buf, size_t n)
{
    uint32_t v;
    int r;
    if (!buf || !n) return 0;
    buf[0] = 0;
    if (!k || !(k->mppe_seen & PPP_MPPE_SEEN_REQ) || k->comp_tx == PPP_COMP_MPPE) return 0;
    v = k->mppe_peer_req;
    if (!(v & 0xe0u)) return 0;                         /* S, M, L: no key length asked */
    r = snprintf(buf, n, "the caller asked for encryption (option 18 %08lx:%s%s%s%s) and none was agreed",
                 (unsigned long)v,
                 v & 0x40u ? " 128-bit," : "", v & 0x80u ? " 56-bit," : "", v & 0x20u ? " 40-bit," : "",
                 v & 0x01000000u ? " stateless" : "");
    if (r < 0) { buf[0] = 0; return 0; }
    /* the list's last comma */
    {
        size_t len = (size_t)r < n ? (size_t)r : n - 1;
        char *c = strstr(buf, ",)");
        if (c) { memmove(c, c + 1, strlen(c + 1) + 1); len--; }
        return len;
    }
}

void srv_set_ppp_trace(srv_t *s, srv_ppp_trace_fn fn) { s->ppp_trace = fn; }

void srv_ppp_trace_text(int out, uint32_t ms, uint16_t proto, const uint8_t *pkt,
                        size_t pn, size_t len, char *buf, size_t n)
{
    char pbuf[8];
    const char *name;
    size_t i;
    sbuf_t b;

    if (!buf || !n) return;
    sb_init(&b, buf, n);
    ppp_put(&b, "PPP +%m s %s %s ", ms, out ? "out" : "in ", ppp_proto_name(proto, pbuf));
    if (pn >= 4) {
        name = ppp_code_name(proto, pkt[0]);
        ppp_put(&b, name ? "%s" : "code ", name);
        if (!name) sb_u64(&b, pkt[0]);
        ppp_put(&b, " id %u, ", pkt[1]);
    }
    ppp_put(&b, len == 1 ? "%u octet" : "%u octets", (uint32_t)len);
    for (i = 4; i < pn; i++) { sb_puts(&b, i == 4 ? ": " : " "); sb_hex2(&b, pkt[i]); }
    if (pn < len && pn > 4) sb_puts(&b, " ...");
    sb_end(&b);
}

int srv_ppp_comp(const ppp_counters_t *k, unsigned alg, int rx)
{
    return alg == PPP_COMP_MPPE && (k->mppe_mppc & (rx ? 2 : 1)) ? ST_COMP_MPPC_MPPE : (int)alg;
}

const char *srv_mppe_weak(const ppp_counters_t *k)
{
    return k && k->mppe_keybits && k->mppe_v1 ? " (weak: MS-CHAPv1 keys)" : "";
}

size_t srv_vj_text(const ppp_counters_t *k, char *buf, size_t n)
{
    char to[80], from[80], drop[32] = "";
    int r;
    if (!buf || !n) return 0;
    buf[0] = 0;
    if (!k || (!k->vj_tx_slots && !k->vj_rx_slots)) return 0;
    if (k->vj_tx_slots)
        snprintf(to, sizeof to, "%lu of %lu TCP packets compressed (%u slots)", (unsigned long)k->vj_tx_comp,
                 (unsigned long)(k->vj_tx_comp + k->vj_tx_uncomp), (unsigned)k->vj_tx_slots);
    else snprintf(to, sizeof to, "not agreed");
    if (k->vj_rx_slots)
        snprintf(from, sizeof from, "%lu of %lu (%u slots)", (unsigned long)k->vj_rx_comp,
                 (unsigned long)(k->vj_rx_comp + k->vj_rx_uncomp), (unsigned)k->vj_rx_slots);
    else snprintf(from, sizeof from, "not agreed");
    if (k->vj_errors) snprintf(drop, sizeof drop, ", %lu dropped", (unsigned long)k->vj_errors);
    r = snprintf(buf, n, "VJ header compression: to caller %s, from caller %s%s", to, from, drop);
    return r < 0 ? 0 : (size_t)r < n ? (size_t)r : n - 1;
}

size_t srv_qc_text(const v90m_qc *q, char *buf, size_t n)
{
    char ask[32], lvl[16];
    int r, l;
    if (!buf || !n) return 0;
    buf[0] = 0;
    if (!q || !q->heard) return 0;
    if (q->uqts < 0)
        r = snprintf(buf, n, "V.92 Quick Connect: a request that is not one, ignored: V.8 instead");
    else {
        snprintf(ask, sizeof ask, "Ucode %d%s", q->uqts, q->lapm ? ", LAPM" : "");
        if (!q->accepted)
            r = snprintf(buf, n, "V.92 Quick Connect: asked (%s); not taken: V.8 instead", ask);
        else {
            l = q->level_db10 < 0 ? -q->level_db10 : q->level_db10;
            snprintf(lvl, sizeof lvl, "%s%d.%d", q->level_db10 < 0 ? "-" : "", l / 10, l % 10);
            if (q->fallback)
                r = snprintf(buf, n, "V.92 Quick Connect: asked (%s); taken, ANSpcm at %s dBm0, no TONEq within 2 s: V.8 instead", ask, lvl);
            else
                r = snprintf(buf, n, "V.92 Quick Connect: asked (%s); taken, ANSpcm at %s dBm0, TONEq after %d ms%s", ask, lvl, q->toneq_ms,
                             q->short_p2 == 1 ? ", short Phase 2" : q->short_p2 == 2 ? ", short Phase 2 begun, then the full one" : "");
        }
    }
    return r < 0 ? 0 : (size_t)r < n ? (size_t)r : n - 1;
}

/* a tenth-unit value as "-13.4" */
static void tenths(char *b, size_t n, int v)
{
    int a = v < 0 ? -v : v;
    snprintf(b, n, "%s%d.%d", v < 0 ? "-" : "", a / 10, a % 10);
}

/* a call may be encrypted: the keys come from an MS-CHAP login */
static int may_encrypt(const cfg_t *c)
{
    return c->auth != CFG_AUTH_NONE && c->mppe != CFG_MPPE_OFF && (c->logins & (CFG_LOGIN_MSCHAPV2 | CFG_LOGIN_MSCHAPV1));
}

/* the IP packet that fits an MRU on this port; not under 68, the least an
 * IPv4 interface may have (RFC 791) */
static int fit_mtu(const cfg_t *c, int mru)
{
    int m = mru - (may_encrypt(c) ? PPP_MPPE_OVERHEAD : 0);
    return m < 68 ? 68 : m;
}

int srv_tun_mtu(const cfg_t *c) { return fit_mtu(c, c->mru); }

int srv_call_mtu(const srv_t *s)
{
    const ppp_t *p = &s->dce.ppp;
    const int up = s->in_call && p->phase == PPP_PHASE_NETWORK && p->b->link == p;
    int peer = up ? (int)ppp_session_mru(p) : PPP_MAX_MRU;
    /* a bundle takes MPPE's octets on top of the IP packet, up to its MRRU */
    if (up && p->b->mp.mrru) {
        peer = fit_mtu(&s->cfg, peer);
        return peer < s->cfg.mru ? peer : s->cfg.mru;
    }
    return fit_mtu(&s->cfg, peer < s->cfg.mru ? peer : s->cfg.mru);
}

void srv_set_mtu_fn(srv_t *s, void (*fn)(void *ctx), void *ctx)
{
    s->mtu_fn = fn; s->mtu_ctx = ctx;
}

static void ppp_phase(void *ctx, ppp_phase_t ph)
{
    srv_t *s = ctx;
    if (ph == PPP_PHASE_NETWORK && s->dce.ppp.b->link == &s->dce.ppp) {
        int m = srv_call_mtu(s);
        ppp_set_mss_max(&s->dce.ppp, m > 40 ? (unsigned)m - 40u : 0u);
    }
    if (s->mtu_fn && (ph == PPP_PHASE_NETWORK || ph == PPP_PHASE_ESTABLISH)) s->mtu_fn(s->mtu_ctx);
}

const char *srv_retrain_whose(int cause)
{
    switch (cause) {
    case V90M_CAUSE_FAR:       return " begun by the caller";
    case V90M_CAUSE_OURS:      return " begun by us";
    case V90M_CAUSE_RX_ERRORS: return " begun by us: too many receive errors";
    case V90M_CAUSE_RX_LOST:   return " begun by us: the caller's signal lost";
    case V90M_CAUSE_HOST:      return " begun by us: asked by v90d";
    case V90M_CAUSE_RX_FRAMES: return " begun by us: out of step with the caller's data frames";
    case V90M_CAUSE_EC_SILENT: return " begun by us: the caller stopped answering";   /* 0.9.7: LAPM polls unanswered */
    default:                   return "";
    }
}

size_t srv_decision_text(const v90m_decision *r, char *buf, size_t n)
{
    char to[32] = "", b1[24] = "";
    int wrong = V90M_EVID_B1_WRONG(r->evid);
    int l;
    if (r->rx_bps_to)       /* two rules put our transmit ceiling there */
        snprintf(to, sizeof to, ", %s to %d",
                 r->rule == V90M_RULE_HST_CAP || r->rule == V90M_RULE_PRECODE_CAP ? "tx" : "rx", r->rx_bps_to);
    if (wrong) snprintf(b1, sizeof b1, ", B1 %d%% wrong", wrong);
    if (!n) return 0;
    l = snprintf(buf, n, "%s%s", to, b1);
    return l < 0 ? 0 : (size_t)l < n ? (size_t)l : n - 1;
}

void srv_stop_mods(int modulation, int conn, const dce_stop_t *k, st_mod_t *before, st_mod_t *after)
{
    st_mod_t fam = conn == V90M_CONN_V32 ? ST_MOD_V32 : ST_MOD_V32BIS;
    *before = *after = ST_MOD_NONE;
    if (modulation != V90M_CONN_V32BIS || (conn != V90M_CONN_V32 && k->tx_before <= 14400 && k->tx_after <= 14400))
        return;
    *before = k->tx_before > 14400 ? ST_MOD_V32TERBO : fam;
    *after = k->tx_after > 14400 ? ST_MOD_V32TERBO : fam;
}

size_t srv_mtu_note(const ppp_status_t *ps, char *buf, size_t n)
{
    const ppp_counters_t *k;
    unsigned m;
    size_t at;
    int r;
    if (!buf || !n) return 0;
    buf[0] = 0;
    if (!ps) return 0;
    k = &ps->counters;
    /* the MRUs as agreed during the call (the live ones are back to 1500) */
    if (!k->peer_mru && !k->our_mru && !k->mss_clamped && !k->tx_too_big) return 0;
    if (k->peer_mru >= 1500 && k->our_mru >= 1500 && !k->mss_clamped && !k->tx_too_big) return 0;
    r = snprintf(buf, n, "packet size: the caller takes %u octets, we take %u", k->peer_mru, k->our_mru);
    at = r < 0 ? 0 : (size_t)r;
    if (k->mss_clamped && at < n) {
        m = k->mss;
        r = snprintf(buf + at, n - at, "; %lu TCP connections held to %u octets a segment",
                     (unsigned long)k->mss_clamped, m);
        at += r < 0 ? 0 : (size_t)r;
    }
    if (k->tx_too_big && at < n) {
        r = snprintf(buf + at, n - at, "; %lu packets too big for the caller dropped", (unsigned long)k->tx_too_big);
        at += r < 0 ? 0 : (size_t)r;
    }
    return at < n ? at : n - 1;
}

size_t srv_data_end_text(const v90m_data_end *e, char *buf, size_t n)
{
    char where[200] = "", snr[16], lvl[16];
    size_t at;
    int r;
    if (!buf || !n) return 0;
    buf[0] = 0;
    if (!e || e->check == V90M_STOP_NONE) return 0;
    if (e->stage == V90M_STAGE_RETRAIN)
        snprintf(where, sizeof where, " (%s)", v90m_phase_name(e->retrain_phase));
    else if (e->reneg_far >= 0) {
        at = (size_t)snprintf(where, sizeof where, ", a renegotiation begun by %s, %d ms in",
                              e->reneg_far ? "the caller" : "us", e->reneg_ms < 0 ? 0 : e->reneg_ms);
        if (at < sizeof where && (e->tx_again || e->rx_again))
            at += (size_t)snprintf(where + at, sizeof where - at, ", data again %s",
                                   e->tx_again && e->rx_again ? "both ways" : e->tx_again ? "to the caller" : "from the caller");
        if (at < sizeof where && (e->far_ask_bps || e->our_rx_bps))
            snprintf(where + at, sizeof where - at, ", asked %d bit/s, offered %d", e->far_ask_bps, e->our_rx_bps);
    }
    if (e->stage == V90M_STAGE_RETRAIN || e->snr_db10 < 0)
        r = snprintf(buf, n, "modem ended: %s in %s%s", v90m_stop_name(e->check), v90m_stage_name(e->stage), where);
    else {
        tenths(snr, sizeof snr, e->snr_db10);
        tenths(lvl, sizeof lvl, e->level_db10);
        if (e->quiet_ms > 0)
            r = snprintf(buf, n, "modem ended: %s in %s%s; SNR %s dB, level %s dB, quiet %d ms",
                         v90m_stop_name(e->check), v90m_stage_name(e->stage), where, snr, lvl, e->quiet_ms);
        else
            r = snprintf(buf, n, "modem ended: %s in %s%s; SNR %s dB, level %s dB",
                         v90m_stop_name(e->check), v90m_stage_name(e->stage), where, snr, lvl);
    }
    return r < 0 ? 0 : (size_t)r < n ? (size_t)r : n - 1;
}

size_t srv_k56_text(const v90m_k56 *k, char *buf, size_t n)
{
    static const char *const vers[4] = { "no versions", "version 1", "version 2", "versions 1 and 2" };
    int r;
    if (!buf || !n) return 0;
    buf[0] = 0;
    if (!k || (!k->offered && !k->exchanged)) return 0;
    if (!k->exchanged)
        r = snprintf(buf, n, "K56flex: we offered %s; the caller did not choose K56flex", vers[k->offered & 3]);
    else
        r = snprintf(buf, n, "K56flex: we offered %s; the caller chose version %d%s", vers[k->offered & 3], k->chosen,
                     k->declined ? ", declined: the call went on without K56flex" : k->agreed ? ", agreed" : "");
    return r < 0 ? 0 : (size_t)r < n ? (size_t)r : n - 1;
}
static const char *const webtv_numbers[] = { SRV_WEBTV, SRV_WEBTV_TF, SRV_WEBTV_56 };
/* a port for a WebTV box: every call on it is the box's */
static int webtv_here(const srv_t *s) { return s->cfg.service == CFG_SERVICE_WEBTV; }
/* a WebTV box logs in with its own built-in name and password: any is taken */
static int webtv_pap(void *ctx, const uint8_t *user, size_t ulen, const uint8_t *pass, size_t plen)
{
    (void)ctx; (void)user; (void)ulen; (void)pass; (void)plen;
    return 1;
}
void srv_set_fax(srv_t *s, faxcall_t *f) { s->fax = f; }

void srv_dial_of(const srv_t *s, const cfg_t *c, int port, srv_dial_t *d)
{
    d->cfg = c;
    d->number = port ? c->port2.line_number : c->line_number;
    d->other = port ? c->line_number : c->port2.line_number;
    d->serial_num = port ? c->port2.serial_numbers : c->serial_numbers;
    for (d->serial = 0; (port ? c->port2.serial_port : c->serial_port) && d->serial < CFG_NUMS_MAX && d->serial_num[d->serial][0]; ) d->serial++;
    d->service = port ? c->port2.service : c->service;
    d->prefixes = port ? c->port2.dc.prefixes : c->dc.prefixes;
    d->listed = c->svc_netstalgia ? s->svc_known : NULL;
    d->fax = s->fax && c->fax_number[0] && d->service != CFG_SERVICE_SATURN && d->service != CFG_SERVICE_WEBTV;
    d->protoweb = s->protoweb_ok && (d->service == CFG_SERVICE_INTERNET || d->service == CFG_SERVICE_ARCHIVE);
    d->acts = s->clock >= 1600000000u;
    d->far = d->service == CFG_SERVICE_SATURN || d->service == CFG_SERVICE_WEBTV ? "" : s->far_number;
}

/* the number that rings the other port, on a port whose callers dial numbers:
 * 2, 1, 0 as tel_cfg.more */
static int far_begins(const srv_dial_t *dl, const char *dialed)
{
    size_t n = strlen(dialed);
    if (!dl->far[0] || strncmp(dl->far, dialed, n)) return 0;
    return dl->far[n] ? 1 : 2;
}

/* the port's own number as the telephony layer takes it (tel.c, tel_dialed):
 * a ten-digit one with the long distance 1 in front as well */
static int own_number(const char *number, const char *dialed)
{
    if (strcmp(dialed, number) == 0) return 1;
    return strlen(number) == 10 && number[0] != '1' && dialed[0] == '1' && strcmp(dialed + 1, number) == 0;
}

/* Return a server only for a complete line number. Any-number lines
 * wait for # or pause. Keep the original dial string for the call log. */
enum { DC_BAD_NUMBER = -2, DC_DEFAULT = -1 };
static int dc_override(const srv_dial_t *dl, const char *d, int *progress)
{
    size_t n;
    if (dl->service != CFG_SERVICE_DREAMCAST || !dl->prefixes || d[0] != '*' || own_number(dl->number, d)) return DC_DEFAULT;
    n = strlen(d);
    if (strncmp("*69", d, n < 3 ? n : 3) && strncmp("*68", d, n < 3 ? n : 3)) return DC_DEFAULT;
    if (!dl->number[0]) {
        if (n < 3) return DC_DEFAULT;
        if (!d[3] || strspn(d + 3, "0123456789") != n - 3) return DC_BAD_NUMBER;
    } else if (n <= 3 || !own_number(dl->number, d + 3)) {
        if (progress && !*progress && (n <= 3 || cfg_svc_number_begins(dl->number, d + 3))) *progress = 1;
        return DC_DEFAULT;
    }
    return d[2] == '9' ? CFG_DC_NET : CFG_DC_LIVE;
}

/* what has been dialled against the numbers that the box answers */
static int box_more(const srv_dial_t *dl, const char *dialed)
{
    int i, best = 0, m;
    if (far_begins(dl, dialed) == 2) return 2;
    /* a port that takes any number (tel.h): only a WebTV port's own numbers
     * end the dialling at once there; on the others it ends on the pause */
    if (dl->service == CFG_SERVICE_WEBTV) {
        for (i = 0; i < 3; i++) if ((m = cfg_svc_number_begins(webtv_numbers[i], dialed)) > best) best = m;
        return best;
    }
    if (dl->service == CFG_SERVICE_SATURN || !dl->number[0]) return 0;
    m = dl->fax ? cfg_svc_number_begins(dl->cfg->fax_number, dialed) : 0;
    if (m == 2) return 2;
    if (!m) m = far_begins(dl, dialed);
    cfg_route(dl->cfg, dialed, &best);
    if (m) best = best >= 2 ? 3 : 1;
    if (dc_override(dl, dialed, &best) >= 0) return 2;
    if (best == 3) {
        if ((dl->listed && dl->listed(dialed) == 2) ||
            (dl->acts && cfg_svc_number_match(SRV_ACTS, dialed)) ||
            (dl->protoweb && cfg_svc_number_match(SRV_PROTOWEB, dialed))) return 2;
        return best;
    }
    if (best < 2 && dl->listed && (m = dl->listed(dialed)) > best) best = m;
    if (best < 2 && dl->protoweb && (m = cfg_svc_number_begins(SRV_PROTOWEB, dialed)) > best) best = m;
    if (best < 2 && dl->acts && (m = cfg_svc_number_begins(SRV_ACTS, dialed)) > best) best = m;
    return best;
}

/* The entry of the port's serial port (serial_num) that has the number, or
 * -1; a pattern does not take the other port's number. *progress as
 * cfg_number_in has it. */
static int serial_entry(const srv_dial_t *dl, const char *dialed, int *progress)
{
    const int i = cfg_number_in(dl->serial_num, dl->serial, dialed, progress);
    if (i < 0 || dl->serial_num[i][0] != '_' || !dl->other[0] || !cfg_svc_number_match(dl->other, dialed) ||
        own_number(dl->number, dialed)) return i;
    *progress = *progress == 3;
    return -1;
}

/* what has been dialled against all numbers of the port, as tel_cfg.more has it */
static int dial_more(const srv_dial_t *dl, const char *dialed)
{
    const cfg_service_t *e;
    int box = box_more(dl, dialed), serial, i;
    if (dl->service == CFG_SERVICE_WEBTV || dl->service == CFG_SERVICE_SATURN || !dl->number[0]) return box;
    i = serial_entry(dl, dialed, &serial);
    if (i >= 0 && dl->serial_num[i][0] != '_') return 2;
    if (!serial) return box;
    /* a number of the box's own ends the dialling, a pattern waits for the
     * longer numbers of the other list */
    if (box == 2 && !((e = cfg_route(dl->cfg, dialed, NULL)) != NULL && e->number[0] == '_')) return 2;
    if (box < 2 && serial < 2) return 1;
    return box == 1 || box == 3 || serial == 1 || serial == 3 ? 3 : 2;
}

/* the telephony layer's question while digits come in (tel_cfg.more) */
static int tel_more(void *ctx, const char *dialed)
{
    const srv_t *s = ctx;
    srv_dial_t dl;
    srv_dial_of(s, &s->cfg, 0, &dl);
    return dial_more(&dl, dialed);
}

/* the numbers that end the dialling on the port, for tel_dialed */
static void dial_numbers(const srv_dial_t *dl, tel_cfg *t)
{
    memcpy(t->number, dl->number, TEL_NUMBER_MAX); t->number[TEL_NUMBER_MAX] = 0;
    /* any number: on Saturn what is dialled is an instruction (saturn.h), a
     * WebTV box's is the box's */
    if (dl->service == CFG_SERVICE_SATURN || dl->service == CFG_SERVICE_WEBTV) t->number[0] = 0;
    /* on every port: 1 800 BBS DIAL and the boards' own numbers (bbs.h) */
    strcpy(t->also[0], BBS_NUMBER); strcpy(t->also[1], BBS_NUMBER_LONG);
    strcpy(t->also[2], BBS_AREA "???????"); strcpy(t->also[3], "1" BBS_AREA "???????");
}

static int more_of(void *ctx, const char *dialed) { return dial_more(ctx, dialed); }
void srv_dial_tel(srv_dial_t *dl, tel_cfg *t)
{
    memset(t, 0, sizeof *t);
    dial_numbers(dl, t);
    t->more = more_of; t->more_ctx = dl;
}

/* whether the number is the computer's on the port's serial port: a number
 * of its list always, a pattern's after the others that are answered here */
static int serial_takes(const srv_dial_t *dl, const char *dialed)
{
    int more, i = serial_entry(dl, dialed, &more);
    if (i < 0 || dl->serial_num[i][0] != '_' || own_number(dl->number, dialed)) return i >= 0;
    for (i = 0; dl->service == CFG_SERVICE_WEBTV && i < 3; i++) if (cfg_svc_number_match(webtv_numbers[i], dialed)) return 0;
    return !(dl->fax && cfg_svc_number_match(dl->cfg->fax_number, dialed)) && !cfg_route(dl->cfg, dialed, NULL) &&
           !(dl->listed && dl->listed(dialed) == 2) && !(dl->protoweb && cfg_svc_number_match(SRV_PROTOWEB, dialed));
}

const char *srv_dial_serial(const srv_dial_t *dl, const char *dialed)
{
    int more, i = serial_entry(dl, dialed, &more);
    return i < 0 ? NULL : dl->serial_num[i];
}

int srv_dial_where(const srv_dial_t *dl, const char *dialed, const cfg_service_t **own)
{
    char board[BBS_NUMBER_LEN + 1];
    const cfg_service_t *e;
    *own = NULL;
    if (far_begins(dl, dialed) == 2 && !own_number(dl->number, dialed)) return SRV_TO_FAR;
    if (serial_takes(dl, dialed)) return SRV_TO_SERIAL;
    if (dl->fax && cfg_svc_number_match(dl->cfg->fax_number, dialed)) return SRV_TO_FAX;
    /* a WebTV port: every call is the box's, whatever it dialled */
    if (dl->service == CFG_SERVICE_WEBTV) return SRV_TO_WEBTV;
    if (!dialed[0] || dc_override(dl, dialed, NULL) >= 0 || own_number(dl->number, dialed)) return SRV_TO_LINE;
    /* a terminal program for a bulletin board (bbs.h) */
    if (bbs_number(dialed, board) != BBS_NUM_NONE) return SRV_TO_BBS;
    /* a number that connects straight to a service ([services]) */
    if ((e = cfg_route(dl->cfg, dialed, NULL)) != NULL) {
        /* on a Saturn port what is dialled is an address: a pattern does not take it to PPP */
        if (e->mode >= CFG_SVC_PPP && dl->service == CFG_SERVICE_SATURN && e->number[0] == '_') return SRV_TO_LINE;
        *own = e;
        return SRV_TO_OWN;
    }
    if (dl->listed && dl->listed(dialed) == 2) return SRV_TO_LIST;
    if (dl->protoweb && cfg_svc_number_match(SRV_PROTOWEB, dialed)) return SRV_TO_PROTOWEB;
    if (dl->acts && cfg_svc_number_match(SRV_ACTS, dialed)) return SRV_TO_ACTS;
    return SRV_TO_LINE;
}

/* the settings of the port's next call */
static const cfg_t *next_cfg(const srv_t *s) { return s->have_next ? &s->next : &s->cfg; }

const char *srv_line_number(const srv_t *s) { return next_cfg(s)->line_number; }

int srv_takes_login(const srv_t *s, const char *dialed)
{
    const cfg_t *c = next_cfg(s);
    const cfg_service_t *own;
    srv_dial_t dl;
    tel_cfg t;
    int to;
    if (!c->multilink || c->auth == CFG_AUTH_NONE || !full_options(c, 0) || c->service == CFG_SERVICE_WEBTV) return 0;
    srv_dial_of(s, c, 0, &dl);
    srv_dial_tel(&dl, &t);
    if (tel_dialed(&t, dialed) < 2) return 0;
    to = srv_dial_where(&dl, dialed, &own);
    return to == SRV_TO_LINE || (to == SRV_TO_OWN && (own->mode == CFG_SVC_PPP || own->mode == CFG_SVC_ARCHIVE));
}

int srv_svc_number(const srv_t *s, const char *dialed)
{
    srv_dial_t dl;
    const cfg_service_t *own;
    int to;
    srv_dial_of(s, &s->cfg, 0, &dl);
    to = srv_dial_where(&dl, dialed, &own);
    if (to == SRV_TO_OWN && own->mode <= CFG_SVC_TELNET) return SRV_SVC_OWN;
    return to == SRV_TO_LIST ? SRV_SVC_LIST : 0;
}

/* where the number of the call goes; a call that the port places itself has none */
static int where(const srv_t *s, const cfg_service_t **own)
{
    srv_dial_t dl;
    srv_dial_of(s, &s->cfg, 0, &dl);
    if (!s->originate) return srv_dial_where(&dl, s->tel.dialed, own);
    *own = NULL;
    return webtv_here(s) ? SRV_TO_WEBTV : SRV_TO_LINE;
}

int srv_link(const srv_t *s, uint32_t *addr, int *online)
{
    if (!s->in_call || s->link == SATURN_NONE) { *online = 0; return SATURN_NONE; }
    *addr = s->link_addr;
    *online = dce_now(&s->dce)->state == DCE_ONLINE;
    return s->link;
}

const char *srv_link_game(const srv_t *s) { return s->link_game; }

size_t srv_send_raw(srv_t *s, const uint8_t *oct, size_t n)
{
    size_t r;
    if (!s->in_call || s->link == SATURN_NONE) return 0;
    r = dce_raw_write(&s->dce, oct, n);
    if (r) { tel_activity(&s->tel); s->status.tx_octets += r; }
    return r;
}

void srv_ppp_watch(srv_t *s, int on)
{
    if (s->in_call && s->link == SRV_LINK_MENU) dce_ppp_watch(&s->dce, on);
}

int srv_in_ppp(const srv_t *s)
{
    return s->in_call && dce_now(&s->dce)->state == DCE_ONLINE && !dce_octet_mode(&s->dce);
}

int srv_start_ppp(srv_t *s)
{
    if (!s->in_call || s->link != SRV_LINK_MENU || dce_start_ppp(&s->dce) < 0) return -1;
    s->link = SATURN_NONE;
    s->ppp_from_s = s->call_s;
    return 0;
}

void srv_hangup(srv_t *s)
{
    if (s->hangup_sent) return;
    if (s->in_call) { dce_hangup(&s->dce); s->hangup_sent = 1; }
    else if (s->fax && s->fax->running) { faxcall_stop(s->fax); s->hangup_sent = 1; }
}

int srv_can_hangup(const srv_t *s)
{
    switch (s->tel.state) {
    case TEL_DIALTONE: case TEL_DIALING: case TEL_CONNECTING: case TEL_RINGOUT: return 1;
    case TEL_ANSWERED:
        if (s->peer) return 1;
        if (s->fax && s->fax->running) return !s->hangup_sent;
        return s->in_call && !s->hangup_sent && dce_now(&s->dce)->state < DCE_CLOSING;   /* not already ending by itself */
    default: return 0;      /* on hook, or already busy tone, intercept, ended */
    }
}

static void refresh(srv_t *s);

/* a joined call is over: each end that is still off hook hears busy tone */
static void unjoin(srv_t *s)
{
    srv_t *o = s->peer;
    s->peer = NULL;
    tel_call_ended(&s->tel);
    if (!o || o->peer != s) return;
    o->peer = NULL;
    tel_call_ended(&o->tel);
    if (o->tel.state == TEL_CONNECTING) tel_end_unanswered(&o->tel);    /* joined, and not a sample later */
}

static int end_here(srv_t *s, st_end_t why)
{
    if (!srv_can_hangup(s)) return 0;
    s->ended_here = why;
    if (s->peer) unjoin(s);
    else if (s->tel.state == TEL_ANSWERED) srv_hangup(s);
    else tel_end_unanswered(&s->tel);
    refresh(s);
    return 1;
}
int srv_operator_hangup(srv_t *s) { return end_here(s, ST_END_OPERATOR); }
int srv_line_fault(srv_t *s) { return s->tel.state != TEL_RINGOUT && end_here(s, ST_END_LINE_FAULT); }

static void ip_from_caller(void *ctx, const uint8_t *pkt, size_t len)
{
    srv_t *s = (srv_t *)ctx;
    ip_activity(s);
    s->status.rx_packets++; s->status.rx_octets += len;
    if (for_console(&s->cfg) && len <= sizeof s->pkt) {
        memcpy(s->pkt, pkt, len);
        if (!console_from_caller(&s->console, s->pkt, len, s->call_s * 1000u + (uint32_t)s->sub / 8u)) return;
        pkt = s->pkt;
    }
    if (s->ip_out) s->ip_out(s->ctx, pkt, len);
}


static void tel_settings(const srv_t *s, tel_cfg *t)
{
    const cfg_t *c = &s->cfg;
    srv_dial_t dl;
    memset(t, 0, sizeof *t);
    srv_dial_of(s, c, 0, &dl);
    dial_numbers(&dl, t);
    t->tones = c->line_tones == CFG_TONES_EU ? TEL_TONES_EU : TEL_TONES_US;
    t->rings = c->rings;
    t->busy_chance = c->busy_chance;
    t->drop_mean_min = c->drop_mean_min;
    t->session_limit_min = c->session_limit_min;
    t->idle_timeout_min = c->idle_timeout_min;
    t->tone_level = srv_level_rms(-13) * 181 / 128;     /* each component -13 dBm0, as a peak */
    t->seed = s->seed;
    t->originate = s->bench_orig;
    t->more = tel_more; t->more_ctx = (void *)s;
}

static void adopt(srv_t *s, const cfg_t *cfg)
{
    tel_cfg t; int i;
    s->cfg = *cfg; s->have_next = s->lent = 0;
    s->sil = v90m_g711_encode(cfg->law == CFG_LAW_ALAW, 0);   /* not per sample: 32% of an idle block */
    s->status.service = cfg->service;
    s->status.v92 = (cfg->exact_mode ? cfg->exact_mode == CFG_EXACT_V92 : cfg->v92) && full_options(cfg, 0);
    s->status.startup_rec = CFG_ON(cfg, CFG_OPT_STARTUP_REC);
    s->status.ppp_compression = (cfg->deflate || cfg->mppc) && full_options(cfg, 0);
    /* never on a console or WebTV port */
    s->status.ppp_encryption = may_encrypt(cfg) && full_options(cfg, 0) && cfg->service != CFG_SERVICE_WEBTV;
    for (i = 0; i < CFG_MAX_USERS; i++) {
        s->users[i].name = s->cfg.users[i].name;
        s->users[i].secret = s->cfg.users[i].secret;
    }
    tel_settings(s, &t);
    tel_reconfigure(&s->tel, &t);
}

/* The next call made ready while the line waits for it, from the moment it
 * goes off hook until the answer (srv.h): the call object cleared from its
 * start, PREP_CHUNK octets a step, then the picture's two halves emptied
 * (64 kB each). At a pace of PREP_PACE octets a sample, saved up so that a
 * step runs once its octets have been saved: one block of the daemon's loop
 * (80 samples) then clears at most one half of the picture and 40 kB, and
 * all of it is done some 125 ms after the line goes off hook, well before
 * any answer (dialling and the post-dial delay alone take longer; the
 * bench's calling mode waits TEL_ORIG_MS). Whatever is not done by the
 * answer, call_start does there. */
#define PREP_PACE  512u
#define PREP_CHUNK 4096u
static void prep_step(srv_t *s)
{
    size_t n;
    s->prep_credit += PREP_PACE;
    if (s->prep_credit > sizeof s->spec.rx) s->prep_credit = sizeof s->spec.rx;
    if (s->dce_clean < sizeof s->dce) {
        n = sizeof s->dce - s->dce_clean;
        if (n > PREP_CHUNK) n = PREP_CHUNK;
        if (s->prep_credit < n) return;
        memset((uint8_t *)&s->dce + s->dce_clean, 0, n);
        s->dce_clean += n;
    } else if ((s->spec.ready & 3) != 3) {
        if (s->prep_credit < sizeof s->spec.rx) return;
        n = callspec_ready(&s->spec, s->spec.ready & 1);
    } else {
        s->prep = 0;
        return;
    }
    s->prep_credit -= (uint32_t)n;
    s->work += n;
}

void srv_init(srv_t *s, const cfg_t *cfg, uint32_t seed, srv_ip_fn ip_out, void *ctx)
{
    tel_cfg t;
    memset(s, 0, sizeof *s);
    s->dce_clean = sizeof s->dce;       /* ready for the first call */
    (void)callspec_ready(&s->spec, 0); (void)callspec_ready(&s->spec, 1);
    s->seed = seed ? seed : 1; s->ip_out = ip_out; s->ctx = ctx;
    s->echo_delay = -1;                 /* measured by the modem */
    s->cfg = *cfg;
    tel_settings(s, &t);
    tel_init(&s->tel, &t);
    status_init(&s->status);
    adopt(s, cfg);                      /* after status_init: it reports the settings */
    s->last_tel = TEL_ONHOOK;
}

void srv_reconfigure(srv_t *s, const cfg_t *cfg)
{
    if (s->tel.state == TEL_ONHOOK) adopt(s, cfg);
    else { s->next = *cfg; s->have_next = 1; }
}

void srv_set_echo_delay(srv_t *s, int samples) { s->echo_delay = samples; }
void srv_set_rx_linear(srv_t *s, int on) { s->rx_linear = on != 0; }
void srv_set_recorder(srv_t *s, diagcap_t *r)
{
    if (r == s->rec) return;
    if (s->rec && s->rec_call && s->rec->owner == (const void *)s) diagcap_drop(s->rec);
    s->rec = r; s->rec_now = 0; s->rec_call = 0;
}
int srv_recording_done(const srv_t *s)
{
    return s->rec && s->rec_call && !s->rec_now && !s->in_call && s->rec->owner == (const void *)s
           && s->rec->state == DIAGCAP_DONE;
}
/* the start-up segment stops here (why: DIAGCAP_CUT_*) */
static void rec_stop(srv_t *s, diagcap_cut_t why)
{
    if (!s->rec_now) return;
    s->rec_now = 0;
    diagcap_cut(s->rec, why);
}
void srv_set_originate(srv_t *s, int on)
{
    tel_cfg t;
    s->originate = s->bench_orig = on != 0;
    tel_settings(s, &t);
    tel_reconfigure(&s->tel, &t);
}

int srv_ring(srv_t *s, const ringout_cfg *r, const char *called, const char *from, int source, int source_line)
{
    if (s->episode || !tel_ring(&s->tel, r)) return 0;
    s->originate = 1; s->joined = source == ST_SRC_LINE; s->peer = NULL;
    s->source = source; s->source_line = source_line;
    snprintf(s->called, sizeof s->called, "%s", called);
    snprintf(s->from, sizeof s->from, "%s", from);
    return 1;
}
int srv_line(const srv_t *s) { return s->tel.state == TEL_RINGOUT ? s->tel.ringout.line : 0; }
void srv_far_number(srv_t *s, const char *number) { snprintf(s->far_number, sizeof s->far_number, "%s", number); }
int srv_wants_far(const srv_t *s) { return s->tel.state == TEL_CONNECTING && s->tel.far == TEL_FAR_RINGING; }

void srv_join(srv_t *caller, srv_t *called)
{
    int i; srv_t *s;
    for (i = 0, s = caller; i < 2; i++, s = called) {
        memset(s->voice, 0, sizeof s->voice);
        s->voice_at = 0; s->voice_n = SRV_VOICE;
        s->joined = 1;
        s->peer = i ? caller : called;
    }
    caller->tel.far = TEL_FAR_ANSWERED;
}

/* one sample of a joined call: what the other end said goes out, ours to it */
static int16_t joined_tick(srv_t *s, int16_t lin)
{
    const unsigned room = sizeof s->voice / sizeof s->voice[0];
    srv_t *o = s->peer;
    int16_t out = 0;
    if (s->voice_n) { out = s->voice[s->voice_at]; s->voice_at = (s->voice_at + 1) % room; s->voice_n--; }
    if (o->voice_n < room) { o->voice[(o->voice_at + o->voice_n) % room] = lin; o->voice_n++; }
    return out;
}

void srv_set_max_tx_code(srv_t *s, int code) { s->max_tx_code = code >= 1 && code <= 31 ? code : 0; }
void srv_set_heavy_slot(srv_t *s, int *slot) { s->heavy_slot = slot; }

/* give back the heavy-call slot this call reserved (see srv_set_heavy_slot) */
static void heavy_release(srv_t *s)
{
    if (s->heavy_held) {
        if (s->heavy_slot && *s->heavy_slot > 0) (*s->heavy_slot)--;
        s->heavy_held = 0;
    }
}

void srv_set_clock(srv_t *s, uint32_t utc_seconds) { s->clock = utc_seconds; }

int srv_ip_up(const srv_t *s)
{
    return s->in_call && dce_now(&s->dce)->state == DCE_ONLINE && s->ds.ip_up;
}

static int login_check(void *ctx, const ppp_login_t *l)
{
    srv_t *s = ctx;
    /* A realm match delegates authentication to the LNS. Let it restart
     * LCP rather than replaying a password or CHAP response. */
    size_t n = strlen(s->cfg.realm);
    if (n && s->cfg.lns && l->ulen > n+1 && l->user[l->ulen-n-1] == '@' &&
        !for_console(&s->cfg) && !s->originate && !s->webtv) {
        size_t i;
        for (i = 0; i < n; i++) {
            unsigned a = l->user[l->ulen-n+i], b = (unsigned char)s->cfg.realm[i];
            if (a >= 'A' && a <= 'Z') a += 'a'-'A';
            if (b >= 'A' && b <= 'Z') b += 'a'-'A';
            if (a != b) break;
        }
        if (i == n) { s->forward_login = 1; return PPP_CHECK_PENDING; }
    }
    return s->login_fn ? s->login_fn(s->login_ctx, s, l) : PPP_CHECK_LOCAL;
}

void srv_set_login_check(srv_t *s, srv_login_fn fn, void *ctx)
{
    s->login_fn = fn; s->login_ctx = ctx;
}

void srv_set_callback(srv_t *s, int (*fn)(void *ctx, srv_t *s, const char *user, ppp_callback_t *cb),
                      int (*to)(void *ctx, srv_t *s, const char *number), void *ctx)
{
    s->back_fn = fn; s->back_to = to; s->back_ctx = ctx;
}
static int back_check(void *ctx, const char *user, ppp_callback_t *cb) { srv_t *s = ctx; return s->back_fn(s->back_ctx, s, user, cb); }
static int back_where(void *ctx, const char *number) { srv_t *s = ctx; return s->back_to(s->back_ctx, s, number); }

void srv_set_bap(srv_t *s, void (*fn)(void *ctx, srv_t *s, const ppp_bap_request_t *q, ppp_bap_answer_t *a), void *ctx)
{
    s->bap_fn = fn; s->bap_ctx = ctx;
}
static void bap_ask(void *ctx, const ppp_bap_request_t *q, ppp_bap_answer_t *a) { srv_t *s = ctx; s->bap_fn(s->bap_ctx, s, q, a); }

void srv_set_pair(srv_t *a, srv_t *b, const uint8_t mac[6], void (*swap)(void))
{
    a->mate = b; b->mate = a;
    a->line_bit = 1; b->line_bit = 2;
    a->swap = b->swap = swap;
    a->disc_n = 0;
    if (mac) { a->disc_n = 7; a->disc[0] = 3; memcpy(a->disc + 1, mac, 6); }    /* class 3: an IEEE 802.1 address */
    memcpy(b->disc, a->disc, sizeof b->disc); b->disc_n = a->disc_n;
}

void srv_swap_address(srv_t *a, srv_t *b)
{
    uint32_t t = a->cfg.ppp_peer;
    a->cfg.ppp_peer = b->cfg.ppp_peer; b->cfg.ppp_peer = t;
    if (a->have_next && b->have_next) {
        t = a->next.ppp_peer; a->next.ppp_peer = b->next.ppp_peer; b->next.ppp_peer = t;
    } else {
        a->next.ppp_peer = a->cfg.ppp_peer; b->next.ppp_peer = b->cfg.ppp_peer;
    }
}

/* the other port's link and how many lines this one's user may join (ppp_config_t.other_link) */
static struct ppp *mate_link(void *ctx, unsigned *max)
{
    const srv_t *s = ctx;
    int i;
    /* an accept earlier in the call was for another login */
    const int rad = s->dce.ppp.cnt.auth_via == PPP_LOGIN_ACCEPT ? s->rad_links : 0;
    *max = rad ? (unsigned)rad : 1;
    for (i = 0; !rad && i < s->cfg.n_users; i++)
        if (ppp_login_is(&s->dce.ppp, s->cfg.users[i].name)) *max += s->cfg.users[i].two_links;
    return s->mate->in_call ? &s->mate->dce.ppp : NULL;
}
/* the line that a connection of both lines began on has gone */
static void mate_gone(void *ctx, void *from) { (void)from; ((srv_t *)ctx)->swap(); }

static int joined_links(const srv_t *s) { return s->dce.ppp.b && s->dce.ppp.b->n_links > 1; }
/* IP went over the port's connection, which may have both lines */
static void ip_activity(srv_t *s)
{
    tel_activity(&s->tel);
    if (joined_links(s)) tel_activity(&s->mate->tel);
}

void srv_login_done(srv_t *s, uint32_t serial, int verdict, const ppp_login_keys_t *k)
{
    if (s->in_call) ppp_auth_done(&s->dce.ppp, serial, verdict, k);
}

uint32_t srv_login_pending(const srv_t *s)
{
    return s->in_call ? ppp_auth_pending(&s->dce.ppp) : 0;
}

int srv_login_how(const srv_t *s)
{
    const ppp_counters_t *k = &s->dce.ppp.cnt;
    int ok = k->auth_result == 1;
    if (!k->auth_result) return ST_LOGIN_NONE;
    switch (k->auth_via) {
    case PPP_LOGIN_ACCEPT:    return ST_LOGIN_RADIUS_OK;
    case PPP_LOGIN_REJECT:    return ok ? ST_LOGIN_REJECT_LOCAL_OK : ST_LOGIN_REJECT_LOCAL_BAD;
    case PPP_LOGIN_NO_ANSWER: return ok ? ST_LOGIN_SILENT_LOCAL_OK : ST_LOGIN_SILENT_LOCAL_BAD;
    default:                  return ok ? ST_LOGIN_LOCAL_OK : ST_LOGIN_LOCAL_BAD;
    }
}

int srv_send_ip(srv_t *s, const uint8_t *pkt, size_t len)
{
    int r;
    /* a line that joined the other port's connection has no client of its own */
    if (!s->in_call || (joined_links(s) && s->dce.ppp.b->link != &s->dce.ppp)) return PPP_ERR_DOWN;
    r = dce_send_ip(&s->dce, pkt, len);
    if (r == 0) { ip_activity(s); s->status.tx_packets++; s->status.tx_octets += len; }
    else if (r != PPP_ERR_FULL && r != PPP_ERR_DOWN) s->status.tx_errors++;
    return r;
}

/* The port's further switches as libv90modem's options (v90m_cfg.options):
 * each on sets its bit; echo_search, quick_connect, v34_3429 and vfc_webtv
 * are on by default in the library, so theirs set the bit that turns them
 * off. vfc and terbo are modulations (call_start). Not here: V90M_OPT_ECHO_SEARCH
 * (changes nothing since the search is on by default), V90M_OPT_K56_58_60
 * (private tables no other modem has: never on a line real clients call)
 * and V90M_OPT_K56_V1_NO_TRN1B (a live WebTV test only); NEG_EVENTS and
 * DECISION_EVENTS are dce.c's, HST_XID, V34_TX_CAP and NO_V8 call_start's. */
uint32_t srv_lib_options(const cfg_t *c)
{
    static const struct { int opt; uint32_t on, off; } t[] = {
        { CFG_OPT_ECHO_SEARCH,    0,                          V90M_OPT_NO_ECHO_SEARCH },
        { CFG_OPT_V32_SLIP,       V90M_OPT_V32_SLIP_REPAIR,   0 },
        { CFG_OPT_UP_SLIP,        V90M_OPT_UP_SLIP_REPAIR,    0 },
        { CFG_OPT_V90_SLIP,       V90M_OPT_V90_SLIP_REPAIR,   0 },
        { CFG_OPT_RETRAIN_CLEAN,  V90M_OPT_RETRAIN_CLEAN,     0 },
        { CFG_OPT_V92_RATE_UP,    V90M_OPT_V92_RATE_UP,       0 },
        { CFG_OPT_CLICK_RENEG,    V90M_OPT_CLICK_RENEG,       0 },
        { CFG_OPT_QC,             0,                          V90M_OPT_NO_QC },
        { CFG_OPT_V34_3429,       0,                          V90M_OPT_V34_NO_3429 },
        { CFG_OPT_X2_RETRAIN,     V90M_OPT_X2_SERVER_RETRAIN, 0 },
        { CFG_OPT_X2_ALAW,        V90M_OPT_X2_ALAW,           0 },
        { CFG_OPT_X2_UP31200,     V90M_OPT_X2_UP31200,        0 },
        { CFG_OPT_K56_V1,         V90M_OPT_K56_V1,            0 },
        { CFG_OPT_K56_V2_ONLY,    V90M_OPT_K56_V2_ONLY,       0 },
        { CFG_OPT_K56_REAL,       V90M_OPT_K56_REAL,          0 },
        { CFG_OPT_K56_ALAW,       V90M_OPT_K56_ALAW,          0 },
        { CFG_OPT_V23_HALF,       V90M_OPT_V23_HALF,          0 },
        { CFG_OPT_V23_CALLER_FWD, V90M_OPT_V23_CALLER_FWD,    0 },
        { CFG_OPT_HST_ADAPT,      V90M_OPT_HST_ADAPT,         0 },
        { CFG_OPT_HST_FULL_LEVEL, V90M_OPT_HST_FULL_LEVEL,    0 },
        { CFG_OPT_HST_FWD_FULL,   V90M_OPT_HST_FWD_FULL,      0 },
        { CFG_OPT_VFC_WEBTV,      0,                          V90M_OPT_NO_VFC_WEBTV_T1 },
        { CFG_OPT_V92_UP_LC,      V90M_OPT_V92_UP_LC,         0 },
        { CFG_OPT_V23_EARLY,      V90M_OPT_V23_EARLY,         0 },
    };
    uint32_t o = 0;
    size_t i;
    for (i = 0; i < sizeof t / sizeof t[0]; i++) o |= CFG_ON(c, t[i].opt) ? t[i].on : t[i].off;
    return o;
}

/* the library's modulation bits as the status page's */
uint32_t srv_offered_of(unsigned m)
{
    static const struct { unsigned bit; uint32_t st; } t[] = {
        { V90M_MOD_V92, 1u << ST_MOD_V92 }, { V90M_MOD_V90, 1u << ST_MOD_V90 }, { V90M_MOD_X2, 1u << ST_MOD_X2 },
        { V90M_MOD_K56, 1u << ST_MOD_K56FLEX }, { V90M_MOD_V34, 1u << ST_MOD_V34 },
        { V90M_MOD_V32BIS, 1u << ST_MOD_V32BIS }, { V90M_MOD_V22, (1u << ST_MOD_V22BIS) | (1u << ST_MOD_V22) },
        { V90M_MOD_BELL212A, 1u << ST_MOD_BELL212A }, { V90M_MOD_V21, 1u << ST_MOD_V21 },
        { V90M_MOD_BELL103, 1u << ST_MOD_BELL103 }, { V90M_MOD_V23, 1u << ST_MOD_V23 },
        { V90M_MOD_HST, 1u << ST_MOD_HST }, { V90M_MOD_VFC, 1u << ST_MOD_VFC },
        { V90M_MOD_V32TERBO, 1u << ST_MOD_V32TERBO }
    };
    uint32_t o = 0;
    size_t i;
    for (i = 0; i < sizeof t / sizeof t[0]; i++) if (m & t[i].bit) o |= t[i].st;
    return o;
}

/* the status page's V.8 bits and reasons are the library's */
#define NEG_SAME(a, b) ((int)(a) == (int)(b))
typedef char neg_values_same[(NEG_SAME(ST_V8_V34, V90M_V8_V34) && NEG_SAME(ST_V8_V34HD, V90M_V8_V34HD)
    && NEG_SAME(ST_V8_V32, V90M_V8_V32) && NEG_SAME(ST_V8_V22, V90M_V8_V22) && NEG_SAME(ST_V8_V17, V90M_V8_V17)
    && NEG_SAME(ST_V8_V29, V90M_V8_V29) && NEG_SAME(ST_V8_V27TER, V90M_V8_V27TER)
    && NEG_SAME(ST_V8_V26TER, V90M_V8_V26TER) && NEG_SAME(ST_V8_V26BIS, V90M_V8_V26BIS)
    && NEG_SAME(ST_V8_V23, V90M_V8_V23) && NEG_SAME(ST_V8_V23HD, V90M_V8_V23HD) && NEG_SAME(ST_V8_V21, V90M_V8_V21)
    && NEG_SAME(ST_V8_PCM_ANALOG, V90M_V8_PCM_ANALOG) && NEG_SAME(ST_V8_PCM_DIGITAL, V90M_V8_PCM_DIGITAL)
    && NEG_SAME(ST_V8_PCM_V91, V90M_V8_PCM_V91) && NEG_SAME(ST_BASIS_NONE, V90M_BASIS_NONE)
    && NEG_SAME(ST_BASIS_TRYING, V90M_BASIS_TRYING) && NEG_SAME(ST_BASIS_HEARD, V90M_BASIS_HEARD)
    && NEG_SAME(ST_BASIS_V8, V90M_BASIS_V8) && NEG_SAME(ST_BASIS_QC, V90M_BASIS_QC)) ? 1 : -1];

/* the negotiation log of the call that ended, for its line of history */
void srv_neg_record(const dce_t *d, uint32_t offered, st_neg_t *h)
{
    dce_neg_t n;
    unsigned i;
    dce_get_neg(d, &n);
    h->valid = 1;
    h->offered = offered;
    h->used_v8 = n.used_v8; h->data_reached = n.data_reached;
    h->stage = n.phase; h->modulation = n.selected; h->error = n.error;
    h->trying = n.trying; h->basis = n.basis;
    h->quick_connect = n.quick_connect;
    h->far_menu = n.far_menu;
    h->cm_modes = n.cm_modes; h->cm_pcm = n.cm_pcm; h->jm_modes = n.jm_modes; h->jm_pcm = n.jm_pcm;
    h->dropped = n.dropped;
    for (i = 0; i < n.n_events && i < STATUS_NEG_EVENTS; i++) {
        h->events[i].at_ms = n.events[i].at_ms;
        h->events[i].stage = n.events[i].phase;
        h->events[i].modulation = n.events[i].selected;
        h->events[i].used_v8 = n.events[i].used_v8;
        h->events[i].trying = n.events[i].trying;
        h->events[i].basis = n.events[i].basis;
    }
    h->n_events = i;
    srv_vfc_record(d, &h->vfc);
    srv_no_rate_record(d, h);
    srv_step_record(d, h);
    srv_stops_record(d, h);
}

/* a rate for st_stop_t: bit/s, at most 65535 (every modulation's are under it) */
static uint16_t rate16(int bps) { return bps <= 0 ? 0 : bps > 65535 ? 65535 : (uint16_t)bps; }

static st_link_t link_info(const dce_status_t *d)
{
    st_link_t l = {0};
    l.protocol = d->ec_protocol == V90M_EC_PROTO_MNP ? ST_V42_MNP :
                 d->ec_protocol == V90M_EC_PROTO_LAPM ? ST_V42_LAPM :
                 d->ec_protocol == V90M_EC_PROTO_ASYNC ? ST_V42_ASYNC : ST_V42_OFF;
    l.algorithm = d->agreed_alg == V90M_EC_COMP_V44 ? ST_MODEM_V44 :
                  d->agreed_alg == V90M_EC_COMP_V42BIS ? ST_MODEM_V42BIS :
                  d->agreed_alg == V90M_EC_COMP_MNP5 ? ST_MODEM_MNP5 : ST_MODEM_NONE;
    l.dict_tx = d->dict_tx; l.dict_rx = d->dict_rx; l.max_string = d->max_string;
    l.retransmits = d->lapm_retx;
    l.rate_changes = d->rate_changes;
    return l;
}

void srv_stops_record(const dce_t *d, st_neg_t *h)
{
    dce_stop_t k[STATUS_STOPS];
    dce_status_t ds;
    unsigned i, n, total;
    dce_get_status(d, &ds);
    h->retrains = ds.retrains;
    h->link = link_info(&ds);
    n = dce_stop_log(d, k, STATUS_STOPS, &total);
    h->n_stops = total;
    h->kept_stops = n;
    memset(h->stops, 0, sizeof h->stops);
    for (i = 0; i < n; i++) {
        st_stop_t *o = &h->stops[i];
        st_mod_t mb, ma;
        o->at_ms = k[i].at_ms;
        o->dur_ms = k[i].dur_ms;
        o->since_ip_ms = k[i].since_ip_ms < 0 ? -1 : k[i].since_ip_ms;
        o->cause = k[i].cause != V90M_CAUSE_NONE ? v90m_cause_name((v90m_cause)k[i].cause) : NULL;
        o->whose = srv_retrain_whose(k[i].cause);
        o->tx_before = rate16(k[i].tx_before); o->rx_before = rate16(k[i].rx_before);
        o->tx_after = rate16(k[i].tx_after); o->rx_after = rate16(k[i].rx_after);
        o->retrain = k[i].retrain != 0;
        o->open = k[i].open != 0;
        srv_stop_mods(ds.modulation, ds.conn, &k[i], &mb, &ma);
        o->mod_before = (uint8_t)mb; o->mod_after = (uint8_t)ma;
    }
}

/* V.92's upstream given up (decision v92_no_rate): when on the timeline,
 * and the first record's own figures */
void srv_no_rate_record(const dce_t *d, st_neg_t *h)
{
    const v90m_decision *r = &d->line.no_rate_rec;
    v90m_conn m = r->modulation;
    memset(&h->no_rate, 0, sizeof h->no_rate);
    h->no_rate.snr_db10 = ST_NO_FIGURE;
    if (!d->line.no_rate_n) return;
    h->no_rate.n = d->line.no_rate_n;
    h->no_rate.at_ms = d->line.no_rate_ms;
    h->no_rate.action = v90m_action_name(r->action);
    /* 0.8.14's conn, if the library filled it (versioned by size) */
    if (r->size >= offsetof(v90m_decision, conn) + sizeof r->conn) m = r->conn;
    h->no_rate.ms = r->ms;
    h->no_rate.modulation = m != V90M_CONN_NONE ? v90m_conn_name(m) : NULL;
    h->no_rate.tx_bps = r->tx_bps; h->no_rate.rx_bps = r->rx_bps;
    h->no_rate.snr_db10 = r->snr_db10 == V90M_NA ? ST_NO_FIGURE : r->snr_db10;
}

/* the answerer's last start-up step for a caller without V.8
 * (v90m_get_step, libv90modem 0.8.14), read by the library's size */
void srv_step_record(const dce_t *d, st_neg_t *h)
{
    v90m_step sp;
    h->step.name = NULL; h->step.ms = -1; h->step.ans_ms = -1;
    if (!d->line.modem || v90m_get_step(d->line.modem, &sp, sizeof sp) < 0) return;
    if (sp.size < offsetof(v90m_step, ans_ms) + sizeof sp.ans_ms) return;
    h->step.ans_ms = sp.ans_ms < 0 ? -1 : sp.ans_ms;
    if (sp.step == V90M_CONN_NONE) return;
    h->step.name = v90m_conn_name(sp.step);
    h->step.ms = sp.step_ms < 0 ? 0 : sp.step_ms;
}

void srv_vfc_record(const dce_t *d, st_vfc_start_t *o)
{
    v90m_vfc_start v;
    memset(o, 0, sizeof *o);
    /* the modem is the call's still (kept until the next call's dce_init);
     * valid 0 for any call but an answering V.FC one */
    if (!d->line.modem || v90m_get_vfc_start(d->line.modem, &v, sizeof v) < 0 || !v.valid) return;
    o->valid = 1;
    o->error = v.error ? v90m_err_name(v.error) : NULL;
    o->rx_sw = v.rx_sw; o->r_far = v.r_far; o->r_ours = v.r_ours;
    o->line_db10 = v.line_db10; o->known_bad = v.known_bad; o->t1_sw = v.t1_sw;
    o->webtv = v.webtv; o->c0_webtv = v.c0_webtv; o->c0 = v.c0; o->cx = v.cx;
    o->win = v.win;
    o->win_bits = v.win_bits < 0 ? 0 : v.win_bits > 64 ? 64 : v.win_bits;
    /* 0.8.12's fields, if the library filled them (versioned by size) */
    if (v.size >= offsetof(v90m_vfc_start, e_after_sw) + sizeof v.e_after_sw) {
        o->s_ms = v.s_ms < 0 ? -1 : v.s_ms;
        o->s_dbm10 = v.s_dbm10 <= -999 ? ST_VFC_NO_DB : v.s_dbm10;
        o->res_dbm10 = v.res_dbm10 <= -999 ? ST_VFC_NO_DB : v.res_dbm10;
        o->e_after_sw = v.e_after_sw < 0 ? -1 : v.e_after_sw;
    } else {
        o->s_ms = -1; o->s_dbm10 = ST_VFC_NO_DB; o->res_dbm10 = ST_VFC_NO_DB; o->e_after_sw = -1;
    }
    /* 0.8.13's, the same way */
    if (v.size >= offsetof(v90m_vfc_start, rec) + sizeof v.rec) {
        int i;
        o->have_rec = 1;
        o->s_late = v.s_late != 0; o->s_drops = v.s_drops < 0 ? 0 : v.s_drops;
        o->drop_bad = v.drop_bad < 0 ? 0 : v.drop_bad;
        o->n_rec = v.n_rec < 0 ? 0 : v.n_rec > 6 ? 6 : v.n_rec;
        for (i = 0; i < o->n_rec; i++) o->rec[i] = v.rec[i];
    }
    /* 0.8.16's, the same way */
    if (v.size >= offsetof(v90m_vfc_start, rockwell) + sizeof v.rockwell) {
        o->have_clock = 1;
        o->clock_ppm = v.clock_ppm;
        o->rockwell = v.rockwell != 0;
    }
#ifdef V90M_HAS_VFC_R_REPEATED
    if (v.size >= offsetof(v90m_vfc_start, r_repeated) + sizeof v.r_repeated) {
        o->have_repeat = 1;
        o->post_ones = v.post_ones;
        o->r_repeated = v.r_repeated != 0;
    }
#endif
}

/* Select once, before ringback. Pending settings always win on hook. */
static const cfg_service_t *select_route(srv_t *s)
{
    const cfg_service_t *e;
    if (where(s, &e) != SRV_TO_OWN || (for_link(&s->cfg) && e->number[0] == '_')) return NULL;
    return e;
}

static void apply_route(srv_t *s, const cfg_service_t *e)
{
    cfg_t *c = &s->cfg;
    if (!s->have_next) { s->next = *c; s->have_next = 1; }
    s->tunnel_call = e->mode == CFG_SVC_L2TP;
    s->radius_route = e->mode == CFG_SVC_RADIUS;
    if (s->radius_route && !s->tel.will_busy) s->tel.hold_answer = 1;
    if (e->mode >= CFG_SVC_PPP) {
        if (!s->lent) s->lent = 1 + c->service;
        c->service = e->mode == CFG_SVC_WEBTV ? CFG_SERVICE_WEBTV :
                     e->mode == CFG_SVC_ARCHIVE ? CFG_SERVICE_ARCHIVE : CFG_SERVICE_INTERNET;
        s->status.service = c->service;
    }
    if (e->profile && e->profile <= CFG_PROFILES) {
        const cfg_profile_t *p = &c->profiles[e->profile-1];
        if (p->rings) s->tel.cfg.rings = p->rings;
        if (p->mods) {
            s->profile_v22 = p->mods == CFG_MOD_V22;
            c->exact_mode = CFG_EXACT_AUTO;
            c->modulations = p->mods;
            c->v92 = c->x2 = c->k56 = c->hst = c->v23 = c->bell103 = c->bell212a = 0;
            c->opts &= ~(CFG_OPT(CFG_OPT_VFC) | CFG_OPT(CFG_OPT_TERBO));
            c->v8 = !!(p->mods & (CFG_MOD_V90 | CFG_MOD_V34));
            s->status.v92 = 0;
        }
    }
}

void srv_set_host(srv_t *s, int on)
{
    s->host_there = on;
    if (!on && s->host == SRV_HOST_CALLING && !s->host_only) { s->host = SRV_HOST_NONE; s->tel.hand = TEL_HAND_NONE; }
}
int srv_host(const srv_t *s) { return s->host; }
int srv_host_ringing(const srv_t *s) { return s->tel.ring; }

int srv_host_answer(srv_t *s, void (*narrow)(void *ctx, dce_cfg_t *c), void *ctx)
{
    if (s->host != SRV_HOST_CALLING) return -1;
    s->host_narrow = narrow; s->host_ctx = ctx;
    s->host = SRV_HOST_UP;
    s->tel.hand = TEL_HAND_ANSWER;
    return 0;
}

void srv_host_called(srv_t *s, void (*narrow)(void *ctx, dce_cfg_t *c), void *ctx)
{
    if (s->tel.state != TEL_RINGOUT) return;
    s->host_narrow = narrow; s->host_ctx = ctx;
    s->host = SRV_HOST_UP;
}

void srv_host_hangup(srv_t *s)
{
    if (s->in_call) srv_hangup(s);
    else if (s->host == SRV_HOST_UP) { s->host = SRV_HOST_NONE; (void)tel_end_unanswered(&s->tel); }
}

/* the call that begins to ring is one for the computer on the port: one to a
 * number of its list, or without a list one to the port itself (to: where()'s
 * answer; route: select_route's) */
static void host_offer(srv_t *s, int to, const cfg_service_t *route)
{
    srv_dial_t dl;
    if (s->tel.will_busy) return;
    srv_dial_of(s, &s->cfg, 0, &dl);
    if (!s->host_only && (dl.serial || !s->host_there || route || for_link(&s->cfg) || (to != SRV_TO_LINE && to != SRV_TO_WEBTV) ||
                          dc_override(&dl, s->tel.dialed, NULL) != DC_DEFAULT)) return;
    s->host = SRV_HOST_CALLING;
    s->tel.hand = TEL_HAND_WAIT;
}

/* Reject an incomplete console command or an unavailable exact mode. */
static void reject_call(srv_t *s)
{
    heavy_release(s);
    memset(&s->ds, 0, sizeof s->ds);
    s->ds.state = DCE_ENDED; s->ds.end_reason = DCE_END_LOCAL;
    s->in_call = 0;
    tel_call_ended(&s->tel);
}

/* The library requires companion offers for some modes. The DCE checks
 * the actual initial connection before it starts error control. */
static const struct { unsigned mask; int conn; } answers[CFG_EXACT_COUNT] = {
    [CFG_EXACT_V90] = { V90M_MOD_V90, V90M_CONN_V90 },
    [CFG_EXACT_V92] = { V90M_MOD_V90 | V90M_MOD_V92, V90M_CONN_V92 },
    [CFG_EXACT_X2] = { V90M_MOD_V34 | V90M_MOD_X2, V90M_CONN_X2 },
    [CFG_EXACT_K56] = { V90M_MOD_V34 | V90M_MOD_K56, V90M_CONN_K56FLEX },
    [CFG_EXACT_V34] = { V90M_MOD_V34, V90M_CONN_V34 },
    [CFG_EXACT_VFC] = { V90M_MOD_VFC, V90M_CONN_VFC },
    [CFG_EXACT_TERBO] = { V90M_MOD_V32BIS | V90M_MOD_V32TERBO, V90M_CONN_V32TERBO },
    [CFG_EXACT_V32BIS] = { V90M_MOD_V32BIS, V90M_CONN_V32BIS },
    [CFG_EXACT_V32] = { V90M_MOD_V32BIS, V90M_CONN_V32 },
    [CFG_EXACT_V22BIS] = { V90M_MOD_V22, V90M_CONN_V22BIS },
    [CFG_EXACT_V22] = { V90M_MOD_V22, V90M_CONN_V22 },
    [CFG_EXACT_BELL212A] = { V90M_MOD_V22 | V90M_MOD_BELL212A, V90M_CONN_BELL212A },
    [CFG_EXACT_V23] = { V90M_MOD_V23, V90M_CONN_V23 },
    [CFG_EXACT_V21] = { V90M_MOD_V21, V90M_CONN_V21 },
    /* The Bell 103 detector listens during V.22 and the 2225 Hz Bell
     * answer tone. Bell 103 alone has no answer sequence in 0.9.1. */
    [CFG_EXACT_BELL103] = { V90M_MOD_V22 | V90M_MOD_BELL212A | V90M_MOD_BELL103, V90M_CONN_BELL103 },
    [CFG_EXACT_HST] = { V90M_MOD_HST | V90M_MOD_V22, V90M_CONN_HST }
};

/* call_start's choice of the modem's options for the call it classified:
 * bbs a call that carries octets, acts the time service, webtv_tf a WebTV
 * 800 number */
static void call_modem_options(srv_t *s, dce_cfg_t *d, int bbs, int acts, int webtv_tf)
{
    const cfg_t *c = &s->cfg;
    int exact = !s->originate && !acts && !webtv_tf && full_options(c, bbs) ? c->exact_mode : CFG_EXACT_AUTO;
    int hst;
    dce_cfg_default(d);
    d->tx_level = srv_level_rms(c->tx_level);
    d->v34_precoding = c->v34_precoding;
    d->modulations = 0;
    if (c->modulations & CFG_MOD_V90) d->modulations |= V90M_MOD_V90;
    /* V.92 rides on the V.90 offer. Only with error control: a V.92 caller
     * that saw LAPM in our JM skips ODP / ADP (V.92 9.3.1) and would wait
     * for a LAPM that v42 = off never starts */
    if ((c->modulations & CFG_MOD_V90) && c->v92 && c->v42 && full_options(c, bbs)) d->modulations |= V90M_MOD_V92;
    if (c->modulations & CFG_MOD_V34) d->modulations |= V90M_MOD_V34;
    if (c->modulations & CFG_MOD_V32BIS) d->modulations |= V90M_MOD_V32BIS;
    /* V.FC (Rockwell's V.Fast Class) and V.32terbo (V.32bis's 16800 and
     * 19200; the library takes it only with V.32bis): experimental, off
     * unless the owner turned them on, both roles (the originate mask below
     * keeps them); not on a console port, which runs a fixed set */
    if (CFG_ON(c, CFG_OPT_VFC) && full_options(c, bbs)) d->modulations |= V90M_MOD_VFC;
    if (CFG_ON(c, CFG_OPT_TERBO) && (c->modulations & CFG_MOD_V32BIS) && full_options(c, bbs))
        d->modulations |= V90M_MOD_V32TERBO;
    /* 1200 bit/s: V.22 and, behind a 2225 Hz answer tone, Bell 212A (the
     * library offers 212A only with V.22) */
    if (c->modulations & (CFG_MOD_V22BIS | CFG_MOD_V22)) {
        d->modulations |= V90M_MOD_V22;
        if (c->bell212a) d->modulations |= V90M_MOD_BELL212A;
    }
    /* 300 bit/s: V.21, and Bell 103 for a caller that turns out to be one */
    if (c->modulations & CFG_MOD_V21) d->modulations |= V90M_MOD_V21;
    if (c->bell103) d->modulations |= V90M_MOD_BELL103;
    /* V.23 (1200 / 75, we send the 1200 unless v23_caller_fwd), and HST:
     * each off unless the owner turned it on. HST runs on MNP error
     * control, so MNP is on for a call that offers it (config: hst needs
     * v42) */
    if (c->v23) d->modulations |= V90M_MOD_V23;
    /* HST two ways: a caller with no V.8 that sends HST's back channel, and
     * a Courier as it calls a Courier, V.22bis at 2400 then a USR "HST" set
     * in its V.42 XID (V90M_OPT_HST_XID; a caller without the set gets LAPM
     * as before). Calling (libv90modem 0.9.0) only as a Courier calls a
     * Courier, through the XID of a V.22bis call: with V.22 offered (else
     * the modem refuses it) */
    if (exact) {
        d->modulations = answers[exact].mask;
        d->exact_conn = answers[exact].conn;
    }
    hst = exact ? exact == CFG_EXACT_HST : c->hst && c->v42 && (!s->originate || (d->modulations & V90M_MOD_V22));
    if (hst) d->modulations |= V90M_MOD_HST;
    if (hst && !s->originate) d->options |= V90M_OPT_HST_XID;
    if (c->v42 && (c->mnp || hst)) d->v42.mnp.enable = 1;
    /* the further switches: the line repairs and the rest (srv_lib_options) */
    d->options |= srv_lib_options(c);
    /* V.8 off (answering): a plain answer tone, the caller starts as
     * without V.8 (V90M_OPT_NO_V8) */
    if (!s->originate && (!c->v8 || (exact && (d->modulations &
            (V90M_MOD_V21 | V90M_MOD_V22 | V90M_MOD_V23))))) d->options |= V90M_OPT_NO_V8;
    /* x2 (U.S. Robotics' 56k of 1997) and K56flex (the 1996 56k, experimental):
     * each offered alongside V.34 when the owner turned it on for this line.
     * The library needs V.34 with either (without it V90M_ENOTSUP), offers
     * neither on an A-law line (unless x2_alaw or k56_alaw), and never in
     * the calling role (both are answering only). Either may be on for
     * both ports, but only one heavy
     * call runs at a time: two heavy data-mode calls do not fit the CPU, so a
     * line offers x2 or K56flex only while the shared slot is free, and holds
     * it for this call. Only one modulation can connect per call, so a call
     * that offers both still needs just one slot. Reserved here (before the
     * originate strip below) only when we really will offer one, so the slot
     * never leaks. */
    if ((exact ? (exact == CFG_EXACT_X2 || exact == CFG_EXACT_K56)
               : (c->x2 || c->k56) && (c->modulations & CFG_MOD_V34)) && !s->originate
        && full_options(c, bbs) && !acts && !webtv_tf
        && (!s->heavy_slot || *s->heavy_slot == 0)) {
        if (!exact && c->x2)  d->modulations |= V90M_MOD_X2;
        if (!exact && c->k56) d->modulations |= V90M_MOD_K56;
        s->heavy_held = 1;
        if (s->heavy_slot) (*s->heavy_slot)++;
    }
    d->alaw = c->law == CFG_LAW_ALAW;
    d->echo_delay = s->echo_delay;
    d->rx_linear = s->rx_linear;
    /* -0.5 dBm0 less 0.5 dB per step */
    d->max_tx_code = s->max_tx_code ? s->max_tx_code : -1 - 2 * c->v90_level;
    d->max_down = c->max_down; d->max_up = c->max_up;
    if (s->originate) {
        /* what the calling side can do so far */
        d->originate = 1;
        d->modulations &= V90M_MOD_V34 | V90M_MOD_VFC | V90M_MOD_V32BIS | V90M_MOD_V32TERBO | V90M_MOD_V22 | V90M_MOD_V21
                         | V90M_MOD_HST;
    }
    if (webtv_tf) d->modulations &= ~(V90M_MOD_V90 | V90M_MOD_V92);      /* (x2 and K56flex: not offered above) */
    /* a WebTV box's modem asks V.34 for more than its own line probe
     * projected and then fails error control: our transmit kept to the
     * box's projection (libv90modem's V.34 transmit cap; answering only) */
    if (s->webtv) d->options |= V90M_OPT_V34_TX_CAP;
    if (!c->v42) { d->v42.detect = 1; d->v42.fallback = 1; d->v42.t400_ms = 1; }  /* straight to start-stop */
    if (acts) {
        /* ACTS's terms: up to 9600 bit/s and on (V.32bis here; no V.34 or
         * V.90, whose delay wanders more), 8N1 with no error control or
         * compression, so that an octet's time is its time on the line */
        uint32_t m = d->modulations & (V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_BELL212A | V90M_MOD_V21 | V90M_MOD_BELL103);
        d->modulations = m ? m : d->modulations & V90M_MOD_V34;   /* the owner left only fast ones on */
        d->v42.detect = 1; d->v42.fallback = 1; d->v42.t400_ms = 1;
        d->v42.mnp.enable = 0;
        d->v42.lapm.v42bis_tx = 0; d->v42.lapm.v42bis_rx = 0; d->v42.lapm.v44_tx = 0; d->v42.lapm.v44_rx = 0;
    }
    /* class 5 is MNP's compression: with the owner's MNP, not with the MNP
     * that HST alone turns on */
    d->mnp5 = c->mnp && c->v42bis && d->v42.mnp.enable;
    if (!c->v42bis) {
        /* the switch is for data compression as a whole: V.42 bis, V.44 and MNP 5 */
        d->v42.lapm.v42bis_tx = 0; d->v42.lapm.v42bis_rx = 0;
        d->v42.lapm.v44_tx = 0; d->v42.lapm.v44_rx = 0;
    }
}

/* call_start's choice of the PPP options (bbs: a call that carries octets) */
static void call_ppp_options(srv_t *s, dce_cfg_t *d, int bbs)
{
    const cfg_t *c = &s->cfg;
    int enc;
    /* The methods of [ppp] logins are asked for from the strongest down
     * (MS-CHAP v1 first to Windows 98, recognised by its first LCP request:
     * it logs in with v2 but makes MPPE keys from v1 only), each for a
     * client that Naks or Rejects the one before. The MS-CHAP methods make
     * the MPPE keys. A console port asks for one method and has no
     * encryption, nor has a WebTV box. */
    enc = c->auth != CFG_AUTH_NONE && full_options(c, bbs) && !s->webtv;
    if (s->webtv) {
        /* the box's own PAP login, whoever it says it is; some boxes give
         * up on a link that asks for none */
        d->ppp.auth = PPP_AUTH_PAP;
        d->ppp.pap_cb = webtv_pap;
        /* VJ header compression offered, as DreamPi's pppd does (its
         * defaults, which WebTV boxes have used for years): on a page of
         * many small images it saves some 40 octets a packet each way */
    } else if (enc)
        d->ppp.auth = (c->logins & CFG_LOGIN_MSCHAPV2 ? PPP_AUTH_MSCHAPV2 : 0) | (c->logins & CFG_LOGIN_MSCHAPV1 ? PPP_AUTH_MSCHAPV1 : 0) |
                      (c->logins & CFG_LOGIN_CHAP ? PPP_AUTH_CHAP : 0) | (c->logins & CFG_LOGIN_PAP ? PPP_AUTH_PAP : 0);
    else
        d->ppp.auth = c->auth == CFG_AUTH_NONE ? PPP_AUTH_NONE : c->logins & CFG_LOGIN_PAP ? PPP_AUTH_PAP : PPP_AUTH_CHAP;
    d->ppp.encrypt = enc && c->mppe == CFG_MPPE_REQUIRED;
    d->ppp.mppe_off = c->mppe == CFG_MPPE_OFF;
    d->ppp.mppe_lens = (uint8_t)((c->mppe_bits & CFG_MPPE_128 ? PPP_MPPE_LEN_128 : 0) | (c->mppe_bits & CFG_MPPE_56 ? PPP_MPPE_LEN_56 : 0) |
                                 (c->mppe_bits & CFG_MPPE_40 ? PPP_MPPE_LEN_40 : 0));
    /* Windows 95 Dial-Up Networking sends an MS-CHAP v1 LM-only response;
     * accept it only where MS-CHAP v1 is offered and the operator asked for it. It makes no MPPE keys. */
    d->ppp.mschap1_lm_ok = (uint8_t)(enc && (c->logins & CFG_LOGIN_MSCHAPV1) && c->mschap1_lm_ok);
    d->ppp.users = s->users; d->ppp.n_users = (size_t)c->n_users;
    d->ppp.our_ip = c->ppp_local; d->ppp.peer_ip = c->ppp_peer;
    /* the callers' name server: the box (dnsrelay.h), or the servers themselves */
    if (!c->give_dns) d->ppp.dns1 = d->ppp.dns2 = 0;
    else if (c->dns_relay) { d->ppp.dns1 = c->ppp_local; d->ppp.dns2 = 0; }
    else { d->ppp.dns1 = c->dns[0]; d->ppp.dns2 = c->dns[1]; }
    d->ppp.wins1 = c->give_dns ? c->wins[0] : 0;
    d->ppp.wins2 = c->give_dns ? c->wins[1] : 0;
    d->ppp.mru = (uint16_t)c->mru;
    /* TCP held to what the tunnel takes (srv_tun_mtu): on a port that may
     * encrypt it is 4 octets short of the MRU even when this call does not */
    d->ppp.mss_max = (uint16_t)(srv_tun_mtu(c) > 40 ? srv_tun_mtu(c) - 40 : 0);
    /* LCP echo keepalive; never for a WebTV box, which answers no
     * Echo-Request (a lost line still ends the call through the modem) */
    d->ppp.echo_interval_ms = s->webtv ? 0 : (uint32_t)c->echo_interval * 1000u;
    /* with neither, CCP only for a client that asks for MPPE */
    d->ppp.comp = (c->deflate ? PPP_COMP_DEFLATE : 0) | (c->mppc ? PPP_COMP_MPPC : 0);
    if (!s->webtv && !for_console(c)) {
        d->ppp.no_vj = !c->vj;
        d->ppp.no_pfc = d->ppp.no_acfc = !c->field_compression;
    }
    if (for_console(c) && !bbs && !s->dc_remote) {
        /* The number and the login are the port's, as for every service.
         * Whatever [ppp] and [network] say: no CCP (one game is known to
         * get it wrong, and the console has no use for it), and the name
         * servers that know where the games' servers are today. V.92 is
         * left out above: the console's modem is older than it. */
        d->ppp.comp = PPP_COMP_NONE;
        d->ppp.no_vj = 1;            /* nor VJ header compression, for the same reason */
        d->ppp.dns1 = CONSOLE_DNS1; d->ppp.dns2 = CONSOLE_DNS2;
        console_init(&s->console);
    }
    /* a different seed for every call */
    s->seed = s->seed * 1664525u + 1013904223u;
    d->ppp.seed = s->seed ^ s->clock;
    if (s->entropy_n) { d->ppp.entropy = s->entropy; d->ppp.entropy_n = s->entropy_n; }
    d->ppp.ctx = s; d->ppp.ip_rx = ip_from_caller; d->ppp.phase_cb = ppp_phase;
    /* the owner's check of each login first (RADIUS), but never of a WebTV
     * box's built-in one, which any name and password pass */
    if (!s->webtv) d->ppp.check_cb = login_check;
    s->rad_service = 0; s->rad_back[0] = s->rad_back_id[0] = 0;
    if (s->back_fn && !s->webtv && !for_console(c)) {
        d->ppp.callback = c->callback && !s->originate;
        d->ppp.callback_cb = back_check; d->ppp.callback_to = back_where;
    }
    s->rad_links = 0; s->with_call = 0;
    if (c->multilink && enc && s->mate) {
        d->ppp.multilink = 1;
        d->ppp.disc_n = s->disc_n; memcpy(d->ppp.disc, s->disc, s->disc_n);
        d->ppp.other_link = mate_link; d->ppp.took_over = mate_gone;
        d->ppp.mp_get = malloc; d->ppp.mp_put = free;
        d->ppp.caller = s->originate != 0;
        if (s->bap_fn) { d->ppp.link_disc = (uint16_t)s->line_bit; d->ppp.bap_cb = bap_ask; }
    }
    d->ppp.trace = s->ppp_trace;
}

/* call_start's last part: the call object made with options d, the
 * start-up picture and recorder, and the call under way */
static void call_init(srv_t *s, const dce_cfg_t *d)
{
    const cfg_t *c = &s->cfg;
    /* the call object: cleared while the line waited (prep_step), as far
     * as dce_clean says; the rest now (a call that came too soon) */
    if (s->dce_clean < sizeof s->dce) {
        memset((uint8_t *)&s->dce + s->dce_clean, 0, sizeof s->dce - s->dce_clean);
        s->work += sizeof s->dce - s->dce_clean;
    }
    dce_init_zeroed(&s->dce, d);
    s->dce_clean = 0; s->prep = 0;
    s->neg_offered = d->exact_conn ? 1u << srv_mod_of(d->exact_conn) :
                     d->force_v22 ? 1u << ST_MOD_V22 : srv_offered_of(d->modulations);
    s->work += callspec_begin(&s->spec, s->dce.line.modem);
    /* the start-up recorder, from the modem's first sample (our answer: no
     * dialing in it), when the owner turned it on for this port and no
     * other port's call is being recorded */
    if (s->rec && CFG_ON(c, CFG_OPT_STARTUP_REC) && !!s->rec->full_limit == !!c->diag_full &&
        s->dce.line.modem && diagcap_begin(s->rec, s, silence(s)) == 0)
    {
        s->rec_now = s->rec_call = 1;
        s->rec->automatic = !s->rec->full_limit && c->diag_auto;
    }
    dce_get_status(&s->dce, &s->ds);
    linerep_start(&s->linerep, &s->report, &s->status, c->tx_level, c->v90_level, c->max_down);
    s->in_call = 1; s->hangup_sent = 0;
}


/* the call object has stopped, for whatever reason: what is kept of it */
static void call_over(srv_t *s)
{
    dce_fetch(&s->dce);
    dce_get_status(&s->dce, &s->ds);
    /* the other line goes on with the connection, or its memory is given back */
    if (joined_links(s) || (s->dce.ppp.b && s->dce.ppp.b->mp.kept)) ppp_lower_down(&s->dce.ppp);
    linerep_end(&s->linerep, &s->report, &s->status, &s->dce, &s->ds);
    heavy_release(s);
    callspec_end(&s->spec);
    s->last_ended_here = s->ended_here;
    s->in_call = 0; s->host = SRV_HOST_NONE;
    if (s->mtu_fn) s->mtu_fn(s->mtu_ctx);
}

/* the fax number was dialled: the port's fax machine answers */
static void fax_start(srv_t *s)
{
    const cfg_t *c = &s->cfg;
    memset(&s->ds, 0, sizeof s->ds);
    s->hangup_sent = 0;
    s->fax_call = 1;
    if (faxcall_begin(s->fax, c->fax_id[0] ? c->fax_id : c->fax_number, c->fax_max, c->fax_pages, srv_level_rms(c->tx_level), s->clock))
        reject_call(s);
}

/* how a fax call ended, for its line of history */
static st_end_t fax_end_of(const srv_t *s)
{
    switch (s->fax->st.ended) {
    case V90MFAX_DONE: case V90MFAX_PAGE_LOST: case V90MFAX_FAR_DISCONNECT: return ST_END_CALLER_HANGUP;
    case V90MFAX_NO_ANSWER: case V90MFAX_NOT_FAX: case V90MFAX_INCOMPATIBLE: case V90MFAX_TRAIN_FAILED: return ST_END_TRAIN_FAILED;
    case V90MFAX_LOST: case V90MFAX_NO_REPLY: return ST_END_CARRIER_LOST;
    case V90MFAX_STOPPED: return ST_END_LOCAL;
    default: return ST_END_ERROR;
    }
}

static void call_start(srv_t *s)
{
    dce_cfg_t d;
    const cfg_t *c = &s->cfg;
    const cfg_service_t *own;
    srv_dial_t dl;
    int host = s->host == SRV_HOST_UP;      /* the computer on the port has answered */
    int bbs, svc, acts, webtv_tf, override, to = where(s, &own);
    srv_dial_of(s, c, 0, &dl);
    override = s->originate ? DC_DEFAULT : dc_override(&dl, s->tel.dialed, NULL);
    s->dc_remote = 0;
    s->link = SATURN_NONE;
#ifdef V90M_HAS_V32_START
    s->v32_count = s->v32_dropped = 0;
#endif
    s->neg_offered = 0;                 /* until a modem runs for this call */
    s->spec.kept = 0; s->spec_last = 0;    /* nor a picture */
    s->rec_now = 0; s->rec_call = 0;        /* nor a recording */
    s->call_start = s->clock; s->call_s = 0; s->ppp_up_once = 0; s->ppp_from_s = 0;
    s->fax_call = s->protoweb = s->webtv = 0;
    s->with_call = 0;
    if (s->joined) { memset(&s->ds, 0, sizeof s->ds); s->hangup_sent = 0; return; }
    if (to == SRV_TO_FAX) { fax_start(s); return; }
    s->webtv = to == SRV_TO_WEBTV && !host;
    bbs = to == SRV_TO_BBS;
    svc = to == SRV_TO_LIST || (to == SRV_TO_OWN && own->mode <= CFG_SVC_TELNET);
    if (to == SRV_TO_OWN && !svc && s->tunnel_call) s->link = SRV_LINK_L2TP;
    /* the PROTOWEB number: the port's dial-up connection, with the archive */
    s->protoweb = to == SRV_TO_PROTOWEB;
    /* WebTV's two 800 numbers (srv.h), V.34 at most: the toll-free one of a
     * box with no TellyScript, and 1-800-WEBTV-00; the 56K number 484 is not */
    webtv_tf = s->webtv && (cfg_svc_number_match(SRV_WEBTV_TF, s->tel.dialed)
                            || cfg_svc_number_match(SRV_WEBTV, s->tel.dialed));
    /* the time service (SRV_ACTS): ACTS's own terms, octets at the line's rate */
    acts = to == SRV_TO_ACTS;
    if (host) s->link = SRV_LINK_HOST;
    else if (bbs) s->link = SRV_LINK_BBS;
    else if (svc) s->link = SRV_LINK_SVC;
    else if (acts) s->link = SRV_LINK_ACTS;
    else if (!s->originate && for_console(c)) {
        if (override == DC_BAD_NUMBER) { reject_call(s); return; }
        s->dc_remote = override == DC_DEFAULT ? c->dc.server : override;
        if (s->dc_remote) s->link = SRV_LINK_SVC;
    } else if (for_link(c)) {
        s->link = saturn_number(s->tel.dialed, &s->link_addr, s->link_game);
        if ((s->link == SATURN_MATCH_WAIT || s->link == SATURN_MATCH_CALL) && !c->sat_match) s->link = SATURN_NONE;
        if (s->link == SATURN_NONE) { reject_call(s); return; }
    }
    bbs |= svc | host;      /* from here on: a call that carries octets */
    call_modem_options(s, &d, bbs, acts, webtv_tf);
    if ((d.exact_conn == V90M_CONN_X2 || d.exact_conn == V90M_CONN_K56FLEX) && !s->heavy_held) {
        reject_call(s); return;
    }
    if (host && s->host_narrow) {
        s->host_narrow(s->host_ctx, &d);
        /* the place for a heavy call is another line's again */
        if (!(d.modulations & (V90M_MOD_X2 | V90M_MOD_K56))) heavy_release(s);
        if (!d.modulations) { reject_call(s); return; }
    }
    call_ppp_options(s, &d, bbs);
    if (for_link(c) || bbs || acts || s->dc_remote || s->link == SRV_LINK_L2TP) d.raw_rx = raw_from_caller;
    d.raw_ec = bbs || s->dc_remote || s->link == SRV_LINK_L2TP;
    /* The terminal menu on a PPP service's own number: the call starts as
     * octets with V.42 kept; a Dial-Up Networking caller's first PPP frame
     * takes it to PPP at once (dce.h, ppp_detect), anyone else gets the
     * menu, whose Start PPP does the same later (srv_start_ppp). */
    if (s->link != SRV_LINK_L2TP && c->svc_menu && !bbs && !acts && !s->protoweb && !s->webtv && !s->originate && !for_console(c) && !for_link(c)) {
        s->link = SRV_LINK_MENU;
        d.raw_rx = raw_from_caller; d.raw_ec = 1; d.ppp_detect = 1;
    }
    /* what the modem refuses (V90M_ENOTSUP) once the call took some of the
     * owner's away (ACTS, a WebTV number): V.32terbo without V.32bis, and
     * HST calling without V.22 or MNP */
    if (!(d.modulations & V90M_MOD_V32BIS)) d.modulations &= ~V90M_MOD_V32TERBO;
    if (d.originate && (!(d.modulations & V90M_MOD_V22) || !d.v42.mnp.enable)) d.modulations &= ~V90M_MOD_HST;
    /* V.8 off needs a modulation that answers without it: what the call
     * kept of the owner's (ACTS, a WebTV number) may have none left */
    if (!(d.modulations & (V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21 | V90M_MOD_BELL103 | V90M_MOD_V23 | V90M_MOD_HST)))
        d.options &= ~V90M_OPT_NO_V8;
    /* Only the exact profile. Line settings and ceilings negotiate as usual. */
    d.force_v22 = (s->profile_v22 || d.force_v22) && d.modulations == V90M_MOD_V22;
    call_init(s, &d);
}

st_mod_t srv_mod_of(int m)
{
    switch (m) {
    case V90M_CONN_V90: return ST_MOD_V90;
    case V90M_CONN_V92: return ST_MOD_V92;
    case V90M_CONN_X2: return ST_MOD_X2;
    case V90M_CONN_K56FLEX: return ST_MOD_K56FLEX;
    case V90M_CONN_V34: return ST_MOD_V34;
    case V90M_CONN_V32BIS: return ST_MOD_V32BIS;
    case V90M_CONN_V32: return ST_MOD_V32;
    case V90M_CONN_V32TERBO: return ST_MOD_V32TERBO;
    case V90M_CONN_V22BIS: return ST_MOD_V22BIS;
    case V90M_CONN_V22: return ST_MOD_V22;
    case V90M_CONN_V21: return ST_MOD_V21;
    case V90M_CONN_BELL103: return ST_MOD_BELL103;
    case V90M_CONN_BELL212A: return ST_MOD_BELL212A;
    case V90M_CONN_V23: return ST_MOD_V23;
    case V90M_CONN_HST: return ST_MOD_HST;
    case V90M_CONN_VFC: return ST_MOD_VFC;
    default: return ST_MOD_NONE;
    }
}

#ifdef V90M_HAS_V32_START
/* Keep the first transitions and always the final one. Only training
 * metadata, sampled every millisecond and at the end of training. */
static void v32_note(srv_t *s, uint32_t sample)
{
    v90m_v32_start v = {0};
    unsigned i = s->v32_count;
    if (v90m_get_v32_start(s->dce.line.modem, &v, sizeof v) < 0 ||
        v.size < offsetof(v90m_v32_start, e_word) + sizeof v.e_word || !v.present) return;
    if (i) {
        const v90m_v32_start *p = &s->v32_log[i-1].state;
        if (p->waiting == v.waiting && p->receiver == v.receiver && p->turnaround == v.turnaround &&
            p->rate_word == v.rate_word && p->repeats == v.repeats && p->e_word == v.e_word) return;
    }
    if (i == sizeof s->v32_log / sizeof s->v32_log[0]) { i--; s->v32_dropped++; }
    else s->v32_count++;
    s->v32_log[i].sample = sample;
    s->v32_log[i].state = v;
}
#endif

/* the live part of the status page */
static void refresh(srv_t *s)
{
    status_t *st = &s->status;
    const dce_status_t *d = &s->ds;
    switch (s->tel.state) {
    case TEL_ONHOOK: st->line = ST_LINE_IDLE; break;
    case TEL_RINGOUT: st->line = ST_LINE_RUNG; break;
    case TEL_ANSWERED: st->line = s->joined ? ST_LINE_JOINED : s->in_call && d->modem_connected ? ST_LINE_CONNECTED : ST_LINE_TRAINING; break;
    case TEL_ENDED: st->line = ST_LINE_HANGUP; break;
    case TEL_DIALTONE: st->line = ST_LINE_DIALTONE; break;
    case TEL_DIALING: st->line = ST_LINE_DIALLING; break;
    case TEL_CONNECTING: st->line = ST_LINE_RINGING; break;
    case TEL_BUSY: st->line = ST_LINE_BUSY; break;
    case TEL_INTERCEPT: st->line = ST_LINE_WRONG; break;
    case TEL_TIMEOUT: st->line = ST_LINE_NO_NUMBER; break;
    }
    st->can_hang_up = srv_can_hangup(s);
    st->ml_lines = 0; st->ml_down_bps = st->ml_up_bps = 0;
    if (!s->in_call) {
        st->modulation = ST_MOD_NONE; st->down_bps = st->up_bps = 0;
        memset(&st->link, 0, sizeof st->link);
        st->v42 = ST_V42_OFF; st->compression = 0; st->ppp = ST_PPP_DEAD;
        st->peer_name[0] = 0; st->peer_ip = 0; st->local_ip = 0;
        st->ppp_comp_tx = st->ppp_comp_rx = ST_COMP_NONE;
        st->ppp_mppe_bits = 0; st->ppp_mppe_weak = 0;
        st->comp_tx_in = st->comp_tx_out = st->comp_rx_in = st->comp_rx_out = 0;
        st->rtd_ms = 0; st->rx_level_x10 = 0; st->snr_x10 = 0;
        st->step = ST_MOD_NONE; st->step_ms = -1;
        st->retraining = 0; st->retrains = 0;
        memset(&st->report, 0, sizeof st->report);
        if (s->fax_call && s->fax->running) {
            const v90mfax_status *f = &s->fax->st;
            if (f->bitrate) st->line = ST_LINE_CONNECTED;
            st->modulation = ST_MOD_FAX;
            st->up_bps = (uint32_t)f->bitrate;
            st->snr_x10 = f->snr_db10 > 0 ? f->snr_db10 : 0;
        }
        return;
    }
    st->report = s->report;
    st->modulation = d->modem_connected ? srv_mod_of(d->conn) : ST_MOD_NONE;
    /* (libv90modem 0.8.15) a retrain under way, this call's retrains */
    st->retraining = d->modem_connected && d->retraining;
    st->retrains = d->retrains;
    /* (libv90modem 0.8.14) the start-up step a caller without V.8 is on */
    st->step = ST_MOD_NONE; st->step_ms = -1;
    if (!d->modem_connected) {
        v90m_step sp;
        if (dce_modem_step(&s->dce, &sp) >= 0
            && sp.size >= offsetof(v90m_step, step_ms) + sizeof sp.step_ms && sp.step != V90M_CONN_NONE) {
            st->step = srv_mod_of((int)sp.step);
            st->step_ms = sp.step_ms < 0 ? 0 : sp.step_ms;
        }
    }
    st->down_bps = d->modem_connected ? (uint32_t)d->bitrate : 0;
    st->up_bps = d->modem_connected ? (uint32_t)d->rx_bitrate : 0;
    st->snr_x10 = d->modem_connected && d->snr_db10 > 0 ? d->snr_db10 : 0;
    st->rtd_ms = d->modem_connected && d->rtd > 0 ? (uint32_t)(d->rtd + 4) / 8 : 0;
    /* what came off the line in the last whole second, the echo of our own
     * signal included, against the 0 dBm0 sine */
    st->rx_level_x10 = d->modem_connected && s->rx_pow_last > 0 ?
        db10(s->rx_pow_last, (int64_t)RMS_0DBM0 * RMS_0DBM0) : 0;
    st->link = link_info(d);
    st->v42 = !d->modem_connected ? ST_V42_OFF :
              d->error_control ? st->link.protocol :
              d->v42_state == V90M_EC_ASYNC ? ST_V42_ASYNC : ST_V42_DETECT;
    st->compression = d->comp_tx || d->comp_rx;
    switch (d->ppp_phase) {
    case PPP_PHASE_ESTABLISH: st->ppp = ST_PPP_ESTABLISH; break;
    case PPP_PHASE_AUTHENTICATE: st->ppp = ST_PPP_AUTHENTICATE; break;
    case PPP_PHASE_NETWORK: st->ppp = d->ip_up ? ST_PPP_RUNNING : ST_PPP_NETWORK; break;
    case PPP_PHASE_TERMINATE: st->ppp = ST_PPP_TERMINATE; break;
    default: st->ppp = ST_PPP_DEAD; break;
    }
    memcpy(st->peer_name, d->peer_name, STATUS_NAME_MAX); st->peer_name[STATUS_NAME_MAX] = 0;
    st->peer_ip = d->ip_up ? d->peer_ip : 0;
    st->local_ip = d->ip_up ? d->our_ip : 0;
    /* PPP compression: what is agreed now, and what went through it in this call */
    st->ppp_comp_tx = srv_ppp_comp(&d->ppp_counters, d->ppp_comp_tx, 0);
    st->ppp_comp_rx = srv_ppp_comp(&d->ppp_counters, d->ppp_comp_rx, 1);
    st->comp_tx_in = d->ppp_counters.comp_tx_in; st->comp_tx_out = d->ppp_counters.comp_tx_out;
    st->comp_rx_in = d->ppp_counters.comp_rx_in; st->comp_rx_out = d->ppp_counters.comp_rx_out;
    /* MPPE's key length, and whether its keys came from MS-CHAP v1 (weak) */
    st->ppp_mppe_bits = d->ppp_counters.mppe_keybits;
    st->ppp_mppe_weak = d->ppp_counters.mppe_keybits && d->ppp_counters.mppe_v1;
    if (joined_links(s) || (s->with_call && s->dce.ppp.b && s->dce.ppp.b->n_links)) {
        const status_t *o = joined_links(s) ? &s->mate->status : NULL;
        st->ml_lines = o ? 3 : s->line_bit;
        st->ml_down_bps = st->down_bps + (o ? o->down_bps : 0);
        st->ml_up_bps = st->up_bps + (o ? o->up_bps : 0);
    }
}

/* how the modem's side of a call ended, for its line of history */
st_end_t srv_end_of(const dce_status_t *d)
{
    switch (d->end_reason) {
    case DCE_END_NO_CARRIER: return ST_END_TRAIN_FAILED;
    case DCE_END_CARRIER_LOST: return ST_END_CARRIER_LOST;
    case DCE_END_RETRAIN_FAILED: return ST_END_RETRAIN_FAILED;
    case DCE_END_AUTH_FAILED: return ST_END_AUTH_FAILED;
    case DCE_END_PEER_CLOSED: case DCE_END_V42_RELEASED: return ST_END_PPP_CLOSED;
    case DCE_END_PPP_FAILED:
        return d->ppp_end == PPP_END_KEEPALIVE ? ST_END_ECHO_TIMEOUT
             : d->ppp_end == PPP_END_ENCRYPT_REQUIRED ? ST_END_ENCRYPTION : ST_END_ERROR;
    case DCE_END_LOCAL: return ST_END_LOCAL;
    case DCE_END_CLEARDOWN: return ST_END_CALLER_HANGUP;
    default: return ST_END_ERROR;
    }
}

/* the line is back on hook: one line of history for what happened */
typedef char neg_events_fit[STATUS_NEG_EVENTS >= DCE_NEG_EVENTS ? 1 : -1];

static void episode_end(srv_t *s)
{
    st_call_t h;
    const dce_status_t *d = &s->ds;
    memset(&h, 0, sizeof h);
    memcpy(h.dialed, s->tel.dialed, STATUS_DIALED_MAX); h.dialed[STATUS_DIALED_MAX] = 0;
    callspec_end(&s->spec);
    s->spec_last = s->tel.answered_this && s->spec.kept;
    if (s->tel.answered_this) {
        if (s->neg_offered) { srv_neg_record(&s->dce, s->neg_offered, &h.neg); h.report = s->report; }
        if (s->neg_offered) h.login = srv_login_how(s);
        h.start_time = s->call_start;
        h.duration_s = s->call_s;
        h.modulation = srv_mod_of(d->conn);
        h.down_bps = (uint32_t)d->bitrate; h.up_bps = (uint32_t)d->rx_bitrate;
        if (s->fax_call) { h.modulation = ST_MOD_FAX; h.down_bps = 0; h.up_bps = (uint32_t)s->fax->st.bitrate; h.fax = s->fax->kept; }
        switch (s->tel.end) {
        case TEL_END_DROP:  h.tel_result = ST_TEL_DROPPED; h.end = ST_END_LOCAL; break;
        case TEL_END_LIMIT: h.tel_result = ST_TEL_SESSION_LIMIT; h.end = ST_END_LOCAL; break;
        case TEL_END_IDLE:  h.tel_result = ST_TEL_IDLE; h.end = ST_END_LOCAL; break;
        case TEL_END_CALLER:
            /* refused for want of encryption, it may hang up before we do */
            h.tel_result = ST_TEL_ANSWERED;
            h.end = !s->fax_call && d->ppp_end == PPP_END_ENCRYPT_REQUIRED ? ST_END_ENCRYPTION : ST_END_CALLER_HANGUP;
            break;
        default:
            h.tel_result = ST_TEL_ANSWERED;
            h.end = s->fax_call ? fax_end_of(s) : srv_end_of(d);
            break;
        }
    } else {
        h.start_time = s->clock;
        h.tel_result = s->tel.was_busy ? ST_TEL_BUSY : s->tel.was_wrong ? ST_TEL_WRONG_NUMBER : ST_TEL_ABANDONED;
        h.end = ST_END_NONE;
    }
    if (s->tel.rung_this) {
        h.outgoing = 1; h.source = s->source; h.source_line = s->source_line;
        memcpy(h.dialed, s->called, sizeof h.dialed); memcpy(h.from, s->from, sizeof h.from);
        if (!s->tel.answered_this) h.tel_result = s->tel.end == TEL_END_NO_ANSWER ? ST_TEL_NO_ANSWER : ST_TEL_ABANDONED;
    }
    if (s->joined && s->tel.answered_this) { h.tel_result = ST_TEL_JOINED; h.end = s->tel.end == TEL_END_CALLER ? ST_END_CALLER_HANGUP : ST_END_LOCAL; }
    if (s->ended_here) {        /* whatever followed is the effect of that */
        h.tel_result = s->tel.answered_this ? ST_TEL_ANSWERED : s->ended_here == ST_END_OPERATOR ? ST_TEL_OPERATOR : ST_TEL_ABANDONED;
        h.end = s->ended_here;
        s->ended_here = ST_END_NONE;
    }
    h.link_port = s->link_port; h.link_call = s->link_call;
    h.back_state = s->back_state; h.back_why = s->back_why; h.back_line = s->back_line; h.back_try = s->back_try;
    memcpy(h.back_user, s->back_user, sizeof h.back_user);
    s->link_port = 0; s->link_call = 0; s->back_state = s->back_why = s->back_line = 0; s->back_try = 0; s->back_user[0] = 0;
    h.ml_line = s->tel.answered_this && s->with_call ? 3 - s->line_bit : 0;
    status_add_call(&s->status, &h);
}

uint8_t srv_tick(srv_t *s, int offhook, uint8_t rx)
{
    return srv_tick_lin(s, offhook, v90m_g711_decode(s->cfg.law == CFG_LAW_ALAW, rx));
}

uint8_t srv_tick_lin(srv_t *s, int offhook, int16_t lin)
{
    int alaw = s->cfg.law == CFG_LAW_ALAW;
    int16_t tone = tel_tick(&s->tel, offhook, lin);
    tel_state ts = s->tel.state;
    uint8_t out;

    s->work = 0;
    if (ts != s->last_tel) {
        if (ts == TEL_CONNECTING) {
            const cfg_service_t *own, *e = select_route(s);
            const int to = where(s, &own);
            if (to == SRV_TO_FAR) { s->tel.far = TEL_FAR_RINGING; s->joined = 1; }
            s->host_only = to == SRV_TO_SERIAL;
            s->profile_v22 = 0;
            if (e) apply_route(s, e);
            if (to == SRV_TO_FAX && fax_room(s->fax->store) < FAX_ROOM) s->tel.will_busy = 1;
            host_offer(s, to, e);
        }
        if (ts == TEL_ANSWERED) call_start(s);
        else if (s->last_tel == TEL_ANSWERED && s->fax && s->fax->running) faxcall_gone(s->fax);
        else if (s->last_tel == TEL_ANSWERED && s->in_call) {
            /* dropped, or the caller hung up: the call object is abandoned as it is */
            rec_stop(s, DIAGCAP_CUT_END);
            call_over(s);
        }
        if (ts != TEL_ONHOOK && !s->episode) {
            /* off hook again: the last call's log has been read, the next
             * one is made ready from now on (prep_step) */
            s->prep = 1; s->prep_credit = 0;
            s->spec_last = 0;
            s->ended_here = ST_END_NONE;
        }
        if (ts != TEL_ONHOOK) s->episode = 1;
        if (ts == TEL_ONHOOK && s->episode) {
            episode_end(s);
            s->radius_route = s->tunnel_call = s->forward_login = 0;
            s->tel.hold_answer = 0;
            s->originate = s->bench_orig; s->joined = 0;
            s->episode = 0;
            if (s->have_next) adopt(s, &s->next);
        }
        if (ts != TEL_CONNECTING && ts != TEL_ANSWERED && ts != TEL_RINGOUT) { s->host = SRV_HOST_NONE; s->host_only = 0; }
        if (s->peer && ts != TEL_ANSWERED && ts != TEL_CONNECTING) unjoin(s);
        s->last_tel = ts;
        refresh(s);
    }

    if (s->in_call) {
        if (s->tel.want_hangup && !s->hangup_sent) { dce_hangup(&s->dce); s->hangup_sent = 1; }
        uint32_t sample = dce_now(&s->dce)->call_ms * 8u + (unsigned)dce_now(&s->dce)->sub;
#ifdef V90M_HAS_V32_START
        int training = s->rec_now && !s->dce.away && dce_now(&s->dce)->state == DCE_TRAINING;
#endif
        int alive = dce_tick_lin(&s->dce, lin, &out);
#ifdef V90M_HAS_V32_START
        if (training && (!(sample % 8) || dce_now(&s->dce)->state != DCE_TRAINING)) v32_note(s, sample);
#endif
        /* data mode reached: its rates now, for those who go by s->ds (the
         * tunnel's connect message, the menu), not up to a second later */
        if (alive && dce_now(&s->dce)->state == DCE_ONLINE && s->ds.state != DCE_ONLINE) dce_get_status(&s->dce, &s->ds);
        if (alive && s->forward_login && dce_now(&s->dce)->state == DCE_ONLINE) {
            s->forward_login = 0;
            if (dce_forward_ppp(&s->dce, raw_from_caller)) srv_hangup(s);
            else s->link = SRV_LINK_L2TP;
        }
        if (alive && !s->rec_now && !s->dce.away && s->rec_call && s->rec && !s->rec->full_limit && s->rec->owner == s) {
            if (dce_now(&s->dce)->stopped && dce_now(&s->dce)->retraining && !dce_now(&s->dce)->moving)
                diagcap_retrain(s->rec, s->dce.line.modem, sample, lin, out);
            else if (s->rec->rt.active)
                diagcap_retrain(s->rec, NULL, sample, 0, 0);
        }
        /* the start-up recorder (srv/diagcap.h): this sample, unless the
         * call ended with it or the start-up is over in it. Error control
         * found: kept up to here. Data mode without it, or the call ended
         * or the cap reached in V.42's detection: cut back to data mode,
         * since the caller's own characters may follow it. */
        if (s->rec_now) {
            int ph = alive ? dce_rec_phase(&s->dce) : DCE_REC_PLAIN;
            if (!alive) rec_stop(s, DIAGCAP_CUT_END);
            else if (!s->rec->full_limit && ph == DCE_REC_EC) rec_stop(s, DIAGCAP_CUT_EC);
            else if (!s->rec->full_limit && ph == DCE_REC_PLAIN) rec_stop(s, DIAGCAP_CUT_NO_EC);
            else {
                if (ph == DCE_REC_DETECT || ph == DCE_REC_EC || ph == DCE_REC_PLAIN) diagcap_mark_data(s->rec);
                diagcap_put(s->rec, lin, out);
                if (s->rec->state != DIAGCAP_RECORDING) s->rec_now = 0;    /* the cap */
            }
        }
        if (!alive) {
            call_over(s);
            tel_call_ended(&s->tel);
            s->last_tel = s->tel.state;
            refresh(s);
        }
        if (!s->dce.away) callspec_watch(&s->spec, dce_now(&s->dce)->state);
        linerep_sample(&s->linerep, lin, out, alaw);
    } else if (s->peer && ts == TEL_ANSWERED) {
        out = v90m_g711_encode(alaw, joined_tick(s, lin));
        if (s->tel.want_hangup) unjoin(s);
    } else if (s->fax && s->fax->running) {
        int16_t x;
        if (s->tel.want_hangup) srv_hangup(s);
        if (!faxcall_tick(s->fax, lin, &x)) {
            tel_call_ended(&s->tel);
            s->last_tel = s->tel.state;
            refresh(s);
        }
        out = v90m_g711_encode(alaw, x);
    } else {
        out = tone ? v90m_g711_encode(alaw, tone) : silence(s);
        if (s->prep) prep_step(s);
    }

    s->rx_pow += (int32_t)lin * lin;
    if (++s->sub >= 8000) {
        s->sub = 0;
        s->rx_pow_last = s->rx_pow / 8000; s->rx_pow = 0;
        s->status.uptime_s++;
        if (s->clock) s->clock++;
        if (s->in_call) {
            s->call_s++; dce_get_status(&s->dce, &s->ds);
            if (joined_links(s)) s->with_call = s->mate->status.calls_total + 1u;
            linerep_second(&s->linerep, &s->report, &s->status, &s->dce, &s->ds,
                           s->rx_pow_last > 0 ? db10(s->rx_pow_last, (int64_t)RMS_0DBM0 * RMS_0DBM0) : ST_NO_FIGURE,
                           srv_mod_of(s->ds.conn));
            /* A PPP caller has SRV_LOGIN_MAX_S from the answer to be logged
             * in and have its network up, once: renegotiating LCP or
             * answering every request with a Nak does not hold a port. */
            if (s->ds.ppp_phase == PPP_PHASE_NETWORK) s->ppp_up_once = 1;
            /* the menu's caller went over to PPP by itself (its first frame) */
            if (s->link == SRV_LINK_MENU && s->ds.state == DCE_ONLINE && !s->ds.raw) {
                s->link = SATURN_NONE; s->ppp_from_s = s->call_s;
            }
            if (s->link == SATURN_NONE && !s->bench_orig && !s->ppp_up_once && s->call_s - s->ppp_from_s >= SRV_LOGIN_MAX_S)
                srv_hangup(s);
        }
        if (s->joined && ts == TEL_ANSWERED) { s->call_s++; tel_activity(&s->tel); }
        if (s->fax && s->fax->running) { s->call_s++; tel_activity(&s->tel); }
        refresh(s);
    }
    return out;
}

/* How many samples srv_run_lin may give the modem at once; 0 when srv_tick_lin has something to do in one of them. */
static int run_len(const srv_t *s, int left)
{
    int n;
    if (!s->in_call || s->last_tel != TEL_ANSWERED || dce_now(&s->dce)->state != DCE_ONLINE || s->ds.state != DCE_ONLINE) return 0;
    if (s->forward_login || (s->tel.want_hangup && !s->hangup_sent)) return 0;
    if (s->rec_now && (!s->rec->full_limit || s->rec->data_at == DIAGCAP_NO_DATA)) return 0;
    n = dce_run_len(&s->dce);
    if (n > left) n = left;
    return s->sub + n < 8000 ? n : 0;
}

void srv_run_lin(srv_t *s, int offhook, const int16_t *rx, uint8_t *tx, int n)
{
    int alaw = s->cfg.law == CFG_LAW_ALAW, i = 0, j, k, alive;
    while (i < n) {
        k = run_len(s, n - i);
        if (!k || !tel_run(&s->tel, offhook, k)) {
            tx[i] = srv_tick_lin(s, offhook, rx[i]);
            i++;
            continue;
        }
        s->work = 0;
        alive = dce_run_lin(&s->dce, &rx[i], &tx[i], k);
        for (j = i; j < i + k; j++) {
            if (s->rec_now) {
                diagcap_put(s->rec, rx[j], tx[j]);
                if (s->rec->state != DIAGCAP_RECORDING) s->rec_now = 0;    /* the recorder is full */
            }
            linerep_sample(&s->linerep, rx[j], tx[j], alaw);
            s->rx_pow += (int32_t)rx[j] * rx[j];
        }
        s->sub += k;
        if (!alive) {
            if (s->rec_now) rec_stop(s, DIAGCAP_CUT_END);
            call_over(s);
            tel_call_ended(&s->tel);
            s->last_tel = s->tel.state;
            refresh(s);
        }
        i += k;
    }
}

int srv_idle(const srv_t *s)
{
    return s->tel.state == TEL_ONHOOK && s->last_tel == TEL_ONHOOK && !s->tel.hook && !s->tel.hook_n && !s->episode
        && !s->prep && !s->have_next && !s->in_call && !s->rec_now && !(s->fax && s->fax->running);
}

void srv_skipped(srv_t *s, uint32_t ms)
{
    uint32_t sec = ms / 1000;
    s->sub += (int)(ms % 1000) * 8;
    if (s->sub >= 8000) { s->sub -= 8000; sec++; }
    s->rx_pow = s->rx_pow_last = 0;
    if (!sec) return;
    s->status.uptime_s += sec;
    if (s->clock) s->clock += sec;
    refresh(s);
}

int srv_spec(const srv_t *s, const callspec_t **p)
{
    if (!s->spec_last) return 0;
    *p = &s->spec;
    return 1;
}
