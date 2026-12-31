/* v90d/cfg - golden dump of what the configuration code does with a fixed
 * set of inputs: every key of the file through the parser (and so the
 * validator and the writer), pairs and random sets of lines, configs
 * with random fields changed through cfg_validate and cfg_write, every
 * field of the settings form through settings_apply, and the settings
 * pages rendered. One line per case on stdout (about 480000 lines, a few
 * seconds). Two builds of the code that behave alike print the same text:
 * a refactor is checked by diffing the dump of the tree before it with the
 * dump after it. It is not one of the tests (its output changes with every
 * change of behaviour, on purpose); build it by hand, in cfg/ after make:
 *
 *   cc -std=c99 -O1 -Wall -Wextra -D_POSIX_C_SOURCE=200809L -I. -I../test \
 *      -I../ppp -Ibuild -o build/golden test/golden.c config.c status.c \
 *      settings.c firmware.c httpd.c vpn.c dcprof.c sbuf.c pagetop.c \
 *      ../ppp/ppp_md5.c
 *   build/golden > after.txt; diff before.txt after.txt
 *
 * The struct hashes (s=) take the padding of cfg_t too: compare dumps made
 * by builds for the same machine. Test side only. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "settings.h"

static uint64_t fnv(const void *p, size_t n)
{
    const unsigned char *b = p;
    uint64_t h = 1469598103934665603ull;
    while (n--) { h ^= *b++; h *= 1099511628211ull; }
    return h;
}

static uint32_t rs = 2463534242u;
static uint32_t rnd(void)
{
    rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
    return rs;
}

/* every key of the file, with its section */
static const char *const keys[][2] = {
    { "network", "lan" }, { "network", "address" }, { "network", "netmask" }, { "network", "gateway" },
    { "network", "ppp_local" }, { "network", "ppp_peer" }, { "network", "ppp_peer2" },
    { "network", "dns1" }, { "network", "dns2" }, { "network", "nat" }, { "network", "archive" },
    { "network", "dns_relay" }, { "network", "ipv6" },
    { "ppp", "auth" }, { "ppp", "mru" }, { "ppp", "echo_interval" }, { "ppp", "user" },
    { "ppp", "logins" }, { "ppp", "mppe" }, { "ppp", "mppe_bits" }, { "ppp", "deflate" }, { "ppp", "mppc" }, { "ppp", "give_dns" },
    { "ppp", "vj" }, { "ppp", "field_compression" }, { "ppp", "multilink" }, { "ppp", "compression" }, { "ppp", "encryption" }, { "ppp", "encryption2" },
    { "modem", "modulations" }, { "modem", "max_downstream" }, { "modem", "max_upstream" },
    { "modem", "tx_level" }, { "modem", "v90_level" }, { "modem", "v42" }, { "modem", "v42bis" }, { "modem", "v92" }, { "modem", "x2" },
    { "modem", "k56" }, { "modem", "bell103" }, { "modem", "bell212a" }, { "modem", "v23" }, { "modem", "mnp" },
    { "modem", "hst" }, { "modem", "v8" }, { "modem", "rings" }, { "modem", "law" },
    { "line", "number" }, { "line", "tones" }, { "line", "busy_chance" }, { "line", "drop_mean" },
    { "line", "session_limit" }, { "line", "idle_timeout" }, { "line", "service" },
    { "line", "dreamcast_server" }, { "line", "dreamcast_host" }, { "line", "dreamcast_port" },
    { "line", "dreamcast_prefixes" }, { "line", "dreamcast_now" }, { "line", "dreamcast_lan" },
    { "line", "dreamcast_upnp" }, { "line", "dreamcast_iwango" }, { "line", "saturn_matchmaking" }, { "line", "fax_detect" },
    { "status", "listen" }, { "status", "port" }, { "status", "admin_password" },
    { "log", "level" }, { "system", "update_check" },
    { "services", "netstalgia" }, { "services", "menu" }, { "services", "service" },
    { "services", "webtv_server" }, { "services", "profile" }, { "services", "lns" },
    { "services", "tunnel_secret" }, { "services", "realm" },
    { "dialout", "raw_port" }, { "dialout", "rfc2217_port" },
    { "radius", "enabled" }, { "radius", "server" }, { "radius", "port" }, { "radius", "secret" },
    { "radius", "timeout" }, { "radius", "tries" }, { "radius", "require_message_authenticator" },
    { "radius", "accounting" }, { "radius", "accounting_port" }, { "radius", "accounting_interval" },
    { "diag", "upload_url" }, { "diag", "token_header" }, { "diag", "upload_token" },
    { "diag", "automatic" }, { "diag", "full_call" },
    { "modem2", "modulations" }, { "modem2", "max_downstream" }, { "modem2", "max_upstream" },
    { "modem2", "tx_level" }, { "modem2", "v90_level" }, { "modem2", "v42" }, { "modem2", "v42bis" }, { "modem2", "v92" }, { "modem2", "x2" },
    { "modem2", "k56" }, { "modem2", "bell103" }, { "modem2", "bell212a" }, { "modem2", "v23" }, { "modem2", "mnp" },
    { "modem2", "hst" }, { "modem2", "v8" }, { "modem2", "rings" }, { "modem2", "law" },
    { "line2", "number" }, { "line2", "tones" }, { "line2", "busy_chance" }, { "line2", "drop_mean" },
    { "line2", "session_limit" }, { "line2", "idle_timeout" }, { "line2", "service" },
    { "line2", "dreamcast_server" }, { "line2", "dreamcast_host" }, { "line2", "dreamcast_port" },
    { "line2", "dreamcast_prefixes" }, { "line2", "dreamcast_now" }, { "line2", "dreamcast_lan" },
    { "line2", "dreamcast_upnp" }, { "line2", "dreamcast_iwango" }, { "line2", "saturn_matchmaking" },
    { "modem", "" }, { "modem2", "" },        /* the further switches: filled in below */
    { "nosuch", "x" }, { "network", "nosuch" },
};

static const char *const vals[] = {
    "", "0", "1", "-1", "2", "3", "4", "5", "6", "9", "10", "11", "67", "68", "99", "100", "101", "299", "300",
    "1500", "1501", "2399", "2400", "3600", "3601", "10080", "10081", "33600", "48000", "48001", "56000", "56001",
    "65535", "65536", "999999999", "1000000000", "-6", "-5", "-12", "-30", "-31", "-0", "007", "+1", " 1", "1 ",
    "on", "off", "On", "yes", "dhcp", "static", "none", "pap", "chap", "ulaw", "alaw", "us", "eu",
    "internet", "archive", "dreamcast", "saturn", "webtv", "live", "dcnet", "other", "lan",
    "error", "warn", "info", "debug",
    "v90", "v34", "v32bis, v22bis, v22, v21", "v90, v34", "v34,v34", "v21 , v22", ",", "v90,", "v90,,v34", "v35", "v90 v34",
    "any", "123", "5551234", "1234567890123456789012345678901234567", "*#1", "1a", "#",
    "192.168.1.2", "192.168.1.0", "192.168.1.255", "192.168.1.1", "10.64.64.1", "10.64.64.2", "10.64.64.3",
    "0.0.0.0", "127.0.0.1", "255.255.255.0", "255.255.255.252", "255.255.255.254", "255.0.255.0",
    "255.255.255.255", "224.0.0.1", "223.1.1.1", "1.2.3", "01.2.3.4", "256.1.1.1", "1.2.3.4.5", "9.9.9.9",
    "redialed", "hacktv", "zefie", "10.0.0.1", "10.0.0.5",
    "\"quoted\"", "\"a\\x41b\"", "\"bad\\q\"", "\"\\x00\"", "\"\\x4\"", "\"unterminated", "bare\"q", "bare\\q", "\"x\"y",
    "\"\\\"\\\\\"", "\"\"", "<redacted>", "\"<redacted>\"", "name secret", "\"na me\" \"se cret\"", "name", "a b c",
    "name <redacted>", "name \"<redacted>\"", "\"\" pw", "name pw extra",
    "admin", "example.net", ".bad", "bad.", "a..b", "host-name.example", "-bad", "a.-b", "dc.example.org", "1.2.3.400",
    "https://example.net/x", "http://example.net/", "https://ex ample", "https://a:0/", "https://a:65536/",
    "https://a:443/p", "https://a/p#f", "https://", "ftp://a/", "https://-a/",
    "X-Token", "Host", "content-length", "tok\"en", "x y", "Authorization",
    "5551234 host:23 telnet Name", "5551234 host:23 raw Name", "555 - ppp Local", "_1XX - ppp Pat", "_1. - archive A",
    "5551234 - radius R", "5551234 - l2tp L", "5551234 host:23 raw@1 N", "8002273425 - ppp X", "1 2 3 name",
    "5551234 host:0 raw N", "5551234 host raw N", "5551234 - webtv W", "5551234 h:1 telnet",
    "_1[2-5]X - ppp R", "_1[5-2]X - ppp R", "12 - ppp Short", "5551234 - ppp N\tN",
    "1 4 3 Fast", "2 0 0 B", "9 1 1 X", "1 999 1 X", "1 2 3", "1 2 3 Default", "1 2 3 a$b", "1 2 3  sp",
    "123456789012345678901", "12345678901234567890123456789012", "123456789012345678901234567890123",
    "123456789012345678901234567890123456789012345678901234567890123",
    "1234567890123456789012345678901234567890123456789012345678901234",
    "12345678901234567890123456789012345678901234567890123456789012345",
};

#define LONGV_N 3
static char longv[LONGV_N][700];

static const char *val(int i)
{
    int n = (int)(sizeof vals / sizeof vals[0]);
    return i < n ? vals[i] : longv[i - n];
}
#define NVALS ((int)(sizeof vals / sizeof vals[0]) + LONGV_N)

static char text[CFG_TEXT_MAX + 64];
static char fbuf[CFG_FILE_MAX + 1];
static char html[SETTINGS_HTML_MAX * 2];

static void show_cfg(const cfg_t *c)
{
    int n = cfg_write(c, 1, text, sizeof text), m;
    uint64_t h1 = fnv(text, n > 0 ? (size_t)n : 0);
    m = cfg_write(c, 0, text, sizeof text);
    printf(" s=%016llx w=%d:%016llx r=%d:%016llx", (unsigned long long)fnv(c, sizeof *c), n, (unsigned long long)h1,
           m, (unsigned long long)fnv(text, m > 0 ? (size_t)m : 0));
}

static void parse_case(const char *tag, const char *f, size_t len)
{
    cfg_t c;
    char err[256];
    int r = cfg_parse(&c, "t.conf", f, len, err, sizeof err);
    printf("%s r=%d e=%s", tag, r, err);
    if (r == CFG_OK) show_cfg(&c);
    putchar('\n');
}

/* the list of (section, key) for the parser cases, the switches included */
static const char *ks[256][2];
static int nks;

static void build_keys(void)
{
    int i, j;
    for (i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++) {
        const char *sec = keys[i][0], *name = keys[i][1];
        if (!name[0]) {          /* the further switches' keys come from cfg_opt_key */
            for (j = 0; j < CFG_OPT_COUNT; j++) { ks[nks][0] = sec; ks[nks][1] = cfg_opt_key(j); nks++; }
        } else { ks[nks][0] = sec; ks[nks][1] = name; nks++; }
    }
}

static void part_file(void)
{
    int i, j;
    for (i = 0; i < nks; i++)
        for (j = 0; j < NVALS; j++) {
            int n = snprintf(fbuf, sizeof fbuf, "[%s]\n%s = %s\n", ks[i][0], ks[i][1], val(j));
            char tag[64];
            snprintf(tag, sizeof tag, "F %d %d", i, j);
            parse_case(tag, fbuf, (size_t)n);
        }
}

/* lines that change something, for the pairs and the random files */
static const char *const lines[] = {
    "[network]\nlan = static", "[network]\naddress = 192.168.1.0", "[network]\naddress = 10.64.64.2",
    "[network]\naddress = 10.64.64.1", "[network]\naddress = 10.64.64.3", "[network]\ngateway = 192.168.1.2",
    "[network]\ngateway = 10.0.0.1", "[network]\nnetmask = 255.255.0.0", "[network]\nppp_local = 10.64.64.2",
    "[network]\nppp_peer = 10.64.64.3", "[network]\nppp_peer2 = 10.64.64.1", "[network]\nppp_peer2 = 10.64.64.2",
    "[network]\narchive = on", "[ppp]\nauth = pap", "[ppp]\nauth = login", "[ppp]\nlogins = chap", "[ppp]\nmppe = required", "[ppp]\nmppe_bits = none", "[ppp]\nuser = a b", "[ppp]\nuser = a c",
    "[ppp]\nuser = c d", "[modem]\nmodulations = v90", "[modem]\nmodulations = v34", "[modem]\nmodulations = v32bis",
    "[modem]\nv42 = off", "[modem]\nv42bis = off", "[modem]\nx2 = on", "[modem]\nk56 = on", "[modem]\nmnp = on",
    "[modem]\nhst = on", "[modem]\nv8 = off", "[modem]\nterbo = on", "[modem]\nk56_v1 = on", "[modem]\nk56_v2_only = on",
    "[modem]\nmax_upstream = 2000", "[modem]\nbell103 = off", "[modem]\nv23 = on",
    "[modem2]\nmodulations = v90", "[modem2]\nv42 = off", "[modem2]\nx2 = on", "[modem2]\nv8 = off", "[modem2]\nmax_upstream = 2000",
    "[line]\nnumber = 5551234", "[line]\nnumber = 1234567890123456789012345678901", "[line]\ndreamcast_prefixes = on",
    "[line]\ndreamcast_server = other", "[line]\ndreamcast_host = dc.example.org", "[line]\nservice = webtv",
    "[line2]\nnumber = 5551234", "[line2]\nnumber = 5559999", "[line2]\nservice = archive", "[line2]\ndreamcast_server = other",
    "[status]\nport = 2323", "[status]\nadmin_password = admin", "[status]\nadmin_password = \"s3cret\"",
    "[services]\nservice = 5551234 - ppp Local", "[services]\nservice = 5559999 h:1 raw R", "[services]\nservice = 5551234 h:2 telnet T",
    "[services]\nservice = 5552222 - l2tp L", "[services]\nservice = 5553333 - radius R", "[services]\nservice = 5554444 - ppp@1 P",
    "[services]\nprofile = 1 4 3 Fast", "[services]\nlns = 10.1.1.1", "[services]\nrealm = example.net",
    "[services]\ntunnel_secret = x", "[services]\nwebtv_server = 10.0.0.5",
    "[dialout]\nraw_port = 2323", "[dialout]\nrfc2217_port = 2323", "[dialout]\nraw_port = 80", "[dialout]\nrfc2217_port = 80",
    "[radius]\nenabled = on", "[radius]\nserver = 10.2.2.2", "[radius]\nsecret = s", "[radius]\nrequire_message_authenticator = off",
    "[diag]\nfull_call = on", "[diag]\nautomatic = on", "[diag]\nupload_url = https://a/b", "[diag]\nupload_url = http://a/b",
    "[diag]\nupload_token = t", "[diag]\ntoken_header = Host",
    "# comment", "; comment", "", "   ", "[line]", "[nosuch]", "[line", "key = x", "= x", "[network]\nlan = dhcp",
};
#define NLINES ((int)(sizeof lines / sizeof lines[0]))

static void part_pairs(void)
{
    int i, j;
    for (i = 0; i < NLINES; i++)
        for (j = 0; j < NLINES; j++) {
            int n = snprintf(fbuf, sizeof fbuf, "%s\n%s\r\n", lines[i], lines[j]);
            char tag[64];
            snprintf(tag, sizeof tag, "P %d %d", i, j);
            parse_case(tag, fbuf, (size_t)n);
        }
}

static void part_random_files(void)
{
    int t;
    for (t = 0; t < 20000; t++) {
        int n = 0, k = 1 + (int)(rnd() % 6), i;
        char tag[64];
        for (i = 0; i < k; i++) {
            if (rnd() % 3) n += snprintf(fbuf + n, sizeof fbuf - (size_t)n, "%s\n", lines[rnd() % NLINES]);
            else {
                int a = (int)(rnd() % (unsigned)nks), b = (int)(rnd() % (unsigned)NVALS);
                n += snprintf(fbuf + n, sizeof fbuf - (size_t)n, "[%s]\n%s = %s\n", ks[a][0], ks[a][1], val(b));
            }
            if (n >= (int)sizeof fbuf) n = (int)sizeof fbuf - 1;
        }
        snprintf(tag, sizeof tag, "R %d", t);
        parse_case(tag, fbuf, (size_t)n);
    }
}

/* a config with much of it set, parsed */
static const char rich_text[] =
    "[network]\nlan = static\naddress = 192.168.5.20\nnetmask = 255.255.255.0\ngateway = 192.168.5.1\n"
    "dns1 = 8.8.8.8\ndns2 = none\nnat = off\nipv6 = off\n"
    "[ppp]\nauth = login\nlogins = mschapv2, pap\nuser = alice \"pw a\"\nuser = \"bob\\x21\" b\necho_interval = 10\n"
    "[modem]\nmodulations = v90, v34, v32bis, v22\nx2 = on\nterbo = on\nmnp = on\nhst = on\nrings = 3\nlaw = alaw\n"
    "[line]\nnumber = 5551234\ntones = eu\nbusy_chance = 5\nservice = dreamcast\ndreamcast_server = other\n"
    "dreamcast_host = dc.example.org\ndreamcast_port = 2000\ndreamcast_prefixes = on\ndreamcast_now = on\n"
    "[modem2]\nmodulations = v34, v21\nv8 = off\nk56 = on\n"
    "[line2]\nnumber = 5556666\nservice = saturn\nsaturn_matchmaking = on\nidle_timeout = 30\n"
    "[status]\nport = 8080\nadmin_password = \"top\\\"secret\"\n[log]\nlevel = debug\n[system]\nupdate_check = on\n"
    "[services]\nmenu = on\nwebtv_server = hacktv\nprofile = 1 4 3 Fast\nprofile = 3 62 0 V34 down\nlns = 10.9.9.9\n"
    "realm = example.net\ntunnel_secret = \"tun\"\nservice = 5550001 host.example:2323 telnet BBS One\n"
    "service = _1XX - ppp@1 Pattern\nservice = 5550002 - l2tp Tunnel\nservice = 5550003 - radius Check\n"
    "[dialout]\nraw_port = 3000\nrfc2217_port = 3001\n"
    "[radius]\nenabled = on\nserver = 10.3.3.3\nsecret = rs\ntimeout = 5\ntries = 3\n"
    "[diag]\nautomatic = off\nfull_call = on\nupload_url = https://up.example:8443/p\ntoken_header = X-Key\nupload_token = tok\n";

static cfg_t rich;

static const uint32_t ivals[] = { 0, 1, 2, 3, 4, 5, 10, 11, 100, 101, 300, 2399, 65535, 65536, 0xFFFFFFFFu,
                                  0xFFFFFFF6u, 0x80000000u, 0x7FFFFFFFu, 0xC0A80102u, 0x0A404001u, 0x0A404002u,
                                  0x0A404003u, 0xFFFFFF00u, 0x7F000001u, 0x41414141u, 0x00000041u, 56000, 48001 };

/* the number fields of cfg_t, for the mutations that aim */
#define O(f) offsetof(cfg_t, f)
static const size_t ioffs[] = {
    O(lan_dhcp), O(lan_addr), O(lan_netmask), O(lan_gateway), O(ppp_local), O(ppp_peer), O(dns[0]), O(dns[1]),
    O(nat), O(ipv6), O(dns_relay), O(auth), O(mru), O(echo_interval), O(logins), O(mppe), O(mppe_bits), O(deflate), O(mppc), O(give_dns), O(vj), O(field_compression), O(multilink), O(old_encryption), O(n_users),
    O(modulations), O(max_down), O(max_up), O(tx_level), O(v42), O(v42bis), O(v92), O(x2), O(k56), O(bell103),
    O(bell212a), O(v23), O(mnp), O(hst), O(v8), O(opts), O(rings), O(law), O(line_tones), O(busy_chance),
    O(drop_mean_min), O(session_limit_min), O(idle_timeout_min), O(service), O(dc.server), O(dc.port), O(dc.prefixes),
    O(dc_iwango), O(sat_match), O(fax_detect), O(port2.fax_detect), O(dc_now), O(dc_lan), O(dc_upnp), O(status_listen), O(status_port), O(log_level),
    O(svc_netstalgia), O(svc_menu), O(webtv_server), O(webtv_addr), O(profiles[0].mods), O(profiles[0].rings),
    O(profiles[1].mods), O(lns), O(n_services), O(do_raw_port), O(do_rfc2217_port), O(update_check), O(radius_on),
    O(radius_addr), O(radius_port), O(radius_timeout), O(radius_tries), O(radius_require_ma), O(radius_acct), O(radius_acct_port), O(radius_acct_every), O(diag_full), O(diag_auto),
    O(port2.ppp_peer), O(port2.modulations), O(port2.max_down), O(port2.max_up), O(port2.tx_level), O(port2.v42),
    O(port2.v42bis), O(port2.v92), O(port2.x2), O(port2.k56), O(port2.rings), O(port2.law), O(port2.bell103),
    O(port2.bell212a), O(port2.v23), O(port2.mnp), O(port2.hst), O(port2.v8), O(port2.opts), O(port2.line_tones),
    O(port2.busy_chance), O(port2.drop_mean_min), O(port2.session_limit_min), O(port2.idle_timeout_min),
    O(port2.service), O(port2.dc.server), O(port2.dc.port), O(port2.dc.prefixes), O(port2.dc_iwango),
    O(port2.sat_match), O(serial_port), O(port2.serial_port), O(serial_allow[0]), O(port2.serial_allow[0]), O(serial_numbers[0]), O(port2.serial_numbers[0]),O(port2.dc_now), O(port2.dc_lan), O(port2.dc_upnp),
    O(line_number), O(port2.line_number), O(admin_password), O(realm), O(dc.host), O(diag_url), O(diag_header),
    O(diag_token), O(radius_secret), O(tunnel_secret), O(users[0].name), O(services[0].number),
};
#undef O

static void part_mutate(void)
{
    int t;
    for (t = 0; t < 120000; t++) {
        cfg_t c;
        char err[256];
        int k = 1 + (int)(rnd() % 4), i, r;
        uint32_t w;
        if (t & 1) c = rich; else cfg_default(&c);
        printf("M %d", t);
        for (i = 0; i < k; i++) {
            size_t off = (t >= 40000 || rnd() % 4 == 0) ? ioffs[rnd() % (sizeof ioffs / sizeof ioffs[0])]
                                                       : (rnd() % (sizeof c / 4)) * 4;
            w = (rnd() % 4) ? ivals[rnd() % (sizeof ivals / sizeof ivals[0])] : rnd();
            memcpy((char *)&c + off, &w, 4);
            printf(" %zu=%x", off, w);
        }
        r = cfg_validate(&c, err, sizeof err);
        printf(" r=%d e=%s", r, err);
        if (r == CFG_OK) show_cfg(&c);
        putchar('\n');
    }
}

/* ---- the settings form ---- */

static const char *const fields[] = {
    "number", "tones", "rings", "busy_chance", "drop_mean", "session_limit", "idle_timeout", "auth",
    "mods", "mod_v90", "mod_v34", "mod_v32bis", "mod_v22bis", "mod_v22", "mod_v21", "max_downstream", "max_upstream",
    "admin_password", "admin_clear", "lan", "address", "netmask", "gateway", "dns1", "dns2", "port", "service",
    "mod_v92", "ppp_form", "login_pap", "mppe", "mppe_56", "deflate", "vj", "mru", "multilink", "dreamcast_server", "dreamcast_host", "dreamcast_port", "dreamcast_prefixes",
    "dreamcast_now", "dreamcast_lan", "dreamcast_upnp", "dreamcast_iwango", "saturn_matchmaking", "update_check",
    "mod_x2", "mod_k56", "netstalgia", "add", "menu", "dns_relay", "ipv6", "webtv_server", "webtv_addr",
    "fxo_raw_port", "fxo_rfc2217_port", "serial_port", "serial_allow", "serial_numbers", "fax_detect", "radius", "radius_server", "radius_port", "radius_secret", "radius_timeout",
    "radius_tries", "radius_require_message_authenticator", "radius_accounting", "radius_accounting_port",
    "radius_accounting_interval", "v42", "v42bis", "mod_bell103", "mod_bell212a",
    "mod_v23", "mnp", "mod_hst", "v8", "tx_level", "diag_upload_url", "diag_token_header", "diag_upload_token",
    "diag_token_clear", "diag_auto", "diag_full", "diag_form", "startup_recording2", "daily", "daily_form",
    "lns", "tunnel_secret", "tunnel_clear", "realm", "mod_vfc", "mod_terbo",
    "user0", "user1", "user15", "user16", "user01", "pass0", "pass3", "pass15", "pass16",
    "snum0", "shost0", "sport0", "smode0", "sname0", "sprofile0", "snum15", "snum16", "snum01",
    "pname0", "pmods0", "prings0", "pname6", "pname7", "nosuch", "",
};
#define NFIELDS ((int)(sizeof fields / sizeof fields[0]))

/* a value as a form encoder writes it */
static void urlenc(const char *v, char *out, size_t cap)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *v && o + 4 < cap; v++) {
        unsigned char ch = (unsigned char)*v;
        if (ch == ' ') out[o++] = '+';
        else if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || strchr("-._*", ch))
            out[o++] = (char)ch;
        else { out[o++] = '%'; out[o++] = hx[ch >> 4]; out[o++] = hx[ch & 15]; }
    }
    out[o] = '\0';
}

static const char *const fvals_raw[] = { "%41", "%zz", "%00", "%4", "a=b", "a&", "%0a", "%7f", "%ff", "%C3%A9", "a b", "+on+" };

static char body[SETTINGS_BODY_MAX * 2];

static void apply_case(const char *tag, const cfg_t *cur, const char *b, size_t n)
{
    cfg_t out;
    char err[SETTINGS_MSG_MAX + 8];
    int r;
    memset(&out, 0x5a, sizeof out);
    strcpy(err, "x");
    r = settings_apply(cur, b, n, &out, err, sizeof err);
    printf("%s r=%d a=%d e=%s", tag, r, settings_added(), r == SETTINGS_BAD ? "" : err);
    if (r == SETTINGS_OK) show_cfg(&out);
    else printf(" s=%016llx", (unsigned long long)fnv(&out, sizeof out));
    putchar('\n');
}

/* the extra fields the more of the 0/1 and whole-row rules need */
static const char *const extras[] = { "", "mods=1&", "port=2&", "diag_form=1&", "daily_form=1&", "port=2&mods=1&" };

static void part_form(void)
{
    int f, j, x, t;
    char ev[2048];
    for (x = 0; x < (int)(sizeof extras / sizeof extras[0]); x++)
        for (f = 0; f < NFIELDS; f++)
            for (j = 0; j < NVALS + (int)(sizeof fvals_raw / sizeof fvals_raw[0]); j++) {
                char tag[64];
                int n, cur;
                if (j < NVALS) urlenc(val(j), ev, sizeof ev);
                else snprintf(ev, sizeof ev, "%s", fvals_raw[j - NVALS]);
                n = snprintf(body, sizeof body, "%s%s=%s", extras[x], fields[f], ev);
                for (cur = 0; cur < 2; cur++) {
                    cfg_t d;
                    cfg_default(&d);
                    snprintf(tag, sizeof tag, "S %d %d %d %d", x, f, j, cur);
                    apply_case(tag, cur ? &rich : &d, body, (size_t)n);
                }
            }
    /* random posts of a few fields */
    for (t = 0; t < 30000; t++) {
        int k = 1 + (int)(rnd() % 5), i, n = 0;
        char tag[64];
        cfg_t d;
        for (i = 0; i < k; i++) {
            int a = (int)(rnd() % NFIELDS), b = (int)(rnd() % (unsigned)NVALS);
            urlenc(val(b), ev, sizeof ev);
            if (rnd() % 8 == 0 && i == 0) n += snprintf(body + n, sizeof body - (size_t)n, "%s", extras[rnd() % 6]);
            n += snprintf(body + n, sizeof body - (size_t)n, "%s%s=%s", i ? "&" : "", fields[a], ev);
            if (n >= (int)sizeof body) n = (int)sizeof body - 1;
        }
        cfg_default(&d);
        snprintf(tag, sizeof tag, "T %d", t);
        apply_case(tag, (t & 1) ? &rich : &d, body, (size_t)n);
    }
    /* the body's own syntax */
    {
        static const char *const bodies[] = { "", "&", "number=1&", "number=1&&tones=us", "number", "=1", "number=1&number=2",
                                              "port=2", "port=1", "port=3", "port=2&port=2", "number=1&port=2", "port=%32",
                                              "user0=a&pass0=b", "user0=a", "pass0=b", "user0=&pass0=b", "user0=admin&user1=admin&pass0=x&pass1=y",
                                              "snum0=5551234&sname0=X&smode0=ppp", "snum0=5551234&smode0=raw&shost0=h&sport0=23&sname0=R",
                                              "snum0=5551234&smode0=raw&shost0=h&sport0=99999&sname0=R", "snum0=5551234&smode0=ppp&sname0=X&sprofile0=1",
                                              "pname0=Fast&pmods0=4&prings0=3", "pname0=Fast&pmods0=4x", "pname1=&snum1=",
                                              "admin_password=x&admin_clear=1", "admin_clear=1", "tunnel_secret=x&tunnel_clear=1",
                                              "diag_upload_token=x&diag_token_clear=on", "diag_token_clear=on",
                                              "diag_form=1&diag_full=1", "diag_form=1&diag_auto=1", "daily_form=1&daily=1",
                                              "webtv_server=other&webtv_addr=10.0.0.5", "webtv_server=other&webtv_addr=127.0.0.1",
                                              "webtv_server=other", "webtv_server=hacktv&webtv_addr=1.2.3.4", "webtv_addr=10.0.0.5",
                                              "mods=1&mod_v34=1", "mods=1", "mod_v90=0", "mods=1&mod_x2=1&mod_v34=1", "mods=1&mod_vfc=1",
                                              "startup_recording2=on", "port=2&startup_recording2=on", "add=x" };
        int i, cur;
        for (i = 0; i < (int)(sizeof bodies / sizeof bodies[0]); i++)
            for (cur = 0; cur < 2; cur++) {
                char tag[64];
                cfg_t d;
                cfg_default(&d);
                snprintf(tag, sizeof tag, "B %d %d", i, cur);
                apply_case(tag, cur ? &rich : &d, bodies[i], strlen(bodies[i]));
            }
    }
}

static void render_cfg(const char *tag, const cfg_t *c)
{
    int p;
    for (p = 0; p < SETTINGS_PAGES; p++) {
        int n = settings_render_page(c, p, 0, NULL, html, sizeof html);
        int m = settings_render_page_add(c, p, 1, 1, "bad <value> & \"x\"", html + SETTINGS_HTML_MAX, SETTINGS_HTML_MAX);
        printf("%s %d n=%d:%016llx", tag, p, n, (unsigned long long)fnv(html, n > 0 ? (size_t)n : 0));
        printf(" m=%d:%016llx\n", m, (unsigned long long)fnv(html + SETTINGS_HTML_MAX, m > 0 ? (size_t)m : 0));
    }
}

static void part_render(void)
{
    cfg_t c;
    int t, fx, two;
    for (fx = 0; fx < 2; fx++)
        for (two = 0; two < 2; two++) {
            char tag[32];
            settings_set_fxo(fx);
            settings_set_two_ports(two);
            cfg_default(&c);
            snprintf(tag, sizeof tag, "H d %d %d", fx, two);
            render_cfg(tag, &c);
            snprintf(tag, sizeof tag, "H r %d %d", fx, two);
            render_cfg(tag, &rich);
        }
    settings_set_fxo(0);
    settings_set_two_ports(1);
    /* some valid configs made from random lines */
    for (t = 0; t < 400; t++) {
        int n = 0, k = 1 + (int)(rnd() % 8), i;
        char tag[32];
        for (i = 0; i < k; i++) n += snprintf(fbuf + n, sizeof fbuf - (size_t)n, "%s\n", lines[rnd() % NLINES]);
        if (cfg_parse(&c, "t", fbuf, (size_t)n, NULL, 0) != CFG_OK) continue;
        snprintf(tag, sizeof tag, "H %d", t);
        render_cfg(tag, &c);
    }
    /* the full page of a rich config, whole: a diff then shows where */
    {
        int n = settings_render_page(&rich, SETTINGS_MODEM, 1, NULL, html, sizeof html);
        printf("HTML modem %d\n%s\nEND\n", n, n > 0 ? html : "");
        n = cfg_write(&rich, 1, text, sizeof text);
        printf("TEXT rich %d\n%s\nEND\n", n, n > 0 ? text : "");
    }
}

static void part_login(void)
{
    static const char *const b[] = { "user=admin&password=pw", "user=admin&password=pw2", "user=admin&password=p",
                                     "user=Admin&password=pw", "password=pw&user=admin", "user=admin", "password=pw",
                                     "user=admin&password=pw&user=admin", "user=admin&password=%70w", "user=admin&password=%zz",
                                     "user=admin&password=", "user=&password=", "x=1", "user=admin&password=pw&", "" };
    static const char *const pw[] = { "pw", "", "p" };
    int i, j;
    for (i = 0; i < (int)(sizeof b / sizeof b[0]); i++)
        for (j = 0; j < 3; j++)
            printf("L %d %d r=%d\n", i, j, login_check(b[i], strlen(b[i]), pw[j]));
}

int main(void)
{
    char err[256];
    int i;
    for (i = 0; i < LONGV_N; i++) {
        size_t n = i == 0 ? 64 : i == 1 ? 65 : 600;
        memset(longv[i], 'a' + i, n);
        longv[i][n] = '\0';
    }
    if (cfg_parse(&rich, "rich", rich_text, sizeof rich_text - 1, err, sizeof err) != CFG_OK) {
        printf("rich config: %s\n", err);
        return 1;
    }
    build_keys();
    part_file();
    part_pairs();
    part_random_files();
    part_mutate();
    part_form();
    part_render();
    part_login();
    return 0;
}
