/* v90d/cfg - the settings form: page renderer and decoder of the posted
 * body. See settings.h. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "settings.h"
#include "cfg_util.h"
#include "cfg_key.h"
#include "sbuf.h"
#include "page.h"

#define VAL_MAX CFG_SECRET_MAX      /* the longest value any field takes */

enum {
    F_NUMBER, F_TONES, F_RINGS, F_BUSY, F_DROP, F_SESSION, F_IDLE, F_AUTH,
    F_MODS, F_V90, F_V34, F_V32BIS, F_V22BIS, F_V22, F_V21, F_DOWN, F_UP, F_ADMINPW, F_ADMINCLR,
    F_LAN, F_ADDRESS, F_NETMASK, F_GATEWAY, F_DNS1, F_DNS2, F_WINS1, F_WINS2, F_PORT, F_SERVICE, F_V92, F_CALLBACK,
    F_PPPFORM, F_MSCHAPV2, F_MSCHAPV1, F_CHAP, F_PAP, F_MPPE, F_MPPE128, F_MPPE56, F_MPPE40, F_DEFLATE, F_MPPC, F_GIVEDNS,
    F_VJ, F_FIELDS, F_MSCHAP1LM, F_ECHO, F_MRU, F_BACKWAIT, F_BACKNUM, F_MULTILINK,     /* the Internet / PPP page */
    F_DCSERVER, F_DCHOST, F_DCPORT, F_DCPREFIX,
    F_DCNOW, F_DCLAN, F_DCUPNP, F_DCIWANGO, F_SATMATCH, F_UPDATE_CHECK, F_X2, F_K56,
    F_SVCNET, F_ADD, F_SVCMENU, F_DNSRELAY, F_IPV6, F_WTV, F_WTVADDR,
    F_DO_RAW, F_DO_RFC2217,         /* the dial-out modem (Modem (FXO)) */
    F_STANDBYV, F_CADENCE, F_RINGHZ, F_CID, F_CIDDATE, F_CIDCALLED, F_CIDTYPE, F_DTMFSTART, F_DTMFSTOP,   /* what the line rings with */
    F_SERIAL, F_SERALLOW, F_SERNUMS,    /* the Line tab: the port as a serial port */
    F_RADON, F_RADSERVER, F_RADPORT, F_RADSECRET, F_RADTIMEOUT, F_RADTRIES, F_RADREQMA, F_RADACCT, F_RADACCTPORT, F_RADACCTEVERY,   /* the RADIUS page */
    F_V42, F_V42BIS, F_BELL103, F_BELL212A, F_V23, F_MNP, F_HST, F_V8, F_EXACT, F_V34PRE,    /* the Modem page: error control, the older modulations, V.8 */
    F_TXLEVEL, F_V90LEVEL,          /* the Modem page: the transmit level, and V.90's and V.92's highest */
    F_DIAGURL, F_DIAGHDR, F_DIAGTOKEN, F_DIAGTOKCLR,   /* manual uploads */
    F_AUTO, F_FULL, F_DIAGFORM, F_REC2, F_DAILY, F_DAILYFORM, F_LNS, F_TUNNEL, F_TUNCLEAR, F_REALM,
    F_FAXNUM, F_FAXID, F_FAXMAX, F_FAXURL, F_FAXUSER, F_FAXSECRET, F_FAXDEL, F_FAXKEEP, F_FAXPAGES,    /* the Fax page */
    F_CALLON, F_CALLNUM1, F_CALLNUM2, F_CALLRINGS, F_CALLIDENT, F_CALLFROM, F_CALLNAME,   /* the Calling page */
    F_ZONE, F_ZONERULE, F_NTP, F_NTPSRV1, F_NTPSRV2, F_NTPSERVE,       /* the System page: the time */
    F_OPT, F_OPT_LAST = F_OPT + CFG_OPT_COUNT - 1,     /* the Modem page: the further switches, CFG_OPT_* (names: cfg_opt_key) */
    F_COUNT,
    F_USER = 200, F_PASS = 220, F_BACK = 240, F_LINK = 280,   /* plus the row */
    F_SVC = 300                     /* plus 100 * the S_ column, plus the row */
};
/* the columns of the service rows */
enum { S_NUM, S_HOST, S_PORT, S_MODE, S_NAME, S_PROFILE, P_NAME, P_MODS, P_RINGS, S_COLS };
static const char *const svc_col[S_COLS] = { "snum", "shost", "sport", "smode", "sname", "sprofile", "pname", "pmods", "prings" };
/* Name on the wire, and the key of the config file that the field sets,
 * whose row (cfg_key.h) says how to read it and names it in messages; a
 * field of the form's own (or one read by code of its own, in set_field)
 * has no key but the section that its messages name. */
typedef char fields_fit_the_seen_bits[F_COUNT <= 192 && F_USER >= 192 ? 1 : -1];
typedef struct { const char *name; const char *sec; short key; } field_t;     /* key: K_ + 1, 0 = none */
#define FK(n, k) { n, NULL, (k) + 1 }
#define FS(n, s) { n, s, 0 }
static const field_t fields[F_COUNT] = {
    FS("number", "line"), FK("tones", K_TONES), FK("rings", K_RINGS), FK("busy_chance", K_BUSY),
    FK("drop_mean", K_DROP), FK("session_limit", K_SESSION), FK("idle_timeout", K_IDLE),
    FK("auth", K_AUTH),
    FS("mods", "modem"), FS("mod_v90", "modem"), FS("mod_v34", "modem"), FS("mod_v32bis", "modem"),
    FS("mod_v22bis", "modem"), FS("mod_v22", "modem"),
    FS("mod_v21", "modem"), FK("max_downstream", K_MAXDOWN), FK("max_upstream", K_MAXUP),
    FS("admin_password", "status"), FS("admin_clear", "status"),
    FK("lan", K_LAN), FK("address", K_ADDRESS), FK("netmask", K_NETMASK),
    FK("gateway", K_GATEWAY), FK("dns1", K_DNS1), FK("dns2", K_DNS2), FK("wins1", K_WINS1), FK("wins2", K_WINS2),
    FS("port", "line"), FK("service", K_SERVICE), FS("mod_v92", "modem"), FK("callback", K_CALLBACK),
    FS("ppp_form", "ppp"), FS("login_mschapv2", "ppp"), FS("login_mschapv1", "ppp"), FS("login_chap", "ppp"), FS("login_pap", "ppp"),
    FK("mppe", K_MPPE), FS("mppe_128", "ppp"), FS("mppe_56", "ppp"), FS("mppe_40", "ppp"), FS("deflate", "ppp"), FS("mppc", "ppp"),
    FS("give_dns", "ppp"), FS("vj", "ppp"), FS("field_compression", "ppp"), FS("mschap1_lm_ok", "ppp"), FK("echo_interval", K_ECHO), FK("mru", K_MRU),
    FK("callback_wait", K_CALLBACK_WAIT), FK("callback_number", K_CALLBACK_NUMBER),
    FK("multilink", K_MULTILINK),
    FK("dreamcast_server", K_DCSERVER), FS("dreamcast_host", "line"), FK("dreamcast_port", K_DCPORT), FK("dreamcast_prefixes", K_DCPREFIX),
    FK("dreamcast_now", K_DCNOW), FK("dreamcast_lan", K_DCLAN), FK("dreamcast_upnp", K_DCUPNP), FK("dreamcast_iwango", K_DCIWANGO),
    FK("saturn_matchmaking", K_SATMATCH),
    FK("update_check", K_UPDATE_CHECK), FS("mod_x2", "modem"), FS("mod_k56", "modem"),
    FK("netstalgia", K_SVC_NETSTALGIA), FS("add", "status"), FK("menu", K_SVC_MENU), FK("dns_relay", K_DNS_RELAY), FK("ipv6", K_IPV6),
    FS("webtv_server", "services"), FS("webtv_addr", "services"),
    FK("fxo_raw_port", K_DO_RAW), FK("fxo_rfc2217_port", K_DO_RFC2217),
    FK("standby_voltage", K_STANDBYV), FK("cadence", K_CADENCE), FK("ring_frequency", K_RINGHZ), FK("caller_id", K_CID),
    FK("send_date", K_CIDDATE), FK("send_called", K_CIDCALLED), FK("send_type", K_CIDTYPE), FK("dtmf_start", K_DTMFSTART), FK("dtmf_stop", K_DTMFSTOP),
    FK("serial_port", K_SERIAL), FK("serial_allow", K_SERALLOW), FK("serial_numbers", K_SERNUMS),
    FK("radius", K_RAD_ON), FK("radius_server", K_RAD_SERVER), FK("radius_port", K_RAD_PORT),
    FS("radius_secret", "radius"), FK("radius_timeout", K_RAD_TIMEOUT), FK("radius_tries", K_RAD_TRIES),
    FK("radius_require_message_authenticator", K_RAD_REQMA), FK("radius_accounting", K_RAD_ACCT),
    FK("radius_accounting_port", K_RAD_ACCTPORT), FK("radius_accounting_interval", K_RAD_ACCTEVERY),
    FK("v42", K_V42), FK("v42bis", K_V42BIS), FS("mod_bell103", "modem"), FS("mod_bell212a", "modem"),
    FS("mod_v23", "modem"), FK("mnp", K_MNP), FS("mod_hst", "modem"), FK("v8", K_V8), FK("exact_mode", K_EXACT), FK("v34_precoding", K_V34PRE),
    FK("tx_level", K_TXLEVEL), FK("v90_level", K_V90LEVEL),
    FS("diag_upload_url", "diag"), FS("diag_token_header", "diag"), FS("diag_upload_token", "diag"),
    FS("diag_token_clear", "diag"), FS("diag_auto", "diag"), FS("diag_full", "diag"), FS("diag_form", "diag"),
    FS("startup_recording2", "modem2"), FS("daily", "system"), FS("daily_form", "system"),
    FK("lns", K_LNS), FS("tunnel_secret", "services"), FS("tunnel_clear", "services"), FS("realm", "services"),
    FS("fax_number", "fax"), FS("fax_id", "fax"), FK("fax_speed", K_FAX_MAX),
    FS("fax_post_url", "fax"), FS("fax_post_user", "fax"), FS("fax_post_secret", "fax"),
    FK("fax_post_delete", K_FAX_DELETE), FK("fax_keep_hours", K_FAX_KEEP), FK("fax_max_pages", K_FAX_PAGES),
    FK("calling", K_CALL_ON), FS("call_port1_number", "calling"), FS("call_port2_number", "calling"),
    FK("call_rings", K_CALL_RINGS), FK("call_identity", K_CALL_IDENT),
    FS("call_number", "calling"), FS("call_name", "calling"),
    FS("time_zone", "system"), FS("time_rule", "system"),
    FK("ntp", K_NTP), FS("ntp_server1", "system"), FS("ntp_server2", "system"), FK("ntp_serve", K_NTP_SERVE),
};

static const char *const t_tones[] = { "North America", "Europe" };
static const char *const t_calling[] = { "Off", "On: the server can ring the phone lines" };
static const char *const t_cadence[CFG_CADENCES] = { "As the region", "2 s, pause 4 s", "1 s, pause 4 s" };
static const char *const t_ring_hz[] = { "20 Hz", "25 Hz" };
/* the caller ID formats (CID_*, tel/cid.h) as the page lists them; with a
 * group's name: the first of it */
static const struct { signed char v; const char *group, *text; } cid_list[CFG_CID_FORMATS + 1] = {
    { CFG_CID_REGION, NULL, "As the region" }, { 0, NULL, "Off" },
    { 1, "North America (Bell 202)", "Number only (single data message)" }, { 2, NULL, "Number and name (multiple data message)" },
    { 3, "Europe, ETSI data (V.23)", "After the first ring" }, { 4, NULL, "After a short ring" }, { 5, NULL, "After the alert tone" },
    { 6, NULL, "After a line reversal and the alert tone" },
    { 10, "Europe, ETSI digits (DTMF)", "After the first ring" }, { 13, NULL, "After a short ring" }, { 11, NULL, "After the alert tone" },
    { 12, NULL, "After a line reversal and the alert tone" }, { 7, NULL, "After a line reversal" },
    { 8, "By country", "United Kingdom (BT)" }, { 9, NULL, "Japan (NTT Number Display)" }, { 14, NULL, "Denmark (DTMF)" },
    { 15, NULL, "Denmark (DTMF), after a line reversal" }, { 16, NULL, "Sweden, Finland (DTMF)" }, { 17, NULL, "Brazil (DTMF)" },
};
static const char *const t_digit[CFG_CID_DIGITS] = { "As the format has it", "A", "B", "C", "D", "#" };
static const char *const t_send[] = { "Off", "On" };
static const char *const t_identity[] = { "Shown", "Private", "Unavailable" };
static const char *const t_auth[]  = { "Not needed", "Needed" };
static const char *const t_mppe[]  = { "On request", "Off", "Required" };
static const char *const t_lan[]   = { "Static address", "DHCP" };
static const char *const t_service[] = { "Internet: as it is", "Archive: the old web (Protoweb)", "Dreamcast: for the game console",
                                         "Saturn: console to console (NetLink)", "WebTV: for a WebTV or MSN TV box" };
static const char *const t_dcnow[]  = { "Off", "On: tell the Dreamcast Now site that a console is online and which game server it asked for" };
static const char *const t_dclan[]  = { "Off: the console is behind this box's address", "On: the console gets an address of its own on the network" };
static const char *const t_dcupnp[] = { "Off", "On: ask the router to send the game ports here (UPnP)" };
static const char *const t_dciwango[] = { "Off", "On: reach the IWANGO games' servers through the VPN (needs a profile, below)" };
static const char *const t_satmatch[] = { "Off: direct only (dial 0 to wait, #a*b*c*d# to call an address)",
                                          "On: pair players through saturn.dreampipe.net (dial #0NN# and #NN)" };
static const char *const t_v34pre[CFG_V34PRE_COUNT] = { "On, as V.34 asks", "Off (not V.34): for a caller that fails with it", "On, at most 28800 at 3429 baud: for a caller that fails faster" };
static const char *const t_v8[] = { "Off", "Automatic negotiation" };
static const char *const t_v42[] = { "Off", "LAPM when supported" };
static const char *const t_faxdel[] = { "Off: it stays until its room is needed", "On: once the server has it" };
static const char *const t_onoff[] = { "Off", "On" };
static const char *const t_v42bis[] = { "Off", "V.42bis, V.44 or MNP 5" };
static const char *const t_back[CFG_BACK_COUNT] = { "Off", "Optional", "Required" };
static const char *const t_backnum[] = { "Show only", "Must match the line" };
static const char *const t_mods[]  = { "V.90", "V.34", "V.32bis", "V.22bis", "V.22", "V.21" };     /* bit i */
static const char *const service_labels[] = { "Raw TCP", "Telnet", "Local PPP", "WebTV", "L2TP", "Archive", "RADIUS" };        /* CFG_SVC_* */
static const char *const t_svcnet[] = { "Off - Local only",
                                        "On - Include directory" };
static const char *const n_wtv[] = { "redialed", "hacktv", "zefie", "other" };
static const char *const t_ipv6[] = { "Off: IPv4 only",
                                      "On: an address from your network's router, when it offers IPv6" };
static const char *const t_dnsrelay[] = { "Off: the callers ask the servers below themselves",
                                          "On: the box answers the callers' names, asking the servers below" };
static const char *const t_radius[] = { "Off: the user list alone", "On: each login goes to the server first" };
static const char *const t_acct[] = { "Off: calls are not reported", "On: each call is reported to the RADIUS server" };
static const char *const t_reqma[] = { "Off: only for an old server that cannot send it",
                                       "On (keep it on): an answer without one is dropped" };
static const char *const t_svcmenu[] = { "Off - PPP only",
                                         "On - Show menu" };

/* ---- the page -------------------------------------------------------------- */

/* length of the string in z[0..max), which may lack its NUL */
static size_t len_of(const char *z, size_t max)
{
    const char *e = memchr(z, '\0', max);
    return e ? (size_t)(e - z) : max;
}

/* 1 if a browser that got these octets in a UTF-8 page sends the same
 * octets back: well-formed UTF-8 (shortest form, no surrogates, at most
 * U+10FFFF) without control characters */
static int form_safe(const char *z, size_t n)
{
    const unsigned char *p = (const unsigned char *)z;
    size_t i = 0, k, need;

    while (i < n) {
        uint32_t cp = p[i], min;
        if (cp < 0x20 || cp == 0x7f) return 0;
        if (cp < 0x80) { i++; continue; }
        if (cp >= 0xc2 && cp <= 0xdf)      { need = 1; cp &= 0x1f; min = 0x80; }
        else if (cp >= 0xe0 && cp <= 0xef) { need = 2; cp &= 0x0f; min = 0x800; }
        else if (cp >= 0xf0 && cp <= 0xf4) { need = 3; cp &= 0x07; min = 0x10000; }
        else return 0;
        if (n - i <= need) return 0;
        for (k = 1; k <= need; k++) {
            if ((p[i + k] & 0xc0) != 0x80) return 0;
            cp = (cp << 6) | (p[i + k] & 0x3fu);
        }
        if (cp < min || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
        i += need + 1;
    }
    return 1;
}

static void row_open(sbuf_t *b, const char *label)
{
    sb_puts(b, "<tr><th>"); sb_puts(b, label); sb_puts(b, "</th><td>");
}

/* the two further switches that are modulations: checkboxes of the
 * Modulations row (posted 1 / 0, named as its other boxes); the rest are
 * on / off selects named by their config keys */
#define OPT_CHECKBOX(i) ((i) == CFG_OPT_VFC || (i) == CFG_OPT_TERBO)
/* a field's name on the wire and its section */
static const char *fname(int f)
{
    if (f == F_OPT + CFG_OPT_VFC) return "mod_vfc";
    if (f == F_OPT + CFG_OPT_TERBO) return "mod_terbo";
    return f >= F_OPT && f <= F_OPT_LAST ? cfg_opt_key(f - F_OPT) : fields[f].name;
}
static const char *fsec(int f)
{
    if (f >= F_OPT && f <= F_OPT_LAST) return "modem";
    return fields[f].key ? cfg_key_sec(fields[f].key - 1) : fields[f].sec;
}

/* the modulations with a config key of their own (not in the modulations
 * list), each a checkbox of the Modulations row */
static int *own_field(cfg_t *c, int f)
{
    switch (f) {
    case F_V92: return &c->v92;
    case F_X2: return &c->x2;
    case F_K56: return &c->k56;
    case F_BELL103: return &c->bell103;
    case F_BELL212A: return &c->bell212a;
    case F_V23: return &c->v23;
    case F_HST: return &c->hst;
    default: return NULL;
    }
}
static int own_switch(const cfg_t *c, int f)
{
    int *p = own_field((cfg_t *)c, f);
    if (f >= F_OPT && f <= F_OPT_LAST) return CFG_ON(c, f - F_OPT);
    return p && *p == 1;
}

static void row_close(sbuf_t *b, const char *note)
{
    if (note[0]) { sb_puts(b, "<small>"); sb_puts(b, note); sb_puts(b, "</small>"); }
    sb_puts(b, "</td></tr>\n");
}

/* <input type=.. name=..[row] size=.. maxlength=..   (left open) */
/* a row number that is written "IDX": the template of a new row, which the
 * page's script copies with the next number in its place (/ui.js) */
#define ROW_TEMPLATE (-2)

static void in_open(sbuf_t *b, const char *type, const char *name, int row, int size, int maxlen)
{
    sb_puts(b, "<input type=\""); sb_puts(b, type);
    sb_puts(b, "\" name=\""); sb_puts(b, name);
    if (row == ROW_TEMPLATE) sb_puts(b, "IDX");
    else if (row >= 0) sb_u64(b, (uint64_t)row);
    sb_puts(b, "\" size=\""); sb_u64(b, (uint64_t)size);
    sb_puts(b, "\" maxlength=\""); sb_u64(b, (uint64_t)maxlen);
    sb_putc(b, '"');
}

static void in_int(sbuf_t *b, const char *label, int f, int v, const char *note)
{
    row_open(b, label);
    in_open(b, "text", fields[f].name, -1, 6, 5);
    sb_puts(b, " value=\""); sb_i32(b, v); sb_puts(b, "\">");
    row_close(b, note);
}

/* an IPv4 address; 0 is shown as an empty field */
static void in_addr(sbuf_t *b, const char *label, int f, uint32_t a, const char *note)
{
    row_open(b, label);
    in_open(b, "text", fields[f].name, -1, 16, 15);
    sb_puts(b, " value=\""); if (a) sb_ip(b, a); sb_puts(b, "\">");
    row_close(b, note);
}

static void in_password(sbuf_t *b, const char *name, int row)
{
    in_open(b, "password", name, row, 24, CFG_SECRET_MAX);
    sb_puts(b, " autocomplete=\"new-password\">");
}

static void in_check(sbuf_t *b, int f, int on, const char *text)
{
    sb_puts(b, "<label><input type=\"checkbox\" name=\""); sb_puts(b, fname(f));
    sb_puts(b, on ? "\" value=\"1\" checked> " : "\" value=\"1\"> ");
    sb_puts(b, text); sb_puts(b, "</label>");
}

static void named_option(sbuf_t *b, const char *name, int selected, const char *text)
{
    sb_puts(b, "<option value=\""); sb_puts(b, name);
    sb_puts(b, selected ? "\" selected>" : "\">");
    sb_puts(b, text); sb_puts(b, "</option>");
}

static void in_select_note(sbuf_t *b, const char *label, int f, int v, const char *const *names,
                           const char *const *texts, int count, const char *note)
{
    int i;
    row_open(b, label);
    sb_puts(b, "<select name=\""); sb_puts(b, fname(f)); sb_puts(b, "\">");
    for (i = 0; i < count; i++) named_option(b, names[i], i == v, texts[i]);
    sb_puts(b, "</select>");
    row_close(b, note);
}

static void in_select(sbuf_t *b, const char *label, int f, int v, const char *const *names,
                      const char *const *texts, int count)
{
    in_select_note(b, label, f, v, names, texts, count, "");
}

/* the time zones offered: label, NUL, rule (zone.h), NUL; an empty label ends them */
static const char zones[] =
    "UTC\0" "\0"
    "Hawaii\0" "HST10\0"
    "Alaska\0" "AKST9AKDT,M3.2.0,M11.1.0\0"
    "US Pacific (Los Angeles)\0" "PST8PDT,M3.2.0,M11.1.0\0"
    "Arizona\0" "MST7\0"
    "US Mountain (Denver)\0" "MST7MDT,M3.2.0,M11.1.0\0"
    "Mexico City\0" "CST6\0"
    "US Central (Chicago)\0" "CST6CDT,M3.2.0,M11.1.0\0"
    "US Eastern (New York)\0" "EST5EDT,M3.2.0,M11.1.0\0"
    "Atlantic (Halifax)\0" "AST4ADT,M3.2.0,M11.1.0\0"
    "Newfoundland\0" "NST3:30NDT,M3.2.0,M11.1.0\0"
    "Brazil (Sao Paulo)\0" "<-03>3\0"
    "Azores\0" "<-01>1<+00>,M3.5.0/0,M10.5.0/1\0"
    "United Kingdom (London)\0" "GMT0BST,M3.5.0/1,M10.5.0\0"
    "Portugal (Lisbon)\0" "WET0WEST,M3.5.0/1,M10.5.0\0"
    "Central Europe (Berlin, Paris, Warsaw)\0" "CET-1CEST,M3.5.0,M10.5.0/3\0"
    "Eastern Europe (Kyiv, Athens, Helsinki)\0" "EET-2EEST,M3.5.0/3,M10.5.0/4\0"
    "South Africa\0" "SAST-2\0"
    "Turkey\0" "<+03>-3\0"
    "East Africa (Nairobi)\0" "EAT-3\0"
    "Gulf (Dubai)\0" "<+04>-4\0"
    "Pakistan\0" "PKT-5\0"
    "India\0" "IST-5:30\0"
    "Bangladesh\0" "<+06>-6\0"
    "Thailand, Vietnam\0" "<+07>-7\0"
    "China\0" "CST-8\0"
    "Singapore\0" "<+08>-8\0"
    "Western Australia\0" "AWST-8\0"
    "Japan\0" "JST-9\0"
    "South Korea\0" "KST-9\0"
    "South Australia\0" "ACST-9:30ACDT,M10.1.0,M4.1.0/3\0"
    "Queensland\0" "AEST-10\0"
    "Sydney, Melbourne\0" "AEST-10AEDT,M10.1.0,M4.1.0/3\0"
    "New Zealand\0" "NZST-12NZDT,M9.5.0,M4.1.0/3\0";

static void time_form(sbuf_t *b, const cfg_t *c)
{
    static const char *const t_ntp[] = { "From DHCP, else the servers below", "The servers below", "Off" };
    const char *z, *rule;
    int listed = 0, i;
    sb_puts(b, "<section><h2>Time</h2>\n<table>\n");
    row_open(b, "Time zone");
    sb_puts(b, "<select name=\"time_zone\">");
    for (z = zones; *z; z = rule + strlen(rule) + 1) {
        int is;
        rule = z + strlen(z) + 1;
        is = !strcmp(rule, c->time_zone);
        listed |= is;
        sb_puts(b, "<option value=\""); sb_html(b, rule, ZONE_MAX, 0);
        sb_puts(b, is ? "\" selected>" : "\">"); sb_puts(b, z); sb_puts(b, "</option>");
    }
    sb_puts(b, listed ? "<option value=\"other\">" : "<option value=\"other\" selected>");
    sb_puts(b, "Other: the rule below</option></select>");
    row_close(b, "");
    row_open(b, "Rule");
    in_open(b, "text", "time_rule", -1, 30, ZONE_MAX);
    sb_puts(b, " value=\""); if (!listed) sb_html(b, c->time_zone, sizeof c->time_zone, 0); sb_puts(b, "\">");
    row_close(b, "only for Other, such as CET-1CEST,M3.5.0,M10.5.0/3");
    in_select(b, "Network time", F_NTP, c->ntp, cfg_n_ntp, t_ntp, 3);
    for (i = 0; i < 2; i++) {
        row_open(b, i ? "Second time server" : "Time server");
        in_open(b, "text", fields[F_NTPSRV1 + i].name, -1, 28, CFG_SVC_HOST_MAX);
        sb_puts(b, " value=\""); sb_html(b, c->ntp_server[i], sizeof c->ntp_server[i], 0); sb_puts(b, "\">");
        row_close(b, "host name or IPv4 address");
    }
    in_select(b, "Give the time to the local network", F_NTPSERVE, c->ntp_serve, cfg_n_onoff, t_onoff, 2);
    sb_puts(b, "</table></section>\n");
}

/* the further switches on the Modem page: on / off selects, a section of
 * them at a time (V.FC and V.32terbo are in the Modulations row) */
typedef struct { signed char opt; const char *label; const char *t[2]; } opt_row_t;
static const opt_row_t opt_repair[] = {
    { CFG_OPT_WIDE_BAND, "Receive filter", { "Standard: up to 3400 Hz", "Wide: up to 3800 Hz" } },
    { CFG_OPT_ECHO_SEARCH, "Echo search", { "Off: an echo the network moved costs a lower rate or a retrain",
                                            "On: V.34 finds where the network moved its echo and keeps the rate" } },
    { CFG_OPT_V32_SLIP, "V.32bis slips", { "Off", "On: V.32bis and V.32terbo step back in time at a slip" } },
    { CFG_OPT_UP_SLIP, "Upstream slips", { "Off", "On: the same for V.34, and the V.90 and V.92 upstream" } },
    { CFG_OPT_V90_SLIP, "Downstream slips", { "Off", "On: the same for the V.90 and V.92 downstream (calling)" } },
    { CFG_OPT_RETRAIN_CLEAN, "Retrain on a clean line", { "Off",
                                            "On: a V.34 start-up trained in a burst of noise is trained again once the line is quiet" } },
    { CFG_OPT_V92_RATE_UP, "V.92 rate up", { "Off: an upstream step lost stays lost for the call",
                                            "On: V.92's PCM upstream goes back up after a drop, once the line is good again" } },
    { CFG_OPT_CLICK_RENEG, "Click recovery", { "Off: a click on the line costs a retrain",
                                            "On: a short renegotiation at the same rate (V.90 and V.92, calling)" } },
};
static const opt_row_t opt_56k[] = {
    { CFG_OPT_QC, "V.92 Quick Connect", { "Off: every V.92 caller starts with V.8",
                                          "On: a V.92 caller that asks for it gets the short start-up" } },
    { CFG_OPT_V92_UP_LC, "V.92: old upload limit (42666)", { "Off: a caller whose modem allows only faster upload rates gets them where the line holds",
                                                             "On: the upload design stops at 42666 as up to libv90modem 0.8.11; such a caller gets V.90" } },
    { CFG_OPT_V34_3429, "V.34 at 3429 baud", { "Off: 3200 baud at most (31200), as before",
                                               "On: 3429 baud (33600) where both modems and the line allow" } },
    { CFG_OPT_X2_RETRAIN, "x2 retrain", { "Off: an x2 call whose upstream is lost ends",
                                          "On: the box retrains it instead" } },
    { CFG_OPT_X2_ALAW, "x2 on A-law", { "Off", "On: offer x2 on an A-law line too (experimental)" } },
    { CFG_OPT_X2_UP31200, "x2 upstream", { "Off: up to 28800", "On: up to 31200" } },
    { CFG_OPT_K56_V1, "K56flex version 1", { "Off: a version 1 client goes on with V.8",
                                             "On: accept it, the WebTV Plus for one (experimental)" } },
    { CFG_OPT_K56_V2_ONLY, "K56flex version 2 only", { "Off: offer versions 1 and 2",
                                                       "On: offer version 2 alone, as 0.7.1 did" } },
    { CFG_OPT_K56_REAL, "K56flex training", { "Off: SM56's", "On: as real servers send it (experimental)" } },
    { CFG_OPT_K56_ALAW, "K56flex on A-law", { "Off", "On: offer K56flex on an A-law line too (experimental)" } },
};
static const opt_row_t opt_hst[] = {
    { CFG_OPT_HST_ADAPT, "HST rate and level", { "Off: fixed (the next two)",
                                                 "On: our forward rate and level follow how the far modem takes our frames" } },
    { CFG_OPT_HST_FULL_LEVEL, "HST level", { "Off: 6 dB under the transmit level", "On: at the transmit level" } },
    { CFG_OPT_HST_FWD_FULL, "HST forward rate", { "Off: 9600 at most when we send forward", "On: up to 14400 (experimental)" } },
    { CFG_OPT_V23_HALF, "V.23 half duplex", { "Off: 1200 one way and 75 the other at once",
                                              "On: 1200 both ways, one at a time" } },
    { CFG_OPT_V23_CALLER_FWD, "V.23 direction", { "Off: the box sends the 1200 (Minitel, Prestel)",
                                                  "On: the caller sends the 1200" } },
    { CFG_OPT_V23_EARLY, "V.23: try early (8 s into the V.22bis wait)", { "Off: V.23 last, some 33 s after our answer tone",
                                                                          "On: V.23 13 s after our answer tone (with V.21 on, a 3 s trial there)" } },
};
static const opt_row_t opt_vfc[] = {
    { CFG_OPT_VFC_WEBTV, "V.FC: WebTV adaptations", { "Off: a Courier's start-up for every caller (switch at 8191, a Courier's waits) and our answer on the old, later timing",
                                                     "On: our answer timed to the caller's 800 Hz reversal; a WebTV's mark gets our switch at 7936, and a caller that trains after us longer waits for its training and its E" } },
};
static void opt_section(sbuf_t *b, const cfg_t *c, const char *title, const opt_row_t *rows, int n, const char *text)
{
    int i;
    sb_puts(b, "<section><h2>"); sb_puts(b, title); sb_puts(b, "</h2>\n<table>\n");
    for (i = 0; i < n; i++)
        in_select(b, rows[i].label, F_OPT + rows[i].opt, CFG_ON(c, rows[i].opt), cfg_n_onoff, rows[i].t, 2);
    sb_puts(b, "</table>\n");
    sb_puts(b, text);
}

static const struct { const char *path, *title; } pages[SETTINGS_PAGES] = {
    { "/settings", "settings" }, { "/line", "line" }, { "/modem", "modem" }, { "/users", "users" },
    { "/network", "network" }, { "/system", "system" },
    { "/line2", "line, port 2" }, { "/modem2", "modem, port 2" },
    { "/dreamcast", "Consoles" }, { "/dreamcast2", "Consoles, port 2" },
    { "/services", "services" }, { "/dialout", "modem (FXO)" }, { "/radius", "RADIUS" },
    { "/diagnostics", "Diagnostics" }, { "/webtv", "WebTV" },
    { "/profiles", "Modem Profiles" }, { "/ppp", "Internet / PPP" }, { "/l2tp", "L2TP" },
    { "/fax", "fax" }, { "/calling", "calling" },
};

const char *settings_page_path(int page)
{
    return pages[page >= 0 && page < SETTINGS_PAGES ? page : 0].path;
}

int settings_page_port2(int page)
{
    return page == SETTINGS_LINE2 || page == SETTINGS_MODEM2 || page == SETTINGS_CONSOLES2;
}

static int two_ports = 1;       /* the box has two FXS ports unless told otherwise */
void settings_set_two_ports(int two) { two_ports = two != 0; }
static int has_fxo;             /* no FXO line unless told otherwise */
void settings_set_fxo(int fxo) { has_fxo = fxo != 0; page_fxo_tab = has_fxo; }

static int can_ring = 1, can_standby = 1, can_hz = 1;
void settings_set_ringing(int ring, int standby, int hz) { can_ring = page_calling_tab = ring != 0; can_standby = standby != 0; can_hz = hz != 0; }

int settings_page_of(const char *path, size_t len)
{
    int i;
    for (i = 0; i < SETTINGS_PAGES; i++)
        if (strlen(pages[i].path) == len && memcmp(pages[i].path, path, len) == 0) {
            if (!two_ports && (i == SETTINGS_LINE2 || i == SETTINGS_MODEM2 || i == SETTINGS_CONSOLES2)) return -1;
            if (!has_fxo && i == SETTINGS_DIALOUT) return -1;
            if (!can_ring && i == SETTINGS_CALLING) return -1;
            return i;
        }
    return -1;
}

static settings_svc_rows_fn svc_rows;
void settings_set_svc_rows(settings_svc_rows_fn fn) { svc_rows = fn; }
static settings_numbers_fn fixed_numbers;
void settings_set_numbers(settings_numbers_fn fn) { fixed_numbers = fn; }
static settings_marks_fn row_marks;
static int marks_on;            /* the page shows settings that are in use, not a form that came back */
static void (*marks_begin)(const cfg_t *c);
void settings_set_marks(settings_marks_fn fn, void (*begin)(const cfg_t *c)) { row_marks = fn; marks_begin = begin; }
int settings_marks_on(void) { return marks_on; }
static settings_fax_fn fax_list;
void settings_set_fax(settings_fax_fn fn) { fax_list = fn; }
static settings_fax_fn calling_state;
void settings_set_calling(settings_fax_fn fn) { calling_state = fn; }
#define FAX_FORM_MAX 5120       /* the rest of the Fax page, after the list */

static char dcnow_box[65];
void settings_set_dcnow(const char *box)
{
    size_t i, n = box ? strlen(box) : 0;
    dcnow_box[0] = 0;
    if (n != 64) return;
    for (i = 0; i < 64; i++) if (!((box[i] >= '0' && box[i] <= '9') || (box[i] >= 'a' && box[i] <= 'f'))) return;
    memcpy(dcnow_box, box, 65);
}
const char *settings_dcnow(void) { return dcnow_box; }

static char vpn_remote[48]; static int vpn_stored;
void settings_set_vpn(const char *remote)
{
    vpn_stored = remote != NULL;
    snprintf(vpn_remote, sizeof vpn_remote, "%s", remote ? remote : "");
}

/* empty rows to show on the Users and Dialplan pages beyond those that are
 * always there (settings_render_page_add) */
static int add_rows;

int settings_render_html(const cfg_t *c, int saved, const char *error, char *buf, size_t cap)
{
    return settings_render_page(c, SETTINGS_ALL, saved, error, buf, cap);
}

/* the start of a row's select, the field name with the row number */
static void row_select(sbuf_t *b, const char *name, int i)
{
    sb_puts(b, "<select name=\""); sb_puts(b, name);
    if (i == ROW_TEMPLATE) sb_puts(b, "IDX"); else sb_u64(b, (unsigned)i);
    sb_puts(b, "\">");
}

static void option(sbuf_t *b, int value, int selected, const char *label)
{
    sb_puts(b, "<option value=\""); sb_u64(b, (unsigned)value);
    sb_puts(b, value == selected ? "\" selected>" : "\">");
    if (label) sb_html(b, label, 21, 0); else sb_u64(b, (unsigned)value);
    sb_puts(b, "</option>");
}

/* one row of the users' table: user i (name[0..nl)), or a new one ("New") */
static void user_row(sbuf_t *b, int i, const char *name, size_t nl, int used, int back, int links)
{
    int k;
    sb_puts(b, used ? "<tr><td>" : "<tr class=\"new\"><td>");
    if (used) sb_u64(b, (uint64_t)i + 1u); else sb_puts(b, "New");
    sb_puts(b, "</td><td>");
    if (form_safe(name, nl)) {
        in_open(b, "text", "user", i, 24, CFG_NAME_MAX);
        sb_puts(b, " value=\""); sb_html(b, name, nl, 1); sb_puts(b, "\">");
    } else {
        sb_html(b, name, nl, 0);
        sb_puts(b, " <i>(change it in the config file)</i>");
    }
    sb_puts(b, "</td><td>");
    in_password(b, "pass", i);
    sb_puts(b, "</td><td>");
    row_select(b, "back", i); for (k = 0; k < CFG_BACK_COUNT; k++) option(b, k, back, t_back[k]);
    sb_puts(b, "</select></td><td>"); row_select(b, "link", i); option(b, 1, links, NULL); option(b, 2, links, NULL);
    sb_puts(b, "</select></td><td>");
    if (form_safe(name, nl)) sb_puts(b, "<button type=button class=remove hidden>Remove</button>");
    sb_puts(b, "</td></tr>\n");
}

static void profiles(sbuf_t *b, const cfg_t *c)
{
    static const char *const labels[] = { "V.90", "V.34", "V.32bis", "V.22bis", "V.22", "V.21" };
    int i, j;
    sb_puts(b, "<section><h2>Modem Profiles</h2><div class=x><table class=profiles><thead><tr>"
               "<th>#</th><th>Name</th><th>Modulation</th><th>Rings</th></tr></thead>"
               "<tbody><tr><td>0</td><td>Default</td><td colspan=2><a href=/modem>Use line settings</a></td></tr>");
    for (i = 0; i < CFG_PROFILES; i++) {
        const cfg_profile_t *p = &c->profiles[i];
        sb_puts(b, "<tr><td>"); sb_u64(b, i+1); sb_puts(b, "</td><td>");
        in_open(b, "text", svc_col[P_NAME], i, 15, 20);
        sb_puts(b, " value=\""); sb_html(b, p->name, sizeof p->name, 0);
        sb_puts(b, "\"></td><td>"); row_select(b, svc_col[P_MODS], i);
        option(b, 0, p->mods, "Line default");
        for (j = 0; j < CFG_MOD_COUNT; j++) {
            option(b, 1 << j, p->mods, labels[j]);
            if (j > 0 && j < CFG_MOD_COUNT-1) {
                char label[21]; snprintf(label, sizeof label, "%s or lower", labels[j]);
                option(b, CFG_MOD_ALL & (~0u << j), p->mods, label);
            }
        }
        if ((p->mods & (p->mods-1)) && p->mods != 62 && p->mods != 60 && p->mods != 56 && p->mods != 48)
            option(b, p->mods, p->mods, "Custom mask");
        sb_puts(b, "</select></td><td>"); row_select(b, svc_col[P_RINGS], i);
        option(b, 0, p->rings, "Default");
        for (j = 1; j <= 10; j++) option(b, j, p->rings, NULL);
        sb_puts(b, "</select></td></tr>");
    }
    sb_puts(b, "</tbody></table></div><div class=bottom>Clear an unused profile's name to remove it.</div></section>");
}

static void mark_link(sbuf_t *b, const settings_mark_t *m)
{
    static const char *const at[] = { "n", "line", "fax", "bbs", "board", "protoweb", "time", "call", "s" };
    static const char *const who[] = { NULL, NULL, "fax", "BBS directory", "BBS boards", "Protoweb", "time service", NULL, "Netstalgia" };
    if (m->by == SETTINGS_BY_SERIAL) {      /* on the Line page */
        const int two = m->index >= CFG_NUMS_MAX;
        sb_puts(b, two ? "<a href=/line2>" : "<a href=/line>"); sb_html(b, m->number, CFG_NUMBER_MAX, 0);
        sb_puts(b, two ? "</a> (serial port, Line 2)" : "</a> (serial port, Line 1)");
        return;
    }
    sb_puts(b, "<a href=#"); sb_puts(b, at[m->by]);
    if (m->by == SETTINGS_BY_OWN || m->by == SETTINGS_BY_LINE || m->by == SETTINGS_BY_LIST || m->by == SETTINGS_BY_FAR) sb_u64(b, (unsigned)m->index + 1u);
    sb_putc(b, '>');
    if (m->by == SETTINGS_BY_BOARD) { sb_puts(b, "BBS boards</a>"); return; }
    sb_html(b, m->number, CFG_NUMBER_MAX, 0); sb_puts(b, "</a>");
    if (m->by == SETTINGS_BY_LINE) { sb_puts(b, " (Line "); sb_u64(b, (unsigned)m->index + 1u); sb_putc(b, ')'); }
    else if (m->by == SETTINGS_BY_FAR) { sb_puts(b, " (Ring line "); sb_u64(b, (unsigned)m->index + 1u); sb_putc(b, ')'); }
    else if (who[m->by]) { sb_puts(b, " ("); sb_puts(b, who[m->by]); sb_putc(b, ')'); }
}

static void put_mark(sbuf_t *b, const settings_mark_t *m)
{
    static const char *const text[][2] = {
        [SETTINGS_MARK_NEVER] = { "Never reached", "never reached" },
        [SETTINGS_MARK_WEBTV] = { "Never reached: every line is for WebTV", "" },
        [SETTINGS_MARK_WITH1] = { "Only with 1 in front", "only with 1 in front" },
        [SETTINGS_MARK_WITHOUT1] = { "Only without 1 in front", "only without 1 in front" },
        [SETTINGS_MARK_PREFIX] = { "Only with *68 or *69", "only with *68 or *69" },
        [SETTINGS_MARK_CUT] = { "Cut short at ", "cut short at " },
        [SETTINGS_MARK_SATURN] = { "Not on a Saturn line", "not on a Saturn line" },
        [SETTINGS_MARK_UNKNOWN] = { "Not checked", "not checked" },
        [SETTINGS_MARK_SUM] = { " never reached", "" },
        [SETTINGS_MARK_BEING] = { "Being checked", "" },
    };
    sb_puts(b, m->kind <= SETTINGS_MARK_WEBTV || m->kind == SETTINGS_MARK_SUM ? "<small class=\"mark never\">" : "<small class=mark>");
    if (m->kind == SETTINGS_MARK_SUM) { sb_u64(b, (unsigned)m->more); sb_puts(b, " of "); sb_u64(b, (unsigned)m->index); }
    if (m->line) { sb_puts(b, "Line "); sb_u64(b, (unsigned)m->line); sb_puts(b, ": "); }
    sb_puts(b, text[m->kind][m->line != 0]);
    if (m->number && m->kind != SETTINGS_MARK_SATURN && m->kind != SETTINGS_MARK_UNKNOWN) {
        const int several = m->more > 0 || m->by == SETTINGS_BY_BOARD;
        if (m->kind != SETTINGS_MARK_CUT) sb_puts(b, ": ");
        mark_link(b, m);
        if (m->more) { sb_puts(b, " and "); sb_u64(b, (unsigned)m->more); sb_puts(b, " more"); }
        if (m->kind != SETTINGS_MARK_CUT) {
            if (m->cuts) sb_puts(b, several ? " connect first" : " connects first");
            else { sb_puts(b, several ? " take " : " takes "); sb_puts(b, m->many ? "these numbers" : "this number"); }
        }
    }
    sb_puts(b, "</small>");
}

size_t settings_mark_html(char *buf, size_t cap, const settings_mark_t *m)
{
    sbuf_t b;
    int n;
    sb_init(&b, buf, cap);
    put_mark(&b, m);
    n = sb_end(&b);
    return n > 0 ? (size_t)n : 0;
}

static void marks(sbuf_t *b, const cfg_t *c, int row, int i)
{
    settings_mark_t m[SETTINGS_MARKS];
    int k, n = marks_on ? row_marks(c, row, i, m) : 0;
    for (k = 0; k < n; k++) put_mark(b, &m[k]);
}

/* one row of the built-in numbers; ten digits are shown as 3, 3 and 4 */
static void number_row(sbuf_t *b, const cfg_t *c, const settings_number_t *n, int row, int k)
{
    size_t i, len = strlen(n->number);
    int digits = len == 10 && strspn(n->number, "0123456789") == len;
    sb_puts(b, n->off ? "<tr class=muted id=" : "<tr id="); sb_puts(b, n->id);
    sb_puts(b, "><td><a href="); sb_puts(b, n->href); sb_putc(b, '>');
    for (i = 0; i < len; i++) {
        if (digits && (i == 3 || i == 6)) sb_putc(b, ' ');
        sb_html(b, n->number + i, 1, 0);
    }
    if (!len) sb_puts(b, "none");
    sb_puts(b, "</a>");
    if (!n->off) marks(b, c, row, k);
    sb_puts(b, "</td><td><a href="); sb_puts(b, n->href); sb_putc(b, '>'); sb_puts(b, n->name);
    sb_puts(b, "</a></td><td>");
    if (n->off) sb_puts(b, n->off);
    else sb_puts(b, n->lines == 3 ? "1, 2" : n->lines == 2 ? "2" : "1");
    sb_puts(b, "</td></tr>\n");
}

static void built_in(sbuf_t *b, const cfg_t *c)
{
    static const char *const service[CFG_SERVICE_COUNT] = { "Internet", "Archive", "Dreamcast", "Saturn", "WebTV" };
    const int all = two_ports ? 3 : 1;
    settings_number_t n;
    int i, fax = 0;
    sb_puts(b, "<section class=directory><h2>Built-in numbers</h2><div class=x><table>\n<tr><th>Number</th><th>Service</th><th>Lines</th></tr>\n");
    for (i = 0; i <= two_ports; i++) {
        const int s = i ? c->port2.service : c->service;
        const char *own = i ? c->port2.line_number : c->line_number;
        char name[40];
        const int any = !own[0] || s == CFG_SERVICE_SATURN || s == CFG_SERVICE_WEBTV;
        snprintf(name, sizeof name, "Line %d: %s", i + 1, (unsigned)s < CFG_SERVICE_COUNT ? service[s] : "-");
        n.id = i ? "line2" : "line1"; n.number = any ? "any number" : own; n.name = name;
        n.href = i ? "/line2" : "/line"; n.lines = 1 << i; n.off = NULL;
        number_row(b, c, &n, SETTINGS_ROW_LINE, i);
        if (s != CFG_SERVICE_SATURN && s != CFG_SERVICE_WEBTV) fax |= 1 << i;
    }
    /* the number of a line is dialled on the other one */
    for (i = 0; two_ports && can_ring && i < 2; i++) {
        const int from = i ? c->service : c->port2.service, to = i ? c->port2.service : c->service;
        n.id = i ? "call2" : "call1"; n.number = c->call_number[i]; n.name = i ? "Ring line 2" : "Ring line 1"; n.href = "/calling"; n.lines = i ? 1 : 2;
        n.off = !c->call_on ? "off under Calling" : !c->call_number[i][0] ? "off: no number set"
              : to == CFG_SERVICE_SATURN ? "off: a Saturn line is not called"
              : from == CFG_SERVICE_SATURN || from == CFG_SERVICE_WEBTV ? "off: the other line's service cannot dial it" : NULL;
        number_row(b, c, &n, SETTINGS_ROW_FAR, i);
    }
    n.id = "fax"; n.number = c->fax_number; n.name = "Fax"; n.href = "/fax"; n.lines = fax;
    n.off = !c->fax_number[0] ? "off: no fax number set" : !fax ? "off: no line takes faxes" : NULL;
    number_row(b, c, &n, SETTINGS_ROW_FAX, 0);
    for (i = 0; fixed_numbers && fixed_numbers(c, i, &n); i++) { n.lines &= all; number_row(b, c, &n, SETTINGS_ROW_FIXED, i); }
    n.id = "netstalgia"; n.number = "listed below"; n.name = "Netstalgia"; n.href = "#dialing"; n.lines = 0;
    for (i = 0; i <= two_ports; i++) if ((i ? c->port2.service : c->service) != CFG_SERVICE_WEBTV) n.lines |= 1 << i;
    n.off = !c->svc_netstalgia ? "off under Dialing options" : !n.lines ? "off: every line is for WebTV" : NULL;
    number_row(b, c, &n, SETTINGS_ROW_LISTS, 0);
    sb_puts(b, "</table></div></section>\n");
}

/* one row of the numbers' table: e, or a new one (e NULL) */
static void svc_row(sbuf_t *b, const cfg_t *c, int i, const cfg_service_t *e)
{
    int m;
    if (e) { sb_puts(b, "<tr id=n"); sb_u64(b, (unsigned)i + 1u); sb_puts(b, "><td>"); }
    else sb_puts(b, "<tr class=\"new\"><td>");
    if (e) sb_u64(b, (uint64_t)i + 1u); else sb_puts(b, "New");
    sb_puts(b, "</td><td>");
    in_open(b, "text", svc_col[S_NUM], i, 13, CFG_SVC_NUMBER_MAX);
    sb_puts(b, " value=\""); if (e) sb_html(b, e->number, sizeof e->number, 0); sb_puts(b, "\">");
    if (e) marks(b, c, SETTINGS_ROW_OWN, i);
    sb_puts(b, "</td><td>");
    in_open(b, "text", svc_col[S_NAME], i, 18, CFG_SVC_NAME_MAX);
    sb_puts(b, " value=\""); if (e) sb_html(b, e->name, sizeof e->name, 0); sb_puts(b, "\"></td><td>");
    row_select(b, svc_col[S_PROFILE], i);
    option(b, 0, e ? e->profile : 0, "Default");
    for (m = 0; m < CFG_PROFILES; m++) if (c->profiles[m].name[0])
        option(b, m+1, e ? e->profile : 0, c->profiles[m].name);
    sb_puts(b, "</select></td><td>");
    row_select(b, svc_col[S_MODE], i);
    for (m = 0; m < CFG_SVC_COUNT; m++) {
        sb_puts(b, "<option value=\""); sb_puts(b, cfg_modes[m]);
        sb_puts(b, e && e->mode == m ? "\" selected>" : "\">"); sb_puts(b, service_labels[m]); sb_puts(b, "</option>");
    }
    sb_puts(b, "</select></td><td>");
    in_open(b, "text", svc_col[S_HOST], i, 18, CFG_SVC_HOST_MAX);
    sb_puts(b, " value=\""); if (e) sb_html(b, e->host, sizeof e->host, 0); sb_puts(b, "\"></td><td>");
    in_open(b, "text", svc_col[S_PORT], i, 5, 5);
    sb_puts(b, " value=\""); if (e && e->port) sb_u64(b, e->port); sb_puts(b, "\"></td></tr>\n");
}

/* the Add button: with the script (/ui.js) it puts a copy of the template
 * tpl into the table body rows, up to max rows, without leaving the page;
 * without it, it posts the form and the page comes back with a new row */
static void add_button(sbuf_t *b, const char *tpl, const char *rows, int max, int full)
{
    sb_puts(b, strcmp(tpl, "utpl") == 0 ? "<p class=bottom><input class=secondary type=\"submit\" name=\"add\" value=\"Add User\" data-tpl=\""
                                         : "<p class=bottom><input class=secondary type=\"submit\" name=\"add\" value=\"Add Number\" data-tpl=\"");
    sb_puts(b, tpl);
    sb_puts(b, "\" data-rows=\""); sb_puts(b, rows);
    sb_puts(b, "\" data-max=\""); sb_u64(b, (uint64_t)max);
    sb_puts(b, full ? "\" disabled></p>\n" : "\"></p>\n");
}

int settings_render_page_add(const cfg_t *c, int page, int saved, int add, const char *error, char *buf, size_t cap)
{
    int r;
    add_rows = add ? 1 : 0;
    r = settings_render_page(c, page, saved, error, buf, cap);
    add_rows = 0;
    return r;
}

/* the voltage of the line, and what it rings with */
static void ring_form(sbuf_t *b, const cfg_t *c)
{
    int i;
    if (can_standby) {
        sb_puts(b, "<section><h2>Voltage</h2>\n<table>\n");
        in_int(b, "Standby voltage", F_STANDBYV, c->standby_voltage, "V while on hook, 30 to 48; default 48");
        sb_puts(b, "</table></section>\n");
    }
    if (!can_ring) return;
    sb_puts(b, "<section><h2>Ringing and caller ID</h2>\n<table>\n");
    in_select_note(b, "Ringing", F_CADENCE, c->ring_cadence, cfg_n_cadence, t_cadence, CFG_CADENCES,
                   "North America: 2 s, pause 4 s; Europe: 1 s, pause 4 s");
    if (can_hz) in_select_note(b, "Ring frequency", F_RINGHZ, c->ring_25hz, cfg_n_ring_hz, t_ring_hz, 2, "default 20 Hz in every region");
    row_open(b, "Caller ID");
    sb_puts(b, "<select name=\""); sb_puts(b, fields[F_CID].name); sb_puts(b, "\">");
    for (i = 0; i <= CFG_CID_FORMATS; i++) {
        if (cid_list[i].group) { sb_puts(b, "<optgroup label=\""); sb_puts(b, cid_list[i].group); sb_puts(b, "\">"); }
        named_option(b, cfg_n_cid[cid_list[i].v], cid_list[i].v == c->cid_format, cid_list[i].text);
        if (i > 1 && (i == CFG_CID_FORMATS || cid_list[i + 1].group)) sb_puts(b, "</optgroup>");
    }
    sb_puts(b, "</select>");
    row_close(b, "North America: Bell 202, number and name; Europe: ETSI data (V.23); both after the first ring");
    in_select_note(b, "Date and time", F_CIDDATE, c->cid_date, cfg_n_onoff, t_send, 2, "sent once the clock is set");
    in_select_note(b, "Number called", F_CIDCALLED, c->cid_called, cfg_n_onoff, t_send, 2, "ETSI data and BT");
    in_select_note(b, "Kind of call", F_CIDTYPE, c->cid_type, cfg_n_onoff, t_send, 2, "marks the server's own calls as data calls; ETSI data and Brazil");
    /* closed unless the format sends digits */
    row_open(b, "DTMF digits");
    sb_puts(b, "<details");
    if (c->cid_format == 7 || (c->cid_format >= 10 && c->cid_format < CFG_CID_FORMATS)) sb_puts(b, " open");
    sb_puts(b, "><summary>Start and stop digit</summary>");
    for (i = 0; i < 2; i++) {
        int k;
        sb_puts(b, i ? " <span class=nw>Stop <select name=\"" : "<span class=nw>Start <select name=\""); sb_puts(b, fields[F_DTMFSTART + i].name); sb_puts(b, "\">");
        for (k = 0; k < CFG_CID_DIGITS; k++) named_option(b, cfg_n_digit[k], k == (i ? c->cid_stop : c->cid_start), t_digit[k]);
        sb_puts(b, "</select></span>");
    }
    sb_puts(b, "</details>");
    row_close(b, "");
    sb_puts(b, "</table></section>\n");
}
static void serial_form(sbuf_t *b, const cfg_t *c)
{
    sb_puts(b, "<section data-pane=serial><h2>Serial port (RFC 2217)</h2><table>");
    in_int(b, "TCP port", F_SERIAL, c->serial_port, "0 = off");
    row_open(b, "Allowed IPs");
    in_open(b, "text", fields[F_SERALLOW].name, -1, 40, CFG_NETS_TEXT);
    sb_puts(b, " value=\""); cfg_put_nets(b, c->serial_allow); sb_puts(b, "\">");
    row_close(b, "addresses or subnets, e.g. 192.168.1.20, 192.168.2.0/24; empty: any on your network");
    row_open(b, "Numbers to answer");
    in_open(b, "text", fields[F_SERNUMS].name, -1, 40, CFG_NUMS_TEXT);
    sb_puts(b, " value=\""); cfg_put_numbers(b, c->serial_numbers); sb_puts(b, "\">");
    row_close(b, "numbers or patterns with commas, e.g. 5551234, _555[2-5]XXX, _77.; empty: the phone number while a computer is connected");
    sb_puts(b, "</table><p><b>Not encrypted, no password.</b> Anyone who can connect takes this line's calls and can read them. Name the"
               " allowed IPs above unless you trust your whole network. Dial-up callers cannot reach it.</p></section>\n");
}

/* a row of checkboxes, a field and its label each, on: bit i for item i */
typedef struct { int f; const char *text; } check_t;
static void in_checks(sbuf_t *b, const char *label, const check_t *item, int n, int on, const char *note)
{
    int i;
    row_open(b, label);
    sb_puts(b, "<div class=ck>");
    for (i = 0; i < n; i++) in_check(b, item[i].f, on >> i & 1, item[i].text);
    sb_puts(b, "</div>");
    row_close(b, note);
}

static const check_t ck_login[] = { { F_MSCHAPV2, "MS-CHAP v2" }, { F_MSCHAPV1, "MS-CHAP v1" }, { F_CHAP, "CHAP" }, { F_PAP, "PAP" } };  /* CFG_LOGIN_* */
static const check_t ck_bits[] = { { F_MPPE128, "128 bit" }, { F_MPPE56, "56 bit" }, { F_MPPE40, "40 bit" } };                         /* CFG_MPPE_* */

/* the Internet / PPP page; open: with the advanced settings in view */
static void ppp_form(sbuf_t *b, const cfg_t *c, int open)
{
    static const check_t comp[] = { { F_DEFLATE, "Deflate" }, { F_MPPC, "MPPC" } }, dns[] = { { F_GIVEDNS, "Give them to the client" } };
    static const check_t vj[] = { { F_VJ, "Offer" } }, fc[] = { { F_FIELDS, "Offer" } }, lm[] = { { F_MSCHAP1LM, "Accept" } };

    sb_puts(b, "<input type=\"hidden\" name=\"ppp_form\" value=\"1\"><section id=login><h2>Login<a href=/users>Users</a></h2><table>\n");
    in_select(b, "Login", F_AUTH, c->auth, cfg_n_auth, t_auth, 2);
    in_checks(b, "Methods offered", ck_login, 4, c->logins, "Asked for in this order until the client takes one. Windows 98 gets MS-CHAP v1 first.");
    sb_puts(b, "</table></section>\n<section id=encryption><h2>Encryption and compression</h2><table>\n");
    in_select_note(b, "Encryption<small>MPPE</small>", F_MPPE, c->mppe, cfg_n_mppe, t_mppe, 3, "Needs MS-CHAP v2 or v1.");
    in_checks(b, "Compression", comp, 2, (c->deflate == 1) | (c->mppc == 1) << 1, "With encryption only MPPC is possible.");
    sb_puts(b, "</table></section>\n<section id=internet><h2>Internet<a href=/network>Network</a></h2><table>\n");
    in_checks(b, "DNS and WINS", dns, 1, c->give_dns == 1, "");
    in_int(b, "Check the client is there", F_ECHO, c->echo_interval, "Seconds between echo requests, 0 = off");
    sb_puts(b, "</table></section>\n<section id=callback><h2>Callback<a href=/calling>Calling</a></h2><table>\n");
    in_select(b, "Callback", F_CALLBACK, c->callback, cfg_n_onoff, t_onoff, 2);
    in_int(b, "Wait before calling", F_BACKWAIT, c->callback_wait, "Seconds, 3 to 255. A client may ask for longer. Callback is set for each user under <a href=/users>Users</a>.");
    in_select_note(b, "Callback number", F_BACKNUM, c->callback_number, cfg_n_backnum, t_backnum, 2,
                   c->callback_number != CFG_BACKNUM_MATCH || (c->call_number[0][0] && (!two_ports || c->call_number[1][0]))
                       ? "Given by the client or by RADIUS. The call always goes to the line of the first call."
                       : !c->call_number[0][0] ? "Line 1 has no number, so no number matches: <a href=/calling>Calling</a>" : "Line 2 has no number, so no number matches: <a href=/calling>Calling</a>");
    sb_puts(b, "</table></section>\n<section id=multilink><h2>Multilink<a href=/users>Users</a></h2><table>\n");
    in_select_note(b, "Multilink<small>MP</small>", F_MULTILINK, c->multilink, cfg_n_onoff, t_onoff, 2,
                   "One user on both lines at once, with two modems. Links are set for each user.");
    sb_puts(b, "</table></section>\n<details class=adv id=advanced"); sb_puts(b, open ? " open" : "");
    sb_puts(b, "><summary>Advanced</summary><section><table>\n");
    in_checks(b, "VJ header<small>TCP header compression</small>", vj, 1, c->vj == 1, "");
    in_checks(b, "Field compression<small>PFC, ACFC</small>", fc, 1, c->field_compression == 1, "");
    in_int(b, "MTU (MRU)", F_MRU, c->mru, "Octets, 68 to 1500");
    in_checks(b, "Encryption keys", ck_bits, 3, c->mppe_bits,
              "Windows 98 as shipped has 40 bit only. With its Dial-Up Networking 1.4 update it may insist on 128 bit.");
    in_checks(b, "Windows 95 login", lm, 1, c->mschap1_lm_ok == 1, "Weak, and makes no encryption keys.");
    sb_puts(b, "</table></section></details>\n");
}

int settings_render_page(const cfg_t *c, int page, int saved, const char *error, char *buf, size_t cap)
{
#define ON(p) (page == SETTINGS_ALL || page == (p))
    sbuf_t b;
    cfg_t two;
    int i, n, own = page, port2 = 0;

    sb_init(&b, buf, cap);
    marks_on = row_marks && page == SETTINGS_SERVICES && !error && !add_rows;
    if (marks_on) marks_begin(c);
    if (page < 0 || page >= SETTINGS_PAGES) page = own = SETTINGS_ALL;
    if (page == SETTINGS_LINE2 || page == SETTINGS_MODEM2 || page == SETTINGS_CONSOLES2) {
        /* port 2: the same sections, filled from its settings */
        port2 = 1;
        cfg_for_port(c, 1, &two); c = &two;
        page = page == SETTINGS_LINE2 ? SETTINGS_LINE : page == SETTINGS_MODEM2 ? SETTINGS_MODEM
             : SETTINGS_CONSOLES;
    }
    page_top(&b, pages[own].title, "",
             page == SETTINGS_PROFILES ? PAGE_TAB_PROFILES : page == SETTINGS_PPP ? PAGE_TAB_PPP :
             page == SETTINGS_L2TP ? PAGE_TAB_L2TP : page == SETTINGS_DIAG ? PAGE_TAB_DIAG : page == SETTINGS_WEBTV ? PAGE_TAB_WEBTV :
             page == SETTINGS_CONSOLES ? PAGE_TAB_CONSOLES : page == SETTINGS_SERVICES ? PAGE_TAB_SERVICES
             : page == SETTINGS_FAX ? PAGE_TAB_FAX : page == SETTINGS_CALLING ? PAGE_TAB_CALLING : page == SETTINGS_DIALOUT ? PAGE_TAB_FXO : page == SETTINGS_RADIUS ? PAGE_TAB_RADIUS : page ? page : -1, NULL);
    if (page) {
        static const char *const titles[SETTINGS_PAGES] = {
            "Settings", "Line Settings", "Modem Settings", "PPP Users", "Network", "System", "", "",
            "Consoles", "", "Dialplan", "Modem (FXO)", "RADIUS", "Diagnostics", "WebTV", "Modem Profiles", "Internet / PPP", "L2TP", "Fax", "Calling"
        };
        sb_puts(&b, "<div class=head><h1>"); sb_puts(&b, titles[page]); sb_puts(&b, "</h1>");
        if (page == SETTINGS_USERS) sb_puts(&b, "<a href=/radius>RADIUS settings</a>");
        if (page == SETTINGS_WEBTV) sb_puts(&b, "<a href=/line>Line settings</a>");
        if (page == SETTINGS_SYSTEM) sb_puts(&b, "<a href=/firmware>Firmware</a>");
    }
    if (two_ports && (page == SETTINGS_LINE || page == SETTINGS_MODEM || page == SETTINGS_CONSOLES)) {
        const char *base = pages[page].path;
        sb_puts(&b, "<div class=tabs>");
        if (port2) { sb_puts(&b, "<a href=\""); sb_puts(&b, base); sb_puts(&b, "\">Line 1</a> <a class=sel aria-current=page>Line 2</a>"); }
        else { sb_puts(&b, "<a class=sel aria-current=page>Line 1</a> <a href=\""); sb_puts(&b, base); sb_puts(&b, "2\">Line 2</a>"); }
        sb_puts(&b, "</div>");
    }
    if (page) {
        const char *help = "";
        sb_puts(&b, "</div>");
        switch (page) {
        case SETTINGS_DIAG:
            help = "<p><b>When uploads happen</b><br>After you enable and save, future failed calls are sent when the lines are idle. Past calls are not sent automatically.</p>"
                   "<p><b>What stays private</b><br>Logs exclude dialed numbers, credentials and other calls. Recording skips normal data traffic.</p>"
                   "<p><b>Access and retention</b><br>Authorized capture reviewers and ISP administrators can access reports for 30 days.</p>"
                   "<p><b>Turn off reporting</b><br>Uncheck the box and save to cancel pending automatic reports.</p><a href=/calls>View call log</a>";
            break;
        case SETTINGS_WEBTV:
            help = "<p><b>Set up WebTV</b><br>Choose a server here and save. Open Phone Lines, select the port connected to the box and choose WebTV under Service.</p>"
                   "<p><b>Dialing and login</b><br>A WebTV line accepts any number and login, <a href=/services#webtv>WebTV's own numbers</a> at once. PPP encryption is off.</p>"
                   "<p><b>Using your own server</b><br>Select Other to enter its IPv4 address.</p>"
                   "<p><b>Modem compatibility</b><br>V.FC settings are under Modem Settings, separate from the WebTV server.</p><a href=/modem#advanced>Advanced modem settings</a>";
            break;
        case SETTINGS_USERS:
            help = "<p><b>Local users</b><br>Up to 16 PPP accounts share this list. These are separate from the administrator login.</p>"
                   "<p><b>Passwords</b><br>Leave a password blank to keep it. New or renamed accounts need a password.</p>"
                   "<p><b>Remove a user</b><br>Choose Remove and save. Cancel restores the saved list.</p>"
                   "<p><b>WebTV</b><br>WebTV accepts any login and bypasses RADIUS.</p><a href=/webtv>WebTV settings</a>";
            break;
        case SETTINGS_MODEM:
            help = "<p data-pane=basic><b>Modem</b><br>Choose only the protocols you want to offer. V.92 requires V.90. V.32terbo requires V.32bis. MNP 5 is offered with MNP and Modem compression on.</p>"
                   "<p data-pane=repair><b>Line repair</b><br>Enable only the repairs needed for this line. Check decisions in the System Log.</p>"
                   "<p data-pane=advanced><b>Advanced</b><br>WebTV adaptations change the V.FC answer timing when V.FC is offered.</p>";
            break;
        case SETTINGS_LINE: help = "<p data-pane=telephone><b>Telephone line</b><br>Set the number a caller dials, the service to answer with and how long to ring.</p>"
                   "<p data-pane=telephone><b>Region</b><br>Dial tone, ringback and busy tone.</p>"
                   "<p data-pane=limits><b>Call limits</b><br>End calls after a time, or drop or refuse some of them. 0 is off.</p>"
                   "<p data-pane=serial><b>Serial port</b><br>A computer that connects to this TCP port has this line as its modem, with AT commands. While it is"
                   " connected, calls to the phone number ring there and only it answers them: ATA, or ATS0=1. With nobody connected the line works as usual, but for the numbers listed below.</p>"
                   "<p data-pane=serial><b>Allowed IPs</b><br>Up to 16 IPv4 addresses or subnets. Other IPs get no answer and are not logged. A change counts for the next connection. An IP that is no longer allowed is disconnected when it has no call.</p>"
                   "<p data-pane=serial><b>Numbers to answer</b><br>Up to 16, as the caller dials them. Only these ring at the computer; every other number, the phone number too, is"
                   " answered as without a serial port. A listed number rings until the caller gives up when no computer is connected or it does not answer. In a pattern X is any digit,"
                   " Z 1 to 9, N 2 to 9, [2-5] a range and a last dot one or more digits. Faxes, boards, services and the other line's number go before a pattern."
                   " With the TCP port at 0 the list is kept and has no effect.</p>"; break;
        case SETTINGS_RADIUS: help = "<p><b>RADIUS server</b><br>The server checks remote accounts before the local list.</p>"
            "<p><b>Pre-authentication</b><br>Assign RADIUS to a number to check the dialed digits before answering. An authenticated accept selects local PPP or an IPv4 L2TP tunnel. Rejection or timeout returns busy.</p>"; break;
        case SETTINGS_FAX:
            help = "<p><b>Receiving</b><br>Dial the <a href=/services#fax>fax number</a> from a fax machine on either line. Black and white, V.27ter, V.29 and V.17 up to 14400 bit/s, with or without error correction.</p>"
                   "<p><b>Storage</b><br>Faxes are kept in memory only: a restart or a firmware update loses them. A fax you downloaded makes room for new ones, the oldest first. One you did not is never dropped for room: when none is left, callers hear busy tone. Set a time to keep faxes to have old ones deleted.</p>"; break;
        case SETTINGS_CALLING:
            help = "<p><b>Dial</b><br>Number: the number of line 1 or line 2, set below. From: the number shown to the called side. When a modem answers, the server is the calling modem, at V.34 at most, and serves it like a caller.</p>"
                   "<p><b>Line to line</b><br>Give a line a number and the other line can dial it. The two are joined; nothing leaves the server.</p>"
                   "<p><b>Caller ID</b><br>A call from a line shows that line's number, a call of the server itself the server's number and name.</p><a href=/calls>View call log</a>"; break;
        case SETTINGS_NETWORK: help = "<p><b>Ethernet</b><br>Use DHCP for automatic addressing. A new address can change how you reach this page.</p>"; break;
        case SETTINGS_PROFILES:
            help = "<p><b>Default</b><br>Use the settings of the line that answered.</p>"
                   "<p><b>Named profiles</b><br>Enter a name and override modulation or ring count. Other settings follow the line. A fixed modulation disables extra protocols such as x2 and V.92.</p>"
                   "<p>Save here, then assign a profile under <a href=/services>Dialplan</a>.</p>"; break;
        case SETTINGS_L2TP:
            help = "<p><b>Remote PPP</b><br>The remote LNS handles login, addressing and routing. Save its IPv4 address, then select L2TP under <a href=/services>Dialplan</a>.</p>"
                   "<p><b>Privacy</b><br>L2TP does not encrypt traffic. Use a trusted network or a protected path. The optional shared secret authenticates the tunnel.</p>"; break;
        case SETTINGS_PPP:
            help = "<p><b>Both lines</b><br>These settings apply to Internet logins on both lines, from the next call on.</p>"
                   "<p><b>Server and client</b><br>The server is this device, the client the computer that connects.</p>"
                   "<p><b>Not offered</b><br>A client that asks for it is told no and goes on without it.</p>"
                   "<p><b>Encryption required</b><br>A client that does not encrypt is disconnected.</p>"
                   "<p><b>WebTV, consoles, L2TP</b><br>They keep their own PPP settings.</p>"
                   "<p><a href=/ppp/status>PPP status</a></p>"; break;
        case SETTINGS_SERVICES:
            help = "<p><b>Order</b><br>A WebTV line takes every call. On the others: the other line's number, fax number, line number, BBS, your numbers, Netstalgia, Protoweb, time service.</p>"
                   "<p><b>Local numbers</b><br>Enter 3 to 15 digits or a pattern. Local entries take priority over Netstalgia. Line and BBS numbers are reserved.</p>"
                   "<p><b>Patterns</b><br>Start with _. X matches any digit, Z matches 1 to 9, N matches 2 to 9. Use [1-5] for a range and a final dot for one or more digits. Exact numbers win. A pattern with a final dot gets what no other number ends first.</p>"
                   "<p><b>Marks</b><br>A call connects as soon as the digits are a complete number. A mark names the number that connects first or takes the call.</p>"
                   "<p><b>Modem profile</b><br>Default uses the answering line. Create exceptions in <a href=/profiles>Modem Profiles</a>.</p>"
                   "<p><b>Service</b><br>Raw TCP and Telnet need a host and port. L2TP uses your LNS. RADIUS checks the number before answering.</p>"
                   "<p><b>Terminal menu</b><br>Leave this off for PPP clients that wait for a prompt.</p>";
            break;
        case SETTINGS_SYSTEM: help = "<p><b>Time zone</b><br>For the times on the pages. Summer time is part of it.</p>"
                   "<p><b>Network time</b><br>If DHCP names no time server, those entered here are asked. With none at all the clock is not set.</p>"
                   "<p><b>Login</b><br>The administrator's password.</p>"; break;
        case SETTINGS_CONSOLES: help = "<p><b>Consoles</b><br>Select the game console and configure its online service.</p>"; break;
        default: help = "<p>Connect a computer on your network to the dial-out modem.</p>"; break;
        }
        page_help(&b, help);
        if (page == SETTINGS_LINE && can_standby)
            sb_puts(&b, "<p data-pane=telephone><b>Voltage</b><br>European lines have at least 38 V on hook (ES 202 971).</p>");
        if (page == SETTINGS_LINE && can_ring)
            sb_puts(&b, "<p data-pane=telephone><b>Ringing and caller ID</b><br>The region gives the default of both, but not of the ring frequency. For the caller ID choose what the telephone or modem on the line understands. DTMF and Japan carry the number alone, SDMF the number and always a date: 1 January, 00:00 while the clock is not set. Brazil sends nothing for a number that is not shown. The time zone is set under <a href=/system>System</a>.</p>");
        if (page == SETTINGS_LINE || page == SETTINGS_MODEM) {
            sb_puts(&b, port2 ? "<p><b>Line 2" : "<p><b>Line 1");
            sb_puts(&b, "</b><br>The next call uses your changes. PPP compression applies to all lines.</p>");
        }
        if (page != SETTINGS_WEBTV && page != SETTINGS_DIAG && page != SETTINGS_USERS)
            sb_puts(&b, "<p><a href=/>Check line status</a></p>");
        sb_puts(&b, PAGE_HELP_END);
    }
    if (error) {
        sb_puts(&b, page == SETTINGS_SERVICES ? "<p class=error><b>Not saved:</b> " : "<p><b>Not saved:</b> ");
        sb_html(&b, error, SETTINGS_MSG_MAX, 0);
        sb_puts(&b, "</p>\n");
    } else if (saved) {
        sb_puts(&b, "<p><b>Settings saved.</b></p>\n");
    }
    if (page == SETTINGS_FAX && fax_list && b.len + FAX_FORM_MAX < b.cap)
        b.len += fax_list(b.p + b.len, b.cap - b.len - FAX_FORM_MAX);
    if (page == SETTINGS_CALLING && calling_state && b.len + FAX_FORM_MAX < b.cap)
        b.len += calling_state(b.p + b.len, b.cap - b.len - FAX_FORM_MAX);
    sb_puts(&b, "<form method=\"post\" action=\""); sb_puts(&b, pages[own].path); sb_puts(&b, "\">\n");
    /* Enter in a field presses the form's first button: a Save first, out of
     * sight, so that it is never the Add button of a table */
    if (ON(SETTINGS_USERS) || page == SETTINGS_SERVICES)
        sb_puts(&b, "<input type=\"submit\" value=\"Save\" class=\"def\" tabindex=\"-1\" aria-hidden=\"true\">\n");
    if (port2) {
        sb_puts(&b, "<input type=\"hidden\" name=\""); sb_puts(&b, fields[F_PORT].name);
        sb_puts(&b, "\" value=\"2\">\n");
    }

    if (ON(SETTINGS_LINE)) {
    if (page) sb_puts(&b, "<div data-pane=telephone>");
    sb_puts(&b, "<section><h2>Telephone line</h2>\n<table>\n");
    row_open(&b, "Phone number");
    in_open(&b, "text", fields[F_NUMBER].name, -1, 22, CFG_NUMBER_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->line_number, sizeof c->line_number, 0); sb_puts(&b, "\">");
    row_close(&b, port2 ? "digits, * and #; empty: every number connects &middot; <a href=/services#line2>Dialplan</a>" : "digits, * and #; empty: every number connects &middot; <a href=/services#line1>Dialplan</a>");
    in_select(&b, "Service", F_SERVICE, c->service, cfg_n_service, t_service, CFG_SERVICE_COUNT);
    in_select(&b, "Region", F_TONES, c->line_tones, cfg_n_tones, t_tones, 2);
    in_int(&b, "Rings before answer", F_RINGS, c->rings, "1 to 10");
    if (page) {
        sb_puts(&b, "</table></section>\n");
        ring_form(&b, c);
        sb_puts(&b, "<div class=report id=serviceNote><b>WebTV / MSN TV</b>Any number and login are accepted. PPP encryption is off.<br>Server: ");
        sb_puts(&b, cfg_webtv_name(c->webtv_server));
        sb_puts(&b, " &middot; <a href=/webtv>WebTV settings</a></div></div><section data-pane=limits><h2>Call limits</h2><table>");
    }
    in_int(&b, "Busy signal", F_BUSY, c->busy_chance, "percent of calls, 0 to 100");
    in_int(&b, "Line drop", F_DROP, c->drop_mean_min,
           "mean minutes until the line drops at random, 0 = never");
    in_int(&b, "Session limit", F_SESSION, c->session_limit_min, "minutes, 0 = none");
    in_int(&b, "Idle timeout", F_IDLE, c->idle_timeout_min, "minutes without traffic, 0 = none");
    sb_puts(&b, "</table></section>\n");
    serial_form(&b, c);
    }
    if (ON(SETTINGS_CONSOLES)) {
    sb_puts(&b, "<section data-pane=dreamcast><h2>Dreamcast</h2>\n<table>\n");
    {
        static const char *const servers[] = { "Dreamcast Live", "DC-Net", "Other (raw PPP over TCP)" };
        static const char *const prefixes[] = { "Off", "On" };
        in_select(&b, "Dreamcast server", F_DCSERVER, c->dc.server, cfg_dc_servers, servers, CFG_DC_COUNT);
        row_open(&b, "Server address");
        in_open(&b, "text", fields[F_DCHOST].name, -1, 28, CFG_SVC_HOST_MAX);
        sb_puts(&b, " value=\""); sb_html(&b, c->dc.host, sizeof c->dc.host, 0); sb_puts(&b, "\">");
        row_close(&b, "host name or IPv4 address");
        in_int(&b, "TCP port", F_DCPORT, c->dc.port, "1 to 65535");
        in_select(&b, "Dialing prefixes", F_DCPREFIX, c->dc.prefixes, cfg_n_onoff, prefixes, 2);
    }
    sb_puts(&b, "</table><p>Dial the usual number for the selected server. With prefixes on, add <b>*69</b> for DC-Net"
                " or <b>*68</b> for Dreamcast Live for one call.</p>"
                "<p>DC-Net (" CFG_DC_HOST ":7654) requires a patched game and the ISP password <b>password</b>."
                " DC-Net and Other send PPP login and game traffic directly to the server over unencrypted TCP."
                " Only use trusted servers. Never reuse a personal password.</p><h2>Dreamcast Live</h2><table>\n");
    in_select(&b, "Dreamcast Now", F_DCNOW, c->dc_now, cfg_n_onoff, t_dcnow, 2);
    if (c->dc_now == 1 && dcnow_box[0]) {
        /* this box's name and picture at the site: a pop-up (/ui.js) of
         * the box's own form for them, which does the site's work (dcprof.h) */
        row_open(&b, "Dreamcast Now profile");
        sb_puts(&b, "<a class=secondary href=/dreamcast/now data-form>Edit profile</a> ");
        row_close(&b, "Your name and Gravatar picture at dreamcast.online/now.");
    }
    in_select(&b, "Console on the network", F_DCLAN, c->dc_lan, cfg_n_onoff, t_dclan, 2);
    in_select(&b, "Game ports from the router", F_DCUPNP, c->dc_upnp, cfg_n_onoff, t_dcupnp, 2);
    in_select(&b, "IWANGO games", F_DCIWANGO, c->dc_iwango, cfg_n_onoff, t_dciwango, 2);
    sb_puts(&b, "</table>\n<p>");
    if (page == SETTINGS_CONSOLES)
        sb_puts(&b, c->service == CFG_SERVICE_DREAMCAST ? "The service of this port is Dreamcast: these switches apply to Dreamcast Live. "
                                                         : "The service of this port is not Dreamcast (Line tab): these switches do nothing until it is. ");
    sb_puts(&b, "They only act on a port whose service is Dreamcast. Dreamcast Now sends a report to"
                " dcnow-2016.appspot.com every 15 seconds during a call (a hash of this box's hardware address"
                " and a hash of the game server's name), which is how that site shows who is online. Console on"
                " the network: the box asks the network's DHCP server for a second address and hands it to the"
                " console, which is then a host of its own and not behind this box's address. Game ports from"
                " the router: the network's router is asked by UPnP to pass the games' ports on, to the console"
                " when it has an address of its own, else to this box. IWANGO games (Sega Tetris, Aero Dancing, Golf Shiyouyo 2, Daytona USA): their servers of today stand"
                " inside a private network that is reached through an OpenVPN tunnel; with the switch on and a profile"
                " for that network stored (below), the box keeps the tunnel up. All four are off unless turned on. A"
                " change takes effect when the lines are free.</p></section>\n");
    }
    if (ON(SETTINGS_CONSOLES)) {
    sb_puts(&b, "<section data-pane=saturn><h2>Saturn</h2>\n<table>\n");
    in_select(&b, "Matchmaking", F_SATMATCH, c->sat_match, cfg_n_onoff, t_satmatch, 2);
    sb_puts(&b, "</table>\n<p>");
    if (page == SETTINGS_CONSOLES)
        sb_puts(&b, c->service == CFG_SERVICE_SATURN ? "The service of this port is Saturn: this switch is in force. "
                                                      : "The service of this port is not Saturn (Line tab): this switch does nothing until it is. ");
    sb_puts(&b, "Direct play always works: the waiting player dials 0, the other dials #a*b*c*d# with"
                " that player's address (the waiting box must be reachable on TCP 65432 and UDP 20001)."
                " Matchmaking, off unless turned on, instead pairs two players who dial the same game"
                " through the match server at saturn.dreampipe.net, and lets them find each other through"
                " home routers (STUN). With it on, dial #0NN# to wait for game NN or #NN to be paired as"
                " the caller. Turning it on makes this box a client of that server; no address of yours is"
                " sent but your game choice and public address are. A change takes effect at the next call.</p></section>\n");
    }
    if (ON(SETTINGS_MODEM)) {
    static const char *const modes[CFG_EXACT_COUNT] = {
        "Automatic", "V.90", "V.92", "x2", "K56flex", "V.34", "V.FC", "V.32terbo",
        "V.32bis", "V.32", "V.22bis", "V.22", "Bell 212A", "V.23", "V.21", "Bell 103", "HST"
    };
    if (page) sb_puts(&b, "<div data-pane=basic>");
    if (c->exact_mode > 0 && c->exact_mode < CFG_EXACT_COUNT) {
        sb_puts(&b, "<p>Incoming calls are set to <b>"); sb_puts(&b, modes[c->exact_mode]);
        sb_puts(&b, "</b>. Select Automatic under Advanced to use the modulation choices below.</p>");
    }
    sb_puts(&b, has_fxo ? "<section><h2>Modem (FXS)</h2>\n<table>\n" : "<section><h2>Modem</h2>\n<table>\n");
    row_open(&b, "Modulations");
    sb_puts(&b, "<div class=checkgrid>");
    sb_puts(&b, "<input type=\"hidden\" name=\""); sb_puts(&b, fields[F_MODS].name);
    sb_puts(&b, "\" value=\"1\">");
    {
        /* every modulation in one row, fastest first: the six of the
         * modulations list and the nine with switches of their own */
        static const short order[] = { -F_V92, 0, -F_X2, -F_K56, 1, -(F_OPT + CFG_OPT_VFC), -(F_OPT + CFG_OPT_TERBO), 2, 3, 4,
                                             -F_BELL212A, -F_BELL103, -F_V23, 5, -F_HST };
        static const char *const t_own[F_COUNT] = { [F_V92] = "V.92", [F_X2] = "x2", [F_K56] = "K56flex",
            [F_BELL212A] = "Bell 212A", [F_V23] = "V.23", [F_BELL103] = "Bell 103", [F_HST] = "HST",
            [F_OPT + CFG_OPT_VFC] = "V.FC", [F_OPT + CFG_OPT_TERBO] = "V.32terbo" };
        for (i = 0; i < (int)(sizeof order / sizeof order[0]); i++) {
            int o = order[i];
            if (i) sb_putc(&b, ' ');
            if (o >= 0) in_check(&b, F_V90 + o, (c->modulations >> o) & 1u, t_mods[o]);
            else in_check(&b, -o, own_switch(c, -o), t_own[-o]);
        }
    }
    sb_puts(&b, "</div>");
    row_close(&b, "");
    in_int(&b, "Max downstream", F_DOWN, c->max_down, "bit/s");
    in_int(&b, "Max upstream", F_UP, c->max_up, "bit/s, above 33600 with V.92 only");
    in_int(&b, "Transmit level", F_TXLEVEL, c->tx_level, "dBm0");
    in_int(&b, "V.90/V.92 power limit", F_V90LEVEL, c->v90_level, "dBm0, -16 to -6");
    in_select(&b, "V.8", F_V8, c->v8, cfg_n_onoff, t_v8, 2);
    in_select(&b, "V.42", F_V42, c->v42, cfg_n_onoff, t_v42, 2);
    in_select(&b, "MNP", F_MNP, c->mnp, cfg_n_onoff, t_onoff, 2);
    in_select(&b, "Modem compression", F_V42BIS, c->v42bis, cfg_n_onoff, t_v42bis, 2);
    row_open(&b, "PPP compression"); sb_puts(&b, "<a href=/ppp#encryption>Internet / PPP</a>"); row_close(&b, "");
    sb_puts(&b, "</table></section>\n");
    if (page == SETTINGS_MODEM) {
        sb_puts(&b, "</div><div data-pane=repair>");
        opt_section(&b, c, "Line repair", opt_repair, sizeof opt_repair / sizeof opt_repair[0], "</section>");
        sb_puts(&b, "</div><div data-pane=advanced><section><h2>Answer mode</h2><table>");
        in_select(&b, "Modulation", F_EXACT, c->exact_mode, cfg_exact_names, modes, CFG_EXACT_COUNT);
        sb_puts(&b, "</table><p>Automatic uses the Basic choices. Selecting one mode overrides those choices for incoming calls "
                    "and rejects a different initial connection. Rates still negotiate. Number profiles and fixed services take priority.</p></section>");
        sb_puts(&b, "<section><h2>V.34</h2><table>");
        in_select(&b, "Precoding", F_V34PRE, c->v34_precoding, cfg_v34pre_names, t_v34pre, CFG_V34PRE_COUNT);
        sb_puts(&b, "</table><p>What we send to a caller whose modem asks for precoding.</p></section>");
        opt_section(&b, c, "Advanced", opt_56k, sizeof opt_56k / sizeof opt_56k[0], "</section>");
        opt_section(&b, c, "HST and V.23", opt_hst, sizeof opt_hst / sizeof opt_hst[0], "</section>");
        opt_section(&b, c, "WebTV adaptations", opt_vfc, 1, "</section>");
        sb_puts(&b, "</div>");
    }
    }
    if (page == SETTINGS_DIALOUT && has_fxo) {
    sb_puts(&b, "<section><h2>Modem (FXO)</h2>\n<table>\n");
    in_int(&b, "Raw TCP port", F_DO_RAW, c->do_raw_port, "0 = off; the octets as they are, as a COM-over-TCP bridge sends them");
    in_int(&b, "RFC 2217 port", F_DO_RFC2217, c->do_rfc2217_port, "0 = off; telnet with the Com Port Control Option: DTR, DCD and RI too");
    sb_puts(&b, "</table>\n<p>The LINE jack is a modem for a computer on your network to dial out with: it"
                " connects to one of these TCP ports on the box's address and finds a Hayes modem (ATD to"
                " dial). Both are off until a port is set here; one computer at a time, and never a dial-up"
                " caller of the box. A change takes effect at once. The modem itself is set by AT commands,"
                " as any Hayes modem: AT+MS=V90 to offer V.90 (V.34 and below unless asked).</p></section>\n");
    }
    if (ON(SETTINGS_USERS)) {
    sb_puts(&b, "<section class=wide><h2>PPP Login</h2>\n<table>\n");
    row_open(&b, "Login, callback, multilink");
    sb_puts(&b, c->auth == CFG_AUTH_NONE ? "Login not needed" : "Login needed");
    sb_puts(&b, c->callback ? ", callback on" : ", callback off");
    sb_puts(&b, c->multilink ? ", multilink on" : ", multilink off"); sb_puts(&b, " &middot; <a href=/ppp>Internet / PPP</a>");
    row_close(&b, "");
    row_open(&b, "RADIUS");
    if (c->radius_on) { sb_puts(&b, "Enabled &middot; "); sb_ip(&b, c->radius_addr); }
    else sb_puts(&b, "Disabled");
    row_close(&b, "");
    sb_puts(&b, "</table></section><section><h2>Local Accounts<span class=state id=count>");
    sb_u64(&b, (unsigned)c->n_users);
    sb_puts(&b, " of ");
    sb_u64(&b, CFG_MAX_USERS);
    sb_puts(&b, "</span></h2><div class=\"x\"><table class=accounts>\n"
                "<thead><tr><th>#</th><th>User name</th><th>Password</th><th>Callback</th><th>Links</th><th>Action</th></tr></thead>\n<tbody id=\"urows\">\n");
    n = c->n_users < 0 ? 0 : c->n_users > CFG_MAX_USERS ? CFG_MAX_USERS : c->n_users;
    /* the users there are, and an empty row when there is none yet or Add
     * asked for one */
    for (i = 0; i < CFG_MAX_USERS && i < n + (n == 0) + add_rows; i++) {
        const char *name = i < n ? c->users[i].name : "";
        user_row(&b, i, name, len_of(name, sizeof c->users[i].name), i < n, i < n ? c->users[i].back : CFG_BACK_OFF, i < n && c->users[i].two_links ? 2 : 1);
    }
    sb_puts(&b, "</tbody></table></div>\n");
    if (n < CFG_MAX_USERS) add_button(&b, "utpl", "urows", CFG_MAX_USERS, 0);
    else sb_puts(&b, "<p class=bottom><input type=submit class=secondary name=add value=\"Add User\" disabled data-tpl=utpl data-rows=urows data-max=16></p>");
    sb_puts(&b, "<p class=muted>Callback to the line of the call. Optional: when the client asks for it. Required: after every login.</p>");
    sb_puts(&b, "<p class=muted>Links: how many lines the user may join into one connection.</p>");
    sb_puts(&b, "<noscript>To remove a user, empty its name and save.</noscript></section>\n");
    }
    if (page == SETTINGS_RADIUS) {
    sb_puts(&b, "<section><h2>RADIUS</h2>\n<table>\n");
    in_select(&b, "RADIUS", F_RADON, c->radius_on, cfg_n_onoff, t_radius, 2);
    in_addr(&b, "Server address", F_RADSERVER, c->radius_addr, "IPv4; empty: none");
    in_int(&b, "Port", F_RADPORT, c->radius_port, "1 to 65535; the standard one is 1812");
    row_open(&b, "Shared secret");
    in_password(&b, fields[F_RADSECRET].name, -1);
    row_close(&b, c->radius_secret[0] ? "A secret is set. Empty: keep it."
                                      : "No secret is set: one is needed to turn RADIUS on.");
    in_int(&b, "Timeout", F_RADTIMEOUT, c->radius_timeout, "seconds to wait for an answer, 1 to 10");
    in_int(&b, "Tries", F_RADTRIES, c->radius_tries, "times a login is sent, 1 to 5");
    in_select(&b, "Require Message-Authenticator", F_RADREQMA, c->radius_require_ma, cfg_n_onoff, t_reqma, 2);
    in_select(&b, "Accounting", F_RADACCT, c->radius_acct, cfg_n_onoff, t_acct, 2);
    in_int(&b, "Accounting port", F_RADACCTPORT, c->radius_acct_port, "1 to 65535; the standard one is 1813");
    in_int(&b, "Accounting interval", F_RADACCTEVERY, c->radius_acct_every,
           "minutes between reports of a call in progress, 1 to 1440; 0: as the RADIUS server says for the user");
    sb_puts(&b, "</table>\n<p>The order: each PPP login (PAP, CHAP, MS-CHAP) goes to the RADIUS server"
                " first, and when it accepts, the caller is in. When it rejects the login, or does not"
                " answer within the timeout times the tries, the user list on the Users page decides: a"
                " user listed there can always log in. An accept for a service other than PPP (Service-Type"
                " not Framed, or Callback Framed while callback is on) counts as a reject. Encryption works as"
                " with the list: the RADIUS server's MS-CHAP answer brings the keys. It can require it for a user"
                " (MS-MPPE-Encryption-Policy): that user's call is encrypted or it ends."
                " The server must know this box as a client, by its"
                " address and this secret. A WebTV box's own login is never sent. Require"
                " Message-Authenticator: keep it on; turn it off only for an old server that cannot send"
                " it. It is what keeps a forged answer (BlastRADIUS, CVE-2024-3596) from letting a caller"
                " in; with it off such an answer can.</p>\n"
                "<p>The RADIUS server can limit a user's call: its length (Session-Timeout), the time without"
                " traffic (Idle-Timeout) and the number of calls at a time (Port-Limit). An address for the"
                " client (Framed-IP-Address) must be the one this port gives its client; any other counts as a"
                " reject.</p>\n"
                "<p>Accounting reports the start and end of each client's call, its length, traffic and reason"
                " for ending, with the same server address and secret. A report without an answer is sent again"
                " for several minutes; calls never wait for it. It needs RADIUS on.");
    if (c->auth == CFG_AUTH_NONE)
        sb_puts(&b, " Login under <a href=/ppp>Internet / PPP</a> is not needed just now: nobody logs in, so the RADIUS server"
                    " is not asked.");
    sb_puts(&b, " A change takes effect at the next login.</p></section>\n");
    }
    if (page == SETTINGS_FAX) {
    sb_puts(&b, "<section><h2>Settings</h2>\n<table>\n");
    row_open(&b, "Fax number");
    in_open(&b, "text", fields[F_FAXNUM].name, -1, 16, CFG_SVC_NUMBER_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->fax_number, sizeof c->fax_number, 0); sb_puts(&b, "\">");
    row_close(&b, "3 to 15 digits, on either line; empty: no faxes &middot; <a href=/services#fax>Dialplan</a>");
    row_open(&b, "Our identification");
    in_open(&b, "text", fields[F_FAXID].name, -1, 22, CFG_FAX_ID_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->fax_id, sizeof c->fax_id, 0); sb_puts(&b, "\">");
    row_close(&b, "shown by the sending machine: digits, + and blanks; empty: the fax number");
    row_open(&b, "Highest speed");
    sb_puts(&b, "<select name=\""); sb_puts(&b, fields[F_FAXMAX].name); sb_puts(&b, "\">");
    for (i = CFG_FAX_SPEEDS - 1; i >= 0; i--) option(&b, cfg_fax_speeds[i], c->fax_max, NULL);
    sb_puts(&b, "</select> bit/s");
    row_close(&b, "a lower one can help on a bad line");
    in_int(&b, "Pages of a fax", F_FAXPAGES, c->fax_pages, "1 to 100 at most; the page after that is not confirmed, and the call ends");
    in_int(&b, "Keep faxes for", F_FAXKEEP, c->fax_keep, "hours, up to 8760; 0: no limit. Then they are deleted, <b>also those nobody has downloaded and those not sent yet</b>");
    sb_puts(&b, "</table></section>\n<section><h2>Send Received Faxes</h2>\n<table>\n");
    row_open(&b, "Send to");
    in_open(&b, "text", fields[F_FAXURL].name, -1, 40, CFG_DIAG_URL_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->fax_post_url, sizeof c->fax_post_url, 0); sb_puts(&b, "\">");
    row_close(&b, "ftp://server/folder, https://server/path or http://server/path; a port: server:2121. Empty: nowhere");
    row_open(&b, "User name");
    in_open(&b, "text", fields[F_FAXUSER].name, -1, 22, CFG_SECRET_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->fax_post_user, sizeof c->fax_post_user, 0); sb_puts(&b, "\">");
    row_close(&b, "https and http: empty sends the password as a bearer token");
    row_open(&b, "Password");
    in_password(&b, fields[F_FAXSECRET].name, -1);
    row_close(&b, c->fax_post_secret[0] ? "A password is set. Empty: keep it; it goes when the address changes." : "No password is set.");
    in_select(&b, "Delete after sending", F_FAXDEL, c->fax_post_delete, cfg_n_onoff, t_faxdel, 2);
    sb_puts(&b, "</table><p>Each fax is sent as a TIFF file when both lines are free, and tried again until the server has it."
                " With ftp:// and http:// the password and the fax are not encrypted: anyone on the way can read them."
                " https:// needs a server with a Let's Encrypt certificate.</p></section>\n");
    }
    if (page == SETTINGS_CALLING) {
    sb_puts(&b, "<section><h2>Settings</h2>\n<table>\n");
    in_select(&b, "Calling", F_CALLON, c->call_on, cfg_n_onoff, t_calling, 2);
    for (i = 0; i < (two_ports ? 2 : 1); i++) {
        row_open(&b, i ? "Number of line 2" : "Number of line 1");
        in_open(&b, "text", fields[F_CALLNUM1 + i].name, -1, 16, CFG_SVC_NUMBER_MAX);
        sb_puts(&b, " value=\""); sb_html(&b, c->call_number[i], sizeof c->call_number[i], 0); sb_puts(&b, "\">");
        row_close(&b, i ? "what line 1 dials to reach it, 2 to 15 digits; empty: it cannot be dialed &middot; <a href=/services#call2>Dialplan</a>"
                        : "what line 2 dials to reach it, 2 to 15 digits; empty: it cannot be dialed &middot; <a href=/services#call1>Dialplan</a>");
    }
    in_int(&b, "Rings", F_CALLRINGS, c->call_rings, "1 to 10, then the call is not answered");
    sb_puts(&b, "</table></section>\n<section><h2>Caller ID</h2>\n<table>\n");
    in_select(&b, "Identity", F_CALLIDENT, c->call_identity, cfg_n_identity, t_identity, 3);
    row_open(&b, "Server's number");
    in_open(&b, "text", fields[F_CALLFROM].name, -1, 22, CFG_CALL_FROM_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->call_from, sizeof c->call_from, 0); sb_puts(&b, "\">");
    row_close(&b, "shown for calls of the server itself: up to 20 digits");
    row_open(&b, "Server's name");
    in_open(&b, "text", fields[F_CALLNAME].name, -1, 22, CFG_CALL_NAME_MAX);
    sb_puts(&b, " value=\""); sb_html(&b, c->call_name, sizeof c->call_name, 0); sb_puts(&b, "\">");
    row_close(&b, "up to 50 characters; North America sends 15");
    sb_puts(&b, "</table><p>The format for each line is under <a href=/line>Line Settings</a>.</p></section>\n");
    }
    if (ON(SETTINGS_NETWORK)) {
    sb_puts(&b, "<section><h2>Ethernet</h2>\n<table>\n");
    row_open(&b, "Address from");
    sb_puts(&b, "<select name=\"lan\">");
    for (i = 1; i >= 0; i--) {
        sb_puts(&b, "<option value=\""); sb_puts(&b, cfg_n_lan[i]);
        sb_puts(&b, c->lan_dhcp == i ? "\" selected>" : "\">");
        sb_puts(&b, t_lan[i]); sb_puts(&b, "</option>");
    }
    sb_puts(&b, "</select>");
    row_close(&b, "");
    in_addr(&b, "Address", F_ADDRESS, c->lan_addr, "static only");
    in_addr(&b, "Netmask", F_NETMASK, c->lan_netmask, "static only");
    in_addr(&b, "Gateway", F_GATEWAY, c->lan_gateway, "static only; empty: none");
    in_select(&b, "IPv6", F_IPV6, c->ipv6, cfg_n_onoff, t_ipv6, 2);
    in_select(&b, "Callers' names", F_DNSRELAY, c->dns_relay, cfg_n_onoff, t_dnsrelay, 2);
    in_addr(&b, "DNS server 1", F_DNS1, c->dns[0], "empty: none");
    in_addr(&b, "DNS server 2", F_DNS2, c->dns[1], "both empty, with the box answering: the network's own");
    in_addr(&b, "WINS server 1", F_WINS1, c->wins[0], "names of Windows computers, for the clients; empty: none");
    in_addr(&b, "WINS server 2", F_WINS2, c->wins[1], "empty: none");
    sb_puts(&b, "</table>\n<p>The Ethernet settings are used from the next restart on. Whatever is"
                " set here, the box also answers on " PAGE_RESCUE_IP " (put the computer on"
                " 169.254.x.x, netmask 255.255.0.0).</p>\n<p>With the box answering the callers'"
                " names, a caller's name server is the box's own dial-up address. It asks the servers"
                " above (or, with both empty, the ones your network gave the box) and answers no"
                " IPv6 addresses: the dial-up link carries IPv4 only, and a caller with an IPv6 stack"
                " (Windows XP with IPv6 installed) would otherwise try addresses it cannot reach.</p></section>\n");

    }
    if (ON(SETTINGS_SYSTEM)) {
    if (page) sb_puts(&b, "<div data-pane=general>");
    time_form(&b, c);
    sb_puts(&b, "<section><h2>Login</h2>\n<table>\n");
    row_open(&b, "Admin password");
    in_password(&b, fields[F_ADMINPW].name, -1);
    row_close(&b, strcmp(c->admin_password, "admin") == 0
        ? "This is still the factory password (admin): set another one. The user name is admin."
        : c->admin_password[0]
        ? "A password is set (user name admin). Empty: keep it."
        : "No password is set: anyone on the LAN can change these settings."
          " With one, the user name is admin.");
    row_open(&b, "Remove");
    in_check(&b, F_ADMINCLR, 0, "remove the admin password");
    row_close(&b, "");
    sb_puts(&b, "</table></section>\n");
    }
    if (page == SETTINGS_DIAG) {
    static const char *const rec_labels[] = { "Off", "On" };
    sb_puts(&b, "<section class=wide><h2>Failed Call Reports<span class=state>");
    sb_puts(&b, c->diag_auto ? "On" : "Off");
    sb_puts(&b, "</span></h2><div class=help>Netstalgia support can use these reports to investigate connection failures. Only failed calls can be sent automatically.</div><table>"
                "<tr><th>Destination</th><td>Netstalgia &middot; HTTPS</td></tr>"
                "<tr><th>Recording</th><td>Up to 40 seconds of start-up and up to 15 seconds of the latest detected retrain.</td></tr>"
                "<tr><th>Call log</th><td>Negotiation timeline, retrains and any modem error.</td></tr>"
                "<tr><th>System logs</th><td>Redacted modem events for this call.</td></tr>"
                "<tr><th>Device details</th><td>Device ID, firmware version, line and call time.</td></tr></table>"
                "<div class=permission><input type=\"hidden\" name=\"diag_form\" value=\"1\">");
    in_check(&b, F_AUTO, c->diag_auto, two_ports ? "Automatically send a diagnostic report to Netstalgia after each failed call on either line."
                                              : "Automatically send a diagnostic report to Netstalgia after each failed call.");
    sb_puts(&b, "</div><div class=report id=summary aria-live=polite>");
    sb_puts(&b, c->diag_auto ? "Enabled for future failed calls." : "Automatic reporting is off.");
    sb_puts(&b, "</div></section><section class=wide><h2>Full Call Recording</h2>"
                "<div class=permission>");
    in_check(&b, F_FULL, c->diag_full, "Record full calls on enabled lines until I turn this off.");
    sb_puts(&b, "</div><p>Use only with permission from everyone on the call. Audio can expose passwords and private traffic. "
                "Change the factory administrator password and turn off automatic reports. Downloads use plain HTTP. Use a trusted LAN.</p>"
                "<p>The next call replaces the last recording in RAM. Recording stops at hangup or when the buffer fills. "
                "Open Call Log to download it. Full calls are never sent automatically or to a custom upload address. Turning this off discards the full recording.</p>"
                "</section><div class=actions><input class=action type=submit value=\"Save Settings\">"
                "<input class=secondary type=reset value=Cancel></div><details><summary>Local recording and manual uploads</summary>"
                "<section><h2>Recording by line</h2><table>");
    in_select(&b, "Line 1", F_OPT + CFG_OPT_STARTUP_REC, CFG_ON(c, CFG_OPT_STARTUP_REC), cfg_n_onoff, rec_labels, 2);
    if (two_ports) in_select(&b, "Line 2", F_REC2, CFG_ON(&c->port2, CFG_OPT_STARTUP_REC), cfg_n_onoff, rec_labels, 2);
    sb_puts(&b, "</table><p>In start-up mode you can also send a recording manually if a call reached data mode, retrained at least twice and ended normally. The next recording replaces the previous one in memory.</p>"
                "</section><section><h2>Manual uploads</h2><table>");
    row_open(&b, "Upload address");
    in_open(&b, "text", fields[F_DIAGURL].name, -1, 50, CFG_DIAG_URL_MAX);
    sb_puts(&b, " placeholder=\"https://example.net/debug/capture\" value=\"");
    sb_html(&b, c->diag_url, sizeof c->diag_url, 0);
    sb_puts(&b, "\">");
    row_close(&b, "HTTPS only. Leave empty for built-in Netstalgia uploads if provisioned.");
    row_open(&b, "Token header");
    in_open(&b, "text", fields[F_DIAGHDR].name, -1, 24, CFG_DIAG_HEADER_MAX);
    sb_puts(&b, " value=\"");
    sb_html(&b, c->diag_header, sizeof c->diag_header, 0);
    sb_puts(&b, "\">");
    row_close(&b, "the request header the token goes in");
    row_open(&b, "Token");
    in_password(&b, fields[F_DIAGTOKEN].name, -1);
    row_close(&b, c->diag_token[0] ? "A token is set. Empty: keep it."
                                   : "The built-in token, if present, works only for Netstalgia.");
    row_open(&b, "Remove");
    in_check(&b, F_DIAGTOKCLR, 0, "remove the token");
    row_close(&b, "");
    sb_puts(&b, "</table><p>Custom destinations apply only to manual start-up reports.</p></section></details>");
    }
    if (page == SETTINGS_PROFILES) profiles(&b, c);
    if (ON(SETTINGS_PPP)) ppp_form(&b, c, error != NULL);
    if (page == SETTINGS_L2TP) {
        sb_puts(&b, "<section><h2>L2TP Network Server</h2><table>");
        in_addr(&b, "LNS address", F_LNS, c->lns, "IPv4, UDP port 1701. Leave empty to disable.");
        row_open(&b, "PPP username domain");
        in_open(&b, "text", "realm", -1, 24, CFG_NAME_MAX);
        sb_puts(&b, " value=\""); sb_html(&b, c->realm, sizeof c->realm, 0); sb_puts(&b, "\">");
        row_close(&b, "Optional. Enter example.net to forward user@example.net logins. The LNS must restart PPP.");
        row_open(&b, "Tunnel secret"); in_password(&b, fields[F_TUNNEL].name, -1);
        row_close(&b, c->tunnel_secret[0] ? "Secret set. Leave blank to keep it." : "Optional. No secret set.");
        if (c->tunnel_secret[0]) {
            row_open(&b, "Remove secret"); in_check(&b, F_TUNCLEAR, 0, "Clear the stored secret"); row_close(&b, "");
        }
        sb_puts(&b, "<tr><th>LAC host name</th><td>v90d</td></tr></table></section>");
    }
    if (page == SETTINGS_SERVICES) {
        n = c->n_services < 0 ? 0 : c->n_services > CFG_MAX_SERVICES ? CFG_MAX_SERVICES : c->n_services;
        sb_puts(&b, "<section><h2>Numbers to services<span class=state id=svcCount>");
        sb_u64(&b, (unsigned)n);
        sb_puts(&b, " of ");
        sb_u64(&b, CFG_MAX_SERVICES);
        sb_puts(&b, "</span></h2><div class=x><table class=routes>"
                    "<thead><tr><th>#</th><th>Number</th><th>Name</th><th>Modem Profile</th><th>Service</th><th>Host</th><th>Port</th><th hidden>Action</th></tr></thead>"
                    "<tbody id=\"srows\">\n");
        for (i = 0; i < CFG_MAX_SERVICES && i < n + (n == 0) + add_rows; i++)
            svc_row(&b, c, i, i < n ? &c->services[i] : NULL);
        sb_puts(&b, "</tbody></table></div>\n");
        add_button(&b, "stpl", "srows", CFG_MAX_SERVICES, i >= CFG_MAX_SERVICES);
        sb_puts(&b, "<noscript>Clear all the fields in a row and save to remove it.</noscript></section>"
                    "<section id=dialing><h2>Dialing options</h2><table>");
        in_select(&b, "Netstalgia's numbers", F_SVCNET, c->svc_netstalgia, cfg_n_onoff, t_svcnet, 2);
        in_select(&b, "Terminal menu", F_SVCMENU, c->svc_menu, cfg_n_onoff, t_svcmenu, 2);
        sb_puts(&b, "</table></section>\n");
        built_in(&b, c);
    }
    if (page == SETTINGS_WEBTV) {
    sb_puts(&b, "<section class=wide><h2>WebTV / MSN TV</h2><table>");
    {   /* the servers' names as the log has them (cfg_webtv_name) */
        const char *t[CFG_WTV_COUNT]; int i;
        for (i = 0; i < CFG_WTV_COUNT - 1; i++) t[i] = cfg_webtv_name(i);
        t[CFG_WTV_OTHER] = "Other: the address below";
        in_select(&b, "WebTV server", F_WTV, c->webtv_server, n_wtv, t, CFG_WTV_COUNT);
    }
    in_addr(&b, "Its address", F_WTVADDR, c->webtv_server == CFG_WTV_OTHER ? c->webtv_addr : 0, "");
    sb_puts(&b, "</table><div class=report>This server applies to all lines using the WebTV service.</div></section>"
                "<section><h2>Service by Line</h2><table class=list><tr><th>Port</th><th>Current service</th><th>Settings</th></tr>");
    for (i = 0; i <= two_ports; i++) {
        int svc = i ? c->port2.service : c->service;
        static const char *const names[] = { "Internet", "Archive", "Dreamcast", "Saturn", "WebTV" };
        sb_puts(&b, i ? "<tr><td>Line 2</td><td>" : "<tr><td>Line 1</td><td>");
        sb_puts(&b, (unsigned)svc < CFG_SERVICE_COUNT ? names[svc] : "-");
        sb_puts(&b, i ? "</td><td><a href=/line2>Edit line 2</a></td></tr>" : "</td><td><a href=/line>Edit line 1</a></td></tr>");
    }
    sb_puts(&b, "</table></section>");
    }
    if (page != SETTINGS_DIAG)
        sb_puts(&b, "<div class=actions><input type=\"submit\" class=action value=\"Save Settings\">"
                    "<input type=reset class=secondary value=Cancel></div>");
    if (page == SETTINGS_SYSTEM) sb_puts(&b, "</div>");
    sb_puts(&b, "</form>\n");
    /* the new rows the Add button copies (outside the form: never posted) */
    if (ON(SETTINGS_USERS)) {
        sb_puts(&b, "<template id=\"utpl\">"); user_row(&b, ROW_TEMPLATE, "", 0, 0, CFG_BACK_OFF, 1); sb_puts(&b, "</template>\n");
    }
    if (page == SETTINGS_SERVICES) {
        sb_puts(&b, "<template id=\"stpl\">"); svc_row(&b, c, ROW_TEMPLATE, NULL); sb_puts(&b, "</template>\n");
    }
    if (page == SETTINGS_CONSOLES) {
        /* one profile for the box, whichever port's page this is; posted as
         * it is (text/plain), since it is longer than a form field may be */
        sb_puts(&b, "<section data-pane=dreamcast><h2>VPN profile for the IWANGO games</h2>\n"
                    "<form method=\"post\" action=\"/dreamcast/vpn\" enctype=\"text/plain\">\n<p>");
        if (vpn_stored) { sb_puts(&b, "A profile is stored (server "); sb_html(&b, vpn_remote, sizeof vpn_remote, 0); sb_puts(&b, ")."); }
        else sb_puts(&b, "No profile is stored.");
        sb_puts(&b, " It is an OpenVPN client profile (.ovpn) with its certificates and keys inside it, from whoever"
                    " runs the network the games' servers are in; this firmware does not come with one. Paste it"
                    " here. It is checked, kept with the settings, and not shown again. One profile serves both"
                    " ports.</p>\n<p><textarea name=\"profile\" rows=\"8\" cols=\"70\" spellcheck=\"false\"></textarea></p>\n"
                    "<p class=\"act\"><input type=\"submit\" value=\"Store the profile\"></p>\n</form>\n");
        if (vpn_stored)
            sb_puts(&b, "<form method=\"post\" action=\"/dreamcast/vpn\" enctype=\"text/plain\">\n"
                        "<p class=\"act\"><input type=\"hidden\" name=\"remove\" value=\"1\">"
                        "<input type=\"submit\" value=\"Remove the stored profile\"></p>\n</form>\n");
        sb_puts(&b, "</section>\n");
    }
    if (page == SETTINGS_SERVICES) {
#define SVC_NOTE "<div class=bottom>The box refreshes this signed directory daily when enabled.</div></section>\n"
        /* room kept for what follows the rows */
        static const char tail[] = "</table></div>\n<p>... and 00000 more.</p>" SVC_NOTE PAGE_RAIL_END PAGE_END;
        sb_puts(&b, "<section class=directory><h2>Netstalgia's numbers</h2>\n");
        if (!c->svc_netstalgia) sb_puts(&b, "<p>Off: the box does not answer these.</p>\n");
        if (svc_rows && b.cap > b.len + sizeof tail + 128) {
            int shown = 0, left = 0;
            sb_puts(&b, "<div class=\"x\"><table>\n<tr><th>Number</th><th>Name</th><th>Mode</th><th>Host</th></tr>\n");
            b.len += svc_rows(c, b.p + b.len, b.cap - b.len - sizeof tail, &shown, &left);
            if (!shown) sb_puts(&b, "<tr><td colspan=\"4\">None yet.</td></tr>\n");
            sb_puts(&b, "</table></div>\n");
            if (left) { sb_puts(&b, "<p>... and "); sb_u64(&b, (uint64_t)left); sb_puts(&b, " more.</p>"); }
        } else if (!svc_rows) sb_puts(&b, "<p>No list.</p>\n");
        sb_puts(&b, SVC_NOTE);
#undef SVC_NOTE
    }
    if (ON(SETTINGS_SYSTEM))
        sb_puts(&b, "<div data-pane=maintenance><form method=\"post\" action=\"/restart\">\n"
                    "<section><h2>Restart</h2>\n<p>Restarts the box. A call in progress is cut off;"
                    " the box is back in about 20 seconds.</p>\n"
                    "<p><input type=\"submit\" value=\"Restart\"></p></section>\n"
                    "</form></div>\n");
    if (page) sb_puts(&b, PAGE_RAIL_END);
    sb_puts(&b, PAGE_END);
#undef ON
    return sb_end(&b);
}

/* ---- the decoder ----------------------------------------------------------- */

typedef struct {
    cfg_t      *out;
    uint64_t    seen[3];                    /* bit per fixed field (F_COUNT of them: at most 192) */
    unsigned    user_seen, pass_seen, back_seen, link_seen;    /* bit per row */
    cfg_user_t  row[CFG_MAX_USERS];         /* names and passwords as posted */
    unsigned    svc_seen[S_COLS];           /* bit per service row */
    char        svc[S_COLS][CFG_MAX_SERVICES][VAL_MAX + 1];   /* the service rows as posted */
    int         sw[F_COUNT];                /* the 0/1 fields: -1 = not posted */
    char        admin_pw[CFG_SECRET_MAX + 1];
    char        rad_secret[CFG_SECRET_MAX + 1];   /* the RADIUS secret as posted, "" = keep */
    char        tunnel_secret[CFG_SECRET_MAX + 1];
    char        fax_secret[CFG_SECRET_MAX + 1];
    char        diag_token[CFG_SECRET_MAX + 1];   /* the upload token as posted, "" = keep */
    char        wtv_addr[VAL_MAX + 1];      /* the WebTV server's address as posted (F_WTVADDR) */
    int         invalid;
    int         port2;                      /* the line and modem fields are port 2's */
    int         own_zone;                   /* the zone list says Other: the rule field counts */
    int         add;                        /* the Add button: a new empty row after saving */
    int         bad;                        /* not a form of ours after all */
    char        msg[SETTINGS_MSG_MAX];
} form_t;

/* the config section a field belongs to, for messages */
static const char *sec_of(const form_t *f, int fi)
{
    const char *s = fsec(fi);
    if (!f->port2) return s;
    if (strcmp(s, "line") == 0) return "line2";
    if (strcmp(s, "modem") == 0) return "modem2";
    return s;
}

/* the config key a field sets, for messages: port 2's own key where it has
 * one outside [line2] and [modem2] */
static const char *key_of(const form_t *f, int fi)
{
    (void)f;
    /* the RADIUS page's fields carry the section in their names */
    if (fi == F_RADON) return "enabled";
    if (fi > F_RADON && fi <= F_RADACCTEVERY) return fields[fi].name + 7;
    if (fi == F_FAXMAX) return "max_speed";
    if (fi >= F_FAXDEL && fi <= F_FAXPAGES) return fields[fi].name + 4;
    if (fi == F_CALLON) return "enabled";
    if (fi > F_CALLON && fi <= F_CALLNAME) return fields[fi].name + 5;
    /* and the upload's, in [diag] */
    if (fi == F_DIAGURL || fi == F_DIAGHDR || fi == F_DIAGTOKEN) return fields[fi].name + 5;
    return fname(fi);
}

/* a value without the blanks at its ends, into out[VAL_MAX + 1] */
static const char *trimmed(const char *v, char out[VAL_MAX + 1])
{
    size_t n;
    while (*v == ' ') v++;
    n = strlen(v);
    while (n && v[n - 1] == ' ') n--;
    memcpy(out, v, n); out[n] = '\0';
    return out;
}

/* note the first thing that is wrong with a value */
static void fail(form_t *f, const char *fmt, ...)
{
    va_list ap;
    if (f->invalid) return;
    f->invalid = 1;
    va_start(ap, fmt);
    vsnprintf(f->msg, sizeof f->msg, fmt, ap);
    va_end(ap);
}

/* Decode the urlencoded value p[0..n) into out (NUL terminated, at most
 * max octets; *len gets the full decoded length, which may be more).
 * -1 if it is malformed: a broken percent escape, a NUL however written,
 * or an octet that a form encoder never leaves bare. */
static int decode_max(const char *p, size_t n, char *out, size_t max, size_t *len)
{
    size_t i = 0, o = 0;
    while (i < n) {
        unsigned ch = (unsigned char)p[i++];
        if (ch == '%') {
            int hi = i < n ? cfg_hexval(p[i]) : -1;
            int lo = i + 1 < n ? cfg_hexval(p[i + 1]) : -1;
            if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) return -1;
            ch = (unsigned)(hi * 16 + lo);
            i += 2;
        } else if (ch == '+') {
            ch = ' ';
        } else if (ch <= 0x20 || ch == 0x7f || ch == '=' || ch == '&') {
            return -1;
        }
        if (o < max) out[o] = (char)ch;
        o++;
    }
    out[o < max ? o : max] = '\0';
    *len = o;
    return 0;
}
/* the same into VAL_MAX octets, every field's but the upload URL's */
static int decode(const char *p, size_t n, char out[VAL_MAX + 1], size_t *len)
{
    return decode_max(p, n, out, VAL_MAX, len);
}

/* the row of a name that is prefix and a row number 0..max-1, no leading zero; -1 if none */
static int row_of(const char *p, size_t n, const char *prefix, int max)
{
    size_t pl = strlen(prefix);
    int row;
    if (n <= pl || n > pl + 2 || memcmp(p, prefix, pl) != 0) return -1;
    if (p[pl] < '0' || p[pl] > '9') return -1;
    row = p[pl] - '0';
    if (n == pl + 2) {
        if (row == 0 || p[pl + 1] < '0' || p[pl + 1] > '9') return -1;
        row = row * 10 + (p[pl + 1] - '0');
    }
    return row < max ? row : -1;
}

/* F_ index of the field name p[0..n), F_USER + row, F_PASS + row,
 * F_BACK + row, F_LINK + row, F_SVC + 100 * column + row, or -1 */
static int field_of(const char *p, size_t n)
{
    int f, k;
    for (f = 0; f < F_COUNT; f++) {
        const char *z = fname(f);
        if (n && z[0] == p[0] && strlen(z) == n && memcmp(z, p, n) == 0) return f;
    }
    for (k = 0; k < S_COLS; k++)
        if ((f = row_of(p, n, svc_col[k], k >= P_NAME ? CFG_PROFILES : CFG_MAX_SERVICES)) >= 0) return F_SVC + 100 * k + f;
    if (n >= 5 && n <= 6 && (memcmp(p, "user", 4) == 0 || memcmp(p, "pass", 4) == 0 || memcmp(p, "back", 4) == 0 || memcmp(p, "link", 4) == 0)) {
        int row = p[4] - '0';
        if (row < 0 || row > 9) return -1;
        if (n == 6) {
            if (row != 1 || p[5] < '0' || p[5] > '9') return -1;    /* no leading zero */
            row = 10 + (p[5] - '0');
        }
        if (row >= CFG_MAX_USERS) return -1;
        return (p[0] == 'u' ? F_USER : p[0] == 'p' ? F_PASS : p[0] == 'b' ? F_BACK : F_LINK) + row;
    }
    return -1;
}

/* decimal number of 1 to 9 digits, blanks around it allowed */
static int get_num(const char *v, int *out)
{
    long n = 0;
    int digits = 0;
    while (*v == ' ') v++;
    while (*v >= '0' && *v <= '9') {
        if (++digits > 9) return -1;
        n = n * 10 + (*v++ - '0');
    }
    while (*v == ' ') v++;
    if (digits == 0 || *v != '\0') return -1;
    *out = (int)n;
    return 0;
}

/* a number that may be below zero (the transmit level, in dBm0): an
 * optional '-' straight before the digits */
static int get_snum(const char *v, int *out)
{
    int neg = 0;
    while (*v == ' ') v++;
    if (*v == '-') { neg = 1; v++; }
    if (*v < '0' || *v > '9') return -1;        /* "- 5", "--5": not a number */
    if (get_num(v, out)) return -1;
    if (neg) *out = -*out;
    return 0;
}

static void set_num(form_t *f, int fi, int *field, const char *v)
{
    char sv[41];
    if (get_num(v, field))
        fail(f, "[%s] %s: '%s' is not a number", sec_of(f, fi), key_of(f, fi), cfg_safe(v, sv));
}

static void set_snum(form_t *f, int fi, int *field, const char *v)
{
    char sv[41];
    if (get_snum(v, field))
        fail(f, "[%s] %s: '%s' is not a number", sec_of(f, fi), key_of(f, fi), cfg_safe(v, sv));
}

/* an address field: blanks around it allowed; empty = none where that is allowed */
static void set_addr(form_t *f, int fi, uint32_t *field, const char *v, int none_ok)
{
    char t[16], sv[41];
    size_t n;
    uint32_t a;

    while (*v == ' ') v++;
    n = strlen(v);
    while (n && v[n - 1] == ' ') n--;
    if (n == 0 && none_ok) { *field = 0; return; }
    if (n < sizeof t) { memcpy(t, v, n); t[n] = '\0'; }
    if (n >= sizeof t || cfg_parse_ip(t, &a))
        fail(f, "[%s] %s: '%s' is not an IPv4 address", sec_of(f, fi), key_of(f, fi), cfg_safe(v, sv));
    else
        *field = a;
}

static void set_enum(form_t *f, int fi, int *field, const char *v, const char *const *names,
                     int count, const char *list)
{
    char sv[41];
    int i;
    for (i = 0; i < count; i++)
        if (strcmp(names[i], v) == 0) { *field = i; return; }
    fail(f, "[%s] %s: '%s' is not one of: %s", sec_of(f, fi), key_of(f, fi), cfg_safe(v, sv), list);
}

/* one decoded field into the form */
static void set_field(form_t *f, int fi, const char *v, size_t len)
{
    cfg_t *c = f->out;
    char sv[41];

    if (fi >= F_SVC) {
        int k = (fi - F_SVC) / 100, row = (fi - F_SVC) % 100;
        memcpy(f->svc[k][row], v, (len > VAL_MAX ? VAL_MAX : len) + 1);
        if (len > VAL_MAX) fail(f, "[services] service %d: %s is too long", row + 1, svc_col[k]);
        return;
    }
    if (fi >= F_LINK) {
        if (len != 1 || (*v != '1' && *v != '2')) fail(f, "[ppp] user %d: links: 1 or 2", fi - F_LINK + 1);
        else f->row[fi - F_LINK].two_links = *v == '2';
        return;
    }
    if (fi >= F_BACK) {
        if (len != 1 || *v < '0' || *v >= '0' + CFG_BACK_COUNT) fail(f, "[ppp] user %d: callback: 0 off, 1 optional or 2 required", fi - F_BACK + 1);
        else f->row[fi - F_BACK].back = (uint8_t)(*v - '0');
        return;
    }
    if (fi >= F_PASS) {
        if (len > CFG_SECRET_MAX)
            fail(f, "[ppp] user %d: password is longer than %d octets", fi - F_PASS + 1, CFG_SECRET_MAX);
        else
            memcpy(f->row[fi - F_PASS].secret, v, len + 1);
        return;
    }
    if (fi >= F_USER) {
        if (len > CFG_NAME_MAX)
            fail(f, "[ppp] user %d: name is longer than %d octets", fi - F_USER + 1, CFG_NAME_MAX);
        else
            memcpy(f->row[fi - F_USER].name, v, len + 1);
        return;
    }
    if (fi >= F_OPT && fi <= F_OPT_LAST && !OPT_CHECKBOX(fi - F_OPT)) {
        /* a further switch's select: on or off */
        int on = CFG_ON(c, fi - F_OPT);
        set_enum(f, fi, &on, v, cfg_n_onoff, 2, "on, off");
        c->opts = on ? c->opts | CFG_OPT(fi - F_OPT) : c->opts & ~CFG_OPT(fi - F_OPT);
        return;
    }
    if (fields[fi].key) {
        /* a field that mirrors a key of the file: read as its row says */
        const cfg_key_t *d = &cfg_keys[fields[fi].key - 1];
        void *p = (char *)c + d->off;
        switch (d->type & T_MASK) {
        case T_INT:    if (d->lo < 0) set_snum(f, fi, p, v); else set_num(f, fi, p, v); return;
        case T_ENUM:   set_enum(f, fi, p, v, cfg_enums[d->lo].names, cfg_enums[d->lo].count, cfg_enums[d->lo].list); return;
        case T_IP:     set_addr(f, fi, p, v, 0); return;
        case T_IPNONE: set_addr(f, fi, p, v, 1); return;
        default:       break;
        }
    }
    switch (fi) {
    case F_REC2: {
        int on = CFG_ON(&c->port2, CFG_OPT_STARTUP_REC);
        if (!two_ports || f->port2) { f->bad = 1; break; }
        set_enum(f, fi, &on, v, cfg_n_onoff, 2, "on, off");
        if (on) c->port2.opts |= CFG_OPT(CFG_OPT_STARTUP_REC);
        else c->port2.opts &= ~CFG_OPT(CFG_OPT_STARTUP_REC);
        break;
    }
    case F_NUMBER:
        if (len > CFG_NUMBER_MAX) {
            fail(f, "[%s] number: longer than %d characters", sec_of(f, fi), CFG_NUMBER_MAX);
            break;
        }
        memset(c->line_number, 0, sizeof c->line_number);
        if (strcmp(v, "any") != 0) memcpy(c->line_number, v, len);
        break;
    case F_FAXNUM:
    case F_FAXID:
    case F_FAXURL:
    case F_FAXUSER: {
        char *to = fi == F_FAXNUM ? c->fax_number : fi == F_FAXID ? c->fax_id : fi == F_FAXURL ? c->fax_post_url : c->fax_post_user;
        size_t max = fi == F_FAXNUM ? CFG_SVC_NUMBER_MAX : fi == F_FAXID ? CFG_FAX_ID_MAX : fi == F_FAXURL ? CFG_DIAG_URL_MAX : CFG_SECRET_MAX;
        while (len && *v == ' ') { v++; len--; }
        while (len && v[len - 1] == ' ') len--;
        if (len > max) { fail(f, "[fax] %s: longer than %d characters", fields[fi].name + 4, (int)max); break; }
        memset(to, 0, max + 1);
        memcpy(to, v, len);
        break;
    }
    case F_SERALLOW: {
        char why[CFG_NETS_WHY];
        if (len > CFG_LINE_MAX) fail(f, "[%s] serial_allow: longer than %d characters", sec_of(f, fi), CFG_LINE_MAX);
        else if (cfg_parse_nets(v, c->serial_allow, why)) fail(f, "[%s] serial_allow: %s", sec_of(f, fi), why);
        break;
    }
    case F_SERNUMS: {
        char why[CFG_NUMS_WHY];
        if (len > CFG_LINE_MAX) fail(f, "[%s] serial_numbers: longer than %d characters", sec_of(f, fi), CFG_LINE_MAX);
        else if (cfg_parse_numbers(v, c->serial_numbers, why)) fail(f, "[%s] serial_numbers: %s", sec_of(f, fi), why);
        break;
    }
    case F_CALLNUM1:
    case F_CALLNUM2:
    case F_CALLFROM:
    case F_CALLNAME:
    case F_NTPSRV1:
    case F_NTPSRV2: {
        char *to = fi >= F_NTPSRV1 && fi <= F_NTPSRV2 ? c->ntp_server[fi - F_NTPSRV1] : fi == F_CALLFROM ? c->call_from : fi == F_CALLNAME ? c->call_name : c->call_number[fi - F_CALLNUM1];
        size_t max = fi >= F_NTPSRV1 && fi <= F_NTPSRV2 ? CFG_SVC_HOST_MAX : fi == F_CALLFROM ? CFG_CALL_FROM_MAX : fi == F_CALLNAME ? CFG_CALL_NAME_MAX : CFG_SVC_NUMBER_MAX;
        while (len && *v == ' ') { v++; len--; }
        while (len && v[len - 1] == ' ') len--;
        if (len > max) { fail(f, "[%s] %s: longer than %d characters", sec_of(f, fi), key_of(f, fi), (int)max); break; }
        memset(to, 0, max + 1);
        memcpy(to, v, len);
        break;
    }
    case F_ZONE:
        f->own_zone = !strcmp(v, "other");
        if (f->own_zone) break;
        /* fall through */
    case F_ZONERULE: {
        char t[VAL_MAX + 1];
        const char *w = len <= VAL_MAX ? trimmed(v, t) : "-";
        if (fi == F_ZONERULE && !f->own_zone) break;
        if (!zone_ok(w)) { fail(f, "[system] time_zone: not a rule such as CET-1CEST,M3.5.0,M10.5.0/3"); break; }
        memset(c->time_zone, 0, sizeof c->time_zone);
        strcpy(c->time_zone, w);
        break;
    }
    case F_DCHOST:
        if (len >= sizeof c->dc.host) { fail(f, "[%s] dreamcast_host: server name too long", sec_of(f, fi)); break; }
        memset(c->dc.host, 0, sizeof c->dc.host);
        memcpy(c->dc.host, v, len);
        break;
    case F_WTV:     set_enum(f, fi, &c->webtv_server, v, n_wtv, CFG_WTV_COUNT, "redialed, hacktv, zefie, other"); break;
    case F_WTVADDR: snprintf(f->wtv_addr, sizeof f->wtv_addr, "%.*s", VAL_MAX, v); break;
    case F_ADD:     f->add = 1; break;          /* the button's label, whatever it is */
    case F_REALM:
        if (len > CFG_NAME_MAX) fail(f, "Domain too long");
        else { memset(c->realm, 0, sizeof c->realm); memcpy(c->realm, v, len); }
        break;
    case F_TUNNEL:
        if (len > CFG_SECRET_MAX) fail(f, "Tunnel secret is too long");
        else if (len) memcpy(f->tunnel_secret, v, len);
        break;
    case F_RADSECRET:
        if (len > CFG_SECRET_MAX)
            fail(f, "[radius] secret: longer than %d octets", CFG_SECRET_MAX);
        else
            memcpy(f->rad_secret, v, len + 1);
        break;
    case F_FAXSECRET:
        if (len > CFG_SECRET_MAX) fail(f, "[fax] post_secret: longer than %d characters", CFG_SECRET_MAX);
        else memcpy(f->fax_secret, v, len + 1);
        break;
    case F_DIAGURL:
        /* blanks around it dropped; what is left is checked with the rest
         * (the length first: v holds no more than the longest URL) */
        if (len > CFG_DIAG_URL_MAX) {
            fail(f, "[diag] upload_url: longer than %d characters", CFG_DIAG_URL_MAX);
            break;
        }
        while (len && *v == ' ') { v++; len--; }
        while (len && v[len - 1] == ' ') len--;
        memset(c->diag_url, 0, sizeof c->diag_url);
        memcpy(c->diag_url, v, len);
        break;
    case F_DIAGHDR:
        if (len > CFG_DIAG_HEADER_MAX) {
            fail(f, "[diag] token_header: longer than %d characters", CFG_DIAG_HEADER_MAX);
            break;
        }
        while (len && *v == ' ') { v++; len--; }
        while (len && v[len - 1] == ' ') len--;
        memset(c->diag_header, 0, sizeof c->diag_header);
        memcpy(c->diag_header, v, len);
        break;
    case F_DIAGTOKEN:
        if (len > CFG_SECRET_MAX)
            fail(f, "[diag] upload_token: longer than %d octets", CFG_SECRET_MAX);
        else
            memcpy(f->diag_token, v, len + 1);
        break;
    case F_PORT:
        /* the pass before took port 2 from the literal pair "port=2" only:
         * the field must say the same however it was written */
        if (len != 1 || (v[0] != '1' && v[0] != '2') || (v[0] == '2' && !two_ports) || (v[0] == '2') != f->port2) f->bad = 1;
        break;
    case F_ADMINPW:
        if (len > CFG_SECRET_MAX)
            fail(f, "[status] admin_password: password is longer than %d octets", CFG_SECRET_MAX);
        else
            memcpy(f->admin_pw, v, len + 1);
        break;
    default:                                    /* the 0/1 fields */
        if (len == 1 && (v[0] == '0' || v[0] == '1')) f->sw[fi] = v[0] - '0';
        /* the remove-token box, posted by a form that left its value out
         * (a browser sends "on" for a checked box without one) */
        else if (fi == F_DIAGTOKCLR && len == 2 && v[0] == 'o' && v[1] == 'n') f->sw[fi] = 1;
        else fail(f, "[%s] %s: '%s' is not 0 or 1", sec_of(f, fi), key_of(f, fi), cfg_safe(v, sv));
        break;
    }
}

/* the user table of the candidate, from the rows posted and the current
 * users (see settings.h for the rules) */
static void build_users(form_t *f, const cfg_t *cur)
{
    cfg_t *c = f->out;
    int ncur = cur->n_users < 0 ? 0 : cur->n_users > CFG_MAX_USERS ? CFG_MAX_USERS : cur->n_users;
    int i, j, n = 0;
    char sn[41];

    cfg_user_t row[CFG_MAX_USERS]; int used[CFG_MAX_USERS], last = -1;

    memset(row, 0, sizeof row); memset(used, 0, sizeof used);
    for (i = 0; i < CFG_MAX_USERS; i++) {
        const char *name = (f->user_seen >> i) & 1u ? f->row[i].name : i < ncur ? cur->users[i].name : "";
        const char *pw = f->row[i].secret;
        cfg_user_t *u = &row[i];

        if (name[0] == '\0') {
            if (pw[0]) fail(f, "[ppp] user %d: password without a name", i + 1);
            continue;
        }
        used[i] = 1; last = i;
        for (j = 0; j < ncur; j++)
            if (strcmp(cur->users[j].name, name) == 0) break;
        strcpy(u->name, name);
        if (pw[0]) strcpy(u->secret, pw);
        else if (j < ncur) strcpy(u->secret, cur->users[j].secret);
        else fail(f, "[ppp] user '%s': a new user needs a password", cfg_safe(name, sn));
        if ((f->back_seen >> i) & 1u) u->back = f->row[i].back;
        else if (j < ncur) u->back = cur->users[j].back;
        if ((f->link_seen >> i) & 1u) u->two_links = f->row[i].two_links;
        else if (j < ncur) u->two_links = cur->users[j].two_links;
    }
    /* Closed up when all is well. On an error the page comes back with the
     * rows where they were posted, so the next post's row numbers still
     * mean the rows of the current settings. */
    memset(c->users, 0, sizeof c->users);
    for (i = 0; i < CFG_MAX_USERS; i++) {
        if (f->invalid) { if (i <= last) c->users[i] = row[i]; }
        else if (used[i]) c->users[n++] = row[i];
    }
    c->n_users = f->invalid ? last + 1 : n;
}

/* the service table of the candidate, when any service field was posted */
static void build_services(form_t *f, const cfg_t *cur)
{
    cfg_t *c = f->out;
    int ncur = cur->n_services < 0 ? 0 : cur->n_services > CFG_MAX_SERVICES ? CFG_MAX_SERVICES : cur->n_services;
    int i, k, n = 0, any = 0;

    cfg_service_t row[CFG_MAX_SERVICES]; int used[CFG_MAX_SERVICES], last = -1;

    for (i = 0; i < CFG_PROFILES; i++) {
        cfg_profile_t *p = &c->profiles[i];
        if ((f->svc_seen[P_NAME] >> i) & 1u) {
            char name[VAL_MAX+1]; trimmed(f->svc[P_NAME][i], name);
            if (strlen(name) >= sizeof p->name) fail(f, "Profile name is too long");
            else { memset(p->name, 0, sizeof p->name); strcpy(p->name, name); }
        }
        for (k = P_MODS; k <= P_RINGS; k++) if ((f->svc_seen[k] >> i) & 1u) {
            const char *v = f->svc[k][i];
            if (!*v || strlen(v) > 2 || v[strspn(v, "0123456789")]) fail(f, "Invalid profile selection");
            else if (k == P_MODS) p->mods = atoi(v);
            else p->rings = atoi(v);
        }
        if (!p->name[0]) memset(p, 0, sizeof *p);
    }
    for (k = 0; k < P_NAME; k++) any |= f->svc_seen[k] != 0;
    if (!any) return;
    memset(row, 0, sizeof row); memset(used, 0, sizeof used);
    for (i = 0; i < CFG_MAX_SERVICES; i++) {
        char col[S_COLS][VAL_MAX + 1], port[8], line[S_COLS * (VAL_MAX + 1) + 8];
        const cfg_service_t *e = i < ncur ? &cur->services[i] : NULL;
        const char *why = "";
        for (k = 0; k < P_NAME; k++) {
            if ((f->svc_seen[k] >> i) & 1u) { trimmed(f->svc[k][i], col[k]); continue; }
            col[k][0] = '\0';
            if (!e) continue;
            if (k == S_NUM) strcpy(col[k], e->number);
            else if (k == S_HOST) strcpy(col[k], e->host);
            else if (k == S_PORT) { snprintf(port, sizeof port, "%u", (unsigned)e->port); strcpy(col[k], port); }
            else if (k == S_MODE) strcpy(col[k], cfg_modes[e->mode < CFG_SVC_COUNT ? e->mode : 0]);
            else if (k == S_PROFILE) snprintf(col[k], sizeof col[k], "%u", e->profile);
            else strcpy(col[k], e->name);
        }
        if (!col[S_MODE][0]) strcpy(col[S_MODE], "raw");
        if (!col[S_NUM][0] && !col[S_HOST][0] && !col[S_PORT][0] && !col[S_NAME][0]) continue;   /* an empty row: not used */
        used[i] = 1; last = i;
        if (!strcmp(col[S_MODE], "raw") || !strcmp(col[S_MODE], "telnet"))
            snprintf(line, sizeof line, "%s %s:%s %s %s", col[S_NUM], col[S_HOST], col[S_PORT], col[S_MODE], col[S_NAME]);
        else snprintf(line, sizeof line, "%s - %s %s", col[S_NUM], col[S_MODE], col[S_NAME]);
        if (!col[S_NUM][0])
            fail(f, "[services] service %d: a number is needed", i + 1);
        else if (strchr(col[S_NUM], ' ') || strchr(col[S_HOST], ' ') || strchr(col[S_PORT], ' ') || strchr(col[S_MODE], ' '))
            fail(f, "[services] service %d: a blank inside the number, host, port or mode", i + 1);
        else if (strchr(col[S_MODE], '@') || strlen(col[S_PROFILE]) > 1 ||
                 (*col[S_PROFILE] && (*col[S_PROFILE] < '0' || *col[S_PROFILE] > '0' + CFG_PROFILES)))
            fail(f, "Invalid service or profile");
        else if (cfg_route_parse(line, strlen(line), &row[i], &why))
            fail(f, "[services] service %d: %s", i + 1, why);
        else { row[i].profile = (uint8_t)atoi(col[S_PROFILE]); continue; }
        /* not taken: the row as it was typed, for the page that says why */
        memset(&row[i], 0, sizeof row[i]);
        /* (cut to what each field holds: the page shows it again) */
        memcpy(row[i].number, col[S_NUM], strnlen(col[S_NUM], sizeof row[i].number - 1));
        memcpy(row[i].host, col[S_HOST], strnlen(col[S_HOST], sizeof row[i].host - 1));
        memcpy(row[i].name, col[S_NAME], strnlen(col[S_NAME], sizeof row[i].name - 1));
        { unsigned long pv = strtoul(col[S_PORT], NULL, 10); row[i].port = pv <= 65535 ? (uint16_t)pv : 0; }
        for (k = 0; k < CFG_SVC_COUNT; k++)
            if (!strcmp(col[S_MODE], cfg_modes[k])) row[i].mode = k;
        if (col[S_PROFILE][0] >= '1' && col[S_PROFILE][0] <= '0'+CFG_PROFILES)
            row[i].profile = col[S_PROFILE][0]-'0';
    }
    /* as for the users: closed up when all is well, in place on an error */
    memset(c->services, 0, sizeof c->services);
    for (i = 0; i < CFG_MAX_SERVICES; i++) {
        if (f->invalid) { if (i <= last) c->services[i] = row[i]; }
        else if (used[i]) c->services[n++] = row[i];
    }
    c->n_services = f->invalid ? last + 1 : n;
}

static int last_add;
int settings_added(void) { return last_add; }

int settings_apply(const cfg_t *cur, const char *body, size_t len, cfg_t *out,
                   char *err, size_t errsz)
{
    form_t f;
    size_t pos = 0;
    unsigned mask;
    int i;

    memset(&f, 0, sizeof f);
    last_add = 0;
    f.out = out;
    for (i = 0; i < F_COUNT; i++) f.sw[i] = -1;
    *out = *cur;
    if (errsz) err[0] = '\0';

    /* port=2 anywhere in the body: the line and modem fields are port 2's.
     * They are then applied to the view of that port and put back at the end. */
    while (pos < len) {
        size_t pl = 0;
        while (pos + pl < len && body[pos + pl] != '&') pl++;
        if (pl == 6 && memcmp(body + pos, "port=2", 6) == 0) f.port2 = 1;
        pos += pl + 1;
    }
    pos = 0;
    if (f.port2) cfg_for_port(cur, 1, out);

    while (pos < len) {
        const char *pair = body + pos, *eq;
        char val[CFG_LINE_MAX + 1];             /* the list of IPs is the longest */
        size_t pl = 0, vlen;
        int fi;

        while (pos + pl < len && pair[pl] != '&') pl++;
        /* a pair is followed by & and another pair, or by the end */
        if (pos + pl < len && pos + pl + 1 == len) goto bad;
        pos += pl + 1;
        eq = memchr(pair, '=', pl);
        if (!eq) goto bad;
        fi = field_of(pair, (size_t)(eq - pair));
        if (fi < 0) goto bad;
        if (fi >= F_SVC) {
            int k = (fi - F_SVC) / 100, row = (fi - F_SVC) % 100;
            if ((f.svc_seen[k] >> row) & 1u) goto bad;
            f.svc_seen[k] |= 1u << row;
        } else if (fi >= F_LINK) {
            if ((f.link_seen >> (fi - F_LINK)) & 1u) goto bad;
            f.link_seen |= 1u << (fi - F_LINK);
        } else if (fi >= F_BACK) {
            if ((f.back_seen >> (fi - F_BACK)) & 1u) goto bad;
            f.back_seen |= 1u << (fi - F_BACK);
        } else if (fi >= F_PASS) {
            if ((f.pass_seen >> (fi - F_PASS)) & 1u) goto bad;
            f.pass_seen |= 1u << (fi - F_PASS);
        } else if (fi >= F_USER) {
            if ((f.user_seen >> (fi - F_USER)) & 1u) goto bad;
            f.user_seen |= 1u << (fi - F_USER);
        } else {
            if ((f.seen[fi / 64] >> (fi % 64)) & 1u) goto bad;
            f.seen[fi / 64] |= (uint64_t)1 << (fi % 64);
        }
        /* every value is decoded to VAL_MAX octets (its set_field sees the
         * whole length and refuses one too long), the upload URL and
         * the lists of IPs and of numbers to their own */
        if (decode_max(eq + 1, pl - (size_t)(eq + 1 - pair), val, fi == F_SERALLOW || fi == F_SERNUMS ? CFG_LINE_MAX : fi == F_DIAGURL || fi == F_FAXURL ? CFG_DIAG_URL_MAX : VAL_MAX, &vlen))
            goto bad;
        set_field(&f, fi, val, vlen);
        if (f.bad) goto bad;
    }

    /* modulations: the whole set, or one switch at a time */
    mask = f.sw[F_MODS] == 1 ? 0u : out->modulations;
    for (i = 0; i < CFG_MOD_COUNT; i++) {
        if (f.sw[F_V90 + i] == 1) mask |= 1u << i;
        if (f.sw[F_V90 + i] == 0) mask &= ~(1u << i);
    }
    out->modulations = mask;
    {
        /* the modulations with keys of their own: unchecked in a whole-row
         * post means off, else each box as it came */
        static const int own[] = { F_V92, F_X2, F_K56, F_BELL103, F_BELL212A, F_V23, F_HST };
        for (i = 0; i < (int)(sizeof own / sizeof own[0]); i++) {
            int *p = own_field(out, own[i]);
            if (f.sw[own[i]] == 1) *p = 1;
            else if (f.sw[own[i]] == 0 || f.sw[F_MODS] == 1) *p = 0;
        }
        /* and the two further switches that are modulations, the same way */
        for (i = 0; i < CFG_OPT_COUNT; i++) {
            if (!OPT_CHECKBOX(i)) continue;
            if (f.sw[F_OPT + i] == 1) out->opts |= CFG_OPT(i);
            else if (f.sw[F_OPT + i] == 0 || f.sw[F_MODS] == 1) out->opts &= ~CFG_OPT(i);
        }
    }

    {
        /* the checkboxes of the Internet / PPP page: with ppp_form a box
         * that is not posted is off, else each as it came */
        static const struct { int f; size_t off; } one[] = {
            { F_DEFLATE, offsetof(cfg_t, deflate) }, { F_MPPC, offsetof(cfg_t, mppc) }, { F_GIVEDNS, offsetof(cfg_t, give_dns) },
            { F_VJ, offsetof(cfg_t, vj) }, { F_FIELDS, offsetof(cfg_t, field_compression) }, { F_MSCHAP1LM, offsetof(cfg_t, mschap1_lm_ok) } };
        int whole = f.sw[F_PPPFORM] == 1;
        for (i = 0; i < (int)(sizeof one / sizeof one[0]); i++)
            if (whole || f.sw[one[i].f] >= 0) *(int *)((char *)out + one[i].off) = f.sw[one[i].f] == 1;
        for (i = 0; i < 4; i++)
            if (whole || f.sw[ck_login[i].f] >= 0) out->logins = (out->logins & ~(1 << i)) | (f.sw[ck_login[i].f] == 1) << i;
        for (i = 0; i < 3; i++)
            if (whole || f.sw[ck_bits[i].f] >= 0) out->mppe_bits = (out->mppe_bits & ~(1 << i)) | (f.sw[ck_bits[i].f] == 1) << i;
        if (out->callback && out->auth == CFG_AUTH_NONE && !(cur->callback && cur->auth == CFG_AUTH_NONE))
            fail(&f, "[ppp] callback: a user is called back after a login, so auth = login is needed");
        if (out->multilink && out->auth == CFG_AUTH_NONE && !(cur->multilink && cur->auth == CFG_AUTH_NONE))
            fail(&f, "[ppp] multilink: lines are joined by the user's name, so auth = login is needed");
    }

    if (f.sw[F_ADMINCLR] == 1 && f.admin_pw[0])
        fail(&f, "[status] admin_password: a new password and admin_clear together");
    else if (f.sw[F_ADMINCLR] == 1)
        memset(out->admin_password, 0, sizeof out->admin_password);
    else if (f.admin_pw[0])
        memcpy(out->admin_password, f.admin_pw, sizeof f.admin_pw);

    if (f.sw[F_DIAGFORM] == 1) {
        out->diag_auto = f.sw[F_AUTO] == 1;
        out->diag_full = f.sw[F_FULL] == 1;
        if (out->diag_full && !CFG_ON(out, CFG_OPT_STARTUP_REC) &&
            (!two_ports || !CFG_ON(&out->port2, CFG_OPT_STARTUP_REC)))
            fail(&f, "Enable recording on at least one line.");
    }
    if (f.sw[F_DAILYFORM] == 1) out->update_check = f.sw[F_DAILY] == 1;
    if (f.sw[F_TUNCLEAR] == 1 && f.tunnel_secret[0])
        fail(&f, "Choose either a new tunnel secret or removal");
    else if (f.sw[F_TUNCLEAR] == 1)
        memset(out->tunnel_secret, 0, sizeof out->tunnel_secret);
    else if (f.tunnel_secret[0]) memcpy(out->tunnel_secret, f.tunnel_secret, sizeof f.tunnel_secret);
    if (f.rad_secret[0]) memcpy(out->radius_secret, f.rad_secret, sizeof f.rad_secret);
    if (f.fax_secret[0]) memcpy(out->fax_post_secret, f.fax_secret, sizeof f.fax_secret);
    else if (strcmp(out->fax_post_url, cur->fax_post_url)) memset(out->fax_post_secret, 0, sizeof out->fax_post_secret);
    if (!out->fax_post_url[0]) memset(out->fax_post_secret, 0, sizeof out->fax_post_secret);
    if (f.sw[F_DIAGTOKCLR] == 1 && f.diag_token[0])
        fail(&f, "[diag] upload_token: a new token and diag_token_clear together");
    else if (f.sw[F_DIAGTOKCLR] == 1)
        memset(out->diag_token, 0, sizeof out->diag_token);
    else if (f.diag_token[0])
        memcpy(out->diag_token, f.diag_token, sizeof f.diag_token);
    build_users(&f, cur);
    build_services(&f, cur);
    /* the WebTV server: the address counts only for Other (and then must be
     * one it can use); a bad one is named as the server's, the key it is
     * saved under */
    if ((f.seen[F_WTV / 64] >> (F_WTV % 64)) & 1u) {
        if (out->webtv_server != CFG_WTV_OTHER) out->webtv_addr = 0;
        else if ((f.seen[F_WTVADDR / 64] >> (F_WTVADDR % 64)) & 1u) {
            const char *v = f.wtv_addr; char t[16], sv[41]; size_t n; uint32_t a = 0;
            while (*v == ' ') v++;
            n = strlen(v);
            while (n && v[n - 1] == ' ') n--;
            if (n < sizeof t) { memcpy(t, v, n); t[n] = '\0'; }
            if (n >= sizeof t || cfg_parse_ip(t, &a) || !cfg_webtv_usable(a))
                fail(&f, "[services] webtv_server: the address '%s' cannot be a WebTV server", cfg_safe(v, sv));
            else out->webtv_addr = a;
        }
    }

    last_add = f.add;
    if (f.port2) { cfg_t view = *out; cfg_for_port(&view, 1, out); }
    if (!f.invalid && cfg_validate(out, f.msg, sizeof f.msg) != CFG_OK) f.invalid = 1;
    if (f.invalid) {
        if (errsz) snprintf(err, errsz, "%s", f.msg);
        return SETTINGS_INVALID;
    }
    return SETTINGS_OK;

bad:
    *out = *cur;
    return SETTINGS_BAD;
}

/* ---- the login page -------------------------------------------------------- */

int login_render_html(int failed, char *buf, size_t cap)
{
    sbuf_t b;

    sb_init(&b, buf, cap);
    page_top(&b, "login", "", -1, "Login");
    /* as a router asks: the box named, the two fields, one button */
    sb_puts(&b, "<div class=\"lg\"><form method=\"post\" action=\"/login\">\n<section><h2>Authorization Required</h2>\n"
                "<p>Enter the administrator's user name and password to manage this " PAGE_NAME " dial-up access server.</p>\n");
    if (failed) sb_puts(&b, "<p class=\"err\">Wrong user name or password.</p>\n");
    sb_puts(&b,
        "<table>\n"
        "<tr><th>User Name</th><td><input type=\"text\" name=\"user\" size=\"20\" maxlength=\"32\""
        " autocomplete=\"username\" autofocus></td></tr>\n"
        "<tr><th>Password</th><td><input type=\"password\" name=\"password\" size=\"20\" maxlength=\"64\""
        " autocomplete=\"current-password\"></td></tr>\n"
        "</table>\n"
        "<p class=\"act\"><input type=\"submit\" value=\"Log In\"></p></section>\n"
        "</form></div>\n" PAGE_ALONE_END);
    return sb_end(&b);
}

int login_check(const char *body, size_t len, const char *pw)
{
    /* both sides of each comparison in buffers of one size, every octet
     * looked at, so the time does not tell how much was right */
    char user[VAL_MAX + 1], pass[VAL_MAX + 1], wu[VAL_MAX + 1], wp[VAL_MAX + 1];
    size_t pos = 0, i;
    unsigned seen = 0, diff = 0;

    memset(user, 0, sizeof user); memset(pass, 0, sizeof pass);
    memset(wu, 0, sizeof wu); memset(wp, 0, sizeof wp);
    while (pos < len) {
        const char *pair = body + pos, *eq;
        char val[VAL_MAX + 1];
        size_t pl = 0, vlen, nl;
        unsigned bit;

        while (pos + pl < len && pair[pl] != '&') pl++;
        if (pos + pl < len && pos + pl + 1 == len) return -1;
        pos += pl + 1;
        eq = memchr(pair, '=', pl);
        if (!eq) return -1;
        nl = (size_t)(eq - pair);
        if (nl == 4 && memcmp(pair, "user", 4) == 0) bit = 1;
        else if (nl == 8 && memcmp(pair, "password", 8) == 0) bit = 2;
        else return -1;
        if (seen & bit) return -1;
        seen |= bit;
        memset(val, 0, sizeof val);
        if (decode(eq + 1, pl - nl - 1, val, &vlen)) return -1;
        if (vlen > VAL_MAX) diff = 1;                   /* longer than any password */
        memcpy(bit == 1 ? user : pass, val, sizeof val);
    }
    if (seen != 3) diff = 1;
    strcpy(wu, "admin");
    for (i = 0; i < VAL_MAX && pw[i]; i++) wp[i] = pw[i];
    diff |= cfg_ct_diff(user, wu, sizeof user) | cfg_ct_diff(pass, wp, sizeof pass);
    return diff == 0;
}

/* ---- the Dreamcast Now profile (dcprof.h) ----------------------------------- */

const char *settings_dcnow_reason(int outcome)
{
    switch (outcome) {
    case DCPROF_BADPAGE: return "dreamcast.online did not answer with the profile form.";
    case DCPROF_REFUSED: return "dreamcast.online did not take the change.";
    case DCPROF_TIMEOUT: return "dreamcast.online did not answer within 10 seconds.";
    case DCPROF_BUSY:    return "the box is talking to dreamcast.online already. Try again in a few seconds.";
    default:             return "dreamcast.online could not be reached.";
    }
}

int settings_render_dcnow(const char *user, const char *note, const char *error, int saved, char *buf, size_t cap)
{
    sbuf_t b;
    sb_init(&b, buf, cap);
    page_top(&b, "Dreamcast Now profile", "", PAGE_TAB_CONSOLES, NULL);
    sb_puts(&b, "<div class=head><h1>Consoles</h1><a href=/dreamcast>Dreamcast settings</a></div>\n"
                "<form id=dcp method=post action=/dreamcast/now><section><h2>Dreamcast Now profile</h2>\n");
    if (error) { sb_puts(&b, "<p role=alert><b>Not saved:</b> "); sb_html(&b, error, 200, 0); sb_puts(&b, "</p>\n"); }
    else if (saved) sb_puts(&b, "<p role=status><b>Saved.</b></p>\n");
    sb_puts(&b, "<table>\n<tr><th><label for=dcpu>Name</label></th><td>"
                "<input type=text id=dcpu name=user size=28 maxlength=500 required value=\"");
    sb_html(&b, user, DCPROF_USER_MAX, 1);
    sb_puts(&b, "\">");
    if (note) { sb_puts(&b, "<small>The current name could not be read: "); sb_html(&b, note, 200, 0); sb_puts(&b, "</small>"); }
    sb_puts(&b, "</td></tr>\n<tr><th><label for=dcpe>Gravatar email</label></th><td>"
                "<input type=email id=dcpe name=email size=28 maxlength=254>"
                "<small>Blank keeps the current picture. Only a hash of the email leaves the box; it is not kept.</small></td></tr>\n"
                "</table>\n<p>dreamcast.online/now can take up to a minute to show the change."
                " <a href=http://dreamcast.online/now target=_blank rel=noopener>dreamcast.online/now</a></p></section>\n"
                "<div class=actions><input type=submit class=action value=Save>"
                "<a class=\"secondary cancel\" href=/dreamcast>Cancel</a></div>\n"
                "</form>\n" PAGE_END);
    return sb_end(&b);
}

int settings_dcnow_form(const char *body, size_t len, char user[DCPROF_USER_MAX + 1], char hash[33], const char **error)
{
    char email[DCPROF_EMAIL_MAX + 1];
    size_t pos = 0, ulen = 0, elen = 0, i;
    unsigned seen = 0;
    int r = 0;

    *error = NULL;
    user[0] = hash[0] = email[0] = 0;
    while (pos < len && r == 0) {
        const char *pair = body + pos, *eq;
        size_t pl = 0, nl;
        while (pos + pl < len && pair[pl] != '&') pl++;
        if (pos + pl + 1 == len) r = -1;            /* a trailing & */
        pos += pl + 1;
        eq = memchr(pair, '=', pl);
        nl = eq ? (size_t)(eq - pair) : 0;
        if (!eq || r) r = -1;
        else if (nl == 4 && memcmp(pair, "user", 4) == 0 && !(seen & 1)) {
            seen |= 1; r = decode_max(eq + 1, pl - 5, user, DCPROF_USER_MAX, &ulen);
        } else if (nl == 5 && memcmp(pair, "email", 5) == 0 && !(seen & 2)) {
            seen |= 2; r = decode_max(eq + 1, pl - 6, email, DCPROF_EMAIL_MAX, &elen);
        } else r = -1;
    }
    if (seen != 3) r = -1;
    if (r == 0) {
        static const char ws[] = " \t\n\r\v\f";
        size_t n = ulen < DCPROF_USER_MAX ? ulen : DCPROF_USER_MAX, s = 0;
        while (s < n && strchr(ws, user[s])) s++;
        while (n > s && strchr(ws, user[n - 1])) n--;
        memmove(user, user + s, n - s); user[n - s] = 0;
        for (i = 0; user[i]; i++) if ((unsigned char)user[i] < 0x20 || user[i] == 0x7f) *error = "The name cannot hold control characters.";
        if (ulen > DCPROF_USER_MAX) *error = "The name is longer than 500 octets.";
        else if (elen > DCPROF_EMAIL_MAX) *error = "The email is longer than 254 octets.";
        else if (!user[0]) *error = "Enter a name.";
        if (!*error) (void)dcprof_email_hash(email, elen, hash);
    }
    memset(email, 0, sizeof email);
    return r;
}
