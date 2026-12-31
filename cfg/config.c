/* v90d/cfg - configuration loader. Format and API: see config.h. */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdarg.h>
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "config.h"
#include "cfg_util.h"
#include "cfg_key.h"
#include "sbuf.h"

#define MSG_MAX 128     /* message without the "file:line: " prefix */

enum { S_NETWORK, S_PPP, S_MODEM, S_LINE, S_STATUS, S_LOG, S_MODEM2, S_LINE2, S_SYSTEM, S_SERVICES, S_DIALOUT, S_RADIUS, S_DIAG, S_FAX, S_CALLING, S_COUNT };
static const char *const sec_names[S_COUNT] = { "network", "ppp", "modem", "line", "status", "log", "modem2", "line2", "system", "services", "dialout", "radius", "diag", "fax", "calling" };

/* value names; the index is the stored value */
const char *const cfg_n_lan[2]   = { "static", "dhcp" };
const char *const cfg_n_onoff[2] = { "off", "on" };
const char *const cfg_n_auth[2]  = { "none", "login" };
const char *const cfg_n_mppe[3]  = { "request", "off", "required" };
const char *const cfg_n_back[CFG_BACK_COUNT] = { "off", "optional", "required" };
const char *const cfg_n_backnum[CFG_BACKNUMS] = { "show", "match", "line" };
static const char *const n_logins[] = { "mschapv2", "mschapv1", "chap", "pap" };    /* bit i: CFG_LOGIN_* */
static const char *const n_mppe_bits[] = { "128", "56", "40" };                     /* bit i: CFG_MPPE_* */
const int cfg_fax_speeds[CFG_FAX_SPEEDS] = { 2400, 4800, 9600, 14400 };
static const char *const n_law[]    = { "ulaw", "alaw" };
const char *const cfg_n_tones[2] = { "us", "eu" };
const char *const cfg_dc_servers[CFG_DC_COUNT] = { "live", "dcnet", "other" };
const char *const cfg_n_service[CFG_SERVICE_COUNT] = { "internet", "archive", "dreamcast", "saturn", "webtv" };
const char *const cfg_n_cadence[CFG_CADENCES] = { "region", "us", "eu" };
const char *const cfg_n_ring_hz[2] = { "20", "25" };
const char *const cfg_n_cid[CFG_CID_FORMATS + 1] = { "off", "sdmf", "mdmf", "etsi", "region" };
const char *const cfg_n_identity[3] = { "shown", "private", "unavailable" };
const char *const cfg_n_ntp[3] = { "dhcp", "servers", "off" };
static const char *const n_listen[] = { "off", "lan" };
const char *const cfg_exact_names[CFG_EXACT_COUNT] = {
    "auto", "v90", "v92", "x2", "k56", "v34", "vfc", "terbo", "v32bis", "v32", "v22bis", "v22", "bell212a", "v23", "v21", "bell103", "hst"
};
const char *const cfg_v34pre_names[CFG_V34PRE_COUNT] = { "on", "off", "28800" };
static const char *const n_level[]  = { "error", "warn", "info", "debug" };
static const char *const n_mods[]   = { "v90", "v34", "v32bis", "v22bis", "v22", "v21" };  /* bit i */
/* the same lists in the order the messages and the docs give them */
static const char l_onoff[]  = "on, off";
static const char l_mods[]   = "v90, v34, v32bis, v22bis, v22, v21";
/* the value names of the T_ENUM and T_LIST keys (cfg_key.h) */
enum { E_ONOFF, E_LAN, E_AUTH, E_LAW, E_TONES, E_SERVICE, E_DC, E_LISTEN, E_LEVEL, E_EXACT, E_V34PRE, E_MPPE, E_LOGINS, E_MPPE_BITS, E_CADENCE, E_RINGHZ, E_CID, E_IDENTITY, E_NTP, E_BACKNUM };
const cfg_names_t cfg_enums[] = {
    { cfg_n_onoff, 2, l_onoff }, { cfg_n_lan, 2, "dhcp, static" }, { cfg_n_auth, 2, "none, login" },
    { n_law, 2, "ulaw, alaw" }, { cfg_n_tones, 2, "us, eu" },
    { cfg_n_service, CFG_SERVICE_COUNT, "internet, archive, dreamcast, saturn, webtv" },
    { cfg_dc_servers, CFG_DC_COUNT, "live, dcnet, other" }, { n_listen, 2, "lan, off" },
    { n_level, 4, "error, warn, info, debug" },
    { cfg_exact_names, CFG_EXACT_COUNT, "auto or a supported answer mode" },
    { cfg_v34pre_names, CFG_V34PRE_COUNT, "on, off, 28800" },
    { cfg_n_mppe, 3, "request, off, required" }, { n_logins, 4, "mschapv2, mschapv1, chap, pap" }, { n_mppe_bits, 3, "128, 56, 40" },
    { cfg_n_cadence, CFG_CADENCES, "region, us, eu" }, { cfg_n_ring_hz, 2, "20, 25" },
    { cfg_n_cid, CFG_CID_FORMATS + 1, "region, off, sdmf, mdmf, etsi" },
    { cfg_n_identity, 3, "shown, private, unavailable" },
    { cfg_n_ntp, 3, "dhcp, servers, off" }, { cfg_n_backnum, CFG_BACKNUMS, "show, match, line" },
};

/* the rows of cfg_keys[]: KEY(section, name, type, field, lo, hi), or
 * one of the shorthands */
#define KEY(s, n, t, f, lo, hi) { n, s, t, offsetof(cfg_t, f), lo, hi }
#define INT(s, n, f, lo, hi)    KEY(s, n, T_INT, f, lo, hi)
#define ENUM(s, n, f, e)        KEY(s, n, T_ENUM, f, e, 0)
#define LIST(s, n, f, e)        KEY(s, n, T_LIST | C_OWN, f, e, 0)
#define ONOFF(s, n, f)          KEY(s, n, T_ENUM, f, E_ONOFF, 0)
#define OWN(s, n)               { n, s, T_OWN, 0, 0, 0 }
#define OPT(s, n)               KEY(s, n, T_OPT, opts, 0, 0)
/* the further switches' keys in CFG_OPT_* order */
#define OPT_KEYS(s) \
    OPT(s, "vfc"), OPT(s, "terbo"), OPT(s, "echo_search"), OPT(s, "v32_slip"), OPT(s, "up_slip"), OPT(s, "v90_slip"), \
    OPT(s, "retrain_clean"), OPT(s, "v92_rate_up"), OPT(s, "click_reneg"), OPT(s, "quick_connect"), OPT(s, "v34_3429"), \
    OPT(s, "x2_retrain"), OPT(s, "x2_alaw"), OPT(s, "x2_up31200"), OPT(s, "k56_v1"), OPT(s, "k56_v2_only"), \
    OPT(s, "k56_real"), OPT(s, "k56_alaw"), OPT(s, "v23_half"), OPT(s, "v23_caller_fwd"), \
    OPT(s, "hst_adapt"), OPT(s, "hst_full_level"), OPT(s, "hst_fwd_full"), OPT(s, "vfc_webtv"), OPT(s, "v92_up_lc"), \
    OPT(s, "v23_early"), OPT(s, "wide_band"), OPT(s, "startup_recording")
const cfg_key_t cfg_keys[] = {
    ENUM(S_NETWORK, "lan", lan_dhcp, E_LAN),
    KEY(S_NETWORK, "address", T_IP, lan_addr, 0, 0),
    KEY(S_NETWORK, "netmask", T_IP | C_OWN, lan_netmask, 0, 0),
    KEY(S_NETWORK, "gateway", T_IPNONE, lan_gateway, 0, 0),
    KEY(S_NETWORK, "ppp_local", T_IP, ppp_local, 0, 0),
    KEY(S_NETWORK, "ppp_peer", T_IP, ppp_peer, 0, 0),
    OWN(S_NETWORK, "ppp_peer2"),
    KEY(S_NETWORK, "dns1", T_IPNONE, dns[0], 0, 0),
    KEY(S_NETWORK, "dns2", T_IPNONE, dns[1], 0, 0),
    ONOFF(S_NETWORK, "nat", nat), ONOFF(S_NETWORK, "dns_relay", dns_relay), ONOFF(S_NETWORK, "ipv6", ipv6),
    KEY(S_NETWORK, "wins1", T_IPNONE, wins[0], 0, 0),
    KEY(S_NETWORK, "wins2", T_IPNONE, wins[1], 0, 0),

    ENUM(S_PPP, "auth", auth, E_AUTH),
    LIST(S_PPP, "logins", logins, E_LOGINS),
    INT(S_PPP, "mru", mru, 68, 1500),
    INT(S_PPP, "echo_interval", echo_interval, 0, 3600),
    ENUM(S_PPP, "mppe", mppe, E_MPPE),
    LIST(S_PPP, "mppe_bits", mppe_bits, E_MPPE_BITS),
    ONOFF(S_PPP, "deflate", deflate), ONOFF(S_PPP, "mppc", mppc),
    ONOFF(S_PPP, "give_dns", give_dns), ONOFF(S_PPP, "vj", vj), ONOFF(S_PPP, "field_compression", field_compression),
    ONOFF(S_PPP, "mschap1_lm_ok", mschap1_lm_ok),
    ONOFF(S_PPP, "callback", callback),
    INT(S_PPP, "callback_wait", callback_wait, CFG_CALLBACK_WAIT_MIN, CFG_CALLBACK_WAIT_MAX),
    ENUM(S_PPP, "callback_number", callback_number, E_BACKNUM),
    ONOFF(S_PPP, "multilink", multilink),

    OWN(S_MODEM, "modulations"),
    INT(S_MODEM, "max_downstream", max_down, 300, 56000),
    INT(S_MODEM, "max_upstream", max_up, 300, 48000),
    INT(S_MODEM, "tx_level", tx_level, -30, -6),
    INT(S_MODEM, "v90_level", v90_level, -16, -6),
    ONOFF(S_MODEM, "v42", v42), ONOFF(S_MODEM, "v42bis", v42bis), ONOFF(S_MODEM, "v92", v92),
    ONOFF(S_MODEM, "x2", x2), ONOFF(S_MODEM, "k56", k56), ONOFF(S_MODEM, "bell103", bell103),
    ONOFF(S_MODEM, "bell212a", bell212a), ONOFF(S_MODEM, "v23", v23), ONOFF(S_MODEM, "mnp", mnp),
    ONOFF(S_MODEM, "hst", hst), ONOFF(S_MODEM, "v8", v8),
    ENUM(S_MODEM, "exact_mode", exact_mode, E_EXACT),
    ENUM(S_MODEM, "v34_precoding", v34_precoding, E_V34PRE),
    OPT_KEYS(S_MODEM),
    INT(S_MODEM, "rings", rings, 1, 10),
    ENUM(S_MODEM, "law", law, E_LAW),
    OWN(S_LINE, "number"),
    ENUM(S_LINE, "tones", line_tones, E_TONES),
    INT(S_LINE, "busy_chance", busy_chance, 0, 100),
    INT(S_LINE, "drop_mean", drop_mean_min, 0, 10080),
    INT(S_LINE, "session_limit", session_limit_min, 0, 10080),
    INT(S_LINE, "idle_timeout", idle_timeout_min, 0, 10080),
    ENUM(S_LINE, "service", service, E_SERVICE),
    ENUM(S_LINE, "dreamcast_server", dc.server, E_DC),
    INT(S_LINE, "dreamcast_port", dc.port, 1, 65535),
    KEY(S_LINE, "dreamcast_prefixes", T_ENUM | C_OWN, dc.prefixes, E_ONOFF, 0),
    OWN(S_LINE, "dreamcast_host"),
    ONOFF(S_LINE, "dreamcast_now", dc_now), ONOFF(S_LINE, "dreamcast_lan", dc_lan),
    ONOFF(S_LINE, "dreamcast_upnp", dc_upnp), ONOFF(S_LINE, "dreamcast_iwango", dc_iwango),
    ONOFF(S_LINE, "saturn_matchmaking", sat_match),
    INT(S_LINE, "standby_voltage", standby_voltage, CFG_STANDBY_V_MIN, CFG_STANDBY_V_MAX),
    ENUM(S_LINE, "cadence", ring_cadence, E_CADENCE),
    ENUM(S_LINE, "ring_frequency", ring_25hz, E_RINGHZ),
    ENUM(S_LINE, "caller_id", cid_format, E_CID),
    ONOFF(S_LINE, "send_date", cid_date),
    INT(S_LINE, "serial_port", serial_port, 0, 65535),
    OWN(S_LINE, "serial_allow"),
    OWN(S_LINE, "serial_numbers"),

    ENUM(S_STATUS, "listen", status_listen, E_LISTEN),
    INT(S_STATUS, "port", status_port, 1, 65535),
    OWN(S_STATUS, "admin_password"),
    ENUM(S_LOG, "level", log_level, E_LEVEL),
    OWN(S_PPP, "user"),

    ONOFF(S_SERVICES, "netstalgia", svc_netstalgia), ONOFF(S_SERVICES, "menu", svc_menu),
    OWN(S_SERVICES, "webtv_server"),
    OWN(S_SERVICES, "profile"),
    KEY(S_SERVICES, "lns", T_IPNONE | C_OWN, lns, 0, 0),      /* checked with realm and tunnel_secret */
    OWN(S_SERVICES, "realm"),
    OWN(S_SERVICES, "tunnel_secret"),
    OWN(S_SERVICES, "service"),

    INT(S_DIALOUT, "raw_port", do_raw_port, 0, 65535),
    INT(S_DIALOUT, "rfc2217_port", do_rfc2217_port, 0, 65535),

    ONOFF(S_RADIUS, "enabled", radius_on),
    KEY(S_RADIUS, "server", T_IPNONE, radius_addr, 0, 0),
    INT(S_RADIUS, "port", radius_port, 1, 65535),
    OWN(S_RADIUS, "secret"),
    INT(S_RADIUS, "timeout", radius_timeout, 1, 10),
    INT(S_RADIUS, "tries", radius_tries, 1, 5),
    ONOFF(S_RADIUS, "require_message_authenticator", radius_require_ma),
    ONOFF(S_RADIUS, "accounting", radius_acct),
    INT(S_RADIUS, "accounting_port", radius_acct_port, 1, 65535),
    INT(S_RADIUS, "accounting_interval", radius_acct_every, 0, 1440),

    KEY(S_DIAG, "full_call", T_ENUM | C_OWN, diag_full, E_ONOFF, 0),
    KEY(S_DIAG, "automatic", T_ENUM | C_OWN, diag_auto, E_ONOFF, 0),
    OWN(S_DIAG, "upload_url"),
    OWN(S_DIAG, "token_header"),
    OWN(S_DIAG, "upload_token"),

    OWN(S_FAX, "number"),
    OWN(S_FAX, "id"),
    KEY(S_FAX, "max_speed", T_INT | C_OWN, fax_max, 0, 0),
    OWN(S_FAX, "post_url"),
    OWN(S_FAX, "post_user"),
    OWN(S_FAX, "post_secret"),
    ONOFF(S_FAX, "post_delete", fax_post_delete),
    INT(S_FAX, "keep_hours", fax_keep, 0, 8760),
    INT(S_FAX, "max_pages", fax_pages, 1, CFG_FAX_PAGES_MAX),

    ONOFF(S_CALLING, "enabled", call_on),
    OWN(S_CALLING, "port1_number"),
    OWN(S_CALLING, "port2_number"),
    OWN(S_CALLING, "port1_also"),
    OWN(S_CALLING, "port2_also"),
    INT(S_CALLING, "rings", call_rings, 1, 10),
    ENUM(S_CALLING, "identity", call_identity, E_IDENTITY),
    OWN(S_CALLING, "number"),
    OWN(S_CALLING, "name"),

    OWN(S_SYSTEM, "time_zone"),
    ENUM(S_SYSTEM, "ntp", ntp, E_NTP),
    OWN(S_SYSTEM, "ntp_server1"), OWN(S_SYSTEM, "ntp_server2"),
    ONOFF(S_SYSTEM, "ntp_serve", ntp_serve),

    ONOFF(S_SYSTEM, "update_check", update_check),
    OWN(S_NETWORK, "archive"),                  /* read and set aside: see cfg_parse */
    OWN(S_PPP, "encryption"),                   /* read and set aside, these two */
    OWN(S_PPP, "encryption2"),
    OWN(S_PPP, "compression"),                  /* of older files: see cfg_parse */
};
typedef char keydefs_whole[sizeof cfg_keys / sizeof cfg_keys[0] == K_ROWS ? 1 : -1];
typedef char fields_reach[sizeof (cfg_t) <= 65535 ? 1 : -1];

/* the row of key k (port 2's keys have port 1's), and its section */
static const cfg_key_t *key_def(int k)
{
    return &cfg_keys[k < K_ROWS ? k : k - K2_OFF];
}
const char *cfg_key_sec(int k)
{
    int s = key_def(k)->sec;
    if (k >= K_ROWS) s = s == S_MODEM ? S_MODEM2 : S_LINE2;
    return sec_names[s];
}

/* the [modem] and [line] fields of *c into a port, and back */
static void port_take(cfg_port_t *p, const cfg_t *c)
{
    p->ppp_peer = c->ppp_peer;
    p->exact_mode = c->exact_mode; p->v34_precoding = c->v34_precoding;
    p->modulations = c->modulations; p->max_down = c->max_down; p->max_up = c->max_up;
    p->tx_level = c->tx_level; p->v90_level = c->v90_level; p->v42 = c->v42; p->v42bis = c->v42bis; p->v92 = c->v92; p->x2 = c->x2; p->k56 = c->k56;
    p->bell103 = c->bell103; p->bell212a = c->bell212a; p->v23 = c->v23; p->mnp = c->mnp; p->hst = c->hst; p->v8 = c->v8; p->opts = c->opts;
    p->rings = c->rings; p->law = c->law;
    memcpy(p->line_number, c->line_number, sizeof p->line_number);
    p->line_tones = c->line_tones; p->busy_chance = c->busy_chance; p->drop_mean_min = c->drop_mean_min;
    p->session_limit_min = c->session_limit_min; p->idle_timeout_min = c->idle_timeout_min;
    p->dc = c->dc;
    p->service = c->service; p->dc_now = c->dc_now; p->dc_lan = c->dc_lan; p->dc_upnp = c->dc_upnp; p->dc_iwango = c->dc_iwango; p->sat_match = c->sat_match; p->serial_port = c->serial_port;
    p->standby_voltage = c->standby_voltage; p->ring_cadence = c->ring_cadence; p->ring_25hz = c->ring_25hz;
    p->cid_format = c->cid_format; p->cid_date = c->cid_date;
    memcpy(p->serial_allow, c->serial_allow, sizeof p->serial_allow);
    memcpy(p->serial_numbers, c->serial_numbers, sizeof p->serial_numbers);
}

static void port_give(const cfg_port_t *p, cfg_t *c)
{
    c->ppp_peer = p->ppp_peer;
    c->exact_mode = p->exact_mode; c->v34_precoding = p->v34_precoding;
    c->modulations = p->modulations; c->max_down = p->max_down; c->max_up = p->max_up;
    c->tx_level = p->tx_level; c->v90_level = p->v90_level; c->v42 = p->v42; c->v42bis = p->v42bis; c->v92 = p->v92; c->x2 = p->x2; c->k56 = p->k56;
    c->bell103 = p->bell103; c->bell212a = p->bell212a; c->v23 = p->v23; c->mnp = p->mnp; c->hst = p->hst; c->v8 = p->v8; c->opts = p->opts;
    c->rings = p->rings; c->law = p->law;
    memcpy(c->line_number, p->line_number, sizeof c->line_number);
    c->line_tones = p->line_tones; c->busy_chance = p->busy_chance; c->drop_mean_min = p->drop_mean_min;
    c->session_limit_min = p->session_limit_min; c->idle_timeout_min = p->idle_timeout_min;
    c->dc = p->dc;
    c->service = p->service; c->dc_now = p->dc_now; c->dc_lan = p->dc_lan; c->dc_upnp = p->dc_upnp; c->dc_iwango = p->dc_iwango; c->sat_match = p->sat_match; c->serial_port = p->serial_port;
    c->standby_voltage = p->standby_voltage; c->ring_cadence = p->ring_cadence; c->ring_25hz = p->ring_25hz;
    c->cid_format = p->cid_format; c->cid_date = p->cid_date;
    memcpy(c->serial_allow, p->serial_allow, sizeof c->serial_allow);
    memcpy(c->serial_numbers, p->serial_numbers, sizeof c->serial_numbers);
}

const char *cfg_opt_key(int i)
{
    return i >= 0 && i < CFG_OPT_COUNT ? cfg_keys[K_OPT + i].name : NULL;
}
/* every switch's key is in the table, and its bit fits cfg_t.opts */
typedef char opt_keys_whole[(sizeof (cfg_key_t[]){ OPT_KEYS(0) } / sizeof (cfg_key_t) == CFG_OPT_COUNT
                             && CFG_OPT_COUNT <= 32) ? 1 : -1];

int cfg_ring_eu(const cfg_t *c)
{
    return c->ring_cadence ? c->ring_cadence == CFG_CADENCE_EU : c->line_tones == CFG_TONES_EU;
}
int cfg_cid(const cfg_t *c)
{
    return c->cid_format != CFG_CID_REGION ? c->cid_format : c->line_tones == CFG_TONES_EU ? CFG_CID_ETSI : CFG_CID_MDMF;
}

void cfg_for_port(const cfg_t *c, int port, cfg_t *out)
{
    if (out != c) *out = *c;
    if (port == 1) {
        cfg_port_t one;
        memset(&one, 0, sizeof one);
        port_take(&one, c);
        port_give(&c->port2, out);
        out->port2 = one;               /* the other port's, so that both views validate */
    }
}

void cfg_default(cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->lan_dhcp      = 1;
    c->lan_addr      = 0xC0A80102u;     /* 192.168.1.2 */
    c->lan_netmask   = 0xFFFFFF00u;
    c->lan_gateway   = 0;
    c->ppp_local     = 0x0A404001u;     /* 10.64.64.1 */
    c->ppp_peer      = 0x0A404002u;     /* 10.64.64.2 */
    c->dns[0]        = 0x09090909u;     /* 9.9.9.9 */
    c->dns[1]        = 0x01010101u;     /* 1.1.1.1 */
    c->nat           = 1;
    c->dns_relay     = 1;
    c->ipv6          = 1;
    c->auth          = CFG_AUTH_NONE;
    c->mru           = 1500;
    c->echo_interval = 30;
    c->logins        = CFG_LOGINS_DEFAULT;
    c->mppe          = CFG_MPPE_REQUEST;
    c->mppe_bits     = CFG_MPPE_128 | CFG_MPPE_56 | CFG_MPPE_40;
    c->deflate       = 1;
    c->mppc          = 1;
    c->give_dns      = 1;
    c->vj            = 1;
    c->field_compression = 1;
    c->callback_wait = CFG_CALLBACK_WAIT_MIN;
    c->modulations   = CFG_MOD_ALL;
    c->max_down      = 56000;
    c->max_up        = 33600;
    c->tx_level      = -12;
    c->v90_level     = -12;
    c->v42           = 1;
    c->v42bis        = 1;
    c->v92           = 1;
    c->bell103       = 1;
    c->bell212a      = 1;
    c->v8            = 1;
    c->opts          = CFG_OPT_DEFAULTS;
    c->rings         = 1;
    c->law           = CFG_LAW_ULAW;
    c->line_tones    = CFG_TONES_US;    /* number "" = any; no busy, no drops */
    c->standby_voltage = CFG_STANDBY_V_MAX;
    c->cid_format    = CFG_CID_REGION;
    c->cid_date      = 1;
    c->status_listen = CFG_LISTEN_LAN;
    c->status_port   = 80;
    c->log_level     = CFG_LOG_INFO;
    c->svc_netstalgia = 1;
    c->radius_port   = CFG_RADIUS_PORT;
    c->radius_timeout = 3;
    c->radius_tries  = 2;
    c->radius_acct_port = CFG_RADIUS_ACCT_PORT;
    c->radius_require_ma = 1;          /* BlastRADIUS: only an old server needs it off */
    snprintf(c->diag_header, sizeof c->diag_header, "%s", CFG_DIAG_HEADER_DEFAULT);
    c->fax_max       = 14400;
    strcpy(c->fax_id, CFG_FAX_ID_DEF);
    c->fax_pages     = CFG_FAX_PAGES_MAX;
    c->call_rings    = 6;
    strcpy(c->ntp_server[0], CFG_NTP_SERVER);
    c->dc.port = CFG_DC_PORT;
    port_take(&c->port2, c);            /* the same modem and line settings */
    c->port2.ppp_peer = 0x0A404003u;    /* 10.64.64.3 */
}

/* ---- messages ---------------------------------------------------------- */

/* "[section] key: <text>" into msg; always returns -1 */
static int kerr(char *msg, int k, const char *fmt, ...)
{
    va_list ap;
    int n = snprintf(msg, MSG_MAX, "[%s] %s: ", cfg_key_sec(k), key_def(k)->name);
    va_start(ap, fmt);
    vsnprintf(msg + n, (size_t)(MSG_MAX - n), fmt, ap);
    va_end(ap);
    return -1;
}

static const char *ipstr(uint32_t a, char out[16])
{
    sbuf_t s;
    sb_init(&s, out, 16);
    sb_ip(&s, a);
    sb_end(&s);
    return out;
}

/* ---- validation (shared by cfg_validate and the parser) ----------------- */

static int host_ok(uint32_t a)
{
    unsigned top = a >> 24;
    return top >= 1 && top <= 223 && top != 127;
}

static int rng(char *msg, int k, long v, long lo, long hi)
{
    if (v >= lo && v <= hi) return 0;
    return kerr(msg, k, "%ld is out of range %ld..%ld", v, lo, hi);
}

static int en(char *msg, int k, long v, long n)
{
    if (v >= 0 && v < n) return 0;
    return kerr(msg, k, "invalid value %ld", v);
}

static int host(char *msg, int k, uint32_t a)
{
    char ip[16];
    if (host_ok(a)) return 0;
    return kerr(msg, k, "%s is not a usable host address", ipstr(a, ip));
}

/* 1 if z is 1..CFG_NUMBER_MAX characters out of 0-9 * # */
static int number_ok(const char *z)
{
    size_t n = strspn(z, "0123456789*#");
    return n >= 1 && n <= CFG_NUMBER_MAX && z[n] == '\0';
}


/* ---- the numbers of services ([services], srv/svc.h) --------------------- */

static int all_digits(const char *z, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) if (z[i] < '0' || z[i] > '9') return 0;
    return 1;
}

const char *const cfg_modes[CFG_SVC_COUNT] = { "raw", "telnet", "ppp", "webtv", "l2tp", "archive", "radius" };

/* Pattern result: invalid, miss, prefix, complete, or complete after a pause.
 * A trailing dot consumes one or more digits. Never match a partial number. */
static int pattern(const char *p, const char *d, int *specificity)
{
    int result = 2, score = 0;
    if (*p++ != '_' || !*p) return -1;
    while (*p) {
        int lo = '0', hi = '9', ch = *p++;
        if (ch == '.' && !*p) {
            *specificity = score;
            if (result == 1 || !*d) return 1;
            return all_digits(d, strlen(d)) ? 3 : 0;
        }
        if (ch >= '0' && ch <= '9') { lo = hi = ch; score += 32; }
        else if (ch == 'Z') lo++;
        else if (ch == 'N') lo += 2;
        else if (ch == '[' && p[0] >= '0' && p[0] <= '9' && p[1] == '-' &&
                 p[2] >= p[0] && p[2] <= '9' && p[3] == ']') {
            lo = p[0]; hi = p[2]; p += 4;
        } else if (ch != 'X') return -1;
        score++;
        if (!*d) result = 1;
        else if (*d < lo || *d > hi) return 0;
        else d++;
    }
    *specificity = score + 1;
    return *d ? 0 : result;
}

int cfg_pattern_begins(const char *p, const char *dialed)
{
    int score;
    return pattern(p, dialed, &score);
}

/* The entry that has the number dialled, or -1: one of n numbers and
 * patterns, stride octets apart. One listed itself goes before a pattern, and
 * of the patterns the most specific counts. *progress (may be NULL):
 * 0 none can be it, 1 more digits may make one, 2 complete, 3 complete after
 * a pause. */
static int best_entry(const char *e, size_t stride, int n, const char *dialed, int *progress)
{
    int i, best = -1, rank = -1, more = 0, done = 0;
    if (cfg_svc_number_taken(dialed)) n = 0;
    for (i = 0; i < n; i++, e += stride) {
        int score = 0, m;
        if (e[0] == '_') m = pattern(e, dialed, &score);
        else {
            m = cfg_svc_number_begins(e, dialed);
            if (m == 2) { best = i; done = 2; more = 0; break; }
        }
        if (m == 1) more = 1;
        if (m >= 2 && score > rank) { best = i; rank = score; done = m; }
    }
    if (progress) *progress = done && more ? 3 : done ? done : more;
    return best;
}

const cfg_service_t *cfg_route(const cfg_t *c, const char *number, int *progress)
{
    int n = c->n_services < CFG_MAX_SERVICES ? c->n_services : CFG_MAX_SERVICES;
    int i = best_entry(c->services[0].number, sizeof c->services[0], n, number, progress);
    return i < 0 ? NULL : &c->services[i];
}

int cfg_serial_listed(const cfg_t *c) { return c->serial_port && c->serial_numbers[0][0]; }

int cfg_serial_count(const cfg_t *c)
{
    int n = 0;
    while (c->serial_port && n < CFG_NUMS_MAX && c->serial_numbers[n][0]) n++;
    return n;
}

int cfg_number_in(const char (*list)[CFG_SVC_NUMBER_MAX + 1], int n, const char *dialed, int *progress)
{
    return best_entry(list ? list[0] : NULL, sizeof *list, n, dialed, progress);
}

int cfg_serial_number(const cfg_t *c, const char *dialed, int *progress)
{
    const int i = cfg_number_in(c->serial_numbers, cfg_serial_count(c), dialed, progress);
    return i < 0 ? CFG_SERNUM_NONE : c->serial_numbers[i][0] == '_' ? CFG_SERNUM_PATTERN : CFG_SERNUM_EXACT;
}

/* v[0..n) as a number of 3 to 15 digits or, where patterns may be, one of
 * those, into out. NULL, or why not. */
static const char *take_number(const char *v, size_t n, int patterns, char out[CFG_SVC_NUMBER_MAX + 1])
{
    int score, p = patterns && n && v[0] == '_' && n <= CFG_SVC_NUMBER_MAX;
    if (!p && (n < CFG_SVC_NUMBER_MIN || n > CFG_SVC_NUMBER_MAX || !all_digits(v, n)))
        return "the number is not 3 to 15 digits";
    memset(out, 0, CFG_SVC_NUMBER_MAX + 1);
    memcpy(out, v, n);
    return p && pattern(out, "", &score) < 0 ? "invalid number pattern" : NULL;
}

static int parse_service(const char *v, size_t n, cfg_service_t *e, const char **why, int local)
{
    static const char hostch[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-";
    size_t i = 0, b, colon, k;
    long port = 0;
    memset(e, 0, sizeof *e);
#define WORD() do { while (i < n && (v[i] == ' ' || v[i] == '\t')) i++; b = i; while (i < n && v[i] != ' ' && v[i] != '\t') i++; } while (0)
    WORD();
    if (i == b) { *why = "missing number"; return -1; }
    if ((*why = take_number(v + b, i - b, local, e->number)) != NULL) return -1;
    WORD();
    if (i == b) { *why = "missing HOST:PORT"; return -1; }
    if (!(local && i - b == 1 && v[b] == '-')) {
        for (colon = i; colon > b && v[colon - 1] != ':'; colon--) { }
        if (colon == b) { *why = "missing :PORT after the host"; return -1; }
        colon--;                                            /* at the ':' */
        if (colon == b || colon - b > CFG_SVC_HOST_MAX || v[b] == '-') { *why = "the host is not 1 to 63 characters"; return -1; }
        for (k = b; k < colon; k++) if (!memchr(hostch, v[k], sizeof hostch - 1)) { *why = "the host has a character other than letters, digits, '.' and '-'"; return -1; }
        if (i - colon - 1 < 1 || i - colon - 1 > 5 || !all_digits(v + colon + 1, i - colon - 1) || v[colon + 1] == '0') {
            *why = "the port is not a number from 1 to 65535"; return -1;
        }
        for (k = colon + 1; k < i; k++) port = port * 10 + (v[k] - '0');
        if (port < 1 || port > 65535) { *why = "the port is not a number from 1 to 65535"; return -1; }
        memcpy(e->host, v + b, colon - b);
        e->port = (uint16_t)port;
    }
    WORD();
    k = i;
    if (local && i - b >= 3 && v[i-2] == '@' && v[i-1] >= '1' && v[i-1] <= '0' + CFG_PROFILES) {
        e->profile = v[i-1] - '0'; k -= 2;
    }
    for (e->mode = 0; e->mode < (local ? CFG_SVC_COUNT : 2); e->mode++)
        if (strlen(cfg_modes[e->mode]) == k - b && !memcmp(cfg_modes[e->mode], v + b, k - b)) break;
    if (e->mode >= (local ? CFG_SVC_COUNT : 2)) { *why = "invalid service mode"; return -1; }
    if ((e->mode <= CFG_SVC_TELNET) != (e->port != 0)) { *why = "check host and port for this service"; return -1; }
#undef WORD
    while (i < n && (v[i] == ' ' || v[i] == '\t')) i++;
    while (n > i && (v[n - 1] == ' ' || v[n - 1] == '\t')) n--;
    if (n == i) { *why = "missing name"; return -1; }
    if (n - i > CFG_SVC_NAME_MAX) { *why = "the name is longer than 47 characters"; return -1; }
    for (k = i; k < n; k++) if (v[k] < 0x20 || v[k] > 0x7e) { *why = "the name is not printable ASCII"; return -1; }
    memcpy(e->name, v + i, n - i);
    for (k = 0; e->name[k]; k++) if (e->name[k] == '\t') e->name[k] = ' ';
    return 0;
}

/* Signed directory rows are always exact TCP/Telnet destinations. */
int cfg_svc_parse(const char *v, size_t n, cfg_service_t *e, const char **why)
{
    return parse_service(v, n, e, why, 0);
}
int cfg_route_parse(const char *v, size_t n, cfg_service_t *e, const char **why)
{
    return parse_service(v, n, e, why, 1);
}

int cfg_svc_number_match(const char *listed, const char *dialed)
{
    size_t a = strlen(listed), d = strlen(dialed);
    if (a == d) return strcmp(listed, dialed) == 0;
    if (a == 11 && d == 10 && listed[0] == '1') return strcmp(listed + 1, dialed) == 0;
    if (d == 11 && a == 10 && dialed[0] == '1') return strcmp(listed, dialed + 1) == 0;
    return 0;
}

/* the digits against a number: 2 = the same, 1 = they begin it, 0 = neither */
static int along(const char *number, const char *digits)
{
    while (*digits && *digits == *number) { digits++; number++; }
    return *digits ? 0 : *number ? 1 : 2;
}

int cfg_svc_number_begins(const char *listed, const char *dialed)
{
    int m, best = along(listed, dialed);
    /* the 1 in front only in the list, or only dialled */
    if (best < 2 && listed[0] == '1' && (m = along(listed + 1, dialed)) > best && strlen(listed) == 11) best = m;
    if (best < 2 && dialed[0] == '1' && (m = along(listed, dialed + 1)) > best && strlen(listed) == 10) best = m;
    return best;
}

int cfg_svc_number_taken(const char *z)
{
    size_t n = strlen(z);
    if (n == 11 && z[0] == '1') { z++; n--; }
    if (n != 10 || !all_digits(z, n)) return 0;
    /* the BBS numbers, and the time service's (srv/srv.h, SRV_ACTS) */
    return strcmp(z, "8002273425") == 0 || memcmp(z, "227", 3) == 0 || strcmp(z, "3034944774") == 0;
}

/* the rules between the [modem] keys of one port (o = 0, or K2_OFF with
 * port 2's values in *c, as for check_key) */
static int modem_rules(const cfg_t *c, int o, char *msg, int *k1, int *k2)
{
    const char *sec = cfg_key_sec(K_V42BIS + o);
    if ((c->exact_mode == CFG_EXACT_V92 || c->exact_mode == CFG_EXACT_HST) && !c->v42) {
        *k1 = K_EXACT + o; *k2 = K_V42 + o;
        snprintf(msg, MSG_MAX, "[%s] V.92 and HST require v42 = on", sec);
        return -1;
    }
    if (c->law == CFG_LAW_ALAW &&
        ((c->exact_mode == CFG_EXACT_X2 && !CFG_ON(c, CFG_OPT_X2_ALAW)) ||
         (c->exact_mode == CFG_EXACT_K56 && !CFG_ON(c, CFG_OPT_K56_ALAW)))) {
        *k1 = K_EXACT + o; *k2 = K_LAW + o;
        snprintf(msg, MSG_MAX, "[%s] enable the selected mode's A-law option first", sec);
        return -1;
    }
    if (c->v42bis && !c->v42) {
        *k1 = K_V42BIS + o; *k2 = K_V42 + o;
        snprintf(msg, MSG_MAX, "[%s] v42bis = on needs v42 = on (set v42bis = off)", sec);
        return -1;
    }
    if (c->x2 && !(c->modulations & CFG_MOD_V34)) {
        *k1 = K_X2 + o; *k2 = K_MODS + o;
        snprintf(msg, MSG_MAX, "[%s] x2 = on needs v34 in modulations", sec);
        return -1;
    }
    if (c->k56 && !(c->modulations & CFG_MOD_V34)) {
        *k1 = K_K56 + o; *k2 = K_MODS + o;
        snprintf(msg, MSG_MAX, "[%s] k56 = on needs v34 in modulations", sec);
        return -1;
    }
    if (c->mnp && !c->v42) {
        *k1 = K_MNP + o; *k2 = K_V42 + o;
        snprintf(msg, MSG_MAX, "[%s] mnp = on needs v42 = on (MNP is error control)", sec);
        return -1;
    }
    if (c->hst && !c->v42) {
        *k1 = K_HST + o; *k2 = K_V42 + o;
        snprintf(msg, MSG_MAX, "[%s] hst = on needs v42 = on (HST runs on MNP error control)", sec);
        return -1;
    }
    if (!c->v8 && !(c->modulations & (CFG_MOD_V32BIS | CFG_MOD_V22BIS | CFG_MOD_V22 | CFG_MOD_V21)) && !c->bell103 && !c->v23 && !c->hst) {
        *k1 = K_V8 + o; *k2 = K_MODS + o;
        snprintf(msg, MSG_MAX, "[%s] v8 = off needs a modulation that answers without it (v32bis, v22bis, v22, v21, bell103, v23 or hst)", sec);
        return -1;
    }
    /* V.32terbo is V.32bis with two more rates: the modem takes it only
     * with V.32bis */
    if (CFG_ON(c, CFG_OPT_TERBO) && !(c->modulations & CFG_MOD_V32BIS)) {
        *k1 = K_OPT + CFG_OPT_TERBO + o; *k2 = K_MODS + o;
        snprintf(msg, MSG_MAX, "[%s] terbo = on needs v32bis in modulations", sec);
        return -1;
    }
    /* with version 2 alone offered, as 0.7.1 did, a version 1 client is
     * never acknowledged */
    if (CFG_ON(c, CFG_OPT_K56_V1) && CFG_ON(c, CFG_OPT_K56_V2_ONLY)) {
        *k1 = K_OPT + CFG_OPT_K56_V1 + o; *k2 = K_OPT + CFG_OPT_K56_V2_ONLY + o;
        snprintf(msg, MSG_MAX, "[%s] k56_v1 = on does nothing with k56_v2_only = on (set one of them off)", sec);
        return -1;
    }
    /* x2's and K56flex's V.34 upstream starts at 2400: the modem refuses a
     * lower ceiling with either on offer */
    if ((c->exact_mode == CFG_EXACT_X2 || c->exact_mode == CFG_EXACT_K56) && c->max_up < 2400) {
        *k1 = K_MAXUP + o; *k2 = K_EXACT + o;
        snprintf(msg, MSG_MAX, "[%s] x2 and K56flex need max_upstream of at least 2400", sec);
        return -1;
    }
    if ((c->x2 || c->k56) && c->max_up < 2400) {
        *k1 = K_MAXUP + o; *k2 = c->x2 ? K_X2 + o : K_K56 + o;
        snprintf(msg, MSG_MAX, "[%s] max_upstream under 2400 with %s = on (its upstream starts at 2400)", sec, c->x2 ? "x2" : "k56");
        return -1;
    }
    return 0;
}

/* [diag]'s token: printable ASCII without blanks, quotes or backslashes,
 * so that it goes into its header line as it is and can never end the
 * line early */
static int diag_word_ok(const char *z)
{
    for (; *z; z++) if (*z <= ' ' || *z > '~' || *z == '"' || *z == '\\') return 0;
    return 1;
}

int cfg_diag_url_parts(const char *u, char *host, size_t hcap, unsigned *port, const char **path)
{
    return cfg_url_parts(u, host, hcap, port, path) == CFG_URL_HTTPS ? 0 : -1;
}

int cfg_url_parts(const char *u, char *host, size_t hcap, unsigned *port, const char **path)
{
    static const struct { char name[9]; unsigned port; } kind[] = { { "https://", 443 }, { "http://", 80 }, { "ftp://", 21 } };
    int k;
    const char *h, *e, *p;
    size_t n, i;
    unsigned long v;
    for (k = 0; k < 3 && strncmp(u, kind[k].name, strlen(kind[k].name)); k++) ;
    if (k == 3) return -1;
    v = kind[k].port;
    h = u + strlen(kind[k].name);
    for (e = h; *e && *e != ':' && *e != '/'; e++)
        if (!((*e >= 'a' && *e <= 'z') || (*e >= 'A' && *e <= 'Z') || (*e >= '0' && *e <= '9') || *e == '.' || *e == '-'))
            return -1;
    n = (size_t)(e - h);
    if (n == 0 || n > 253 || n >= hcap || h[0] == '.' || h[0] == '-' || h[n - 1] == '.' || h[n - 1] == '-') return -1;
    p = e;
    if (*p == ':') {
        p++;
        v = 0;
        for (i = 0; p[i] >= '0' && p[i] <= '9'; i++) { if (i == 5) return -1; v = v * 10 + (unsigned long)(p[i] - '0'); }
        if (i == 0 || v == 0 || v > 65535) return -1;
        p += i;
    }
    if (*p && *p != '/') return -1;
    for (i = 0; p[i]; i++)
        if (p[i] <= ' ' || p[i] > '~' || p[i] == '"' || p[i] == '\\' || p[i] == '#') return -1;
    memcpy(host, h, n);
    host[n] = '\0';
    *port = (unsigned)v;
    *path = *p ? p : "/";
    return k;
}

int cfg_diag_header_ok(const char *h)
{
    static const char *const own[] = { "host", "content-type", "content-length", "connection", "transfer-encoding",
                                       "user-agent", "expect", "te", "upgrade", "trailer" };
    size_t n = strlen(h), i;
    if (n == 0 || n > CFG_DIAG_HEADER_MAX) return 0;
    for (i = 0; i < n; i++)
        if (!((h[i] >= 'a' && h[i] <= 'z') || (h[i] >= 'A' && h[i] <= 'Z') || (h[i] >= '0' && h[i] <= '9')
              || strchr("!#$%&'*+-.^_`|~", h[i]))) return 0;
    for (i = 0; i < sizeof own / sizeof own[0]; i++)
        if (!strcasecmp(h, own[i])) return 0;
    return 1;
}

/* z[0..n) holds a string of printable ASCII, blanks among it */
static int printable(const char *z, size_t n)
{
    size_t i;
    for (i = 0; i < n && z[i]; i++) if (z[i] < ' ' || z[i] > '~') return 0;
    return i < n;
}

/* a server's name or IPv4 address, or nothing */
static int check_host(const char *h, int mk, char *msg)
{
    uint32_t ip;
    if (!h[0]) return 0;
    if (strspn(h, "0123456789.") == strlen(h) && (cfg_parse_ip(h, &ip) || !host_ok(ip)))
        return kerr(msg, mk, "invalid IPv4 address");
    if (h[strspn(h, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")] ||
        h[0] == '-' || h[0] == '.' || h[strlen(h)-1] == '-' || h[strlen(h)-1] == '.' ||
        strstr(h, "..") || strstr(h, ".-") || strstr(h, "-."))
        return kerr(msg, mk, "invalid server name");
    return 0;
}

/* the checks of their own (C_OWN, and the keys of type T_OWN that have
 * any); arguments as for check_key */
static int check_own(const cfg_t *c, int k, int o, char *msg)
{
    char sn[41];
    uint32_t inv;
    int i, j, mk = k + o;

    switch (k) {
    case K_LOGINS:
        if (c->logins & ~(CFG_LOGINS_DEFAULT | CFG_LOGIN_PAP)) return kerr(msg, k, "unknown method bits");
        if (c->auth != CFG_AUTH_NONE && !c->logins) return kerr(msg, k, "a login needs at least one method");
        return 0;
    case K_MPPE_BITS:
        if (c->mppe_bits & ~(CFG_MPPE_128 | CFG_MPPE_56 | CFG_MPPE_40)) return kerr(msg, k, "unknown key lengths");
        if (c->mppe != CFG_MPPE_OFF && !c->mppe_bits) return kerr(msg, k, "encryption needs at least one key length");
        return 0;
    case K_NETMASK: {
        char ip[16];
        inv = ~c->lan_netmask;
        if ((inv & (inv + 1u)) != 0 || inv < 3u || inv == 0xFFFFFFFFu)
            return kerr(msg, K_NETMASK, "%s is not a contiguous netmask of /1 to /30",
                        ipstr(c->lan_netmask, ip));
        return 0;
    }
    case K_MODS:
        if (c->modulations == 0) return kerr(msg, mk, "empty list");
        if (c->modulations & ~CFG_MOD_ALL) return kerr(msg, mk, "unknown modulation bits");
        return 0;
    case K_NUMBER:
        if (!memchr(c->line_number, '\0', sizeof c->line_number))
            return kerr(msg, mk, "longer than %d characters", CFG_NUMBER_MAX);
        if (c->line_number[0] && !number_ok(c->line_number))
            return kerr(msg, mk, "only 0-9 * # are allowed");
        return 0;
    case K_SERALLOW:
        for (i = 0, j = 1; i < CFG_NETS_MAX; i++) {
            const cfg_net_t *n = &c->serial_allow[i];
            if (!n->mask && !n->addr) { j = 0; continue; }
            inv = ~n->mask;
            if (!j || !n->mask || (inv & (inv + 1u)) || (n->addr & inv) || !host_ok(n->addr))
                return kerr(msg, mk, "entry %d is not an IP address or subnet", i + 1);
        }
        return 0;
    case K_SERNUMS:
        for (i = 0, j = 1; i < CFG_NUMS_MAX; i++) {
            const char *e = c->serial_numbers[i];
            char t[CFG_SVC_NUMBER_MAX + 1];
            int n;
            if (!e[0]) { j = 0; continue; }
            if (!j || !memchr(e, '\0', sizeof c->serial_numbers[i]) || take_number(e, strlen(e), 1, t))
                return kerr(msg, mk, "entry %d is not 3 to 15 digits or a pattern", i + 1);
            for (n = 0; n < i; n++)
                if (cfg_svc_number_match(c->serial_numbers[n], e)) return kerr(msg, mk, "%s is listed twice", e);
        }
        return 0;
    case K_DCPREFIX:
        if (en(msg, mk, c->dc.prefixes, 2)) return -1;
        if (c->dc.prefixes && strlen(c->line_number) + 3 > CFG_NUMBER_MAX)
            return kerr(msg, mk, "leave three digits for the Dreamcast prefix");
        return 0;
    case K_DCHOST:
        if (!memchr(c->dc.host, 0, sizeof c->dc.host) ||
            (c->dc.server == CFG_DC_OTHER && !c->dc.host[0]))
            return kerr(msg, mk, "enter a server name or IPv4 address");
        return check_host(c->dc.host, mk, msg);
    case K_ADMINPW:
        if (!memchr(c->admin_password, '\0', sizeof c->admin_password))
            return kerr(msg, K_ADMINPW, "password is longer than %d octets", CFG_SECRET_MAX);
        return 0;
    case K_USER:                        /* the user table */
        if (c->n_users < 0 || c->n_users > CFG_MAX_USERS)
            return kerr(msg, K_USER, "more than %d users", CFG_MAX_USERS);
        for (i = 0; i < c->n_users; i++) {
            const cfg_user_t *u = &c->users[i];
            if (!memchr(u->name, '\0', sizeof u->name))
                return kerr(msg, K_USER, "name is longer than %d octets", CFG_NAME_MAX);
            if (!memchr(u->secret, '\0', sizeof u->secret))
                return kerr(msg, K_USER, "secret is longer than %d octets", CFG_SECRET_MAX);
            if (u->name[0] == '\0') return kerr(msg, K_USER, "empty name");
            for (j = 0; j < i; j++)
                if (strcmp(c->users[j].name, u->name) == 0)
                    return kerr(msg, K_USER, "name '%s' already defined", cfg_safe(u->name, sn));
        }
        return 0;
    case K_SVC_WTV:
        if (en(msg, K_SVC_WTV, c->webtv_server, CFG_WTV_COUNT)) return -1;
        if (c->webtv_server == CFG_WTV_OTHER && !cfg_webtv_usable(c->webtv_addr))
            return kerr(msg, K_SVC_WTV, "no address for the server");
        return 0;
    case K_PROFILE:
        for (i = 0; i < CFG_PROFILES; i++) {
            const cfg_profile_t *p = &c->profiles[i];
            if (!p->name[0]) continue;
            if (!memchr(p->name, 0, sizeof p->name) || p->name[0] == ' ' ||
                p->name[strlen(p->name)-1] == ' ' || !strcmp(p->name, "Default"))
                return kerr(msg, K_PROFILE, "choose a distinct profile name without outer spaces");
            if (p->name[strspn(p->name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 ._-/")])
                return kerr(msg, K_PROFILE, "use letters, digits, spaces, dot, slash, dash or underscore");
            for (j = 0; j < i; j++) if (!strcmp(p->name, c->profiles[j].name))
                return kerr(msg, K_PROFILE, "duplicate profile name");
            if ((unsigned)p->mods > CFG_MOD_ALL || (unsigned)p->rings > 10)
                return kerr(msg, K_PROFILE, "invalid modulation or rings");
        }
        return 0;
    case K_LNS:                         /* with realm and tunnel_secret */
        if (!memchr(c->realm, 0, sizeof c->realm) ||
            c->realm[strspn(c->realm, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-")])
            return kerr(msg, K_REALM, "enter a domain without the @");
        if (c->realm[0] && (c->realm[0] == '.' || c->realm[strlen(c->realm)-1] == '.' || strstr(c->realm, "..")))
            return kerr(msg, K_REALM, "empty domain label");
        if (c->realm[0] && (!c->lns || c->auth == CFG_AUTH_NONE))
            return kerr(msg, K_REALM, "username routing needs an LNS address and PPP authentication");
        if (c->lns && host(msg, K_LNS, c->lns)) return -1;
        if (!memchr(c->tunnel_secret, 0, sizeof c->tunnel_secret)) return kerr(msg, K_TUNNEL, "secret too long");
        return 0;
    case K_SVC:
        if (c->n_services < 0 || c->n_services > CFG_MAX_SERVICES)
            return kerr(msg, K_SVC, "more than %d services", CFG_MAX_SERVICES);
        for (i = 0; i < c->n_services; i++) {
            const cfg_service_t *e = &c->services[i];
            char t[CFG_SVC_NUMBER_MAX + CFG_SVC_HOST_MAX + CFG_SVC_NAME_MAX + 20];
            cfg_service_t back; const char *why = "";
            int tl;
            if (!memchr(e->number, '\0', sizeof e->number) || !memchr(e->host, '\0', sizeof e->host)
                || !memchr(e->name, '\0', sizeof e->name))
                return kerr(msg, K_SVC, "a field is too long");
            /* the same rules as the file: the entry written out reads back */
            if (e->profile > CFG_PROFILES || (e->profile && !c->profiles[e->profile-1].name[0]))
                return kerr(msg, K_SVC, "a number uses a missing profile. Reassign it first");
            if (e->mode >= CFG_SVC_COUNT) return kerr(msg, K_SVC, "invalid service mode");
            if (e->mode == CFG_SVC_RADIUS && (!c->radius_on || !c->radius_require_ma))
                return kerr(msg, K_SVC, "RADIUS routes require RADIUS and Message-Authenticator enabled");
            if (e->mode == CFG_SVC_L2TP && !c->lns) return kerr(msg, K_SVC, "set the LNS address on the L2TP page first");
            if (e->mode <= CFG_SVC_TELNET)
                tl = snprintf(t, sizeof t, "%s %s:%u %s %s", e->number, e->host, (unsigned)e->port, cfg_modes[e->mode], e->name);
            else {
                if (e->host[0] || e->port) return kerr(msg, K_SVC, "unexpected target");
                tl = snprintf(t, sizeof t, "%s - %s %s", e->number, cfg_modes[e->mode], e->name);
            }
            if (tl < 0 || (size_t)tl >= sizeof t || cfg_route_parse(t, (size_t)tl, &back, &why))
                return kerr(msg, K_SVC, "%s: %s", cfg_safe(e->number, sn), why);
            if (strcmp(back.name, e->name) != 0)
                return kerr(msg, K_SVC, "%s: the name has blanks at an end or a tab", cfg_safe(e->number, sn));
            if (cfg_svc_number_taken(e->number))
                return kerr(msg, K_SVC, "%s is a number the box answers itself (the BBS numbers, the time service)", cfg_safe(e->number, sn));
            for (j = 0; j < i; j++)
                if (cfg_svc_number_match(c->services[j].number, e->number))
                    return kerr(msg, K_SVC, "%s is listed twice", cfg_safe(e->number, sn));
            if (c->line_number[0] && cfg_svc_number_match(e->number, c->line_number))
                return kerr(msg, K_SVC, "%s is the number of port 1", cfg_safe(e->number, sn));
            if (c->port2.line_number[0] && cfg_svc_number_match(e->number, c->port2.line_number))
                return kerr(msg, K_SVC, "%s is the number of port 2", cfg_safe(e->number, sn));
        }
        return 0;
    case K_RAD_SECRET:
        if (!memchr(c->radius_secret, '\0', sizeof c->radius_secret))
            return kerr(msg, K_RAD_SECRET, "longer than %d octets", CFG_SECRET_MAX);
        return 0;
    /* [diag]: https only, and words a request can carry as they are */
    case K_DIAG_FULL:
        if (c->diag_full != 0 && c->diag_full != 1)
            return kerr(msg, K_DIAG_FULL, "expected on or off");
        if (c->diag_full && c->diag_auto)
            return kerr(msg, K_DIAG_FULL, "turn off automatic reports before recording full calls");
        if (c->diag_full && (!c->admin_password[0] || !strcmp(c->admin_password, "admin")))
            return kerr(msg, K_DIAG_FULL, "set a non-default administrator password to protect full call recordings");
        return 0;
    case K_DIAG_AUTO:
        if (c->diag_auto != 0 && c->diag_auto != 1)
            return kerr(msg, K_DIAG_AUTO, "expected on or off");
        return 0;
    case K_DIAG_URL:
        if (!memchr(c->diag_url, '\0', sizeof c->diag_url))
            return kerr(msg, K_DIAG_URL, "longer than %d octets", CFG_DIAG_URL_MAX);
        if (c->diag_url[0]) {
            char host[CFG_DIAG_URL_MAX + 1];
            unsigned port;
            const char *path;
            if (!strncmp(c->diag_url, "http://", 7))
                return kerr(msg, K_DIAG_URL, "https only: the token and the recording are not sent in the clear");
            if (cfg_diag_url_parts(c->diag_url, host, sizeof host, &port, &path))
                return kerr(msg, K_DIAG_URL, "not https://HOST[:PORT][/PATH] (HOST of letters, digits, dots and hyphens; "
                                             "PATH printable ASCII without blanks, quotes, backslashes or #)");
        }
        return 0;
    case K_DIAG_HDR:
        if (!memchr(c->diag_header, '\0', sizeof c->diag_header) || !cfg_diag_header_ok(c->diag_header))
            return kerr(msg, K_DIAG_HDR, "1..%d characters of a header name, not one the request has of its own",
                        CFG_DIAG_HEADER_MAX);
        return 0;
    case K_DIAG_TOKEN:
        if (!memchr(c->diag_token, '\0', sizeof c->diag_token))
            return kerr(msg, K_DIAG_TOKEN, "longer than %d octets", CFG_SECRET_MAX);
        if (!diag_word_ok(c->diag_token))
            return kerr(msg, K_DIAG_TOKEN, "printable ASCII without blanks, quotes or backslashes only");
        return 0;
    case K_FAX_NUMBER: {
        const char *z = c->fax_number;
        size_t n = strnlen(z, sizeof c->fax_number);
        if (!n) return 0;
        if (n < CFG_SVC_NUMBER_MIN || n > CFG_SVC_NUMBER_MAX || !all_digits(z, n))
            return kerr(msg, k, "3 to 15 digits, or empty");
        if (cfg_svc_number_taken(z))
            return kerr(msg, k, "%s is a number the box answers itself (the BBS numbers, the time service)", z);
        for (i = 0; i < 2; i++) {
            const char *port = i ? c->port2.line_number : c->line_number;
            if (port[0] && cfg_svc_number_begins(port, z))
                return kerr(msg, k, "%s is the number of port %d, or begins it", z, i + 1);
        }
        for (i = 0; i < c->n_services; i++)
            if (cfg_svc_number_match(c->services[i].number, z))
                return kerr(msg, k, "%s is listed under [services]", z);
        if (!c->admin_password[0] || !strcmp(c->admin_password, "admin"))
            return kerr(msg, k, "set a non-default administrator password to protect received faxes");
        return 0;
    }
    case K_FAX_ID:
        if (!memchr(c->fax_id, '\0', sizeof c->fax_id) || c->fax_id[strspn(c->fax_id, "0123456789+ ")])
            return kerr(msg, k, "digits, + and blanks only");
        return 0;
    case K_FAX_MAX:
        for (i = 0; i < CFG_FAX_SPEEDS; i++) if (c->fax_max == cfg_fax_speeds[i]) return 0;
        return kerr(msg, k, "%d is not one of: 2400, 4800, 9600, 14400", c->fax_max);
    case K_FAX_URL: {
        char host[CFG_DIAG_URL_MAX + 1];
        unsigned port;
        const char *path;
        if (!memchr(c->fax_post_url, '\0', sizeof c->fax_post_url) ||
            (c->fax_post_url[0] && cfg_url_parts(c->fax_post_url, host, sizeof host, &port, &path) < 0))
            return kerr(msg, k, "not https://, http:// or ftp:// with HOST[:PORT][/PATH]");
        return 0;
    }
    case K_FAX_USER:
        if (!printable(c->fax_post_user, sizeof c->fax_post_user) || strchr(c->fax_post_user, ':'))
            return kerr(msg, k, "printable ASCII without a colon only");
        return 0;
    case K_FAX_SECRET:
        if (!printable(c->fax_post_secret, sizeof c->fax_post_secret)) return kerr(msg, k, "printable ASCII only");
        return 0;
    case K_CALL_NUM1:
    case K_CALL_NUM2: {
        const char *z = c->call_number[k - K_CALL_NUM1];
        size_t n = strnlen(z, sizeof c->call_number[0]);
        if (!n) return 0;
        if (n < CFG_CALL_NUMBER_MIN || n > CFG_SVC_NUMBER_MAX || !all_digits(z, n))
            return kerr(msg, k, "2 to 15 digits, or empty");
        if (cfg_svc_number_taken(z))
            return kerr(msg, k, "%s is a number the box answers itself (the BBS numbers, the time service)", z);
        for (i = 0; i < 2; i++) {
            const char *port = i ? c->port2.line_number : c->line_number;
            if (port[0] && cfg_svc_number_begins(port, z))
                return kerr(msg, k, "%s is the number port %d answers, or begins it", z, i + 1);
        }
        for (i = 0; i < c->n_services; i++)
            if (cfg_svc_number_match(c->services[i].number, z))
                return kerr(msg, k, "%s is listed under [services]", z);
        if (c->fax_number[0] && cfg_svc_number_begins(c->fax_number, z))
            return kerr(msg, k, "%s is the fax number, or begins it", z);
        if (k == K_CALL_NUM2 && !strcmp(z, c->call_number[0]))
            return kerr(msg, k, "%s is port1_number too", z);
        return 0;
    }
    case K_CALL_ALSO1:
    case K_CALL_ALSO2: {
        const int p = k - K_CALL_ALSO1;
        for (i = 0; i < CFG_ALSO_MAX; i++) {
            const char *z = c->call_also[p][i];
            const size_t n = strnlen(z, sizeof c->call_also[p][i]);
            if (!n) continue;
            if (n < CFG_CALL_NUMBER_MIN || n > CFG_SVC_NUMBER_MAX || !all_digits(z, n) || (i && !z[-(int)sizeof c->call_also[p][i]]))
                return kerr(msg, k, "2 to 15 digits each");
            for (j = 0; j < 2; j++)
                if (!strcmp(z, c->call_number[j])) return kerr(msg, k, "%s is port%d_number", z, j + 1);
            for (j = 0; j < p * CFG_ALSO_MAX + i; j++)
                if (!strcmp(z, c->call_also[j / CFG_ALSO_MAX][j % CFG_ALSO_MAX])) return kerr(msg, k, j / CFG_ALSO_MAX < p ? "%s is in port1_also too" : "%s is listed twice", z);
        }
        return 0;
    }
    case K_CALL_FROM:
        if (!memchr(c->call_from, '\0', sizeof c->call_from) || !all_digits(c->call_from, strlen(c->call_from)))
            return kerr(msg, k, "digits only");
        return 0;
    case K_CALL_NAME:
        if (!printable(c->call_name, sizeof c->call_name)) return kerr(msg, k, "printable ASCII only");
        return 0;
    case K_TIME_ZONE:
        if (!memchr(c->time_zone, '\0', sizeof c->time_zone) || !zone_ok(c->time_zone))
            return kerr(msg, k, "not a rule such as CET-1CEST,M3.5.0,M10.5.0/3");
        return 0;
    case K_NTP_SERVER1: case K_NTP_SERVER2: {
        const char *h = c->ntp_server[k - K_NTP_SERVER1];
        if (!memchr(h, '\0', sizeof c->ntp_server[0])) return kerr(msg, k, "server name too long");
        return check_host(h, k, msg); }
    default:        /* ppp_peer2 (with port 2, in validate), realm and tunnel_secret (with lns) */
        return 0;
    }
}

/* 0 if key k of *c passes its check. o = 0, or K2_OFF when the [modem]
 * and [line] fields of *c hold port 2's values (the messages then name
 * [modem2] and [line2]). */
static int check_key(const cfg_t *c, int k, int o, char *msg)
{
    const cfg_key_t *d = &cfg_keys[k];
    const void *f = (const char *)c + d->off;
    if (d->type & C_OWN) return check_own(c, k, o, msg);
    switch (d->type) {
    case T_INT:    return rng(msg, k + o, *(const int *)f, d->lo, d->hi);
    case T_ENUM:   return en(msg, k + o, *(const int *)f, cfg_enums[d->lo].count);
    case T_IP:     return host(msg, k + o, *(const uint32_t *)f);
    case T_IPNONE: return *(const uint32_t *)f && host(msg, k + o, *(const uint32_t *)f);
    case T_OPT:    /* all of them at once, blamed on the first */
        return k == K_OPT && (c->opts & ~CFG_OPT_ALL) ? kerr(msg, k + o, "unknown switch bits") : 0;
    default:       return check_own(c, k, o, msg);
    }
}

/* keys a..b in their order, *k1 the one being checked */
static int check_keys(const cfg_t *c, int a, int b, int o, char *msg, int *k1)
{
    int k;
    for (k = a; k <= b; k++) {
        *k1 = k + o;
        if (check_key(c, k, o, msg)) return -1;
    }
    return 0;
}

/* A number listed for a port's serial port, in use, is nobody else's (o as
 * for modem_rules; the other port's settings are in c->port2). A pattern may
 * cover such numbers: they go before it. */
static int serial_clash(const cfg_t *c, int o, char *msg, int *k1, int *k2)
{
    int i, j;
    if (!cfg_serial_listed(c)) return 0;
    *k1 = K_SERNUMS + o;
    for (i = 0; i < CFG_NUMS_MAX && c->serial_numbers[i][0]; i++) {
        const char *e = c->serial_numbers[i], *other = c->port2.line_number;
        if (e[0] == '_') continue;
        *k2 = -1;
        if (cfg_svc_number_taken(e))
            return kerr(msg, *k1, "%s is a number the box answers itself (the BBS numbers, the time service)", e);
        *k2 = K_FAX_NUMBER;
        if (c->fax_number[0] && cfg_svc_number_match(c->fax_number, e)) return kerr(msg, *k1, "%s is the number of [fax]", e);
        *k2 = K_NUMBER + (o ? 0 : K2_OFF);
        if (other[0] && cfg_svc_number_match(other, e) && !cfg_svc_number_match(c->line_number, e))
            return kerr(msg, *k1, "%s is the number of port %d", e, o ? 1 : 2);
        *k2 = K_SVC;
        for (j = 0; j < c->n_services; j++)
            if (cfg_svc_number_match(c->services[j].number, e)) return kerr(msg, *k1, "%s is listed under [services]", e);
    }
    *k2 = -1;
    return 0;
}

/* 0 if valid. Otherwise -1, the message in msg, and in *k1 / *k2 the keys
 * to blame (the parser reports the line of k1 if the file set it, else of
 * k2, else no line). */
static int validate(const cfg_t *c, char *msg, int *k1, int *k2)
{
    char ip[16], nm[16];
    uint32_t inv = ~c->lan_netmask;

    *k2 = -1;
    /* [network], [ppp], port 1's [modem] and [line], [status], [log],
     * the users and [services] */
    if (check_keys(c, K_LAN, K_SVC, 0, msg, k1)) return -1;

    /* rules across fields */
    if (c->ppp_peer == c->ppp_local) {
        *k1 = K_PPP_PEER; *k2 = K_PPP_LOCAL;
        return kerr(msg, K_PPP_PEER, "%s is the same as ppp_local", ipstr(c->ppp_peer, ip));
    }
    if (!c->lan_dhcp) {
        *k1 = K_ADDRESS; *k2 = K_NETMASK;
        if ((c->lan_addr & inv) == 0)
            return kerr(msg, K_ADDRESS, "%s is the network address of %s",
                        ipstr(c->lan_addr, ip), ipstr(c->lan_netmask, nm));
        if ((c->lan_addr & inv) == inv)
            return kerr(msg, K_ADDRESS, "%s is the broadcast address of %s",
                        ipstr(c->lan_addr, ip), ipstr(c->lan_netmask, nm));
        *k2 = K_LAN;
        if (c->lan_addr == c->ppp_peer)
            return kerr(msg, K_ADDRESS, "%s is the same as ppp_peer", ipstr(c->lan_addr, ip));
        if (c->lan_addr == c->ppp_local)
            return kerr(msg, K_ADDRESS, "%s is the same as ppp_local", ipstr(c->lan_addr, ip));
        if (c->lan_gateway) {
            *k1 = K_GATEWAY; *k2 = K_ADDRESS;
            if (c->lan_gateway == c->lan_addr)
                return kerr(msg, K_GATEWAY, "%s is the same as address", ipstr(c->lan_gateway, ip));
            if ((c->lan_gateway ^ c->lan_addr) & c->lan_netmask)
                return kerr(msg, K_GATEWAY, "%s is not in the network of address %s",
                            ipstr(c->lan_gateway, ip), ipstr(c->lan_addr, nm));
        }
    }
    /* with RADIUS on, the users may all be the server's */
    if (c->auth != CFG_AUTH_NONE && c->n_users == 0 && !c->radius_on) {
        *k1 = K_AUTH; *k2 = K_USER;
        return kerr(msg, K_AUTH, "%s needs at least one user", cfg_n_auth[c->auth]);
    }
    if (c->mppe == CFG_MPPE_REQUIRED) {
        /* the keys come from an MS-CHAP login with the NT response */
        *k1 = K_MPPE; *k2 = K_AUTH;
        if (c->auth == CFG_AUTH_NONE) return kerr(msg, K_MPPE, "required needs auth = login");
        *k2 = K_LOGINS;
        if (!(c->logins & (CFG_LOGIN_MSCHAPV2 | CFG_LOGIN_MSCHAPV1)))
            return kerr(msg, K_MPPE, "required needs MS-CHAP v2 or MS-CHAP v1 under logins");
        *k2 = K_MSCHAP1LM;
        if (c->mschap1_lm_ok) return kerr(msg, K_MPPE, "required cannot go with mschap1_lm_ok, which makes no keys");
        *k2 = -1;
    }
    if (modem_rules(c, 0, msg, k1, k2)) return -1;

    /* the dial-out modem */
    if (check_keys(c, K_DO_RAW, K_DO_RFC2217, 0, msg, k1)) return -1;
    if (c->do_raw_port && c->do_raw_port == c->do_rfc2217_port) {
        *k1 = K_DO_RAW; *k2 = K_DO_RFC2217;
        return kerr(msg, K_DO_RAW, "%d is rfc2217_port too", c->do_raw_port);
    }
    if (c->do_raw_port && c->do_raw_port == c->status_port) {
        *k1 = K_DO_RAW; *k2 = K_PORT;
        return kerr(msg, K_DO_RAW, "%d is the status port", c->do_raw_port);
    }
    if (c->do_rfc2217_port && c->do_rfc2217_port == c->status_port) {
        *k1 = K_DO_RFC2217; *k2 = K_PORT;
        return kerr(msg, K_DO_RFC2217, "%d is the status port", c->do_rfc2217_port);
    }
    *k2 = -1;

    /* the RADIUS server: an address and a secret before it is on */
    if (check_keys(c, K_RAD_ON, K_RAD_ACCTEVERY, 0, msg, k1)) return -1;
    if (c->radius_on && !c->radius_addr) {
        *k1 = K_RAD_SERVER; *k2 = K_RAD_ON;
        return kerr(msg, K_RAD_SERVER, "needed with enabled = on");
    }
    if (c->radius_on && !c->radius_secret[0]) {
        *k1 = K_RAD_SECRET; *k2 = K_RAD_ON;
        return kerr(msg, K_RAD_SECRET, "needed with enabled = on");
    }
    *k2 = -1;

    if (check_keys(c, K_DIAG_FULL, K_NTP_SERVE, 0, msg, k1)) return -1;

    /* port 2 */
    {
        cfg_t two;
        int i, j;
        cfg_for_port(c, 1, &two);
        *k2 = -1;
        if (check_keys(&two, K_MODS, K_SERNUMS, K2_OFF, msg, k1)) return -1;
        if (modem_rules(&two, K2_OFF, msg, k1, k2)) return -1;
        /* x2 and k56 may be on for both ports: the daemon serves only one heavy
         * call at a time (srv.c, the shared heavy slot), so no config rule
         * limits it. */
        /* a phone port's TCP port is nobody else's */
        for (i = 0; i < 2; i++) {
            const struct { int port, key; } other[] = {
                { c->status_port, K_PORT }, { c->do_raw_port, K_DO_RAW }, { c->do_rfc2217_port, K_DO_RFC2217 },
                { i ? c->serial_port : 0, K_SERIAL }
            };
            int v = i ? two.serial_port : c->serial_port;
            for (j = 0; v && j < (int)(sizeof other / sizeof other[0]); j++) {
                if (v != other[j].port) continue;
                *k1 = K_SERIAL + (i ? K2_OFF : 0); *k2 = other[j].key;
                return kerr(msg, *k1, "%d is [%s] %s too", v, cfg_key_sec(*k2), cfg_keys[*k2].name);
            }
        }
        if (serial_clash(c, 0, msg, k1, k2) || serial_clash(&two, K2_OFF, msg, k1, k2)) return -1;
        *k1 = K_PPP_PEER2; *k2 = -1;
        if (host(msg, K_PPP_PEER2, two.ppp_peer)) return -1;
        *k2 = K_PPP_LOCAL;
        if (two.ppp_peer == c->ppp_local)
            return kerr(msg, K_PPP_PEER2, "%s is the same as ppp_local", ipstr(two.ppp_peer, ip));
        *k2 = K_PPP_PEER;
        if (two.ppp_peer == c->ppp_peer)
            return kerr(msg, K_PPP_PEER2, "%s is the same as ppp_peer", ipstr(two.ppp_peer, ip));
        if (!c->lan_dhcp && c->lan_addr == two.ppp_peer) {
            *k1 = K_ADDRESS; *k2 = K_PPP_PEER2;
            return kerr(msg, K_ADDRESS, "%s is the same as ppp_peer2", ipstr(c->lan_addr, ip));
        }
    }
    return 0;
}

int cfg_validate(const cfg_t *c, char *err, size_t errsz)
{
    char msg[MSG_MAX];
    int k1, k2;
    if (validate(c, msg, &k1, &k2) == 0) {
        if (errsz) err[0] = '\0';
        return CFG_OK;
    }
    if (errsz) snprintf(err, errsz, "%s", msg);
    return CFG_ERR;
}

/* ---- value syntax -------------------------------------------------------- */

/* plain decimal, optional '-', no leading zeros, at most 9 digits */
static int get_int(const char *v, long *out)
{
    const char *p = v;
    long n = 0;
    int neg = 0, digits = 0;
    if (*p == '-') { neg = 1; p++; }
    if (p[0] == '0' && p[1] != '\0') return -1;
    while (*p >= '0' && *p <= '9') {
        if (++digits > 9) return -1;
        n = n * 10 + (*p++ - '0');
    }
    if (digits == 0 || *p != '\0') return -1;
    *out = neg ? -n : n;
    return 0;
}

/* dotted quad, each part 0..255 without leading zeros */
static int get_ip(const char *v, uint32_t *out)
{
    const char *p = v;
    uint32_t a = 0;
    int i;
    for (i = 0; i < 4; i++) {
        unsigned n = 0;
        int digits = 0;
        if (p[0] == '0' && p[1] >= '0' && p[1] <= '9') return -1;
        while (*p >= '0' && *p <= '9') {
            if (++digits > 3) return -1;
            n = n * 10u + (unsigned)(*p++ - '0');
        }
        if (digits == 0 || n > 255u) return -1;
        if (*p++ != (i < 3 ? '.' : '\0')) return -1;
        a = (a << 8) | n;
    }
    *out = a;
    return 0;
}

/* index of the n-octet word v in names[0..count), or -1 */
static int pick(const char *v, size_t n, const char *const *names, int count)
{
    int i;
    for (i = 0; i < count; i++)
        if (strlen(names[i]) == n && memcmp(names[i], v, n) == 0) return i;
    return -1;
}

/* One bare or quoted word from *pp into out (NUL terminated, at most max
 * octets). Returns 0, or -1 with *why set to what is wrong ("long" when
 * the word exceeds max). *quoted tells which form it was. */
static int get_word(const char **pp, char *out, size_t max, int *quoted, const char **why,
                    char *esc)
{
    const char *p = *pp;
    size_t n = 0;
    int ch;

    *quoted = (*p == '"');
    if (*quoted) {
        p++;
        for (;;) {
            if (*p == '\0') { *why = "unterminated quoted string"; return -1; }
            if (*p == '"') { p++; break; }
            ch = (unsigned char)*p++;
            if (ch == '\\') {
                if (*p == '\\' || *p == '"') {
                    ch = *p++;
                } else if (*p == 'x') {
                    int hi = cfg_hexval(p[1]);
                    int lo = hi < 0 ? -1 : cfg_hexval(p[2]);
                    if (lo < 0 || (hi == 0 && lo == 0)) {
                        *why = "bad \\x escape (two hex digits, not 00)";
                        return -1;
                    }
                    ch = hi * 16 + lo;
                    p += 3;
                } else {
                    *esc = *p ? *p : ' ';
                    *why = "unknown escape";
                    return -1;
                }
            }
            if (n >= max) { *why = "long"; return -1; }
            out[n++] = (char)ch;
        }
        if (*p != '\0' && !cfg_is_blank(*p)) { *why = "missing blank after closing quote"; return -1; }
    } else {
        while (*p != '\0' && !cfg_is_blank(*p)) {
            if (*p == '"' || *p == '\\') {
                *why = "quote or backslash in a bare word (use a quoted string)";
                return -1;
            }
            if (n >= max) { *why = "long"; return -1; }
            out[n++] = *p++;
        }
    }
    out[n] = '\0';
    *pp = p;
    return 0;
}

/* ---- parser -------------------------------------------------------------- */

typedef struct {
    int line_of[K_COUNT];               /* line that set each key, 0 = none */
    int user_line[CFG_MAX_USERS];
    int old_archive;                    /* [network] archive = on */
    int old_pap;                        /* [ppp] auth = pap */
    int old_comp;                       /* [ppp] compression */
    cfg_t two;                          /* [modem2] and [line2] are read into the
                                           [modem] and [line] fields of this one */
} pctx_t;

/* the message for a get_word failure on the word called `what` */
static int word_err(char *msg, int k, const char *what, int max, const char *why, char esc)
{
    if (strcmp(why, "long") == 0)
        return kerr(msg, k, "%s is longer than %d octets", what, max);
    if (strcmp(why, "unknown escape") == 0)
        return kerr(msg, k, "unknown escape \\%c (use \\\" \\\\ or \\xHH)", esc);
    return kerr(msg, k, "%s", why);
}

static int set_user(cfg_t *c, pctx_t *px, int line, const char *v, char *msg)
{
    cfg_user_t u;
    const char *p = v, *why = "";
    char esc = ' ', sn[41];
    int quoted, i;

    memset(&u, 0, sizeof u);
    if (get_word(&p, u.name, CFG_NAME_MAX, &quoted, &why, &esc))
        return word_err(msg, K_USER, "name", CFG_NAME_MAX, why, esc);
    if (u.name[0] == '\0') return kerr(msg, K_USER, "empty name");
    while (cfg_is_blank(*p)) p++;
    if (*p == '\0') return kerr(msg, K_USER, "missing secret (user = NAME SECRET)");
    if (get_word(&p, u.secret, CFG_SECRET_MAX, &quoted, &why, &esc))
        return word_err(msg, K_USER, "secret", CFG_SECRET_MAX, why, esc);
    if (!quoted && strcmp(u.secret, "<redacted>") == 0)
        return kerr(msg, K_USER, "secret is <redacted>: this is a redacted dump, not a config file");
    while (cfg_is_blank(*p)) p++;
    if (strncmp(p, "callback=", 9) == 0) {
        size_t n = strcspn(p += 9, " \t");
        for (i = 0; i < CFG_BACK_COUNT && (strlen(cfg_n_back[i]) != n || memcmp(p, cfg_n_back[i], n)); i++) { }
        if (i == CFG_BACK_COUNT) return kerr(msg, K_USER, "callback: off, optional or required");
        u.back = (uint8_t)i; p += n;
        while (cfg_is_blank(*p)) p++;
    }
    if (strncmp(p, "links=", 6) == 0) {
        if ((p[6] != '1' && p[6] != '2') || (p[7] && !cfg_is_blank(p[7]))) return kerr(msg, K_USER, "links: 1 or 2");
        u.two_links = p[6] == '2';
        for (p += 7; cfg_is_blank(*p); ) p++;
    }
    if (*p != '\0') return kerr(msg, K_USER, "unexpected text after the secret");
    for (i = 0; i < c->n_users; i++)
        if (strcmp(c->users[i].name, u.name) == 0)
            return kerr(msg, K_USER, "name '%s' already defined on line %d",
                        cfg_safe(u.name, sn), px->user_line[i]);
    if (c->n_users >= CFG_MAX_USERS)
        return kerr(msg, K_USER, "more than %d users", CFG_MAX_USERS);
    px->user_line[c->n_users] = line;
    c->users[c->n_users++] = u;
    return 0;
}

static int set_service(cfg_t *c, const char *v, char *msg)
{
    cfg_service_t e; const char *why = "";
    if (cfg_route_parse(v, strlen(v), &e, &why)) return kerr(msg, K_SVC, "%s (service = NUMBER HOST:PORT|- MODE NAME)", why);
    if (c->n_services >= CFG_MAX_SERVICES) return kerr(msg, K_SVC, "more than %d services", CFG_MAX_SERVICES);
    c->services[c->n_services++] = e;
    return 0;
}

/* one word like a user secret into field (the admin password, the RADIUS
 * secret; `what` names it in messages); nothing at all is the empty one */
static int set_password(char *field, int k, const char *what, const char *v, char *msg)
{
    char pw[CFG_SECRET_MAX + 1];
    const char *p = v, *why = "";
    char esc = ' ';
    int quoted;

    memset(pw, 0, sizeof pw);
    if (get_word(&p, pw, CFG_SECRET_MAX, &quoted, &why, &esc))
        return word_err(msg, k, what, CFG_SECRET_MAX, why, esc);
    if (!quoted && strcmp(pw, "<redacted>") == 0)
        return kerr(msg, k, "%s is <redacted>: this is a redacted dump, not a config file", what);
    while (cfg_is_blank(*p)) p++;
    if (*p != '\0') return kerr(msg, k, "unexpected text after the %s", what);
    memcpy(field, pw, sizeof pw);
    return 0;
}

/* one word of [diag] or [fax] (a URL, a header, a number) into field[max + 1];
 * what it may hold is checked with the rest (validate) */
static int set_diag_word(char *field, size_t max, int k, const char *what, const char *v, char *msg)
{
    char u[CFG_DIAG_URL_MAX + 1];
    const char *p = v, *why = "";
    char esc = ' ';
    int quoted;

    memset(u, 0, sizeof u);
    if (get_word(&p, u, max, &quoted, &why, &esc))
        return word_err(msg, k, what, (int)max, why, esc);
    while (cfg_is_blank(*p)) p++;
    if (*p != '\0') return kerr(msg, k, "unexpected text after the %s", what);
    memcpy(field, u, max + 1);
    return 0;
}

static int set_number(cfg_t *c, int k, const char *v, char *msg)
{
    memset(c->line_number, 0, sizeof c->line_number);
    if (strcmp(v, "any") == 0) return 0;
    if (!number_ok(v))
        return kerr(msg, k, "'%.40s' is not 1..%d characters from 0-9 * # or the word any",
                    v, CFG_NUMBER_MAX);
    strcpy(c->line_number, v);
    return 0;
}

/* names with commas between them: bit i for names[i] */
static int set_list(unsigned *field, int k, const char *v, const char *const *names, int count, const char *list, char *msg)
{
    unsigned mask = 0;
    const char *p = v;
    for (;;) {
        const char *b, *e;
        int m;
        while (cfg_is_blank(*p)) p++;
        b = p;
        while (*p != '\0' && *p != ',') p++;
        e = p;
        while (e > b && cfg_is_blank(e[-1])) e--;
        if (e == b) return kerr(msg, k, "empty list item");
        m = pick(b, (size_t)(e - b), names, count);
        if (m < 0)
            return kerr(msg, k, "'%.*s' is not one of: %s",
                        (int)(e - b > 40 ? 40 : e - b), b, list);
        if (mask & (1u << m)) return kerr(msg, k, "'%s' is listed twice", names[m]);
        mask |= 1u << m;
        if (*p == '\0') break;
        p++;
    }
    *field = mask;
    return 0;
}

static int set_enum(int *field, int k, const char *v, const char *const *names, int count,
                    const char *list, char *msg)
{
    int i = pick(v, strlen(v), names, count);
    if (i < 0) return kerr(msg, k, "'%.40s' is not one of: %s", v, list);
    *field = i;
    return 0;
}

static int set_int(int *field, int k, const char *v, char *msg)
{
    long n;
    if (get_int(v, &n)) return kerr(msg, k, "'%.40s' is not a number", v);
    *field = (int)n;
    return 0;
}

static const char *const n_wtv[] = { "redialed", "hacktv", "zefie" };
int cfg_webtv_usable(uint32_t a)
{
    return (a >> 24) != 0 && (a >> 24) != 127 && a < 0xE0000000u
           && a != 0x0A000001u && a != 0x0A000002u && a != 0x0A008001u && a != 0x0A000181u;
}
const char *cfg_webtv_name(int server)
{
    static const char *const t[] = { "WebTV Redialed", "HackTV Public Minisrv", "ZefieTV", "Other" };
    return server >= 0 && server < CFG_WTV_COUNT ? t[server] : "?";
}
uint32_t cfg_webtv_fixed(const cfg_t *c)
{
    switch (c->webtv_server) {
    case CFG_WTV_HACKTV: return CFG_WTV_HACKTV_ADDR;
    case CFG_WTV_ZEFIE:  return CFG_WTV_ZEFIE_ADDR;
    case CFG_WTV_OTHER:  return c->webtv_addr;
    default:             return 0;
    }
}
static int set_wtv(cfg_t *c, int k, const char *v, char *msg)
{
    uint32_t a; int i;
    for (i = 0; i < 3; i++) if (strcmp(v, n_wtv[i]) == 0) { c->webtv_server = i; c->webtv_addr = 0; return 0; }
    if (get_ip(v, &a)) return kerr(msg, k, "'%.40s' is not one of: redialed, hacktv, zefie, or an IPv4 address", v);
    if (!cfg_webtv_usable(a)) return kerr(msg, k, "%.40s cannot be a server", v);
    c->webtv_server = CFG_WTV_OTHER; c->webtv_addr = a;
    return 0;
}

int cfg_parse_nets(const char *v, cfg_net_t out[CFG_NETS_MAX], char why[CFG_NETS_WHY])
{
    cfg_net_t list[CFG_NETS_MAX];
    int n = 0;
    memset(list, 0, sizeof list);
    v += strspn(v, " \t");
    if (!strncmp(v, "none", 4) && !v[4 + strspn(v + 4, " \t")]) v += strlen(v);
    for (;;) {
        char t[20], sv[41], e[41], *slash;
        size_t len;
        uint32_t a, m = 0xFFFFFFFFu;
        v += strspn(v, ", \t");
        if (!*v) break;
        len = strcspn(v, ", \t");
        snprintf(e, sizeof e, "%.*s", (int)(len > 40 ? 40 : len), v);
        cfg_safe(e, sv);
        if (n == CFG_NETS_MAX) { snprintf(why, CFG_NETS_WHY, "'%s' is one too many: %d entries at most", sv, CFG_NETS_MAX); return -1; }
        snprintf(t, sizeof t, "%.*s", (int)(len < sizeof t ? len : sizeof t - 1), v);
        if ((slash = strchr(t, '/')) != NULL) {
            const char *p = slash + 1;
            size_t d = strspn(p, "0123456789");
            int bits = d && d <= 2 && !p[d] && p[0] != '0' ? atoi(p) : 0;
            if (bits < 1 || bits > 32) { snprintf(why, CFG_NETS_WHY, "'%s' is not a subnet: the prefix is /1 to /32", sv); return -1; }
            m <<= 32 - bits;
            *slash = '\0';
        }
        if (len >= sizeof t || get_ip(t, &a) || !host_ok(a) || !host_ok(a & m)) {
            snprintf(why, CFG_NETS_WHY, "'%s' is not an IP address or subnet", sv);
            return -1;
        }
        list[n].addr = a & m; list[n++].mask = m;
        v += len;
    }
    memcpy(out, list, sizeof list);
    return 0;
}

int cfg_nets_have(const cfg_net_t nets[CFG_NETS_MAX], uint32_t a)
{
    int i;
    for (i = 0; i < CFG_NETS_MAX && nets[i].mask; i++) if ((a & nets[i].mask) == nets[i].addr) return 1;
    return 0;
}

void cfg_put_net(sbuf_t *s, const cfg_net_t *n)
{
    int bits = 0;
    while (bits < 32 && n->mask << bits) bits++;
    sb_ip(s, n->addr);
    if (bits < 32) { sb_putc(s, '/'); sb_u64(s, (uint64_t)bits); }
}

void cfg_put_nets(sbuf_t *s, const cfg_net_t nets[CFG_NETS_MAX])
{
    int i;
    for (i = 0; i < CFG_NETS_MAX && nets[i].mask; i++) { if (i) sb_puts(s, ", "); cfg_put_net(s, &nets[i]); }
}

int cfg_parse_numbers(const char *v, char out[CFG_NUMS_MAX][CFG_SVC_NUMBER_MAX + 1], char why[CFG_NUMS_WHY])
{
    char list[CFG_NUMS_MAX][CFG_SVC_NUMBER_MAX + 1];
    int i, n = 0;
    memset(list, 0, sizeof list);
    v += strspn(v, " \t");
    if (!strncmp(v, "none", 4) && !v[4 + strspn(v + 4, " \t")]) v += strlen(v);
    for (;;) {
        char e[41], sv[41];
        size_t len, all;
        v += strspn(v, ", \t");
        if (!*v) break;
        len = all = strcspn(v, ",");
        while (cfg_is_blank(v[len - 1])) len--;     /* a blank inside is refused: "555 1234" is one number */
        snprintf(e, sizeof e, "%.*s", (int)(len > 40 ? 40 : len), v);
        cfg_safe(e, sv);
        if (n == CFG_NUMS_MAX) { snprintf(why, CFG_NUMS_WHY, "'%s' is one too many: %d entries at most", sv, CFG_NUMS_MAX); return -1; }
        if (take_number(v, len, 1, list[n])) { snprintf(why, CFG_NUMS_WHY, "'%s' is not 3 to 15 digits or a pattern", sv); return -1; }
        for (i = 0; i < n; i++)
            if (cfg_svc_number_match(list[i], list[n])) { snprintf(why, CFG_NUMS_WHY, "%s is listed twice", sv); return -1; }
        n++; v += all;
    }
    memcpy(out, list, sizeof list);
    return 0;
}

void cfg_put_numbers(sbuf_t *s, const char (*nums)[CFG_SVC_NUMBER_MAX + 1])
{
    int i;
    for (i = 0; i < CFG_NUMS_MAX && nums[i][0]; i++) { if (i) sb_puts(s, ", "); sb_html(s, nums[i], sizeof nums[i], 0); }
}

int cfg_parse_also(const char *v, char out[CFG_ALSO_MAX][CFG_SVC_NUMBER_MAX + 1], char why[CFG_NUMS_WHY])
{
    char list[CFG_ALSO_MAX][CFG_SVC_NUMBER_MAX + 1];
    int i = 0, n = 0;
    memset(list, 0, sizeof list);
    for (;; v++) {
        const int first = !n;
        if (*v == ',' || !*v) { i += n > 0; n = 0; if (!*v) break; }
        else if (strchr(" \t-.()", *v) || (*v == '+' && first)) continue;
        else if (*v < '0' || *v > '9' || n == CFG_SVC_NUMBER_MAX) { snprintf(why, CFG_NUMS_WHY, "2 to 15 digits each"); return -1; }
        else if (i < CFG_ALSO_MAX) list[i][n++] = *v;
        if (i >= CFG_ALSO_MAX && *v != ',') { snprintf(why, CFG_NUMS_WHY, "%d numbers at most", CFG_ALSO_MAX); return -1; }
    }
    memcpy(out, list, sizeof list);
    return 0;
}

void cfg_put_also(sbuf_t *s, const char (*nums)[CFG_SVC_NUMBER_MAX + 1])
{
    int i;
    for (i = 0; i < CFG_ALSO_MAX && nums[i][0]; i++) { if (i) sb_puts(s, ", "); sb_html(s, nums[i], sizeof nums[i], 0); }
}

int cfg_parse_ip(const char *v, uint32_t *out)
{
    return get_ip(v, out) ? -1 : 0;
}

static int set_ip(uint32_t *field, int k, const char *v, int none_ok, char *msg)
{
    uint32_t a;
    if (none_ok && strcmp(v, "none") == 0) { *field = 0; return 0; }
    if (get_ip(v, &a)) return kerr(msg, k, "'%.40s' is not an IPv4 address", v);
    /* 0 in the struct means "none", so a literal 0.0.0.0 must fail here */
    if (none_ok && host(msg, k, a)) return -1;
    *field = a;
    return 0;
}

/* the keys of type T_OWN (see set_value) */
static int set_own(cfg_t *c, pctx_t *px, int k, int mk, int line, const char *v, char *msg)
{
    switch (k) {
    case K_PPP_PEER2: return set_ip(&px->two.ppp_peer, mk, v, 0, msg);
    /* the switch for the whole box of older settings: see cfg_parse */
    case K_ARCHIVE:   return set_enum(&px->old_archive, mk, v, cfg_n_onoff, 2, l_onoff, msg);
    /* an older file's lines, read and set aside */
    case K_COMPRESSION: return set_enum(&px->old_comp, mk, v, cfg_n_onoff, 2, l_onoff, msg);
    case K_ENCRYPTION: case K_ENCRYPTION2: {
        int old = 0, r = set_enum(&old, mk, v, cfg_n_onoff, 2, l_onoff, msg);
        if (r == 0 && old) c->old_encryption = 1;     /* for the daemon to say so */
        return r; }
    case K_USER:      return set_user(c, px, line, v, msg);
    case K_REALM: return set_diag_word(c->realm, CFG_NAME_MAX, mk, "realm", v, msg);
    case K_TUNNEL: return set_password(c->tunnel_secret, mk, "secret", v, msg);
    case K_PROFILE: {
        int a[3] = {0}, j;
        cfg_profile_t *profile;
        for (j = 0; j < 3; j++) {
            size_t n = strspn(v, "0123456789");
            if (!n || n > 2 || !cfg_is_blank(v[n]))
                return kerr(msg, mk, "expected slot, modulation mask, rings and name");
            a[j] = v[0]-'0';
            if (n == 2) a[j] = 10*a[j] + v[1]-'0';
            v += n;
            while (cfg_is_blank(*v)) v++;
        }
        if (a[0] < 1 || a[0] > CFG_PROFILES) return kerr(msg, mk, "invalid profile number");
        profile = &c->profiles[a[0]-1];
        if (profile->name[0] || !*v || strlen(v) >= sizeof profile->name)
            return kerr(msg, mk, "expected a unique slot and a name up to 20 characters");
        profile->mods = a[1]; profile->rings = a[2];
        strcpy(profile->name, v);
        return 0;
    }
    case K_SVC:       return set_service(c, v, msg);
    case K_SVC_WTV:   return set_wtv(c, mk, v, msg);
    case K_MODS:      return set_list(&c->modulations, mk, v, n_mods, CFG_MOD_COUNT, l_mods, msg);
    case K_NUMBER:    return set_number(c, mk, v, msg);
    case K_SERALLOW: {
        char why[CFG_NETS_WHY];
        return cfg_parse_nets(v, c->serial_allow, why) ? kerr(msg, mk, "%s", why) : 0;
    }
    case K_SERNUMS: {
        char why[CFG_NUMS_WHY];
        return cfg_parse_numbers(v, c->serial_numbers, why) ? kerr(msg, mk, "%s", why) : 0;
    }
    case K_DCHOST:
        if (strlen(v) >= sizeof c->dc.host) return kerr(msg, mk, "server name too long");
        strcpy(c->dc.host, v);
        return 0;
    case K_ADMINPW:   return set_password(c->admin_password, mk, "password", v, msg);
    case K_RAD_SECRET: return set_password(c->radius_secret, mk, "secret", v, msg);
    case K_DIAG_URL:  return set_diag_word(c->diag_url, CFG_DIAG_URL_MAX, mk, "URL", v, msg);
    case K_DIAG_HDR:  return set_diag_word(c->diag_header, CFG_DIAG_HEADER_MAX, mk, "header name", v, msg);
    case K_DIAG_TOKEN: return set_password(c->diag_token, mk, "token", v, msg);
    case K_FAX_NUMBER: return set_diag_word(c->fax_number, CFG_SVC_NUMBER_MAX, mk, "number", v, msg);
    case K_FAX_ID:    return set_diag_word(c->fax_id, CFG_FAX_ID_MAX, mk, "identification", v, msg);
    case K_FAX_URL:   return set_diag_word(c->fax_post_url, CFG_DIAG_URL_MAX, mk, "URL", v, msg);
    case K_FAX_USER:  return set_password(c->fax_post_user, mk, "name", v, msg);
    case K_FAX_SECRET: return set_password(c->fax_post_secret, mk, "password", v, msg);
    case K_CALL_NUM1: return set_diag_word(c->call_number[0], CFG_SVC_NUMBER_MAX, mk, "number", v, msg);
    case K_CALL_NUM2: return set_diag_word(c->call_number[1], CFG_SVC_NUMBER_MAX, mk, "number", v, msg);
    case K_CALL_ALSO1: case K_CALL_ALSO2: {
        char why[CFG_NUMS_WHY];
        return cfg_parse_also(v, c->call_also[k - K_CALL_ALSO1], why) ? kerr(msg, mk, "%s", why) : 0;
    }
    case K_CALL_FROM: return set_diag_word(c->call_from, CFG_CALL_FROM_MAX, mk, "number", v, msg);
    case K_CALL_NAME: return set_diag_word(c->call_name, CFG_CALL_NAME_MAX, mk, "name", v, msg);
    case K_TIME_ZONE: return set_diag_word(c->time_zone, ZONE_MAX, mk, "rule", v, msg);
    case K_NTP_SERVER1: case K_NTP_SERVER2:
        return set_diag_word(c->ntp_server[k - K_NTP_SERVER1], CFG_SVC_HOST_MAX, mk, "name", v, msg);
    default:          return -1;
    }
}

/* k says which field, mk is the key the messages name (the same, but for
 * port 2) */
static int set_value(cfg_t *c, pctx_t *px, int k, int mk, int line, const char *v, char *msg)
{
    const cfg_key_t *d;
    void *f;
    if (k >= K_ROWS) return set_value(&px->two, px, k - K2_OFF, k, line, v, msg);
    if (k == K_AUTH && (!strcmp(v, "pap") || !strcmp(v, "chap"))) {
        /* the names of older files */
        c->auth = CFG_AUTH_LOGIN;
        px->old_pap = v[0] == 'p';
        return 0;
    }
    d = &cfg_keys[k];
    f = (char *)c + d->off;
    switch (d->type & T_MASK) {
    case T_LIST: {
        unsigned mask = 0;
        if (strcmp(v, "none") && set_list(&mask, mk, v, cfg_enums[d->lo].names, cfg_enums[d->lo].count, cfg_enums[d->lo].list, msg)) return -1;
        *(int *)f = (int)mask;
        return 0;
    }
    case T_INT:    return set_int(f, mk, v, msg);
    case T_ENUM:   return set_enum(f, mk, v, cfg_enums[d->lo].names, cfg_enums[d->lo].count, cfg_enums[d->lo].list, msg);
    case T_IP:     return set_ip(f, mk, v, 0, msg);
    case T_IPNONE: return set_ip(f, mk, v, 1, msg);
    case T_OPT: {
        int on = 0, r = set_enum(&on, mk, v, cfg_n_onoff, 2, l_onoff, msg);
        if (r == 0) c->opts = on ? c->opts | CFG_OPT(k - K_OPT) : c->opts & ~CFG_OPT(k - K_OPT);
        return r;
    }
    default:       return set_own(c, px, k, mk, line, v, msg);
    }
}

/* "name:line: msg" (line 0: "name: msg"); long names keep their tail */
static void report(char *err, size_t errsz, const char *name, int line, const char *msg)
{
    size_t nl = strlen(name);
    if (!errsz) return;
    if (nl > 60) name += nl - 60;
    if (line > 0) snprintf(err, errsz, "%s:%d: %s", name, line, msg);
    else snprintf(err, errsz, "%s: %s", name, msg);
}

/* trim blanks at both ends of [b, e); returns the new start, NUL at the end */
static char *trim(char *b, char *e)
{
    while (b < e && cfg_is_blank(*b)) b++;
    while (e > b && cfg_is_blank(e[-1])) e--;
    *e = '\0';
    return b;
}

/* parse one line (already checked for length and bytes, NUL terminated) */
static int do_line(cfg_t *c, pctx_t *px, int *sec, int lineno, char *line, char *msg)
{
    char *l = trim(line, line + strlen(line));
    char *eq, *key, *val;
    size_t n = strlen(l);
    int k, ps;

    if (*l == '\0' || *l == '#' || *l == ';') return 0;
    if (*l == '[') {
        if (l[n - 1] != ']' || memchr(l, ']', n) != l + n - 1) {
            snprintf(msg, MSG_MAX, "section header: missing ] at the end of the line");
            return -1;
        }
        key = trim(l + 1, l + n - 1);
        *sec = pick(key, strlen(key), sec_names, S_COUNT);
        if (*sec < 0) {
            snprintf(msg, MSG_MAX, "unknown section [%.16s] (sections: network ppp modem modem2"
                     " line line2 status log system services dialout radius)", key);
            return -1;
        }
        return 0;
    }
    eq = strchr(l, '=');
    if (!eq) { snprintf(msg, MSG_MAX, "expected key = value, got '%.40s'", l); return -1; }
    val = trim(eq + 1, l + n);
    key = trim(l, eq);
    if (*key == '\0') { snprintf(msg, MSG_MAX, "missing key before ="); return -1; }
    if (*sec < 0) {
        snprintf(msg, MSG_MAX, "key '%.40s' outside any [section]", key);
        return -1;
    }
    ps = *sec == S_MODEM2 ? S_MODEM : *sec == S_LINE2 ? S_LINE : *sec;     /* port 2's keys are port 1's */
    for (k = 0; k < K_ROWS; k++)
        if (cfg_keys[k].sec == ps && strcmp(cfg_keys[k].name, key) == 0) break;
    if (k == K_ROWS) {
        snprintf(msg, MSG_MAX, "unknown key '%.40s' in [%s]", key, sec_names[*sec]);
        return -1;
    }
    if (ps != *sec) k += K2_OFF;
    if (k != K_USER && k != K_SVC && k != K_PROFILE && px->line_of[k]) {
        snprintf(msg, MSG_MAX, "duplicate key '%s' (first set on line %d)", key, px->line_of[k]);
        return -1;
    }
    if (*val == '\0' && k != K_ADMINPW && k != K_RAD_SECRET) return kerr(msg, k, "missing value");
    if (set_value(c, px, k, k, lineno, val, msg)) return -1;
    if (!px->line_of[k]) px->line_of[k] = lineno;
    return 0;
}

int cfg_parse(cfg_t *c, const char *name, const char *text, size_t len,
              char *err, size_t errsz)
{
    pctx_t px;
    char line[CFG_LINE_MAX + 1], msg[MSG_MAX];
    size_t pos = 0;
    int sec = -1, lineno = 0, k1, k2;

    memset(&px, 0, sizeof px);
    cfg_default(c);
    cfg_for_port(c, 1, &px.two);
    if (errsz) err[0] = '\0';
    msg[0] = '\0';

    while (pos < len) {
        const char *l = text + pos;
        size_t ll = 0, i;
        while (pos + ll < len && l[ll] != '\n') ll++;
        pos += ll + (pos + ll < len ? 1u : 0u);
        lineno++;
        if (ll && l[ll - 1] == '\r') ll--;
        if (ll > CFG_LINE_MAX) {
            snprintf(msg, sizeof msg, "line is longer than %d characters", CFG_LINE_MAX);
            goto fail;
        }
        for (i = 0; i < ll; i++) {
            unsigned ch = (unsigned char)l[i];
            if (ch != '\t' && (ch < 0x20 || ch > 0x7e)) {
                snprintf(msg, sizeof msg, "invalid byte 0x%02x at column %d (printable ASCII only;"
                         " write other octets as \\xHH in a quoted string)", ch, (int)i + 1);
                goto fail;
            }
        }
        memcpy(line, l, ll);
        line[ll] = '\0';
        if (do_line(c, &px, &sec, lineno, line, msg)) goto fail;
    }

    /* Settings written before each port had a service of its own: archive
     * = on in [network] meant both ports. It still does, for a port whose
     * section does not say. */
    if (px.old_archive) {
        if (!px.line_of[K_SERVICE]) c->service = CFG_SERVICE_ARCHIVE;
        if (!px.line_of[K_SERVICE + K2_OFF]) px.two.service = CFG_SERVICE_ARCHIVE;
    }
    if (px.old_pap && !px.line_of[K_LOGINS]) c->logins |= CFG_LOGIN_PAP;
    if (px.line_of[K_COMPRESSION] && !px.old_comp) {
        if (!px.line_of[K_DEFLATE]) c->deflate = 0;
        if (!px.line_of[K_MPPC]) c->mppc = 0;
    }
    port_take(&c->port2, &px.two);
    if (validate(c, msg, &k1, &k2)) {
        lineno = px.line_of[k1];
        if (!lineno && k2 >= 0) lineno = px.line_of[k2];
        goto fail;
    }
    return CFG_OK;

fail:
    cfg_default(c);
    report(err, errsz, name, lineno, msg);
    return CFG_ERR;
}

int cfg_load(cfg_t *c, const char *path, char *err, size_t errsz)
{
    char text[CFG_FILE_MAX + 1], msg[MSG_MAX];
    size_t len = 0;
    int fd;

    cfg_default(c);
    if (errsz) err[0] = '\0';
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (errno == ENOENT || errno == ENOTDIR) return CFG_DEFAULTS;
        snprintf(msg, sizeof msg, "cannot open: %s", strerror(errno));
        report(err, errsz, path, 0, msg);
        return CFG_ERR;
    }
    while (len < sizeof text) {
        ssize_t r = read(fd, text + len, sizeof text - len);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            snprintf(msg, sizeof msg, "cannot read: %s", strerror(errno));
            close(fd);
            report(err, errsz, path, 0, msg);
            return CFG_ERR;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    close(fd);
    if (len > CFG_FILE_MAX) {
        snprintf(msg, sizeof msg, "file is larger than %d bytes", CFG_FILE_MAX);
        report(err, errsz, path, 0, msg);
        return CFG_ERR;
    }
    return cfg_parse(c, path, text, len, err, errsz);
}

/* ---- canonical writer ---------------------------------------------------- */

static void w_key(sbuf_t *s, int k)
{
    sb_puts(s, key_def(k)->name);
    sb_puts(s, " = ");
}

static void w_str(sbuf_t *s, int k, const char *v)
{
    w_key(s, k); sb_puts(s, v); sb_putc(s, '\n');
}

static void w_int(sbuf_t *s, int k, int v)
{
    w_key(s, k); sb_i32(s, v); sb_putc(s, '\n');
}

static void w_ip(sbuf_t *s, int k, uint32_t a, int none_ok)
{
    w_key(s, k);
    if (none_ok && a == 0) sb_puts(s, "none"); else sb_ip(s, a);
    sb_putc(s, '\n');
}

/* value name, or "?" for a field outside its range (cfg_validate refuses it) */
static const char *nm(const char *const *names, int count, int v)
{
    return (v >= 0 && v < count) ? names[v] : "?";
}

static void w_quoted(sbuf_t *s, const char *z, size_t max)
{
    size_t i;
    sb_putc(s, '"');
    for (i = 0; i < max && z[i]; i++) {
        unsigned ch = (unsigned char)z[i];
        if (ch == '"' || ch == '\\') { sb_putc(s, '\\'); sb_putc(s, (char)ch); }
        else if (ch < 0x20 || ch > 0x7e) { sb_puts(s, "\\x"); sb_hex2(s, ch); }
        else sb_putc(s, (char)ch);
    }
    sb_putc(s, '"');
}

/* set_list's names, and the end of the line */
static void w_list(sbuf_t *s, unsigned mask, const char *const *names, int count)
{
    int i, n = 0;
    for (i = 0; i < count; i++) {
        if (!(mask >> i & 1u)) continue;
        if (n++) sb_puts(s, ", ");
        sb_puts(s, names[i]);
    }
    sb_puts(s, n ? "\n" : "none\n");
}

static void w_text(sbuf_t *s, int k, const char *z, size_t max)
{
    w_key(s, k); w_quoted(s, z, max); sb_putc(s, '\n');
}

/* key k of *c by its row, o as for check_key (keys of type T_OWN are
 * written where they come) */
static void w_value(sbuf_t *s, const cfg_t *c, int k, int o)
{
    const cfg_key_t *d = &cfg_keys[k];
    const void *f = (const char *)c + d->off;
    switch (d->type & T_MASK) {
    case T_INT:    w_int(s, k + o, *(const int *)f); break;
    case T_ENUM:   w_str(s, k + o, nm(cfg_enums[d->lo].names, cfg_enums[d->lo].count, *(const int *)f)); break;
    case T_IP:     w_ip(s, k + o, *(const uint32_t *)f, 0); break;
    case T_IPNONE: w_ip(s, k + o, *(const uint32_t *)f, 1); break;
    case T_OPT:    w_str(s, k + o, nm(cfg_n_onoff, 2, CFG_ON(c, k - K_OPT))); break;
    case T_LIST:   w_key(s, k + o); w_list(s, (unsigned)*(const int *)f, cfg_enums[d->lo].names, cfg_enums[d->lo].count); break;
    default:       break;
    }
}

/* keys a..b in their order */
static void w_values(sbuf_t *s, const cfg_t *c, int a, int b, int o)
{
    int k;
    for (k = a; k <= b; k++) w_value(s, c, k, o);
}

/* [modem] and [line], or with o = K2_OFF and port 2's values in *c,
 * [modem2] and [line2] */
static void w_port(sbuf_t *s, const cfg_t *c, int o)
{
    int i;
    sb_puts(s, o ? "\n[modem2]\n" : "\n[modem]\n");
    w_key(s, K_MODS + o);
    w_list(s, c->modulations, n_mods, CFG_MOD_COUNT);
    w_values(s, c, K_MAXDOWN, K_V8, o);
    if (c->exact_mode) w_values(s, c, K_EXACT, K_EXACT, o);
    if (c->v34_precoding) w_values(s, c, K_V34PRE, K_V34PRE, o);
    w_values(s, c, K_RINGS, K_LAW, o);
    w_values(s, c, K_OPT, K_OPT_LAST, o);

    sb_puts(s, o ? "\n[line2]\n" : "\n[line]\n");
    w_key(s, K_NUMBER + o);
    if (c->line_number[0]) {
        for (i = 0; i < CFG_NUMBER_MAX && c->line_number[i]; i++) sb_putc(s, c->line_number[i]);
    } else {
        sb_puts(s, "any");
    }
    sb_putc(s, '\n');
    w_values(s, c, K_TONES, K_SERVICE, o);
    if (c->dc.server) w_value(s, c, K_DCSERVER, o);
    if (c->dc.host[0]) {
        w_key(s, K_DCHOST + o);
        for (i = 0; i < CFG_SVC_HOST_MAX && c->dc.host[i]; i++) sb_putc(s, c->dc.host[i]);
        sb_putc(s, '\n');
    }
    if (c->dc.port != CFG_DC_PORT) w_value(s, c, K_DCPORT, o);
    if (c->dc.prefixes) w_str(s, K_DCPREFIX + o, "on");
    w_values(s, c, K_DCNOW, K_SATMATCH, o);
    if (c->standby_voltage != CFG_STANDBY_V_MAX) w_value(s, c, K_STANDBYV, o);
    if (c->ring_cadence) w_value(s, c, K_CADENCE, o);
    if (c->ring_25hz) w_value(s, c, K_RINGHZ, o);
    if (c->cid_format != CFG_CID_REGION) w_value(s, c, K_CID, o);
    if (!c->cid_date) w_value(s, c, K_CIDDATE, o);
    if (c->serial_port) w_value(s, c, K_SERIAL, o);
    if (c->serial_allow[0].mask) { w_key(s, K_SERALLOW + o); cfg_put_nets(s, c->serial_allow); sb_putc(s, '\n'); }
    if (c->serial_numbers[0][0]) { w_key(s, K_SERNUMS + o); cfg_put_numbers(s, c->serial_numbers); sb_putc(s, '\n'); }
}

int cfg_write(const cfg_t *c, int with_secrets, char *buf, size_t cap)
{
    sbuf_t s;
    cfg_t two;
    int i, n;

    sb_init(&s, buf, cap);
    sb_puts(&s, with_secrets ? "# v90d configuration\n"
                             : "# v90d configuration, secrets redacted\n");
    sb_puts(&s, "\n[network]\n");
    w_values(&s, c, K_LAN, K_PPP_PEER, 0);
    w_ip(&s, K_PPP_PEER2, c->port2.ppp_peer, 0);
    w_values(&s, c, K_DNS1, K_IPV6, 0);
    if (c->wins[0]) w_value(&s, c, K_WINS1, 0);
    if (c->wins[1]) w_value(&s, c, K_WINS2, 0);

    sb_puts(&s, "\n[ppp]\n");
    w_values(&s, c, K_AUTH, K_MSCHAP1LM, 0);
    if (c->callback) w_value(&s, c, K_CALLBACK, 0);
    if (c->callback_wait != CFG_CALLBACK_WAIT_MIN) w_value(&s, c, K_CALLBACK_WAIT, 0);
    if (c->callback_number) w_value(&s, c, K_CALLBACK_NUMBER, 0);
    if (c->multilink) w_value(&s, c, K_MULTILINK, 0);
    n = c->n_users < 0 ? 0 : c->n_users > CFG_MAX_USERS ? CFG_MAX_USERS : c->n_users;
    for (i = 0; i < n; i++) {
        w_key(&s, K_USER);
        w_quoted(&s, c->users[i].name, sizeof c->users[i].name);
        sb_putc(&s, ' ');
        if (with_secrets) w_quoted(&s, c->users[i].secret, sizeof c->users[i].secret);
        else sb_puts(&s, "<redacted>");
        if (c->users[i].back > 0 && c->users[i].back < CFG_BACK_COUNT) { sb_puts(&s, " callback="); sb_puts(&s, cfg_n_back[c->users[i].back]); }
        if (c->users[i].two_links) sb_puts(&s, " links=2");
        sb_putc(&s, '\n');
    }

    w_port(&s, c, 0);
    cfg_for_port(c, 1, &two);
    w_port(&s, &two, K2_OFF);

    sb_puts(&s, "\n[status]\n");
    w_values(&s, c, K_LISTEN, K_PORT, 0);
    w_key(&s, K_ADMINPW);
    if (with_secrets || c->admin_password[0] == '\0')
        w_quoted(&s, c->admin_password, sizeof c->admin_password);
    else
        sb_puts(&s, "<redacted>");
    sb_putc(&s, '\n');

    sb_puts(&s, "\n[log]\n");
    w_value(&s, c, K_LEVEL, 0);

    sb_puts(&s, "\n[system]\n");
    w_value(&s, c, K_UPDATE_CHECK, 0);
    w_text(&s, K_TIME_ZONE, c->time_zone, sizeof c->time_zone);
    w_value(&s, c, K_NTP, 0);
    w_text(&s, K_NTP_SERVER1, c->ntp_server[0], sizeof c->ntp_server[0]);
    w_text(&s, K_NTP_SERVER2, c->ntp_server[1], sizeof c->ntp_server[1]);
    w_value(&s, c, K_NTP_SERVE, 0);

    sb_puts(&s, "\n[services]\n");
    w_values(&s, c, K_SVC_NETSTALGIA, K_SVC_MENU, 0);
    if (c->webtv_server == CFG_WTV_OTHER) w_ip(&s, K_SVC_WTV, c->webtv_addr, 0);
    else w_str(&s, K_SVC_WTV, nm(n_wtv, 3, c->webtv_server));
    if (c->realm[0]) w_str(&s, K_REALM, c->realm);
    if (c->lns) w_value(&s, c, K_LNS, 0);
    if (c->tunnel_secret[0]) {
        w_key(&s, K_TUNNEL);
        if (with_secrets) w_quoted(&s, c->tunnel_secret, sizeof c->tunnel_secret);
        else sb_puts(&s, "<redacted>");
        sb_putc(&s, '\n');
    }
    for (i = 0; i < CFG_PROFILES; i++) if (c->profiles[i].name[0]) {
        const cfg_profile_t *p = &c->profiles[i];
        w_key(&s, K_PROFILE); sb_u64(&s, i+1); sb_putc(&s, ' ');
        sb_u64(&s, p->mods); sb_putc(&s, ' '); sb_u64(&s, p->rings);
        sb_putc(&s, ' '); sb_puts(&s, p->name); sb_putc(&s, '\n');
    }
    n = c->n_services < 0 ? 0 : c->n_services > CFG_MAX_SERVICES ? CFG_MAX_SERVICES : c->n_services;
    for (i = 0; i < n; i++) {
        const cfg_service_t *e = &c->services[i];
        w_key(&s, K_SVC);
        sb_puts(&s, e->number);
        sb_putc(&s, ' ');
        if (e->mode <= CFG_SVC_TELNET) {
            sb_puts(&s, e->host); sb_putc(&s, ':'); sb_u64(&s, e->port);
        } else sb_putc(&s, '-');
        sb_putc(&s, ' '); sb_puts(&s, nm(cfg_modes, CFG_SVC_COUNT, e->mode));
        if (e->profile) { sb_putc(&s, '@'); sb_u64(&s, e->profile); }
        sb_putc(&s, ' ');
        sb_puts(&s, e->name); sb_putc(&s, '\n');
    }

    sb_puts(&s, "\n[dialout]\n");
    w_values(&s, c, K_DO_RAW, K_DO_RFC2217, 0);

    sb_puts(&s, "\n[radius]\n");
    w_values(&s, c, K_RAD_ON, K_RAD_PORT, 0);
    w_key(&s, K_RAD_SECRET);
    if (with_secrets || c->radius_secret[0] == '\0')
        w_quoted(&s, c->radius_secret, sizeof c->radius_secret);
    else
        sb_puts(&s, "<redacted>");
    sb_putc(&s, '\n');
    w_values(&s, c, K_RAD_TIMEOUT, K_RAD_ACCTEVERY, 0);

    sb_puts(&s, "\n[diag]\n");
    if (c->diag_full) w_str(&s, K_DIAG_FULL, "on");
    w_value(&s, c, K_DIAG_AUTO, 0);
    w_key(&s, K_DIAG_URL);
    w_quoted(&s, c->diag_url, sizeof c->diag_url);
    sb_putc(&s, '\n');
    w_key(&s, K_DIAG_HDR);
    w_quoted(&s, c->diag_header, sizeof c->diag_header);
    sb_putc(&s, '\n');
    w_key(&s, K_DIAG_TOKEN);
    if (with_secrets || c->diag_token[0] == '\0')
        w_quoted(&s, c->diag_token, sizeof c->diag_token);
    else
        sb_puts(&s, "<redacted>");
    sb_putc(&s, '\n');

    if (c->fax_number[0] || strcmp(c->fax_id, CFG_FAX_ID_DEF) || c->fax_max != 14400 || c->fax_post_url[0] || c->fax_post_user[0] || c->fax_post_secret[0] ||
        c->fax_post_delete || c->fax_keep || c->fax_pages != CFG_FAX_PAGES_MAX) {
        sb_puts(&s, "\n[fax]\n");
        w_key(&s, K_FAX_NUMBER);
        w_quoted(&s, c->fax_number, sizeof c->fax_number);
        sb_putc(&s, '\n');
        w_key(&s, K_FAX_ID);
        w_quoted(&s, c->fax_id, sizeof c->fax_id);
        sb_putc(&s, '\n');
        w_value(&s, c, K_FAX_MAX, 0);
        if (c->fax_post_url[0] || c->fax_post_user[0] || c->fax_post_secret[0]) {
            w_key(&s, K_FAX_URL);
            w_quoted(&s, c->fax_post_url, sizeof c->fax_post_url);
            sb_putc(&s, '\n');
            w_key(&s, K_FAX_USER);
            w_quoted(&s, c->fax_post_user, sizeof c->fax_post_user);
            sb_putc(&s, '\n');
            w_key(&s, K_FAX_SECRET);
            if (with_secrets || !c->fax_post_secret[0]) w_quoted(&s, c->fax_post_secret, sizeof c->fax_post_secret);
            else sb_puts(&s, "<redacted>");
            sb_putc(&s, '\n');
        }
        if (c->fax_post_delete) w_value(&s, c, K_FAX_DELETE, 0);
        if (c->fax_keep) w_value(&s, c, K_FAX_KEEP, 0);
        if (c->fax_pages != CFG_FAX_PAGES_MAX) w_value(&s, c, K_FAX_PAGES, 0);
    }

    if (c->call_on || c->call_number[0][0] || c->call_number[1][0] || c->call_rings != 6 || c->call_identity ||
        c->call_from[0] || c->call_name[0] || c->call_also[0][0][0] || c->call_also[1][0][0]) {
        sb_puts(&s, "\n[calling]\n");
        w_value(&s, c, K_CALL_ON, 0);
        w_text(&s, K_CALL_NUM1, c->call_number[0], sizeof c->call_number[0]);
        w_text(&s, K_CALL_NUM2, c->call_number[1], sizeof c->call_number[1]);
        for (i = 0; i < 2; i++) if (c->call_also[i][0][0]) { w_key(&s, K_CALL_ALSO1 + i); cfg_put_also(&s, c->call_also[i]); sb_putc(&s, '\n'); }
        w_values(&s, c, K_CALL_RINGS, K_CALL_IDENT, 0);
        w_text(&s, K_CALL_FROM, c->call_from, sizeof c->call_from);
        w_text(&s, K_CALL_NAME, c->call_name, sizeof c->call_name);
    }
    return sb_end(&s);
}

/* ---- saving --------------------------------------------------------------- */

int cfg_save(const cfg_t *c, const char *path, char *err, size_t errsz)
{
    char text[CFG_TEXT_MAX], tmp[CFG_PATH_MAX + 5], msg[MSG_MAX];
    size_t pl = strlen(path), off = 0;
    int len, fd, k1, k2;

    if (errsz) err[0] = '\0';
    if (pl == 0) { snprintf(msg, sizeof msg, "empty path"); goto fail; }
    if (pl > CFG_PATH_MAX) {
        snprintf(msg, sizeof msg, "path is longer than %d characters", CFG_PATH_MAX);
        goto fail;
    }
    if (validate(c, msg, &k1, &k2)) goto fail;
    len = cfg_write(c, 1, text, sizeof text);
    if (len < 0) {                              /* a valid config always fits */
        snprintf(msg, sizeof msg, "config text is larger than %d bytes", CFG_TEXT_MAX);
        goto fail;
    }
    memcpy(tmp, path, pl);
    memcpy(tmp + pl, ".tmp", 5);

    /* A temporary left by an earlier crash goes first, so that the file is
     * always made here, with mode 0600, and never opened through a link. */
    unlink(tmp);
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (fd < 0) {
        snprintf(msg, sizeof msg, "cannot write: %s", strerror(errno));
        goto fail;
    }
    while (off < (size_t)len) {
        ssize_t w = write(fd, text + off, (size_t)len - off);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) goto fail_write;
        off += (size_t)w;
    }
    if (fsync(fd) < 0) goto fail_write;
    if (close(fd) < 0) { fd = -1; goto fail_write; }
    if (rename(tmp, path) < 0) {
        snprintf(msg, sizeof msg, "cannot replace: %s", strerror(errno));
        unlink(tmp);
        goto fail;
    }
    return CFG_OK;

fail_write:
    snprintf(msg, sizeof msg, "cannot write: %s", strerror(errno));
    if (fd >= 0) close(fd);
    unlink(tmp);
fail:
    report(err, errsz, path, 0, msg);
    return CFG_ERR;
}
