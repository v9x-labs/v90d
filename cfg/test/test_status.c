/* Tests for the status struct and its HTML and JSON renderers: content,
 * escaping of hostile strings, bounded output at every buffer size. */
#include <string.h>
#include "test.h"
#include "page.h"
#include "status.h"
#include "report.h"
#include "rating.h"
#include "zone.h"

#define IP(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

static char html[STATUS_HTML_MAX], json[STATUS_JSON_MAX];

/* ---- a strict little JSON syntax checker (RFC 8259) ---------------------- */

static const char *jp;

static void j_ws(void) { while (*jp == ' ' || *jp == '\n' || *jp == '\t' || *jp == '\r') jp++; }
static int j_value(int depth);

static int j_string(void)
{
    if (*jp++ != '"') return 0;
    for (;;) {
        unsigned ch = (unsigned char)*jp++;
        if (ch == '"') return 1;
        if (ch < 0x20 || ch > 0x7e) return 0;   /* we also demand pure ASCII */
        if (ch == '\\') {
            ch = (unsigned char)*jp++;
            if (ch == 'u') {
                int i;
                for (i = 0; i < 4; i++, jp++)
                    if (!((*jp >= '0' && *jp <= '9') || (*jp >= 'a' && *jp <= 'f') ||
                          (*jp >= 'A' && *jp <= 'F'))) return 0;
            } else if (!strchr("\"\\/bfnrt", (int)ch) || ch == 0) {
                return 0;
            }
        }
    }
}

static int j_number(void)
{
    const char *b = jp;
    if (*jp == '-') jp++;
    if (*jp == '0') jp++;
    else if (*jp >= '1' && *jp <= '9') { while (*jp >= '0' && *jp <= '9') jp++; }
    else return 0;
    if (*jp == '.') {
        jp++;
        if (!(*jp >= '0' && *jp <= '9')) return 0;
        while (*jp >= '0' && *jp <= '9') jp++;
    }
    return jp > b;
}

static int j_value(int depth)
{
    if (depth > 8) return 0;
    j_ws();
    if (*jp == '{') {
        jp++; j_ws();
        if (*jp == '}') { jp++; return 1; }
        for (;;) {
            j_ws();
            if (!j_string()) return 0;
            j_ws();
            if (*jp++ != ':') return 0;
            if (!j_value(depth + 1)) return 0;
            j_ws();
            if (*jp == ',') { jp++; continue; }
            return *jp++ == '}';
        }
    }
    if (*jp == '[') {
        jp++; j_ws();
        if (*jp == ']') { jp++; return 1; }
        for (;;) {
            if (!j_value(depth + 1)) return 0;
            j_ws();
            if (*jp == ',') { jp++; continue; }
            return *jp++ == ']';
        }
    }
    if (*jp == '"') return j_string();
    if (!strncmp(jp, "true", 4)) { jp += 4; return 1; }
    if (!strncmp(jp, "false", 5)) { jp += 5; return 1; }
    if (!strncmp(jp, "null", 4)) { jp += 4; return 1; }
    return j_number();
}

static int json_ok(const char *text)
{
    jp = text;
    if (!j_value(0)) return 0;
    j_ws();
    return *jp == '\0';
}

static int ascii_only(const char *z)
{
    for (; *z; z++)
        if (!(*z == '\n' || (*z >= 0x20 && *z <= 0x7e))) return 0;
    return 1;
}

static int has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

/* ---- tests ---------------------------------------------------------------- */

static void fill(status_t *s)
{
    status_init(s);
    s->uptime_s = 2 * 86400 + 3 * 3600 + 4 * 60 + 5;
    s->line = ST_LINE_CONNECTED;
    s->modulation = ST_MOD_V90;
    s->down_bps = 52000;
    s->up_bps = 31200;
    s->rtd_ms = 12;
    s->rx_level_x10 = -145;
    s->snr_x10 = 382;
    s->v42 = ST_V42_LAPM;
    s->compression = 1;
    s->link.protocol = ST_V42_LAPM;
    s->link.algorithm = ST_MODEM_V42BIS;
    s->link.dict_tx = s->link.dict_rx = 2048; s->link.max_string = 32;
    s->ppp = ST_PPP_RUNNING;
    strcpy(s->peer_name, "alice");
    s->peer_ip = IP(10, 64, 64, 2);
    s->local_ip = IP(10, 64, 64, 1);
    s->rx_octets = 123456789012ull;
    s->tx_octets = 18446744073709551615ull;
    s->rx_packets = 1001; s->tx_packets = 2002;
    s->rx_errors = 3; s->tx_errors = 4;
    s->serial.state = ST_SER_CONNECTED; s->serial.tcp_port = 65535; s->serial.host = IP(192, 168, 100, 200); s->serial.since_s = 4294967295u;
    { int k; for (k = 0; k < CFG_NETS_MAX; k++) { s->serial.allow[k].addr = IP(192, 168, 100, 128) + ((uint32_t)k << 8); s->serial.allow[k].mask = 0xFFFFFF80u; } }
    s->serial.baud = 4294967295u; s->serial.data_bits = 8; s->serial.parity = 1; s->serial.stop = 3; s->serial.mode = 3;
    s->serial.from_host = s->serial.to_host = 18446744073709551615ull;
}

static void test_checker(void)
{
    /* the checker itself must reject what it should */
    CHECK(json_ok("{\"a\":[1,-2.5,true,null,\"x\\u00e9\\\"\"],\"b\":{}}"));
    CHECK(!json_ok("{\"a\":1,}"));
    CHECK(!json_ok("{\"a\":01}"));
    CHECK(!json_ok("{\"a\":\"\x01\"}"));
    CHECK(!json_ok("{\"a\":\"\\x41\"}"));
    CHECK(!json_ok("{\"a\":1} x"));
    CHECK(!json_ok("{\"a\":\"unterminated}"));
}

static int calls_html(const status_t *s);

static void test_idle(void)
{
    status_t s;
    int n;
    memset(&s, 0xff, sizeof s);
    status_init(&s);
    CHECK_EQ_I(s.line, ST_LINE_IDLE);
    CHECK_EQ_I(s.n_calls, 0);
    CHECK(status_call(&s, 0) == NULL);

    n = status_render_json(&s, json, sizeof json);
    CHECK(n > 0);
    CHECK_EQ_I((int)strlen(json), n);
    CHECK(json_ok(json));
    CHECK(has(json, "\"line\":\"idle\""));
    CHECK(has(json, "\"modulation\":\"none\""));
    CHECK(has(json, "\"peer_name\":\"\""));
    CHECK(has(json, "\"peer_ip\":null"));
    CHECK(has(json, "\"calls\":[]"));

    n = status_render_html(&s, html, sizeof html);
    CHECK(n > 0);
    CHECK_EQ_I((int)strlen(html), n);
    CHECK(strncmp(html, "<!DOCTYPE html>", 15) == 0);
    CHECK(has(html, "</html>\n"));
    CHECK(has(html, "<i class=led></i>On hook"));
    /* self-contained: the box's one script, nothing inline, nothing fetched from anywhere else */
    CHECK(has(html, "<script src=\"/ui.js?v=" V90D_VERSION "\" defer></script>") && !has(html, "<script>"));
    CHECK(strstr(strstr(html, "src=") + 4, "src=") == NULL &&
          !has(html, "url(") && !has(html, "http:") && !has(html, "https:") && !has(html, "@import"));
    /* every link leads to a page of the same server; the first to the settings */
    {
        const char *a = strstr(html, "href=");
        int n_links = 0;
        CHECK(a != NULL && strncmp(a, "href=\"/ui.css?v=", 16) == 0);    /* first the style sheet */
        for (; a; a = strstr(a + 5, "href=")) {
            const char *url = a + 5;
            if (*url == '"') url++;
            CHECK((*url == '/' && url[1] != '/') || *url == '#' || *url == '"');
            n_links++;
        }
        /* The header, navigation, help and port links all stay local. */

        CHECK_EQ_I(n_links, 28);
    }
    CHECK(has(html, "<meta http-equiv=\"refresh\" content=\"5\">"));
    /* the look: the router's frame, the line in a box with its state in
     * the title bar, the last calls, the buttons at the foot */
    CHECK(has(html, "<link rel=\"stylesheet\" href=\"/ui.css?v=" V90D_VERSION "\">"));
    CHECK(has(html, "<nav class=\"tb\"><a class=\"sel\" href=\"/\">Status</a><a href=\"/services\">Dialplan</a><a href=\"/line\">Phone Lines</a>"
                    "<a href=\"/modem\">Modem</a><a href=\"/users\">Users</a><a href=\"/profiles\">Services</a>"
                    "<a href=\"/network\">Administration</a></nav>"));
    CHECK(has(html, "href=\"/\">Lines</a><a href=\"/calls\">Call Log</a><a href=\"/ppp/status\">PPP</a><a href=\"/fax\">Fax</a><a href=\"/syslog\">System Log</a>"));

    CHECK(has(html, "<title>V.9x-OS status</title>"));
    CHECK(has(html, "<div class=name>" PAGE_LOGO "<div><strong>V.9x-OS</strong><small>Dial-up Access Server &middot; v90d</small></div>"));
    CHECK(has(html, "<h2>Telephone Lines</h2>"));
    CHECK(has(html, "<th>Last connection</th><td>None</td>"));
    CHECK(has(html, "<tr><td colspan=\"6\">none yet</td></tr>"));          /* no recent calls */
    CHECK(has(html, "Help for this page") && !has(html, "Modem settings"));
    CHECK(!has(html, "Last calls"));                       /* the calls have their own page */
    CHECK(!has(html, "\xe2\x80\x94"));
}

/* the port as a serial port: no section while it is off, else the same rows
 * whether a computer is connected or not */
static int rows(const char *h)
{
    int n = 0;
    const char *p = strstr(h, "Serial port<a "), *end = p ? strstr(p, "</table>") : NULL;
    for (; p && (p = strstr(p, "<tr")) != NULL && p < end; p += 3) n++;
    return n;
}

static void test_serial(void)
{
    status_t s;
    int n;
    memset(&s, 0, sizeof s);
    status_init(&s);
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(!has(html, "Serial port<a "));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"serial\":{\"state\":\"off\",\"tcp_port\":0,\"allowed\":[],\"host\":null}"));
    s.serial.state = ST_SER_LISTENING; s.serial.tcp_port = 2217;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "Waiting on TCP port 2217") && has(html, "Any on your network") && has(html, "Nobody")
          && has(html, "title=\"DTR off\"") && has(html, "title=\"DSR off\""));
    n = rows(html);
    CHECK_EQ_I(n, 9);
    s.serial.state = ST_SER_CONNECTED; s.serial.host = 0xC0A80709; s.serial.since_s = 725;
    s.serial.allow[0].addr = 0xC0A80709; s.serial.allow[0].mask = 0xFFFFFFFFu; s.serial.allow[1].addr = 0xC0A80800; s.serial.allow[1].mask = 0xFFFFFF00u;
    s.serial.baud = 115200; s.serial.data_bits = 8; s.serial.parity = 1; s.serial.stop = 1;
    s.serial.dtr = s.serial.dcd = 1; s.serial.mode = 2; s.serial.from_host = 1234; s.serial.to_host = 5678;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK_EQ_I(rows(html), n);
    CHECK(has(html, "115200 8N1") && has(html, "Connected on TCP port 2217")
          && has(html, "192.168.7.9, for 00:12:05") && has(html, "Allowed IPs") && has(html, ">192.168.7.9, 192.168.8.0/24<"));
    CHECK(has(html, "<span role=img title=\"DTR on\" aria-label=\"DTR on\"><i class=on></i>DTR</span>")
          && has(html, "<span role=img title=\"RTS off\" aria-label=\"RTS off\"><i></i>RTS</span>")
          && has(html, "title=\"DSR on\"") && has(html, "title=\"CTS on\"") && has(html, "title=\"DCD on\"") && has(html, "title=\"RI off\""));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"allowed\":[\"192.168.7.9\",\"192.168.8.0/24\"],\"host\":\"192.168.7.9\",\"connected_s\":725,\"modem\":\"Online\",\"baud\":115200,") && has(json, "\"octets_from\":1234,\"octets_to\":5678}"));
    s.serial.mode = 5;
    CHECK(status_render_html(&s, html, sizeof html) > 0 && has(html, "<td>Calling</td>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && has(json, "\"modem\":\"Calling\""));
    /* a list too long for the row: the first and how many more */
    s.serial.allow[2] = s.serial.allow[1];
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK_EQ_I(rows(html), n);
    CHECK(has(html, "<span title=\"192.168.7.9, 192.168.8.0/24, 192.168.8.0/24\">192.168.7.9 and 2 more</span>"));
    s.serial.state = ST_SER_CLOSED;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "Cannot open TCP port 2217"));
}

static void a_time(sbuf_t *b) { sb_puts(b, "Not set<br>x"); }
static void test_values(void)
{
    status_t s;
    fill(&s);
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"uptime_s\":183845"));
    CHECK(has(json, "\"service\":\"internet\""));
    s.service = 2;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"service\":\"dreamcast\""));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<td>Dreamcast</td>"));
    s.service = 1;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"service\":\"archive\""));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<td>Archive (Protoweb)</td>"));
    s.service = 4;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"service\":\"webtv\""));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<td>WebTV</td>"));
    s.service = 0;
    /* V.92 allowed on this port: the setting, next to archive */
    CHECK(has(html, "<tr><th>V.92</th><td>off</td></tr>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"service\":\"internet\",\"v92\":false,"));
    s.v92 = 1;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"service\":\"internet\",\"v92\":true,"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>V.92</th><td>on</td></tr>"));
    CHECK(has(html, "<td>Internet</td>"));
    s.v92 = 0;
    /* PPP compression: the setting, and what this call makes of it */
    CHECK(has(json, "\"v92\":true,\"ppp_compression\":false,"));
    CHECK(has(html, "<tr><th>PPP compression</th><td>off</td></tr>"));
    CHECK(has(json, "\"local_ip\":\"10.64.64.1\",\"comp_tx\":\"none\",\"comp_rx\":\"none\","
                    "\"comp_tx_in\":0,\"comp_tx_out\":0,\"comp_rx_in\":0,\"comp_rx_out\":0,\"mppe_weak\":false}"));
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>no</td></tr>"));
    CHECK(has(html, "<tr><th>Compressed from caller</th><td>no</td></tr>"));
    s.ppp_compression = 1;
    s.ppp_comp_tx = ST_COMP_DEFLATE; s.ppp_comp_rx = ST_COMP_MPPC;
    s.comp_tx_in = 322830; s.comp_tx_out = 93219; s.comp_rx_in = 1000; s.comp_rx_out = 2449;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"ppp_compression\":true,"));
    CHECK(has(json, "\"comp_tx\":\"deflate\",\"comp_rx\":\"mppc\","
                    "\"comp_tx_in\":322830,\"comp_tx_out\":93219,\"comp_rx_in\":1000,\"comp_rx_out\":2449,\"mppe_weak\":false}"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>PPP compression</th><td>on</td></tr>"));
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>Deflate: 322830 octets sent as 93219 (3.4 to 1)</td></tr>"));
    CHECK(has(html, "<tr><th>Compressed from caller</th><td>MPPC: 2449 octets received as 1000 (2.4 to 1)</td></tr>"));
    /* agreed and nothing through it yet: no ratio to show */
    s.comp_tx_in = s.comp_tx_out = 0; s.ppp_comp_tx = 77;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>no</td></tr>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"comp_tx\":\"unknown\""));        /* as every enum out of range */
    s.ppp_comp_tx = ST_COMP_MPPC;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>MPPC</td></tr>"));
    /* MPPE encryption: offered on request, and the per-direction report (no ratio) */
    s.ppp_encryption = 1; s.ppp_comp_tx = s.ppp_comp_rx = ST_COMP_MPPE;
    s.comp_tx_in = s.comp_tx_out = 0;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"ppp_encryption\":true,"));
    CHECK(has(json, "\"comp_tx\":\"mppe\",\"comp_rx\":\"mppe\","));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>PPP encryption</th><td>MPPE on request</td></tr>"));
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>MPPE (encrypted)</td></tr>"));
    CHECK(has(json, "\"mppe_weak\":false}"));
    /* with the key length known, and keyed from MS-CHAP v1: said to be weak */
    s.ppp_mppe_bits = 128;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>MPPE 128-bit (encrypted)</td></tr>"));
    /* compressed inside the encryption: both names, and what it made of the octets */
    s.ppp_comp_tx = ST_COMP_MPPC_MPPE;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>MPPC and MPPE 128-bit (encrypted)</td></tr>"));
    s.comp_tx_in = 3000; s.comp_tx_out = 1000;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>MPPC and MPPE 128-bit (encrypted): 3000 octets sent as 1000 (3.0 to 1)</td></tr>"));
    CHECK(has(html, "<tr><th>Compressed from caller</th><td>MPPE 128-bit (encrypted)</td></tr>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"comp_tx\":\"mppc_mppe\",\"comp_rx\":\"mppe\","));
    s.ppp_comp_tx = ST_COMP_MPPE; s.comp_tx_in = s.comp_tx_out = 0;
    s.ppp_mppe_weak = 1;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Compressed to caller</th><td>MPPE 128-bit (weak: MS-CHAPv1 keys)</td></tr>"));
    CHECK(has(html, "<tr><th>Compressed from caller</th><td>MPPE 128-bit (weak: MS-CHAPv1 keys)</td></tr>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"mppe_weak\":true}"));
    s.ppp_mppe_bits = 0; s.ppp_mppe_weak = 0;
    s.ppp_encryption = 0;
    s.ppp_compression = 0; s.ppp_comp_tx = s.ppp_comp_rx = 0; s.comp_rx_in = s.comp_rx_out = 0;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"line\":\"connected\""));
    CHECK(has(json, "\"modulation\":\"v90\""));
    CHECK(has(json, "\"down_bps\":52000"));
    CHECK(has(json, "\"up_bps\":31200"));
    CHECK(has(json, "\"rtd_ms\":12"));
    CHECK(has(json, "\"rx_level_dbm0\":-14.5"));
    CHECK(has(json, "\"snr_db\":38.2"));
    CHECK(has(json, "\"v42\":\"lapm\""));
    CHECK(has(json, "\"compression\":true"));
    CHECK(has(json, "\"phase\":\"running\""));
    CHECK(has(json, "\"peer_name\":\"alice\""));
    CHECK(has(json, "\"peer_ip\":\"10.64.64.2\""));
    CHECK(has(json, "\"local_ip\":\"10.64.64.1\""));
    CHECK(has(json, "\"rx_octets\":123456789012"));
    CHECK(has(json, "\"tx_octets\":18446744073709551615"));
    CHECK(has(json, "\"rx_packets\":1001"));
    CHECK(has(json, "\"tx_packets\":2002"));
    CHECK(has(json, "\"rx_errors\":3"));
    CHECK(has(json, "\"tx_errors\":4"));

    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<i class=led></i>Connected"));
    /* the line's box: its state in the title bar, then the call on it */
    CHECK(has(html, "<th>State</th><td>Connected<span class=dw hidden id=r-line "));
    CHECK(has(html, "Downstream</th><td><span id=v-down>52000 bit/s</span><span class=dw "));
    CHECK(has(html, "<th>Error control</th><td>LAPM"));
    CHECK(has(html, "V.42bis (2048 codewords, max string 32 bytes)"));
    CHECK(has(html, "Peer name</th><td>alice"));
    CHECK(has(html, "Peer address</th><td>10.64.64.2"));
    CHECK(has(html, "<tr><th>Up time</th><td>2 days, 03:04:05</td></tr>"));
    CHECK(!has(html, "<th>Time</th>"));
    CHECK(has(html, "<td>V.90</td>"));
    CHECK(has(html, "<span id=v-up>31200 bit/s</span>"));
    CHECK(has(html, "<span id=v-rtd>12 ms</span>"));
    CHECK(has(html, "<span id=v-level>-14.5 dBm0</span>") && has(html, "<span class=mm id=m-level></span>"));
    CHECK(has(html, "<span id=v-snr>38.2 dB</span>") && has(html, "<span class=mm id=m-snr></span>"));
    CHECK(has(html, "<td>LAPM</td>"));
    CHECK(has(html, "<td>alice</td>"));
    CHECK(has(html, "<td>10.64.64.2</td>"));
    CHECK(has(html, "<td>10.64.64.1</td>"));
    CHECK(has(html, "<td>123456789012</td>"));
    CHECK(has(html, "<td>18446744073709551615</td>"));

    /* the time, by whoever knows it */
    status_time(a_time);
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Time</th><td>Not set<br>x</td></tr>"));
    status_time(NULL);

    /* fixed-point corners */
    s.rx_level_x10 = -5; s.snr_x10 = 0;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"rx_level_dbm0\":-0.5"));
    CHECK(has(json, "\"snr_db\":0.0"));
    s.rx_level_x10 = (int32_t)0x80000000u; s.snr_x10 = 0x7fffffff;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"rx_level_dbm0\":-214748364.8"));
    CHECK(has(json, "\"snr_db\":214748364.7"));
}

static void test_enums(void)
{
    static const char *const lines[] = { "idle", "ringing", "negotiating", "connected", "hanging up", "rung", "joined",
                                         "dial tone", "dialling", "busy", "wrong number", "no number" };
    static const char *const mods[] = { "none", "v90", "v34", "v32bis", "v22bis", "v22", "v21", "v92", "bell103", "bell212a",
                                        "x2", "k56flex", "v23", "hst", "vfc", "v32terbo", "v32", "fax" };
    static const char *const modh[] = { "none", "V.90", "V.34", "V.32bis", "V.22bis", "V.22", "V.21", "V.92", "Bell 103", "Bell 212A",
                                        "x2", "K56flex", "V.23", "HST", "V.FC", "V.32terbo", "V.32", "Fax" };
    static const char *const v42s[] = { "off", "detect", "lapm", "async", "mnp" };
    static const char *const ppps[] = { "dead", "establish", "authenticate", "network", "running", "terminate" };
    status_t s;
    char want[96];
    int i;
    CHECK_EQ_I(ST_LINE_RUNG, 5); CHECK_EQ_I(ST_LINE_DIALTONE, 7); CHECK_EQ_I(ST_LINE_NO_NUMBER, 11);
    for (i = 0; i <= ST_LINE_NO_NUMBER; i++) {
        status_init(&s); s.line = (st_line_t)i; s.modulation = (st_mod_t)i;
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        snprintf(want, sizeof want, "\"line\":\"%s\"", lines[i]);
        CHECK(has(json, want));
        CHECK(status_render_html(&s, html, sizeof html) > 0);
        {
            static const char *const states[] = { "On hook", "Calling", "Training", "Connected", "Hanging up", "Ringing", "Joined to the other line",
                                                   "Dial tone", "Dialling", "Busy tone", "Wrong number", "No number dialled" };
            snprintf(want, sizeof want, ">%s</td>", states[i]);
        }
        CHECK(has(html, want));
    }
    CHECK_EQ_I(ST_MOD_V21, 6); CHECK_EQ_I(ST_MOD_V92, 7); CHECK_EQ_I(ST_MOD_BELL103, 8); CHECK_EQ_I(ST_MOD_BELL212A, 9);      /* appended: the old values stay */
    CHECK_EQ_I(ST_MOD_HST, 13); CHECK_EQ_I(ST_MOD_VFC, 14); CHECK_EQ_I(ST_MOD_V32TERBO, 15);
    CHECK_EQ_I(ST_MOD_V32, 16); CHECK_EQ_I(ST_MOD_FAX, 17); CHECK_EQ_I(ST_MOD_COUNT, 18);
    for (i = 0; i < ST_MOD_COUNT; i++) {
        st_call_t call;
        status_init(&s); s.modulation = (st_mod_t)i;
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        snprintf(want, sizeof want, "\"modulation\":\"%s\",\"down_bps\":0,\"up_bps\":0,\"rtd_ms\"", mods[i]);
        CHECK(has(json, want));
        CHECK(status_render_html(&s, html, sizeof html) > 0);
        snprintf(want, sizeof want, "<tr><th>Modulation</th><td>%s</td></tr>", modh[i]);
        CHECK(has(html, want));
        /* and in a row of the call history */
        status_init(&s);
        memset(&call, 0, sizeof call);
        call.modulation = (st_mod_t)i; call.down_bps = 14400; call.up_bps = 12000;   /* rates any of them can have (V.32bis above 14400 is V.32terbo) */
        status_add_call(&s, &call);
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        CHECK(json_ok(json));
        snprintf(want, sizeof want, "\"modulation\":\"%s\",\"down_bps\":14400,\"up_bps\":12000,", mods[i]);
        CHECK(has(json, want));
        CHECK(calls_html(&s) > 0);
        snprintf(want, sizeof want, "answered, %s / 12000 bit/s\">%s<br>", i == ST_MOD_FAX ? "&mdash;" : "14400", modh[i]);
        CHECK(has(html, want));
    }
    /* a V.92 call as the page shows it */
    status_init(&s); s.line = ST_LINE_CONNECTED; s.modulation = ST_MOD_V92; s.down_bps = 52000; s.up_bps = 44000;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Modulation</th><td>V.92</td></tr>"));
    CHECK(has(html, "Upstream</th><td><span id=v-up>44000 bit/s</span>"));
    s.modulation = (st_mod_t)ST_MOD_COUNT;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"modulation\":\"unknown\""));
    status_init(&s); s.line = ST_LINE_CONNECTED; s.modulation = ST_MOD_V34;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "V.34"));
    s.modulation = ST_MOD_V32BIS;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "V.32bis"));
    /* (libv90modem 0.8.14) a V.32 and a V.32terbo call named as they are,
     * live and in the history (whatever the rate) */
    s.modulation = ST_MOD_V32; s.down_bps = s.up_bps = 9600;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Modulation</th><td>V.32</td></tr>") && !has(html, "V.32bis"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"modulation\":\"v32\",\"down_bps\":9600,"));
    s.modulation = ST_MOD_V32TERBO; s.down_bps = s.up_bps = 19200;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Modulation</th><td>V.32terbo</td></tr>") && !has(html, "V.32bis"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"modulation\":\"v32terbo\",\"down_bps\":19200,"));
    /* (libv90modem 0.8.14) the start-up step a caller without V.8 is on,
     * while it trains: none at rest */
    status_init(&s);
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, ",\"step\":null,\"step_ms\":null,\"retraining\":false,\"retrains\":0,\"v42\":"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<tr><th>Start-up step</th><td>none</td></tr>") && !has(html, "Start-up Step"));
    s.line = ST_LINE_TRAINING; s.step = ST_MOD_V21; s.step_ms = 13020;
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, ",\"step\":\"v21\",\"step_ms\":13020,\"retraining\":false,\"retrains\":0,\"v42\":"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "State</th><td>Training"));
    CHECK(has(html, "<tr><th>Start-up step</th><td>V.21, 13.0 s after our answer tone</td></tr>"));
    s.step = ST_MOD_V22BIS; s.step_ms = 0;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, ",\"step\":\"v22bis\",\"step_ms\":0,"));
    for (i = 0; i < 5; i++) {
        status_init(&s); s.v42 = (st_v42_t)i;
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        snprintf(want, sizeof want, "\"v42\":\"%s\"", v42s[i]);
        CHECK(has(json, want));
    }
    for (i = 0; i < 6; i++) {
        status_init(&s); s.ppp = (st_ppp_t)i;
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        snprintf(want, sizeof want, "\"phase\":\"%s\"", ppps[i]);
        CHECK(has(json, want));
    }
    /* values outside the enums do not index anything */
    status_init(&s);
    s.line = (st_line_t)(ST_LINE_NO_NUMBER + 1); s.modulation = (st_mod_t)-1; s.v42 = (st_v42_t)1000000;
    s.ppp = (st_ppp_t)6; s.compression = 77;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"line\":\"unknown\""));
    CHECK(has(json, "\"modulation\":\"unknown\""));
    CHECK(has(json, "\"v42\":\"unknown\""));
    CHECK(has(json, "\"phase\":\"unknown\""));
    CHECK(has(json, "\"compression\":true"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<td>unknown</td>"));
}

static void test_escaping(void)
{
    status_t s;
    int i, base;

    fill(&s);
    strcpy(s.peer_name, "<script>alert('x')</script>&\"\\");
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(!has(html, "<script>"));
    CHECK(!has(html, "alert('"));
    CHECK(has(html, "<td>&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt;&amp;&quot;\\</td>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"peer_name\":\"\\u003cscript\\u003ealert('x')\\u003c/script\\u003e\\u0026\\\"\\\\\""));

    /* a name that tries to close the JSON string and add a member */
    strcpy(s.peer_name, "x\",\"line\":\"pwned");
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(!has(json, ",\"line\":\"pwned"));
    CHECK(has(json, "\"peer_name\":\"x\\\",\\\"line\\\":\\\"pwned\""));

    /* control and 8-bit octets */
    strcpy(s.peer_name, "a\x01\n\x7f\x80\xff" "b");
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<td>a\\x01\\x0a\\x7f\\x80\\xffb</td>"));
    CHECK(ascii_only(html));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"peer_name\":\"a\\u0001\\u000a\\u007f\\u0080\\u00ffb\""));

    /* every octet value 1..255, 63 at a time */
    for (base = 1; base < 256; base += STATUS_NAME_MAX) {
        memset(s.peer_name, 0, sizeof s.peer_name);
        for (i = 0; i < STATUS_NAME_MAX && base + i < 256; i++) s.peer_name[i] = (char)(base + i);
        CHECK(status_render_html(&s, html, sizeof html) > 0);
        CHECK(ascii_only(html));
        CHECK(!has(html, "Peer name</th><td><") && strstr(strstr(html, "Peer name"), "</td></tr>") != NULL);
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        CHECK(ascii_only(json));
        CHECK(json_ok(json));
    }

    /* a name without its NUL: exactly 64 octets are shown, nothing beyond */
    memset(s.peer_name, 'N', sizeof s.peer_name);
    s.peer_ip = IP(78, 78, 78, 78);
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    {
        const char *p = strstr(json, "\"peer_name\":\"");
        CHECK(p != NULL);
        if (p) { p += 13; CHECK_EQ_I(strspn(p, "N"), 64); CHECK(p[64] == '"'); }
    }
    CHECK(status_render_html(&s, html, sizeof html) > 0);
}

/* the call history page of a box with the one port s */
static int calls_html(const status_t *s)
{
    const status_t *one[STATUS_PORTS] = { s, NULL, NULL };
    return status_render_calls(one, html, sizeof html);
}

static void test_calls(void)
{
    status_t s;
    st_call_t c;
    const st_call_t *q;
    unsigned i;
    const char *a, *b;

    status_init(&s);
    for (i = 1; i <= 24; i++) {
        memset(&c, 0, sizeof c);
        c.start_time = 1700000000u + i * 1000u;
        c.duration_s = 7000u + i;
        c.down_bps = 40000u + i;
        c.up_bps = 30000u + i;
        c.modulation = ST_MOD_V90;
        c.end = ST_END_CALLER_HANGUP;
        strcpy(c.dialed, "5551234");
        c.tel_result = ST_TEL_ANSWERED;
        status_add_call(&s, &c);
        CHECK_EQ_I(s.n_calls, i < STATUS_MAX_CALLS ? i : STATUS_MAX_CALLS);
        q = status_call(&s, 0);
        CHECK(q && q->duration_s == 7000u + i);
    }
    CHECK_EQ_I(s.calls_total, 24);
    for (i = 0; i < STATUS_MAX_CALLS; i++) {
        q = status_call(&s, i);
        CHECK(q && q->duration_s == 7024u - i);
    }
    CHECK(status_call(&s, STATUS_MAX_CALLS) == NULL);
    CHECK(status_call(&s, 0xffffffffu) == NULL);

    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"calls_total\":24"));
    CHECK(has(json, "\"duration_s\":7024"));
    CHECK(has(json, "\"duration_s\":7005"));
    CHECK(!has(json, "\"duration_s\":7004"));
    a = strstr(json, "\"duration_s\":7024"); b = strstr(json, "\"duration_s\":7005");
    CHECK(a && b && a < b);                         /* newest first */
    CHECK(has(json, "{\"number\":24,\"log\":false,\"start\":\"2023-11-15T04:53:20Z\",\"start_unix\":1700024000,\"duration_s\":7024,"
                    "\"dialed\":\"5551234\",\"tel_result\":\"answered\","
                    "\"modulation\":\"v90\",\"down_bps\":40024,\"up_bps\":30024,\"end\":\"caller_hangup\",\"retrains\":null}"));
    CHECK(calls_html(&s) > 0);
    CHECK(has(html, "<th>Start (UTC)</th><th>Line</th><th>Call</th><th>Mode</th><th>Length</th><th>Ended</th>"));

    CHECK(has(html, "<td>2023-11-15 04:53:20</td><td>1</td><td>5551234 from line 1</td><td title=\"answered, 40024 / 30024 bit/s\">V.90<br><small>40024 / 30024</small></td><td>1:57:04</td><td>caller hung up</td>"));

    CHECK(!has(html, "<td>30004</td>"));

    /* with a time zone the page has its time, the JSON UTC */
    zone_set("CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK(calls_html(&s) > 0);
    CHECK(has(html, "<th>Start (local)</th>") && has(html, "<td>2023-11-15 05:53:20</td>"));
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"start\":\"2023-11-15T04:53:20Z\",\"start_unix\":1700024000,"));
    zone_set("");

    /* the dashboard has no table of calls any more: they are on /calls */
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(!has(html, "Last calls") && !has(html, "Start (UTC)") && !has(html, "<td>40024</td>"));
    CHECK(has(html, "<td>24</td>"));

    /* dates and end reasons */
    {
        static const struct { uint32_t t; const char *iso; } d[] = {
            { 1u, "1970-01-01T00:00:01Z" },
            { 951782400u, "2000-02-29T00:00:00Z" },
            { 951868799u, "2000-02-29T23:59:59Z" },
            { 1700000000u, "2023-11-14T22:13:20Z" },
            { 1709251199u, "2024-02-29T23:59:59Z" },
            { 1735689600u, "2025-01-01T00:00:00Z" },
            { 4107542399u, "2100-02-28T23:59:59Z" },
            { 4107542400u, "2100-03-01T00:00:00Z" },
            { 4294967295u, "2106-02-07T06:28:15Z" },
        };
        static const char *const ends[] = { "none", "caller_hangup", "carrier_lost", "train_failed",
            "auth_failed", "ppp_closed", "echo_timeout", "local", "error", "retrain_failed", "operator_hangup",
            "encryption_required", "line_fault", "unknown" };
        char want[64];
        for (i = 0; i < sizeof d / sizeof d[0]; i++) {
            status_init(&s);
            memset(&c, 0, sizeof c);
            c.start_time = d[i].t;
            status_add_call(&s, &c);
            CHECK(status_render_json(&s, json, sizeof json) > 0);
            snprintf(want, sizeof want, "\"start\":\"%s\"", d[i].iso);
            CHECK(has(json, want));
            if (!has(json, want)) printf("  want %s\n", want);
        }
        for (i = 0; i < 14; i++) {
            status_init(&s);
            memset(&c, 0, sizeof c);
            c.end = (st_end_t)i;
            c.modulation = (st_mod_t)(i == 13 ? 99 : 0);
            status_add_call(&s, &c);
            CHECK(status_render_json(&s, json, sizeof json) > 0);
            CHECK(json_ok(json));
            snprintf(want, sizeof want, "\"end\":\"%s\"", ends[i]);
            CHECK(has(json, want));
            CHECK(has(json, "\"start\":null,\"start_unix\":0"));    /* clock not set */
            CHECK(calls_html(&s) > 0);
        }
    }

    /* how the call ended at the telephone level */
    {
        static const struct { int r; const char *j, *h; } tel[] = {
            { ST_TEL_ANSWERED, "answered", "answered" },
            { ST_TEL_BUSY, "busy", "busy" },
            { ST_TEL_WRONG_NUMBER, "wrong_number", "wrong number" },
            { ST_TEL_ABANDONED, "abandoned", "hung up, aborted" },
            { ST_TEL_DROPPED, "dropped", "line dropped" },
            { ST_TEL_SESSION_LIMIT, "session_limit", "session limit" },
            { ST_TEL_IDLE, "idle", "idle timeout" },
            { ST_TEL_DIALED, "dialed", "dialed" },
            { ST_TEL_OPERATOR, "operator", "hung up from the web page" },
            { ST_TEL_NO_ANSWER, "no_answer", "no answer" },
            { ST_TEL_JOINED, "joined", "joined to the other line" },
            { 11, "unknown", "unknown" },
            { -1, "unknown", "unknown" },
        };
        char want[96];
        CHECK_EQ_I(ST_TEL_ANSWERED, 0);
        for (i = 0; i < sizeof tel / sizeof tel[0]; i++) {
            status_init(&s);
            memset(&c, 0, sizeof c);
            strcpy(c.dialed, "*67#0800");
            c.tel_result = tel[i].r;
            status_add_call(&s, &c);
            CHECK(status_render_json(&s, json, sizeof json) > 0);
            CHECK(json_ok(json));
            snprintf(want, sizeof want, "\"dialed\":\"*67#0800\",\"tel_result\":\"%s\",", tel[i].j);
            CHECK(has(json, want));
            CHECK(calls_html(&s) > 0);
            snprintf(want, sizeof want, "<td>*67#0800 from line 1</td><td title=\"%s,", tel[i].h);
            CHECK(has(html, want));
        }
        /* nothing dialed (the daemon did not see digits) */
        status_init(&s);
        memset(&c, 0, sizeof c);
        status_add_call(&s, &c);
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        CHECK(has(json, "\"dialed\":\"\","));
        CHECK(calls_html(&s) > 0);
    CHECK(has(html, "<td>from line 1</td><td title=\"answered, 0 / 0 bit/s"));
        /* a call the box placed */
        s.calls[0].outgoing = 1; s.calls[0].tel_result = ST_TEL_NO_ANSWER; strcpy(s.calls[0].from, "5550199");
        CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"retrains\":null,\"outgoing\":true,\"from\":\"5550199\"}"));
        CHECK(calls_html(&s) > 0 && has(html, "<td>1</td><td>-</td><td title=\"Number sent: 5550199, no answer, ") && has(html, "<td>no answer</td>"));
        s.calls[0].outgoing = 0; s.calls[0].tel_result = 0; s.calls[0].from[0] = 0;
        /* the digits come from the caller: escaped like the peer name, and
         * a field without its NUL is read to its end and no further */
        strcpy(s.calls[0].dialed, "<b>\"&'\x01\xff");
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        CHECK(json_ok(json));
        CHECK(has(json, "\"dialed\":\"\\u003cb\\u003e\\\"\\u0026'\\u0001\\u00ff\","));
        CHECK(calls_html(&s) > 0);
    CHECK(has(html, "<td>&lt;b&gt;&quot;&amp;&#39;\\x01\\xff from line 1</td>"));
        CHECK(ascii_only(html));
        memset(s.calls[0].dialed, '7', sizeof s.calls[0].dialed);
        s.calls[0].tel_result = ST_TEL_BUSY;
        CHECK(status_render_json(&s, json, sizeof json) > 0);
        CHECK(json_ok(json));
        CHECK(has(json, "\"dialed\":\"777777777777777777777\",\"tel_result\":\"busy\""));
        CHECK(calls_html(&s) > 0);
    CHECK(has(html, "<td>777777777777777777777 from line 1</td><td title=\"busy,"));
    }

    /* a corrupt ring header cannot make the renderers read outside it */
    status_init(&s);
    s.n_calls = 1000; s.call_next = 0xfffffff0u;
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(calls_html(&s) > 0);
    CHECK(status_call(&s, STATUS_MAX_CALLS) == NULL);
    memset(&c, 0, sizeof c);
    status_add_call(&s, &c);
    CHECK(s.n_calls <= STATUS_MAX_CALLS && s.call_next < STATUS_MAX_CALLS);
}

/* the largest text each renderer can produce */
static void worst(status_t *s)
{
    unsigned i;
    memset(s, 0xff, sizeof *s);         /* every counter and rate at its maximum */
    s->line = ST_LINE_HANGUP;
    s->modulation = ST_MOD_V22BIS;
    s->v42 = ST_V42_DETECT;
    s->ppp = ST_PPP_AUTHENTICATE;
    s->rx_level_x10 = (int32_t)0x80000000u;
    s->snr_x10 = (int32_t)0x80000000u;
    memset(s->peer_name, '"', sizeof s->peer_name);     /* 6 chars each, both formats */
    s->n_calls = STATUS_MAX_CALLS;
    s->call_next = 0;
    for (i = 0; i < STATUS_MAX_CALLS; i++) {
        s->calls[i].start_time = 4294967295u;
        s->calls[i].modulation = ST_MOD_V22BIS;
        s->calls[i].end = ST_END_CALLER_HANGUP;
        memset(s->calls[i].dialed, '"', sizeof s->calls[i].dialed);
        s->calls[i].tel_result = ST_TEL_WRONG_NUMBER;
    }
}

static void test_bounds(void)
{
    static char ref[STATUS_HTML_MAX], g[STATUS_HTML_MAX + 16];
    status_t s;
    int pass, n, cap;

    static char up[STATUS_DIAG_UPLOAD_MAX + 40];
    worst(&s);
    /* the start-up recorder's rows at their longest: every octet escaped */
    memset(up, '<', sizeof up - 1);
    status_diag("line 1 and line 2 and the third<<<<<<", up);
    n = status_render_html(&s, html, sizeof html);
    CHECK(n > 0 && n < STATUS_HTML_MAX);
    printf("  worst-case HTML %d of %d bytes", n, STATUS_HTML_MAX);
    n = status_render_json(&s, json, sizeof json);
    CHECK(n > 0 && n < STATUS_JSON_MAX);
    CHECK(json_ok(json));
    printf(", JSON %d of %d bytes\n", n, STATUS_JSON_MAX);
    /* JSON is at its longest with octets that take a \u escape */
    memset(s.peer_name, '\x80', sizeof s.peer_name);
    for (n = 0; n < STATUS_MAX_CALLS; n++) memset(s.calls[n].dialed, '<', sizeof s.calls[n].dialed);
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    n = status_render_json(&s, json, sizeof json);
    CHECK(n > 0 && n < STATUS_JSON_MAX);
    CHECK(json_ok(json));
    printf("  worst-case JSON with \\u escapes %d bytes\n", n);

    /* every capacity from 0 up: nothing past cap, NUL inside, a clean
     * prefix of the full text, -1 until the whole text fits */
    for (pass = 0; pass < 2; pass++) {
        int (*render)(const status_t *, char *, size_t) =
            pass ? status_render_json : status_render_html;
        n = render(&s, ref, sizeof ref);
        CHECK(n > 0);
        for (cap = 0; cap <= n + 1; cap++) {
            int r, ok = 1;
            memset(g, '#', sizeof g);
            r = render(&s, g, (size_t)cap);
            if (cap <= n && r != -1) ok = 0;
            if (cap == n + 1 && r != n) ok = 0;
            if (g[cap] != '#' || g[cap + 1] != '#') ok = 0;
            if (cap > 0 && memchr(g, '\0', (size_t)cap) == NULL) ok = 0;
            if (cap > 0 && strncmp(g, ref, strlen(g)) != 0) ok = 0;
            if (!ok) { CHECK(ok); printf("  pass %d cap %d r %d\n", pass, cap, r); break; }
        }
        CHECK(cap == n + 2);
    }
    status_diag(NULL, NULL);
}

/* the dashboard of a box with two ports */
static void test_ports(void)
{
    static status_t p1, p2;
    const status_t *both[2] = { &p1, &p2 };
    st_call_t call;
    int i, n;

    status_init(&p1); status_init(&p2);
    p1.uptime_s = 100; p2.uptime_s = 100;
    p2.line = ST_LINE_CONNECTED; p2.modulation = ST_MOD_V34; p2.down_bps = 28800; p2.up_bps = 26400;
    strcpy(p2.peer_name, "bob"); p2.calls_total = 7;

    n = status_render_ports(both, 0, html, sizeof html);
    CHECK(n > 0 && (size_t)n == strlen(html));
    CHECK(has(html, "<meta http-equiv=\"refresh\" content=\"5\">"));
    /* both ports at a glance, whichever is selected */
    CHECK(has(html, ">Line 1</a></td><td><i class=led></i>On hook"));
    CHECK(has(html, ">Line 2</a></td><td><i class=led></i>Connected"));
    CHECK(has(html, "<th>Line</th><th>State</th><th>Service</th><th>Calls</th>"));
    CHECK(!has(html, "bob"));
    CHECK(has(html, "<a class=sel>Line 1</a><a href=/port2#statusDetails>Line 2</a>"));
    /* the details are port 1's */
    CHECK(has(html, "<tr><th>Modulation</th><td>none</td></tr>"));
    CHECK(has(html, "<td>0</td><td>&mdash;"));

    n = status_render_ports(both, 1, html, sizeof html);
    CHECK(n > 0);
    CHECK(has(html, ">Line 1</a></td><td><i class=led></i>On hook"));
    CHECK(has(html, "<a href=/#statusDetails>Line 1</a><a class=sel>Line 2</a>"));
    CHECK(has(html, "<tr><th>Modulation</th><td>V.34</td></tr>"));
    CHECK(has(html, "Downstream</th><td><span id=v-down>28800 bit/s</span>"));
    CHECK(has(html, "<tr><th>Peer name</th><td>bob</td></tr>"));

    /* the largest page still fits */
    for (i = 0; i < 2; i++) {
        status_t *s = i ? &p2 : &p1;
        int k;
        memset(s, 0xff, sizeof *s);
        s->line = ST_LINE_CONNECTED; s->modulation = ST_MOD_V32BIS; s->v42 = ST_V42_DETECT; s->ppp = ST_PPP_AUTHENTICATE;
        s->n_calls = STATUS_MAX_CALLS; s->call_next = 0;
        for (k = 0; k < STATUS_MAX_CALLS; k++) {
            memset(&call, 0xff, sizeof call);
            call.modulation = ST_MOD_V32BIS; call.end = ST_END_CARRIER_LOST; call.tel_result = ST_TEL_WRONG_NUMBER;
            call.source = ST_SRC_CALLBACK; call.ml_line = 1;
            memset(call.dialed, '"', sizeof call.dialed); memset(call.back_user, '"', sizeof call.back_user);
            s->calls[k] = call;
        }
    }
    n = status_render_ports(both, 1, html, sizeof html);
    CHECK(n > 0 && n < STATUS_HTML_MAX);
    printf("  largest two-port dashboard: %d octets of %d\n", n, STATUS_HTML_MAX);
    CHECK_EQ_I(status_render_ports(both, 1, html, 4000), -1);
}

static unsigned count_of(const char *hay, const char *needle)
{
    unsigned n = 0; size_t l = strlen(needle);
    for (hay = strstr(hay, needle); hay; hay = strstr(hay + l, needle)) n++;
    return n;
}

static int every_ppp_log(int port, uint32_t number) { (void)port; (void)number; return 1; }

/* the page of the last calls of both ports together */
static void test_history(void)
{
    static status_t p1, p2;
    const status_t *both[STATUS_PORTS] = { &p1, &p2, NULL }, *one[STATUS_PORTS] = { &p1, NULL, NULL };
    st_call_t c;
    const char *a, *b, *d, *e, *f;
    unsigned i;
    int n;

    status_init(&p1); status_init(&p2);
    n = status_render_calls(both, html, sizeof html);
    CHECK(n > 0 && (size_t)n == strlen(html));
    CHECK(has(html, "<h2>Call History<small>Newest first</small>"));
    CHECK(has(html, "<th>Start (UTC)</th><th>Line</th><th>Call</th><th>Mode</th><th>Length</th><th>Ended</th><th>Start-up picture</th><th>Details</th>"));

    CHECK(has(html, "<tr><td colspan=8>none yet</td></tr>"));
    CHECK(has(html, "aria-current=page href=\"/calls\">Call Log</a>"));

    /* port 1: 15 calls at even seconds, port 2: 12 at the odd ones between */
    for (i = 1; i <= 15; i++) {
        memset(&c, 0, sizeof c);
        c.start_time = 1700002000u + 2 * i; c.duration_s = 60; c.down_bps = 40000u + i; c.up_bps = 30000;
        c.modulation = ST_MOD_V90; c.end = ST_END_CALLER_HANGUP; c.tel_result = ST_TEL_ANSWERED;
        strcpy(c.dialed, "6387825442");
        status_add_call(&p1, &c);
        if (i > 12) continue;
        c.start_time++; c.down_bps = 50000u + i; c.modulation = ST_MOD_V34;
        status_add_call(&p2, &c);
    }
    n = status_render_calls(both, html, sizeof html);
    CHECK(n > 0 && (size_t)n == strlen(html));
    CHECK(!has(html, "none yet"));
    /* the newest STATUS_HISTORY of the 27, whichever port they came in on */
    CHECK_EQ_I(STATUS_HISTORY, 20);
    CHECK_EQ_I(count_of(html, "<tr><td>"), 20);
    CHECK_EQ_I(count_of(html, "<td>1</td><td>"), 11);
    CHECK_EQ_I(count_of(html, "<td>2</td><td>"), 9);
    /* newest first across the two ports */
    a = strstr(html, ", 40015 / "); b = strstr(html, ", 40014 / "); d = strstr(html, ", 40013 / ");
    e = strstr(html, ", 50012 / "); f = strstr(html, ", 40012 / ");
    CHECK(a && b && d && e && f && a < b && b < d && d < e && e < f);
    /* the seven oldest are gone: port 1's first four, port 2's first three */
    CHECK(!has(html, ", 40004 / ") && has(html, ", 40005 / "));
    CHECK(!has(html, ", 50003 / ") && has(html, ", 50004 / "));
    /* Start time and line identify the call. Mode carries the dialed number and rates. */
    CHECK(has(html, "<td>2023-11-14 22:47:05</td><td>2</td>"));
    CHECK(has(html, "<td>6387825442 from line 2</td><td title=\"answered, 50012 / 30000 bit/s\">V.34<br>"));

    /* a box with one port */
    n = status_render_calls(one, html, sizeof html);
    CHECK(n > 0);
    CHECK_EQ_I(count_of(html, "<td>1</td><td>"), 15);
    CHECK_EQ_I(count_of(html, "<td>2</td><td>"), 0);

    /* a port keeps STATUS_HISTORY calls itself, so one busy port fills the page */
    CHECK(STATUS_MAX_CALLS >= STATUS_HISTORY);
    for (i = 16; i <= 32; i++) { c.start_time = 1700002000u + 2 * i; c.down_bps = 40000u + i; status_add_call(&p1, &c); }
    n = status_render_calls(both, html, sizeof html);
    CHECK_EQ_I(count_of(html, "<td>1</td><td>"), 20);
    CHECK_EQ_I(count_of(html, "<td>2</td><td>"), 0);

    /* the largest page fits, a buffer too small is refused */
    for (i = 0; i < 2; i++) {
        status_t *s = i ? &p2 : &p1;
        int k;
        memset(s, 0xff, sizeof *s);
        s->n_calls = STATUS_MAX_CALLS; s->call_next = 0;
        for (k = 0; k < STATUS_MAX_CALLS; k++) {
            memset(&c, 0xff, sizeof c);
            c.neg.valid = 1;                /* every row with its link */
            c.modulation = ST_MOD_V32BIS; c.end = ST_END_CARRIER_LOST; c.tel_result = ST_TEL_WRONG_NUMBER;
            c.source = ST_SRC_CALLBACK; c.ml_line = 1;
            memset(c.dialed, '"', sizeof c.dialed); memset(c.from, '"', sizeof c.from); memset(c.back_user, '"', sizeof c.back_user);
            s->calls[k] = c;
        }
    }
    status_ppp_logs(every_ppp_log);
    n = status_render_calls(both, html, sizeof html);
    CHECK(n > 0 && n < STATUS_HTML_MAX && has(html, "/ppp/log?port=1&amp;call="));
    printf("  largest call history: %d octets of %d\n", n, STATUS_HTML_MAX);
    CHECK_EQ_I(status_render_calls(both, html, 2000), -1);
    status_ppp_logs(NULL);
}

/* a fax call links to its fax's log, for as long as that fax is kept */
static uint32_t kept_fax;
static int is_kept(uint32_t id) { return id == kept_fax; }
static int only_1_1(int port, uint32_t number) { return port == 1 && number == 1; }
static void test_fax_link(void)
{
    static const char link[] = "<a href=\"/fax/log?id=7\" data-pop>";
    static status_t p1;
    const status_t *one[STATUS_PORTS] = { &p1, NULL, NULL }, *two[STATUS_PORTS] = { &p1, &p1, NULL };
    st_call_t c;
    memset(&c, 0, sizeof c); memset(&p1, 0, sizeof p1);
    c.start_time = 1; c.modulation = ST_MOD_FAX; c.up_bps = 9600; c.tel_result = ST_TEL_ANSWERED; c.end = ST_END_CALLER_HANGUP;
    c.fax = 7;
    status_add_call(&p1, &c);
    CHECK(status_render_calls(one, html, sizeof html) > 0 && !has(html, "/fax/log"));
    CHECK(has(html, "&mdash; / 9600 bit/s") && !has(html, "0 / 9600 bit/s"));
    status_faxes(is_kept); kept_fax = 7;
    CHECK(status_render_calls(one, html, sizeof html) > 0 && has(html, link));
    CHECK(status_render_html(&p1, html, sizeof html) > 0 && has(html, link) && has(html, "00:00:01</a>"));
    CHECK(has(html, "<br><small>&mdash; / 9600</small></td>") && has(html, "&mdash; / 9600 bit/s"));
    kept_fax = 8;
    CHECK(status_render_calls(one, html, sizeof html) > 0 && !has(html, "/fax/log"));
    CHECK(status_render_html(&p1, html, sizeof html) > 0 && !has(html, "/fax/log"));
    status_faxes(NULL);
    /* a call with a PPP log links to it */
    CHECK(!has(html, "/ppp/log"));
    status_ppp_logs(only_1_1);
    CHECK(status_render_calls(one, html, sizeof html) > 0 && has(html, " &middot; <a href=\"/ppp/log?port=1&amp;call=1\">PPP</a>"));
    CHECK(status_render_calls(two, html, sizeof html) > 0 && !has(html, "/ppp/log?port=2"));
    status_ppp_logs(NULL);
}

/* a call whose log is as full as it can be */
static void worst_report(st_report_t *r);
static void full_log(st_call_t *c)
{
    unsigned i;
    memset(c, 0, sizeof *c);
    c->start_time = 4294967295u; c->duration_s = 4294967295u;
    c->tel_result = ST_TEL_SESSION_LIMIT; c->end = ST_END_RETRAIN_FAILED;
    c->login = ST_LOGIN_SILENT_LOCAL_BAD;      /* the longest words */
    memset(c->dialed, '<', sizeof c->dialed);
    c->neg.valid = 1; c->neg.offered = 0xffffffffu; c->neg.used_v8 = 1;
    c->neg.stage = "phase4"; c->neg.modulation = "Bell 212A"; c->neg.error = "ANS_ERR_K56_RETRAIN";
    c->neg.n_events = 0xffffffffu; c->neg.dropped = 4294967295u;
    c->neg.trying = "Bell 212A"; c->neg.basis = ST_BASIS_TRYING; c->neg.far_menu = 1;
    c->neg.cm_modes = c->neg.cm_pcm = c->neg.jm_modes = c->neg.jm_pcm = 0xffffffffu;
    for (i = 0; i < STATUS_NEG_EVENTS; i++) {
        c->neg.events[i].trying = "Bell 212A"; c->neg.events[i].basis = ST_BASIS_TRYING;
        c->neg.events[i].at_ms = 4294967295u;
        c->neg.events[i].stage = "phase4"; c->neg.events[i].modulation = "Bell 212A";
    }
    /* (libv90modem 0.8.15) every stop kept, each at its longest */
    c->neg.retrains = 0xffffffffu; c->neg.n_stops = 0xffffffffu; c->neg.kept_stops = STATUS_STOPS;
    for (i = 0; i < STATUS_STOPS; i++) {
        st_stop_t *k = &c->neg.stops[i];
        k->at_ms = k->dur_ms = 4294967295u; k->since_ip_ms = 2147483647;
        k->cause = "rx_frames"; k->whose = " begun by us: out of step with the caller's data frames";
        k->tx_before = k->rx_before = k->tx_after = k->rx_after = 65535;
        k->mod_before = k->mod_after = ST_MOD_V32TERBO;
    }
    worst_report(&c->report);
}

/* a report as a V.34 call gives it */
static void fill_report(st_report_t *r)
{
    static const int16_t lvl[ST_TONES] = { -145, -145, -145, -145, -145, ST_NO_FIGURE, -145, ST_NO_FIGURE, -145, -145, -145,
        ST_NO_FIGURE, -145, -145, -145, ST_NO_FIGURE, -145, -145, -147, -151, -155, -162, -175, -205, -258 };
    st_snap_t *p = &r->first;
    int i;
    memset(r, 0, sizeof *r);
    r->valid = r->complete = r->steady = 1; r->tx_level = -9;
    p->down_bps = 28800; p->up_bps = 33600; p->down_sym = p->up_sym = 3429;
    p->down.carrier_x10 = p->up.carrier_x10 = 19592;
    p->down.trellis = 16; p->down.nonlinear = 1; p->down.shaping = 0; p->down.precoding = p->down.preemph = ST_NO_FIGURE;
    p->up.trellis = p->up.nonlinear = p->up.shaping = p->up.precoding = p->up.preemph = ST_NO_FIGURE;
    p->pwr_red = ST_NO_FIGURE;
    p->level_x10 = -103; p->snr_x10 = 397; p->rtd_ms = 33; p->near_x10 = 140; p->far_x10 = 533;
    p->clock_x10 = -1040; p->carrier_off_x100 = -112;
    for (i = 0; i < ST_TONES; i++) { p->tone_x10[i] = lvl[i]; r->tone_snr_x10[i] = lvl[i] == ST_NO_FIGURE ? ST_NO_FIGURE : 400; }
    r->last = r->first;
    r->level.min = -104; r->level.max = -102; r->level.sum = -1030; r->level.n = 10;
    r->snr.min = 397; r->snr.max = 421; r->snr.sum = 4136; r->snr.n = 10;
    r->down_min = 26400; r->down_max = 31200; r->up_min = r->up_max = 33600;
    r->shift_far[ST_SHIFT_SAME] = 1;
    r->protocol = ST_V42_LAPM; r->block_tx = r->block_rx = 128; r->window_tx = r->window_rx = 15;
    r->blocks_tx = 132; r->blocks_rx = 268; r->blocks_dropped = 3; r->rej_tx = 1;
    r->compressed = 1; r->comp_in = 26884; r->comp_out = 11646; r->decomp_in = 27524; r->decomp_out = 26772;
}

/* every member at the figure that takes the most characters */
static void worst_report(st_report_t *r)
{
    int i;
    fill_report(r);
    memset(&r->shift_ours, 0xff, sizeof r->shift_ours); memset(&r->shift_far, 0xff, sizeof r->shift_far);
    r->shift_unfinished = r->retrain_ours = r->retrain_far = 0xffffffffu;
    r->blocks_tx = r->blocks_again = r->blocks_rx = r->blocks_dropped = r->rej_tx = r->rej_rx = r->timeouts = 0xffffffffu;
    r->comp_in = r->comp_out = r->decomp_in = r->decomp_out = 0xffffffffu;
    r->down_min = r->down_max = r->up_min = r->up_max = 4294967295u;
    r->block_tx = r->window_tx = 65535; r->block_rx = r->window_rx = 65534;
    r->first.down.precoding = r->first.down.preemph = -32767; r->first.pwr_red = 32767;
    r->first.up = r->first.down;
    r->first.clock_x10 = -2147483647; r->first.carrier_off_x100 = -32767;
    r->first.level_x10 = r->first.snr_x10 = r->first.near_x10 = r->first.far_x10 = -32767;
    for (i = 0; i < ST_TONES; i++) r->first.tone_x10[i] = (int16_t)(i ? -20000 - i : 0);
    r->last = r->first; r->last.rtd_ms = -32767; r->last.down_sym = -32767; r->last.down.nonlinear = 0;
    r->last.tone_x10[3] = -30000;
    r->id_len = ST_REMOTE_ID_MAX + 1;
    memset(r->id, 0x80, sizeof r->id);
    memcpy(r->id, "HTS:", 4);
}

static void test_report(void)
{
    static status_t s;
    const status_t *one[STATUS_PORTS] = { &s, NULL, NULL };
    st_call_t c;
    int n;

    fill(&s); fill_report(&s.report);
    memset(&c, 0, sizeof c);
    c.tel_result = ST_TEL_ANSWERED; c.neg.valid = 1; c.report = s.report;
    status_add_call(&s, &c);
    CHECK(status_render_call_log(one, 1, 1, 0, html, sizeof html) > 0);
    CHECK(has(html, "\n\nLink at connect\n"
        "  Speed: 28800/33600 bit/s\n"
        "  Symbol rate 3429/3429, carrier 1959/1959 Hz\n"
        "  Sent signal: trellis 16 states, nonlinear on, shaping minimum\n"
        "  Level: received -10.3 dBm0, sent -9 dBm0 (setting)\n"
        "  SNR 39.7 dB, round trip 33 ms\n"
        "  Error control: LAPM, 128-byte blocks, window 15\n"
        "  Echo loss: near 14.0 dB, far 53.3 dB\n"
        "  Response (dB): 150-2850 Hz flat, 3000 -0.6, 3150 -1.0, 3300 -1.7,\n"
        "    3450 -3.0, 3600 -6.0, 3750 -11.3\n"));
    CHECK(has(html, "\n\nLink at the end\n"
        "  Speed: 28800/33600, lowest 26400/33600, highest 31200/33600 bit/s\n"
        "  Level: min -10.4, average -10.3, max -10.2 dBm0\n"
        "  SNR: min 39.7, average 41.4, max 42.1 dB\n"
        "  Timing offset -104.0 ppm, carrier offset -1.1 Hz\n"
        "  Retrains: 0 requested, 0 granted\n"
        "  Speed shifts: 0 requested; 1 granted (0 up, 0 down, 1 same speed)\n"
        "  Blocks: 132 sent, 0 again; 268 received, 3 dropped\n"
        "  Block errors: REJ 1 sent, 0 received; 0 timeouts\n"
        "  Compression: sent 26884 -> 11646, received 27524 -> 26772 bytes\n"));
    CHECK(strstr(html, "Retrains: ") < strstr(html, "Link at connect") && strstr(html, "Link at the end") < strstr(html, "Timeline"));
    CHECK(!has(html, "Remote ID") && !has(html, "good"));
    CHECK(status_render_call_log(one, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"near_echo_loss_db\":14.0,\"far_echo_loss_db\":53.3,") && has(json, "\"shifts_granted\":{\"up\":0,\"down\":0,\"same\":1}"));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"level_dbm0\":{\"min\":-10.4,\"average\":-10.3,\"max\":-10.2,\"seconds\":10}") && !has(json, "remote_id"));

    /* the page: now, least and greatest; the live reply says the same */
    s.rx_level_x10 = -103; s.snr_x10 = 390;
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<span id=v-snr>39.0 dB</span>") && has(html, "<span class=mm id=m-snr>min 39.0, max 42.1</span>"));
    CHECK(has(html, "<tr hidden><th>Remote ID</th>") && has(html, "data-call=2 data-live=1") && has(html, "<section id=spectrum hidden>"));
    s.live.have_rx = s.live.have_tx = 1; memset(s.live.rx, 0xa1, ST_BANDS); memset(s.live.tx, 0x0b, ST_BANDS);
    CHECK(status_render_live(&s, 0, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "{\"call\":2,\"line\":3,\"v\":{\"down\":\"28800 bit/s") || has(json, "{\"call\":2,\"line\":3,\"v\":{\"down\":\"52000 bit/s"));
    CHECK(has(json, "\"m\":{\"level\":\"min -10.4, max -10.2\",\"snr\":\"min 39.0, max 42.1\"}"));
    CHECK(has(json, "\"resp\":[0,0,0,0,0,null,") && has(json, "\"rx\":\"a1a1") && !has(json, "\"tx\"") && !has(json, "\"snr\":["));
    CHECK(status_render_live(&s, 1, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"tx\":\"0b0b") && has(json, "\"snr\":[400,"));
    CHECK(status_render_connect(&s, 2, html, sizeof html) > 0);
    CHECK(!strncmp(html, "Port 2, call 2, in progress\n\nLink at connect\n", 45) && !has(html, "Link at the end"));
    s.report.complete = 0;
    CHECK_EQ_I(status_render_connect(&s, 2, html, sizeof html), STATUS_NO_CALL);

    /* the ratings: in status.json, the live reply and the page's dots, not in the log */
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json) && has(json, "\"rating\":{}"));
    s.modulation = ST_MOD_V34;
    s.rating[RT_LINE] = s.rating[RT_SNR] = RATE_FAIR; s.rating[RT_LEVEL] = RATE_GOOD; s.rating[RT_ECHO] = RATE_POOR;
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"rating\":{\"line\":\"fair\",\"level\":\"good\",\"snr\":\"fair\",\"echo\":\"poor\",\"limit\":\"snr\"}"));
    CHECK(status_render_live(&s, 0, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"r\":{\"line\":\"fair\",") && has(json, "\"l\":\"34 dB and up|25 to 34 dB|under 25 dB\""));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "Connected<span class=dw hidden id=r-line data-l=\"Line\" data-t=\"Follows "));
    CHECK(has(html, "</span><span class=dw hidden id=r-snr data-l=\"Receive SNR\" data-t=\"How far ") && has(html, "|34 dB and up|"));
    CHECK(has(html, "<span id=v-resp>3000 Hz -0.6 dB, 3300 Hz -1.7 dB</span><span class=dw hidden id=r-resp"));
    c.report = s.report; status_add_call(&s, &c);
    CHECK(status_render_call_log(one, 1, 1, 0, html, sizeof html) > 0 && !has(html, "good") && !has(html, "fair") && !has(html, "poor"));
    CHECK(status_render_call_log(one, 1, 1, 1, json, sizeof json) > 0 && !has(json, "rating") && !has(json, "\"good\""));
    s.line = ST_LINE_IDLE; memset(s.rating, 0, sizeof s.rating); s.report.valid = 0;
    CHECK(status_render_html(&s, html, sizeof html) > 0 && !has(html, "class=dw"));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && has(json, "\"rating\":null"));
    s.line = ST_LINE_CONNECTED; s.report.valid = 1;

    /* a call with nothing but its rates has no line for the rest */
    fill_report(&s.report);
    s.report.first.level_x10 = s.report.first.snr_x10 = s.report.first.rtd_ms = ST_NO_FIGURE;
    s.report.first.near_x10 = s.report.first.far_x10 = s.report.first.down.trellis = ST_NO_FIGURE;
    s.report.first.down_sym = s.report.first.up_sym = 0; s.report.protocol = ST_V42_OFF;
    for (n = 0; n < ST_TONES; n++) s.report.first.tone_x10[n] = ST_NO_FIGURE;
    CHECK(status_render_connect(&s, 1, html, sizeof html) > 0);
    CHECK(has(html, "\n\nLink at connect\n  Speed: 28800/33600 bit/s\n  Level: sent -9 dBm0 (setting)\n  Error control: none\n"));
    /* V.90 and V.92 choose their power within the setting */
    s.report.tx_most = 1;
    CHECK(status_render_connect(&s, 1, html, sizeof html) > 0);
    CHECK(has(html, "\n  Level: sent up to -9 dBm0\n"));
    CHECK(status_render_live(&s, 0, json, sizeof json) > 0 && has(json, "\"up to -9 dBm0\""));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && has(json, "\"sent_level_max_dbm0\":-9") && !has(json, "\"sent_level_dbm0\""));

    /* an ID that would be markup, and one that is not text */
    fill(&s); fill_report(&s.report);
    strcpy((char *)s.report.id, "<b>\"&\\"); s.report.id_len = 7; s.report.id[6] = 0x07;
    s.report.first.near_x10 = 140;
    c.report = s.report; status_add_call(&s, &c);
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "<span id=v-id>&lt;b&gt;&quot;&amp;\\&lt;0x07&gt;</span>") && !has(html, "<b>\""));
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"remote_id\":\"\\u003cb\\u003e\\\"\\u0026\\\\\\u003c0x07\\u003e\""));
    CHECK(status_render_live(&s, 0, json, sizeof json) > 0 && json_ok(json) && !has(json, "<b>"));
    CHECK(status_render_call_log(one, 1, 1, 0, html, sizeof html) > 0);
    CHECK(has(html, "\n  Remote ID: <b>\"&\\<0x07>\n"));
    CHECK(status_render_call_log(one, 1, 1, 1, json, sizeof json) > 0 && json_ok(json) && !has(json, "<b>"));

    /* who made the modem: every listed ID, and none for anything else */
    {
        static const char *const known[][2] = {
            { "HST", "U.S. Robotics" }, { "USR", "U.S. Robotics" }, { "USR:ID_SDL", "U.S. Robotics" },
            { "USR:ID_SDL (ver. 400 / 0000)", "U.S. Robotics" }, { "ZyXEL", "ZyXEL U-1496" }, { "Ztest", "ZyXEL U-1496" },
            { "Flash", "ZyXEL V.34" }, { "IDC", "IDC 2814 or later" }, { "CODEX", "Motorola Codex" }, { "GVC", "GVC" },
            { "SOFTART", "TaiNet or GVC" }, { "TELiNDUS", "Telindus Aster 4" }, { "DIGICOM", "Digicom or UMC" },
            { "OMR", "Omron V.32bis" }, { "CIS", "Aiwa V.34" }, { "ANALYTIC-TS", "AnCom ST" }, { "HTS", "HT-Systems" },
            { "HTS:A2CnIn4D01:7E43", "HT-Systems" } };
        static const char *const other[] = { "HS", "HSTX", "HST ", "hst", "USR2", "USR:", "USR:ID", "USR:ID_SDLX", "Flash2", "Flash ",
            "FLASH", "GVC 28800", "HTSX", "HTS-1", "ZyXEL:1", "00", "IDC2814", "x", "(ZyXEL)" };
        char want[96];
        size_t i;
        for (i = 0; i < sizeof known / sizeof known[0]; i++) {
            fill(&s); fill_report(&s.report);
            s.report.id_len = (int)strlen(known[i][0]); memcpy(s.report.id, known[i][0], strlen(known[i][0]));
            CHECK(report_id_name(&s.report) && !strcmp(report_id_name(&s.report), known[i][1]));
            CHECK(status_render_connect(&s, 1, html, sizeof html) > 0);
            snprintf(want, sizeof want, "\n  Remote ID: %s (%s)\n", known[i][0], known[i][1]); CHECK(has(html, want));
            CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
            snprintf(want, sizeof want, "\"remote_id\":\"%s\",\"remote_id_name\":\"%s\"", known[i][0], known[i][1]); CHECK(has(json, want));
        }
        for (i = 0; i < sizeof other / sizeof other[0]; i++) {
            s.report.id_len = (int)strlen(other[i]); memcpy(s.report.id, other[i], strlen(other[i]));
            CHECK(!report_id_name(&s.report));
            CHECK(status_render_connect(&s, 1, html, sizeof html) > 0);
            snprintf(want, sizeof want, "\n  Remote ID: %s\n", other[i]); CHECK(has(html, want));
            CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json) && !has(json, "remote_id_name"));
        }
        /* a known beginning, then octets that are not text or are markup */
        memcpy(s.report.id, "HST\0", 4); s.report.id_len = 4; CHECK(!report_id_name(&s.report));
        memcpy(s.report.id, "\x80\xff\n", 3); s.report.id_len = 3; CHECK(!report_id_name(&s.report));
        memcpy(s.report.id, "HTS:<i>\n", 8); s.report.id_len = 8;
        CHECK(status_render_html(&s, html, sizeof html) > 0 && !has(html, "<i>\n") && !has(html, "HTS:<i>"));
        CHECK(has(html, "<span id=v-id>HTS:&lt;i&gt;&lt;0x0a&gt; (HT-Systems)</span>"));
        CHECK(status_render_live(&s, 0, json, sizeof json) > 0 && json_ok(json) && !has(json, "<i>"));
    }

    /* the longest report still fits every renderer */
    worst(&s); s.line = ST_LINE_CONNECTED; worst_report(&s.report); memset(s.rating, RATE_GOOD, sizeof s.rating);
    memset(&s.live, 0xff, sizeof s.live);
    memset(s.peer_name, '\x80', sizeof s.peer_name);
    for (n = 0; n < STATUS_MAX_CALLS; n++) memset(s.calls[n].dialed, '<', sizeof s.calls[n].dialed);
    n = status_render_html(&s, html, sizeof html);
    CHECK(n > 0 && strlen(html) == (size_t)n);
    printf("  longest report: page %d of %d octets", n, STATUS_HTML_MAX);
    n = status_render_json(&s, json, sizeof json);
    CHECK(n > 0 && json_ok(json));
    printf(", status.json %d of %d", n, STATUS_JSON_MAX);
    n = status_render_live(&s, 1, json, STATUS_LIVE_MAX);
    CHECK(n > 0 && json_ok(json));
    printf(", live.json %d of %d\n", n, STATUS_LIVE_MAX);
}

static void test_call_log(void)
{
    static status_t p1, p2;
    const status_t *both[STATUS_PORTS] = { &p1, &p2, NULL }, *one[STATUS_PORTS] = { &p1, NULL, NULL };
    st_call_t c;
    int n;

    status_init(&p1); status_init(&p2);
    CHECK_EQ_I(status_render_call_log(both, 1, 1, 0, html, sizeof html), STATUS_NO_CALL);
    memset(&c, 0, sizeof c);                        /* not answered: no log */
    c.tel_result = ST_TEL_BUSY;
    status_add_call(&p1, &c);
    c.tel_result = ST_TEL_ANSWERED; c.start_time = 1700000000u; c.duration_s = 34; c.end = ST_END_TRAIN_FAILED;
    strcpy(c.dialed, "5551234");
    c.neg.valid = 1; c.neg.offered = (1u << ST_MOD_V22) | (1u << ST_MOD_V22BIS) | (1u << ST_MOD_V21);
    c.neg.stage = "train"; c.neg.modulation = "none"; c.neg.error = "V21_ERR_NO_CARRIER";
    c.neg.n_events = 2;
    c.neg.events[0].stage = "tone"; c.neg.events[0].modulation = "none";
    c.neg.events[1].at_ms = 6150; c.neg.events[1].stage = "train"; c.neg.events[1].modulation = "none";
    c.neg.events[0].trying = "none";
    c.neg.events[1].trying = "V.21"; c.neg.events[1].basis = ST_BASIS_TRYING;
    c.neg.trying = "V.21"; c.neg.basis = ST_BASIS_TRYING;
    /* (libv90modem 0.8.14) the step it failed in, from our answer tone */
    c.neg.step.name = "V.21"; c.neg.step.ms = 5400; c.neg.step.ans_ms = 612;
    status_add_call(&p1, &c);
    CHECK_EQ_I(status_call(&p1, 0)->number, 2);

    CHECK(status_render_calls(one, html, sizeof html) > 0);
    CHECK(has(html, "<span class=fail>Negotiation failed</span></td><td></td><td><a href=\"/calls/log?port=1&amp;call=2\" data-pop>Log</a></td></tr>"));
    /* the pop-up's style; the page is read again by the script, which waits
     * while a log is open, and by the browser itself only without script */
    CHECK(has(html, "<noscript><meta http-equiv=\"refresh\" content=\"15\"></noscript>"));
    CHECK(has(html, "<section id=\"calls\">") && has(PAGE_STYLE, ".pop{") && !has(html, "<script>"));
    /* its tabs in the switches' look; the picture as tall as the text */
    CHECK(has(PAGE_STYLE, ".pop .tabs a[aria-selected=true]"));
    CHECK(has(PAGE_STYLE, ".pop canvas{") && has(PAGE_STYLE, ".pop textarea{"));
    CHECK(has(PAGE_JS, "counts[port]>4") && has(PAGE_JS, "pick(picture?1:0)"));

    CHECK(has(html, "<td>-</td></tr>"));
    CHECK(!has(html, "call=1\""));
    CHECK(status_render_json(&p1, json, sizeof json) > 0);
    CHECK(has(json, "{\"number\":2,\"log\":true,"));
    CHECK(has(json, "{\"number\":1,\"log\":false,"));

    n = status_render_call_log(one, 1, 2, 0, html, sizeof html);
    CHECK(n > 0 && (size_t)n == strlen(html));
    CHECK(has(html, "Port 1, call 2, 2023-11-14 22:13:20 UTC\nCall: 5551234 from line 1\nResult: answered\n"
                    "Ended: negotiation failed after 0:00:34\n"));
    CHECK(has(html, "\nOffered: V.22bis, V.22, V.21\nCaller used V.8: no\n"
                    "Caller's V.8 menu (CM): not received\nFurthest stage: train\nModulation chosen: none\n"
                    "Last on: V.21 (our fallback, nothing heard from the caller)\n"
                    "Last step without V.8: V.21, 5400 ms after our answer tone (which began 612 ms into the call)\n"
                    "Data mode reached: no\nModem error: V21_ERR_NO_CARRIER\n"));
    CHECK(!has(html, "(JM)"));
    CHECK(has(html, "\n  0.0  stage tone, modulation none, V.8 no\n"
                    "  6.1  stage train, modulation none, V.8 no, on V.21 (fallback)\n"));
    n = status_render_call_log(one, 1, 2, 1, json, sizeof json);
    CHECK(n > 0 && json_ok(json));
    CHECK(has(json, "\"offered\":[\"v22bis\",\"v22\",\"v21\"],\"used_v8\":false,\"quick_connect\":false,\"v8_menu\":null,\"stage\":\"train\""));
    CHECK(has(json, "\"modulation\":\"none\",\"trying\":\"V.21\",\"basis\":\"trying\",\"data_reached\":false"));
    CHECK(has(json, "{\"at_ms\":6150,\"stage\":\"train\",\"modulation\":\"none\",\"used_v8\":false,"
                    "\"trying\":\"V.21\",\"basis\":\"trying\"}],\"decisions\":[]}"));
    CHECK(has(json, "\"error\":\"V21_ERR_NO_CARRIER\",\"step\":{\"name\":\"V.21\",\"step_ms\":5400,\"ans_ms\":612},"));
    /* the step's time is the library's, 65535 at most; a tone not yet begun */
    {
        static status_t ps;
        const status_t *sone[STATUS_PORTS] = { &ps, NULL, NULL };
        st_call_t t = c;
        status_init(&ps);
        t.neg.step.ms = 65535; t.neg.step.ans_ms = -1;
        status_add_call(&ps, &t);
        CHECK(status_render_call_log(sone, 1, 1, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nLast step without V.8: V.21, 65535 ms or more after our answer tone\n"));
        CHECK(status_render_call_log(sone, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"step\":{\"name\":\"V.21\",\"step_ms\":65535,\"ans_ms\":null},"));
    }
    /* the login: none here; and who decided one, in words and in JSON */
    CHECK(has(html, "after 0:00:34\nLogin: none\n\nOffered:"));
    CHECK(has(json, "\"end\":\"train_failed\",\"login\":\"none\",\"offered\""));
    {
        static const struct { int v; const char *text, *json; } lg[] = {
            { ST_LOGIN_LOCAL_OK, "local list accepted", "local_accept" },
            { ST_LOGIN_LOCAL_BAD, "local list rejected", "local_reject" },
            { ST_LOGIN_RADIUS_OK, "RADIUS accepted", "radius_accept" },
            { ST_LOGIN_REJECT_LOCAL_OK, "RADIUS rejected, local list accepted", "radius_reject_local_accept" },
            { ST_LOGIN_REJECT_LOCAL_BAD, "RADIUS rejected, local list rejected", "radius_reject_local_reject" },
            { ST_LOGIN_SILENT_LOCAL_OK, "RADIUS did not answer, local list accepted", "radius_silent_local_accept" },
            { ST_LOGIN_SILENT_LOCAL_BAD, "RADIUS did not answer, local list rejected", "radius_silent_local_reject" },
        };
        static status_t pl;
        const status_t *lone[STATUS_PORTS] = { &pl, NULL, NULL };
        char want[96];
        size_t k;
        status_init(&pl);
        for (k = 0; k < sizeof lg / sizeof lg[0]; k++) {
            c.login = lg[k].v;
            status_add_call(&pl, &c);
            CHECK(status_render_call_log(lone, 1, (uint32_t)k + 1, 0, html, sizeof html) > 0);
            snprintf(want, sizeof want, "\nLogin: %s\n", lg[k].text);
            CHECK(has(html, want));
            CHECK(status_render_call_log(lone, 1, (uint32_t)k + 1, 1, json, sizeof json) > 0 && json_ok(json));
            snprintf(want, sizeof want, "\"login\":\"%s\",", lg[k].json);
            CHECK(has(json, want));
            CHECK(strcmp(status_login_text(lg[k].v), lg[k].text) == 0);
        }
        CHECK(strcmp(status_login_text(ST_LOGIN_COUNT), "unknown") == 0 && strcmp(status_login_text(-1), "unknown") == 0);
        c.login = ST_LOGIN_NONE;
    }

    /* a caller that offered its modes: its menu and ours */
    {
        static status_t p3;
        const status_t *three[STATUS_PORTS] = { &p3, NULL, NULL };
        st_call_t m = c;
        status_init(&p3);
        m.neg.used_v8 = 1; m.neg.far_menu = 1; m.neg.trying = "V.90"; m.neg.basis = ST_BASIS_V8;
        m.neg.cm_modes = ST_V8_V34 | ST_V8_V32 | ST_V8_V22 | ST_V8_V23 | ST_V8_V21; m.neg.cm_pcm = ST_V8_PCM_ANALOG;
        m.neg.jm_modes = ST_V8_V34; m.neg.jm_pcm = ST_V8_PCM_DIGITAL;
        m.neg.step.name = NULL; m.neg.step.ms = -1; m.neg.step.ans_ms = 480;    /* V.8: no step */
        status_add_call(&p3, &m);
        CHECK(status_render_call_log(three, 1, 1, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nCaller used V.8: yes\n"
                        "Caller's V.8 menu (CM): V.34, V.32bis, V.22bis, V.23, V.21; PCM (Analog)\n"
                        "Our joint menu (JM): V.34; PCM (Digital)\n"));
        CHECK(has(html, "\nLast on: V.90 (chosen by V.8)\nLast step without V.8: none\n"));
        CHECK(status_render_call_log(three, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, ",\"step\":null,"));
        CHECK(has(json, "\"v8_menu\":{\"cm\":{\"modes\":[\"v34\",\"v32\",\"v22\",\"v23\",\"v21\"],\"pcm\":[\"analog\"]},"
                        "\"jm\":{\"modes\":[\"v34\"],\"pcm\":[\"digital\"]}},"));
        /* Quick Connect: V.8 used, and no menus to show */
        {
            st_call_t q = m;
            q.neg.far_menu = 0; q.neg.quick_connect = 1; q.neg.basis = ST_BASIS_QC;
            q.neg.n_events = 1; q.neg.events[0].trying = "V.90"; q.neg.events[0].basis = ST_BASIS_QC;
            status_add_call(&p3, &q);
            CHECK(status_render_call_log(three, 1, 2, 0, html, sizeof html) > 0);
            CHECK(has(html, "\nCaller's V.8 menu (CM): none (V.92 Quick Connect)\nFurthest stage: "));
            CHECK(status_render_call_log(three, 1, 2, 1, json, sizeof json) > 0 && json_ok(json));
            CHECK(has(json, "\"quick_connect\":true,\"v8_menu\":null,"));
            CHECK(has(json, "\"basis\":\"qc\",\"data_reached\""));
            CHECK(status_render_call_log(three, 1, 2, 0, html, sizeof html) > 0);
            CHECK(has(html, "\nLast on: V.90 (V.92 Quick Connect)\n") && has(html, ", on V.90 (QC)\n"));
        }
        /* nothing in common, and a modem on nothing */
        m.neg.jm_modes = 0; m.neg.jm_pcm = 0; m.neg.cm_pcm = 0; m.neg.trying = "none"; m.neg.basis = ST_BASIS_NONE;
        status_add_call(&p3, &m);
        CHECK(status_render_call_log(three, 1, 3, 0, html, sizeof html) > 0);
        CHECK(has(html, "V.23, V.21\nOur joint menu (JM): none\n") && has(html, "\nLast on: nothing\n"));
    }

    /* the dial-out modem's call (the FXO line): we called, so the CM was
     * ours and the JM the far end's; its row says FXO, its log port 3 */
    {
        static status_t fx;
        const status_t *all[STATUS_PORTS] = { &p1, NULL, &fx };
        st_call_t o;
        memset(&o, 0, sizeof o);
        status_init(&fx);
        o.outgoing = 1; o.tel_result = ST_TEL_DIALED; o.start_time = 1700000100u; o.duration_s = 40;
        o.end = ST_END_CALLER_HANGUP; o.modulation = ST_MOD_V34; o.down_bps = 26400; o.up_bps = 28800;
        strcpy(o.dialed, "5000");
        o.neg.valid = 1; o.neg.offered = (1u << ST_MOD_V34) | (1u << ST_MOD_V21); o.neg.used_v8 = 1;
        o.neg.data_reached = 1; o.neg.stage = "data"; o.neg.modulation = "V.34"; o.neg.error = "none";
        o.neg.far_menu = 1; o.neg.cm_modes = ST_V8_V34 | ST_V8_V21; o.neg.jm_modes = ST_V8_V34;
        o.neg.trying = "V.34"; o.neg.basis = ST_BASIS_V8;
        o.neg.n_events = 1; o.neg.events[0].at_ms = 2100; o.neg.events[0].stage = "v8";
        o.neg.events[0].modulation = "V.34"; o.neg.events[0].used_v8 = 1;
        o.neg.events[0].trying = "V.34"; o.neg.events[0].basis = ST_BASIS_V8;
        status_add_call(&fx, &o);
        CHECK(status_render_calls(all, html, sizeof html) > 0);
        /* newest first: the FXO call began after port 1's */
    CHECK(has(html, "<td>2023-11-14 22:15:00</td><td>FXO</td><td>5000</td><td title=\"dialed, 26400 / 28800 bit/s\">V.34<br><small>26400 / 28800</small></td><td>00:40</td><td>far end hung up</td>"));

    CHECK(has(html, "/calls/log?port=3&amp;call=1\" data-pop>Log</a>"));
    CHECK(has(html, "</body></html>\n"));
        CHECK(status_render_call_log(all, STATUS_PORT_FXO, 1, 0, html, sizeof html) > 0);
        CHECK(has(html, "Dial-out modem (FXO), call 1, 2023-11-14 22:15:00 UTC\nCall: 5000\nResult: dialed\n"
                        "Ended: far end hung up after 0:00:40\n"));
        CHECK(has(html, "\nV.8 used: yes\nOur V.8 menu (CM): V.34, V.21\nThe far end's joint menu (JM): V.34\n"));
        CHECK(has(html, "\nLast on: V.34 (chosen by V.8)\nData mode reached: yes\n"));
        CHECK(!has(html, "Last step without V.8"));      /* an answerer's only */
        CHECK(has(html, "Timeline (seconds after the modem started, once dialed, up to data mode)\n"
                        "  2.1  stage v8, modulation V.34, V.8 yes, on V.34 (V.8)\n"));
        CHECK(!has(html, "Caller"));
        CHECK(status_render_call_log(all, STATUS_PORT_FXO, 1, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "{\"port\":3,\"number\":1,\"outgoing\":true,"));
        CHECK(has(json, "\"tel_result\":\"dialed\",\"end\":\"far_end_hangup\","));
        /* no answer: nothing heard from the far end */
        o.neg.far_menu = 0; o.neg.used_v8 = 0; o.neg.basis = ST_BASIS_TRYING; o.end = ST_END_TRAIN_FAILED;
        status_add_call(&fx, &o);
        CHECK(status_render_call_log(all, STATUS_PORT_FXO, 2, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nV.8 used: no\nThe far end's joint menu (JM): none came back\nFurthest stage: "));
        CHECK(has(html, "(our fallback, nothing heard from the far end)\n"));
        CHECK_EQ_I(status_render_call_log(all, 4, 1, 0, html, sizeof html), STATUS_NO_CALL);
        CHECK_EQ_I(status_render_call_log(both, STATUS_PORT_FXO, 1, 0, html, sizeof html), STATUS_NO_CALL);
    }

    /* a V.FC call's start-up as our receiver saw it: after the timeline, in
     * the text the Copy button copies, and in the JSON; none for the rest */
    {
        static status_t pv;
        const status_t *only[STATUS_PORTS] = { &pv, NULL, NULL };
        st_call_t v;
        memset(&v, 0, sizeof v);
        status_init(&pv);
        v.tel_result = ST_TEL_ANSWERED; v.neg.valid = 1;
        v.neg.stage = "train"; v.neg.modulation = "none"; v.neg.error = "VFCA_ERR_NO_E";
        v.neg.n_events = 1; v.neg.events[0].at_ms = 3200; v.neg.events[0].stage = "train";
        v.neg.events[0].modulation = "none"; v.neg.events[0].trying = "V.FC"; v.neg.events[0].basis = ST_BASIS_HEARD;
        v.neg.vfc.valid = 1; v.neg.vfc.error = "VFCA_ERR_NO_E";
        v.neg.vfc.rx_sw = 7936; v.neg.vfc.r_far = 0; v.neg.vfc.r_ours = 0xFFC5; v.neg.vfc.line_db10 = 314;
        v.neg.vfc.known_bad = 3; v.neg.vfc.t1_sw = 7936; v.neg.vfc.webtv = 1; v.neg.vfc.c0_webtv = 1;
        v.neg.vfc.c0 = 0x1234567u; v.neg.vfc.cx = 0xABCDEu; v.neg.vfc.win = 0x0123456789ABCDEFull; v.neg.vfc.win_bits = 64;
        v.neg.vfc.s_ms = 2530; v.neg.vfc.s_dbm10 = -382; v.neg.vfc.res_dbm10 = -550; v.neg.vfc.e_after_sw = 27104;
        v.neg.vfc.have_rec = 1; v.neg.vfc.s_late = 1; v.neg.vfc.s_drops = 1; v.neg.vfc.drop_bad = 503;
        v.neg.vfc.n_rec = 6; v.neg.vfc.rec[0] = 0x1C0123u; v.neg.vfc.rec[1] = 0x2C4567u; v.neg.vfc.rec[2] = 0x3C89ABu;
        v.neg.vfc.rec[3] = 0x4CCDEFu; v.neg.vfc.rec[4] = 0x5C0001u; v.neg.vfc.rec[5] = 0x1F00C000u;
        v.neg.vfc.have_repeat = 1; v.neg.vfc.post_ones = 4096; v.neg.vfc.r_repeated = 1;
        v.neg.vfc.have_clock = 1; v.neg.vfc.clock_ppm = 1855; v.neg.vfc.rockwell = 1;     /* (0.8.16) */
        status_add_call(&pv, &v);
        CHECK(status_render_call_log(only, 1, 1, 0, html, sizeof html) > 0);
        CHECK(has(html, "  3.2  stage train, modulation none, V.8 no, on V.FC (heard)\n"
                        "\nV.FC start-up (as our receiver saw it): error VFCA_ERR_NO_E\n"
                        "  Caller: switch at symbol 7936, R none, C0 0x1234567 (the WebTV's), WebTV mark yes (0x00abcde)\n"
                        "  Caller: S heard at 2530 ms, -38.2 dBm0 (our echo residue -55.0); E 27104 symbols after its switch\n"
                        "  Caller records (6): 0x1c0123 0x2c4567 0x3c89ab 0x4ccdef 0x5c0001 0x1f00c000; S late yes, S drops 1 (bad 503)\n"
                        "  Caller clock: +1855 ppm (Rockwell family: our sequence 2 and data at its clock)\n"
                        "  Us: switch at its symbol 7936, R 0xffc5, line estimate 31.4 dB\n"
                        "  Ones after record 6: 4096, R repeated yes\n"
                        "  Known symbols missed: 3; last bits: 0x0123456789abcdef (64 decoded, newest first)\n"));
        CHECK(status_render_call_log(only, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"error\":\"VFCA_ERR_NO_E\",\"step\":null,\"vfc_start\":{\"error\":\"VFCA_ERR_NO_E\",\"rx_sw\":7936,"
                        "\"r_far\":null,\"r_ours\":65477,\"line_db10\":314,\"known_bad\":3,\"t1_sw\":7936,"
                        "\"webtv\":true,\"c0_webtv\":true,\"c0\":19088743,\"cx\":703710,"
                        "\"win\":\"0x0123456789abcdef\",\"win_bits\":64,\"s_ms\":2530,\"s_dbm10\":-382,\"res_dbm10\":-550,"
                        "\"e_after_sw\":27104,\"s_late\":true,\"s_drops\":1,\"drop_bad\":503,\"n_rec\":6,"
                        "\"rec\":[\"0x1c0123\",\"0x2c4567\",\"0x3c89ab\",\"0x4ccdef\",\"0x5c0001\",\"0x1f00c000\"],\"post_ones\":4096,\"r_repeated\":true,\"clock_ppm\":1855,\"rockwell\":true},\"retrains\":0,\"stops_total\":0,\"stops\":[],\"events_dropped\":0,"));
        /* early in the start-up: nothing heard yet, nothing sent */
        v.neg.vfc.error = NULL; v.neg.vfc.rx_sw = -1; v.neg.vfc.r_ours = 0; v.neg.vfc.line_db10 = -1;
        v.neg.vfc.known_bad = 0; v.neg.vfc.t1_sw = 0; v.neg.vfc.webtv = 0; v.neg.vfc.c0_webtv = 0;
        v.neg.vfc.c0 = 0; v.neg.vfc.cx = 0; v.neg.vfc.win = 0; v.neg.vfc.win_bits = 0;
        v.neg.vfc.s_ms = -1; v.neg.vfc.s_dbm10 = ST_VFC_NO_DB; v.neg.vfc.res_dbm10 = ST_VFC_NO_DB; v.neg.vfc.e_after_sw = -1;
        /* from a library that does not fill 0.8.13's fields */
        v.neg.vfc.have_rec = 0; v.neg.vfc.s_late = 0; v.neg.vfc.s_drops = 0; v.neg.vfc.drop_bad = 0; v.neg.vfc.n_rec = 0;
        /* nor 0.8.16's: no clock line, null in the JSON */
        v.neg.vfc.have_repeat = 0;
        v.neg.vfc.have_clock = 0; v.neg.vfc.clock_ppm = 0; v.neg.vfc.rockwell = 0;
        status_add_call(&pv, &v);
        CHECK(status_render_call_log(only, 1, 2, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nV.FC start-up (as our receiver saw it): error none\n"
                        "  Caller: switch at symbol none heard, R none, C0 none, WebTV mark no\n"
                        "  Caller: S not heard (our echo residue none); E none\n"
                        "  Caller records: none; S late none, S drops none\n"
                        "  Us: switch at its symbol not reached, R none, line estimate none\n"
                        "  Known symbols missed: 0; last bits: none decoded\n"));
        CHECK(status_render_call_log(only, 1, 2, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"vfc_start\":{\"error\":\"none\",\"rx_sw\":null,\"r_far\":null,\"r_ours\":null,"
                        "\"line_db10\":null,\"known_bad\":0,\"t1_sw\":null,\"webtv\":false,"));
        CHECK(has(json, "\"win_bits\":0,\"s_ms\":null,\"s_dbm10\":null,\"res_dbm10\":null,\"e_after_sw\":null,"
                        "\"s_late\":null,\"s_drops\":null,\"drop_bad\":null,\"n_rec\":null,\"rec\":null,"
                        "\"post_ones\":null,\"r_repeated\":null,\"clock_ppm\":null,\"rockwell\":null},"));
        CHECK(!has(html, "Caller clock"));
        /* no S heard, but how loud the caller got */
        v.neg.vfc.s_dbm10 = -612; v.neg.vfc.res_dbm10 = -548;
        v.neg.vfc.have_rec = 1;     /* filled, nothing read: a Courier's way */
        v.neg.vfc.have_repeat = 1; v.neg.vfc.post_ones = 0; v.neg.vfc.r_repeated = 0;
        v.neg.vfc.have_clock = 1;   /* (0.8.16) filled, but our sequence 2 never began */
        status_add_call(&pv, &v);
        CHECK(status_render_call_log(only, 1, 3, 0, html, sizeof html) > 0);
        CHECK(has(html, "  Caller: S not heard, -61.2 dBm0 (our echo residue -54.8); E none\n"
                        "  Caller records (0): none; S late no, S drops 0\n"
                        "  Caller clock: not measured (our sequence 2 not begun)\n"
                        "  Us: switch at its symbol not reached, R none,"));
        CHECK(status_render_call_log(only, 1, 3, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"s_late\":false,\"s_drops\":0,\"drop_bad\":null,\"n_rec\":0,\"rec\":[],"
                        "\"post_ones\":0,\"r_repeated\":false,\"clock_ppm\":null,\"rockwell\":false},"));
        /* (0.8.16) measured: a Courier's clock (a minus; no sign for 0) to
         * 999 either way, clocks neither family's, and a Rockwell's not
         * taken for one (the WebTV adaptations off) */
        {
            static const struct { int ppm; const char *text, *js; } ck[] = {
                { -14, "  Caller clock: -14 ppm (Courier family)\n", "\"clock_ppm\":-14,\"rockwell\":false}," },
                { 0, "  Caller clock: 0 ppm (Courier family)\n", "\"clock_ppm\":0,\"rockwell\":false}," },
                { 37, "  Caller clock: +37 ppm (Courier family)\n", "\"clock_ppm\":37,\"rockwell\":false}," },
                { 999, "  Caller clock: +999 ppm (Courier family)\n", "\"clock_ppm\":999,\"rockwell\":false}," },
                { 2900, "  Caller clock: +2900 ppm (neither family's: ours sent at our clock)\n", "\"clock_ppm\":2900,\"rockwell\":false}," },
                { -1000, "  Caller clock: -1000 ppm (neither family's: ours sent at our clock)\n", "\"clock_ppm\":-1000,\"rockwell\":false}," },
                { 1849, "  Caller clock: +1849 ppm (a Rockwell's, but ours sent at our clock: the WebTV adaptations off)\n",
                  "\"clock_ppm\":1849,\"rockwell\":false}," },
            };
            unsigned i;
            v.neg.vfc.r_ours = 0x88C5;
            for (i = 0; i < sizeof ck / sizeof ck[0]; i++) {
                v.neg.vfc.clock_ppm = ck[i].ppm; v.neg.vfc.rockwell = 0;
                status_add_call(&pv, &v);
                CHECK(status_render_call_log(only, 1, 4 + i, 0, html, sizeof html) > 0);
                CHECK(has(html, ck[i].text));
                CHECK(status_render_call_log(only, 1, 4 + i, 1, json, sizeof json) > 0 && json_ok(json));
                CHECK(has(json, ck[i].js));
            }
        }
        /* any other call: no block, null in the JSON */
        v.neg.vfc.valid = 0;
        status_add_call(&pv, &v);
        CHECK(status_render_call_log(only, 1, 11, 0, html, sizeof html) > 0 && !has(html, "V.FC start-up"));
        CHECK(!has(html, "Caller clock"));
        CHECK(status_render_call_log(only, 1, 11, 1, json, sizeof json) > 0 && json_ok(json) && has(json, "\"vfc_start\":null,"));
    }

    /* V.92's upstream given up (decision v92_no_rate, libv90modem 0.8.12):
     * a line of the timeline at its time, and in the JSON's decisions */
    {
        static status_t pn;
        const status_t *only[STATUS_PORTS] = { &pn, NULL, NULL };
        st_call_t v;
        memset(&v, 0, sizeof v);
        status_init(&pn);
        v.tel_result = ST_TEL_ANSWERED; v.neg.valid = 1; v.neg.data_reached = 1;
        v.neg.stage = "data"; v.neg.modulation = "V.90"; v.neg.error = "none";
        v.neg.n_events = 2;
        v.neg.events[0].at_ms = 6900; v.neg.events[0].stage = "train"; v.neg.events[0].modulation = "V.92";
        v.neg.events[0].trying = "V.92"; v.neg.events[0].basis = ST_BASIS_V8; v.neg.events[0].used_v8 = 1;
        v.neg.events[1].at_ms = 13220; v.neg.events[1].stage = "data"; v.neg.events[1].modulation = "V.90";
        v.neg.events[1].trying = "V.90"; v.neg.events[1].basis = ST_BASIS_V8; v.neg.events[1].used_v8 = 1;
        v.neg.no_rate.n = 1; v.neg.no_rate.at_ms = 8420; v.neg.no_rate.action = "retrain";
        /* (libv90modem 0.8.14) the record's own: the call's time, V.92, the
         * downstream the caller's CPu chose, no upstream, the PCM training's SNR */
        v.neg.no_rate.ms = 8412; v.neg.no_rate.modulation = "V.92";
        v.neg.no_rate.tx_bps = 48000; v.neg.no_rate.rx_bps = 0; v.neg.no_rate.snr_db10 = 385;
        status_add_call(&pn, &v);
        CHECK(status_render_call_log(only, 1, 1, 0, html, sizeof html) > 0);
        CHECK(has(html, "  6.9  stage train, modulation V.92, V.8 yes, on V.92 (V.8)\n"
                        "  8.4  decision v92_no_rate, retrain: no V.92 upload rate the caller allows fits our design;"
                        " V.90 from here; record: 8412 ms, V.92, down 48000, up 0 bit/s, SNR 38.5 dB\n"
                        "  13.2  stage data, modulation V.90, V.8 yes, on V.90 (V.8)\n"));
        CHECK(status_render_call_log(only, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "],\"decisions\":[{\"at_ms\":8420,\"rule\":\"v92_no_rate\",\"action\":\"retrain\",\"count\":1,"
                        "\"ms\":8412,\"modulation\":\"V.92\",\"tx_bps\":48000,\"rx_bps\":0,\"snr_db10\":385}]}"));
        /* after the last event, and twice in one call; the CPu not yet come,
         * no SNR measured */
        v.neg.no_rate.n = 2; v.neg.no_rate.at_ms = 14000;
        v.neg.no_rate.ms = 13990; v.neg.no_rate.tx_bps = 0; v.neg.no_rate.snr_db10 = ST_NO_FIGURE;
        status_add_call(&pn, &v);
        CHECK(status_render_call_log(only, 1, 2, 0, html, sizeof html) > 0);
        CHECK(has(html, "  13.2  stage data, modulation V.90, V.8 yes, on V.90 (V.8)\n"
                        "  14.0  decision v92_no_rate, retrain: no V.92 upload rate the caller allows fits our design;"
                        " V.90 from here (2 times); record: 13990 ms, V.92, down 0, up 0 bit/s, SNR none\n"));
        CHECK(status_render_call_log(only, 1, 2, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"count\":2,\"ms\":13990,\"modulation\":\"V.92\",\"tx_bps\":0,\"rx_bps\":0,\"snr_db10\":null}]}"));
        /* a library before 0.8.14: a start-up's record had nothing of its own */
        v.neg.no_rate.n = 1; v.neg.no_rate.ms = 0; v.neg.no_rate.modulation = NULL;
        status_add_call(&pn, &v);
        CHECK(status_render_call_log(only, 1, 3, 0, html, sizeof html) > 0);
        CHECK(has(html, " V.90 from here; record: 0 ms, none, down 0, up 0 bit/s, SNR none\n"));
        CHECK(status_render_call_log(only, 1, 3, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"count\":1,\"ms\":0,\"modulation\":null,\"tx_bps\":0,\"rx_bps\":0,\"snr_db10\":null}]}"));
        /* none: no line, an empty list */
        v.neg.no_rate.n = 0;
        status_add_call(&pn, &v);
        CHECK(status_render_call_log(only, 1, 4, 0, html, sizeof html) > 0 && !has(html, "v92_no_rate"));
        CHECK(status_render_call_log(only, 1, 4, 1, json, sizeof json) > 0 && has(json, ",\"decisions\":[]}"));
    }

    /* (libv90modem 0.8.15) a call's retrains and its stops of the data, as a
     * fixed record: "Retrains", the timeline's stop lines worded as the
     * system log's (in time order with a decision of data mode's, an open
     * one the call ended in last, the stops not kept counted), the JSON;
     * "retrain failed" as the end, in the log, the JSON and the row */
    {
        static status_t pr;
        const status_t *only[STATUS_PORTS] = { &pr, NULL, NULL };
        st_call_t v;
        memset(&v, 0, sizeof v);
        status_init(&pr);
        v.tel_result = ST_TEL_ANSWERED; v.end = ST_END_RETRAIN_FAILED; v.duration_s = 95;
        v.modulation = ST_MOD_VFC; v.down_bps = v.up_bps = 28800;
        v.neg.valid = 1; v.neg.data_reached = 1;
        v.neg.stage = "data"; v.neg.modulation = "V.FC"; v.neg.error = "VFCA_ERR_RETRAIN";
        v.neg.n_events = 1; v.neg.events[0].at_ms = 9100; v.neg.events[0].stage = "data";
        v.neg.events[0].modulation = "V.FC"; v.neg.events[0].trying = "V.FC"; v.neg.events[0].basis = ST_BASIS_HEARD;
        v.neg.retrains = 3;
        v.neg.link.protocol = ST_V42_MNP;
        v.neg.link.retransmits = 12; v.neg.link.rate_changes = 1;
        v.neg.n_stops = 3; v.neg.kept_stops = 3;
        v.neg.stops[0].at_ms = 31250; v.neg.stops[0].dur_ms = 120; v.neg.stops[0].since_ip_ms = 8460;
        v.neg.stops[0].cause = "far"; v.neg.stops[0].whose = " begun by the caller"; v.neg.stops[0].retrain = 1;
        v.neg.stops[0].tx_before = v.neg.stops[0].rx_before = v.neg.stops[0].tx_after = v.neg.stops[0].rx_after = 28800;
        v.neg.stops[1] = v.neg.stops[0];
        v.neg.stops[1].at_ms = 47000; v.neg.stops[1].dur_ms = 1530; v.neg.stops[1].since_ip_ms = -1;
        v.neg.stops[1].retrain = 0; v.neg.stops[1].cause = "ours"; v.neg.stops[1].whose = " begun by us";
        v.neg.stops[1].tx_after = v.neg.stops[1].rx_after = 26400;
        v.neg.stops[2] = v.neg.stops[0];
        v.neg.stops[2].at_ms = 64900; v.neg.stops[2].dur_ms = 30010; v.neg.stops[2].open = 1;
        v.neg.stops[2].tx_after = v.neg.stops[2].rx_after = 0;
        v.neg.no_rate.n = 1; v.neg.no_rate.at_ms = 40000; v.neg.no_rate.action = "retrain";
        v.neg.no_rate.snr_db10 = ST_NO_FIGURE;
        status_add_call(&pr, &v);
        CHECK(status_render_call_log(only, 1, 1, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nEnded: retrain failed after 0:01:35\n"));
        CHECK(has(html, "\nError control: MNP\nModem compression: off\nRetransmits: 12\nRate changes: 1\nModem error: VFCA_ERR_RETRAIN\nRetrains: 3\n\n"
                        "Timeline (seconds after the answer, up to data mode, then the data's stops)\n"
                        "  9.1  stage data, modulation V.FC, V.8 no, on V.FC (heard)\n"
                        "  31.2  data stopped 0.12 s, 8.4 s after PPP came up: a retrain begun by the caller,"
                        " 28800/28800 -> 28800/28800 bit/s\n"
                        "  40.0  decision v92_no_rate, retrain: "));
        CHECK(has(html, " SNR none\n"
                        "  47.0  data stopped 1.53 s: a rate renegotiation begun by us, 28800/28800 -> 26400/26400 bit/s\n"
                        "  64.9  data stopped, 8.4 s after PPP came up: a retrain begun by the caller, 28800/28800 bit/s;"
                        " data never moved again: the call ended 30.01 s later\n"));
        CHECK(status_render_call_log(only, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"end\":\"retrain_failed\","));
        CHECK(has(json, "\"error\":\"VFCA_ERR_RETRAIN\","));
        CHECK(has(json, "\"error_control\":\"mnp\",\"modem_compression\":\"none\""));
        CHECK(has(json, "\"retransmits\":12,\"rate_changes\":1"));
        CHECK(has(json, "\"vfc_start\":null,\"retrains\":3,\"stops_total\":3,\"stops\":["
                        "{\"at_ms\":31250,\"dur_ms\":120,\"since_ip_ms\":8460,\"kind\":\"retrain\",\"cause\":\"far\","
                        "\"mod_before\":null,\"tx_before\":28800,\"rx_before\":28800,\"open\":false,"
                        "\"mod_after\":null,\"tx_after\":28800,\"rx_after\":28800},"
                        "{\"at_ms\":47000,\"dur_ms\":1530,\"since_ip_ms\":null,\"kind\":\"renegotiation\",\"cause\":\"ours\","));
        CHECK(has(json, "{\"at_ms\":64900,\"dur_ms\":30010,\"since_ip_ms\":8460,\"kind\":\"retrain\",\"cause\":\"far\","
                        "\"mod_before\":null,\"tx_before\":28800,\"rx_before\":28800,\"open\":true,"
                        "\"mod_after\":null,\"tx_after\":null,\"rx_after\":null}],\"events_dropped\":0,"));
        {   /* the same with class 5 */
            st_call_t w = v;
            static status_t p5;
            const status_t *five[STATUS_PORTS] = { &p5, NULL, NULL };
            status_init(&p5);
            w.neg.link.algorithm = ST_MODEM_MNP5;
            status_add_call(&p5, &w);
            CHECK(status_render_call_log(five, 1, 1, 0, html, sizeof html) > 0);
            CHECK(has(html, "\nError control: MNP\nModem compression: MNP 5\nRetransmits: 12\n"));
            CHECK(status_render_call_log(five, 1, 1, 1, json, sizeof json) > 0 && json_ok(json));
            CHECK(has(json, "\"error_control\":\"mnp\",\"modem_compression\":\"mnp5\""));
        }
        CHECK(status_render_json(&pr, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"end\":\"retrain_failed\",\"retrains\":3}"));
        CHECK(status_render_calls(only, html, sizeof html) > 0);
        CHECK(has(html, "<td>retrain failed</td>"));
        /* more stops than kept, a V.32terbo one named, no cause known; none:
         * the plain timeline header and no stop line */
        v.end = ST_END_CALLER_HANGUP; v.neg.no_rate.n = 0; v.neg.error = "none";
        v.neg.retrains = 0; v.neg.n_stops = 7; v.neg.kept_stops = 1;
        v.neg.stops[0].retrain = 0; v.neg.stops[0].cause = NULL; v.neg.stops[0].whose = "";
        v.neg.stops[0].tx_before = v.neg.stops[0].rx_before = 19200;
        v.neg.stops[0].tx_after = v.neg.stops[0].rx_after = 14400;
        v.neg.stops[0].mod_before = ST_MOD_V32TERBO; v.neg.stops[0].mod_after = ST_MOD_V32BIS;
        status_add_call(&pr, &v);
        CHECK(status_render_call_log(only, 1, 2, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nRetrains: 0\n"));
        CHECK(has(html, "  ... 6 earlier stops of the data not kept\n"
                        "  31.2  data stopped 0.12 s, 8.4 s after PPP came up: a rate renegotiation,"
                        " V.32terbo 19200/19200 -> V.32bis 14400/14400 bit/s\n"));
        CHECK(status_render_call_log(only, 1, 2, 1, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, "\"retrains\":0,\"stops_total\":7,\"stops\":[{\"at_ms\":31250,\"dur_ms\":120,\"since_ip_ms\":8460,"
                        "\"kind\":\"renegotiation\",\"cause\":null,\"mod_before\":\"v32terbo\",\"tx_before\":19200,"
                        "\"rx_before\":19200,\"open\":false,\"mod_after\":\"v32bis\",\"tx_after\":14400,\"rx_after\":14400}],"));
        v.neg.n_stops = 2; v.neg.kept_stops = 1;
        status_add_call(&pr, &v);
        CHECK(status_render_call_log(only, 1, 3, 0, html, sizeof html) > 0);
        CHECK(has(html, "  ... 1 earlier stop of the data not kept\n"));
        v.neg.n_stops = 0; v.neg.kept_stops = 0;
        status_add_call(&pr, &v);
        CHECK(status_render_call_log(only, 1, 4, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nTimeline (seconds after the answer, up to data mode)\n  9.1  stage data,"));
        CHECK(!has(html, "data stopped") && !has(html, "then the data's stops"));
        CHECK(status_render_call_log(only, 1, 4, 1, json, sizeof json) > 0 && has(json, "\"stops_total\":0,\"stops\":[],"));
        /* the box calling: the same lines, its own timeline header */
        v.outgoing = 1; v.neg.n_stops = 1; v.neg.kept_stops = 1;
        status_add_call(&pr, &v);
        CHECK(status_render_call_log(only, 1, 5, 0, html, sizeof html) > 0);
        CHECK(has(html, "\nTimeline (seconds after the modem started, once dialed, up to data mode, then the data's stops)\n"));
    }

    /* (libv90modem 0.8.15) live: a retrain under way and the call's count,
     * in status.json, the Line section and the line's box (only while it
     * retrains there) */
    {
        static status_t pl;
        status_init(&pl);
        pl.line = ST_LINE_CONNECTED; pl.modulation = ST_MOD_VFC; pl.down_bps = pl.up_bps = 28800;
        pl.retraining = 1; pl.retrains = 2;
        CHECK(status_render_json(&pl, json, sizeof json) > 0 && json_ok(json));
        CHECK(has(json, ",\"step_ms\":null,\"retraining\":true,\"retrains\":2,\"v42\":"));
        CHECK(status_render_html(&pl, html, sizeof html) > 0);
        CHECK(has(html, "<tr><th>Retraining</th><td>yes: data stopped</td></tr>\n"));
        pl.report.valid = 1; pl.report.retrain_ours = 2; pl.report.retrain_far = 1;
        CHECK(status_render_html(&pl, html, sizeof html) > 0);
        CHECK(has(html, "<tr><th>Retrains</th><td><span id=v-retr>2 requested, 1 granted</span>"));
        {
            const status_t *two[2] = { &pl, &pl };
            CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "<th>Retraining</th><td>yes: data stopped</td>"));

            pl.retraining = 0;
            CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "<th>Retraining</th><td>no</td>"));
        }
        CHECK(status_render_json(&pl, json, sizeof json) > 0);
        CHECK(has(json, ",\"retraining\":false,\"retrains\":2,"));
        CHECK(status_render_html(&pl, html, sizeof html) > 0);
        CHECK(has(html, "<tr><th>Retraining</th><td>no</td></tr>"));
    }

    /* (libv90modem 0.8.14) a V.32 and a V.32terbo call: their log, row and
     * JSON name them; a V.32bis call stays V.32bis */
    {
        static status_t pt;
        const status_t *only[STATUS_PORTS] = { &pt, NULL, NULL };
        static const struct { st_mod_t m; uint32_t bps; const char *lib, *html, *json; } t[] = {
            { ST_MOD_V32, 9600, "V.32", "V.32", "v32" },
            { ST_MOD_V32TERBO, 19200, "V.32terbo", "V.32terbo", "v32terbo" },
            { ST_MOD_V32BIS, 14400, "V.32bis", "V.32bis", "v32bis" },
        };
        char want[160];
        unsigned k;
        status_init(&pt);
        for (k = 0; k < sizeof t / sizeof t[0]; k++) {
            st_call_t v;
            memset(&v, 0, sizeof v);
            v.tel_result = ST_TEL_ANSWERED; v.end = ST_END_CALLER_HANGUP; v.duration_s = 60;
            v.modulation = t[k].m; v.down_bps = v.up_bps = t[k].bps;
            v.neg.valid = 1; v.neg.data_reached = 1; v.neg.offered = 1u << t[k].m;
            v.neg.stage = "data"; v.neg.modulation = t[k].lib; v.neg.error = "none";
            v.neg.trying = t[k].lib; v.neg.basis = ST_BASIS_HEARD;
            v.neg.n_events = 1; v.neg.events[0].at_ms = 3100; v.neg.events[0].stage = "data";
            v.neg.events[0].modulation = t[k].lib; v.neg.events[0].trying = t[k].lib; v.neg.events[0].basis = ST_BASIS_HEARD;
            v.neg.step.name = "V.32bis"; v.neg.step.ms = 1020; v.neg.step.ans_ms = 300;
            status_add_call(&pt, &v);
            CHECK(status_render_call_log(only, 1, k + 1, 0, html, sizeof html) > 0);
            snprintf(want, sizeof want, "\nOffered: %s\n", t[k].html);
            CHECK(has(html, want));
            snprintf(want, sizeof want, "\nModulation chosen: %s\nLast on: %s (", t[k].lib, t[k].lib);
            CHECK(has(html, want));
            snprintf(want, sizeof want, "  3.1  stage data, modulation %s, V.8 no, on %s (heard)\n", t[k].lib, t[k].lib);
            CHECK(has(html, want));
            CHECK(has(html, "\nLast step without V.8: V.32bis, 1020 ms after our answer tone (which began 300 ms into the call)\n"));
            CHECK(status_render_call_log(only, 1, k + 1, 1, json, sizeof json) > 0 && json_ok(json));
            snprintf(want, sizeof want, "\"stage\":\"data\",\"modulation\":\"%s\",\"trying\":\"%s\",", t[k].lib, t[k].lib);
            CHECK(has(json, want));
            CHECK(status_render_calls(only, html, sizeof html) > 0);
            snprintf(want, sizeof want, "answered, %u / %u bit/s\">%s<br>", (unsigned)t[k].bps, (unsigned)t[k].bps, t[k].html);
            CHECK(has(html, want));
            CHECK(status_render_json(&pt, json, sizeof json) > 0 && json_ok(json));
            snprintf(want, sizeof want, "\"modulation\":\"%s\",\"down_bps\":%u,", t[k].json, (unsigned)t[k].bps);
            CHECK(has(json, want));
            CHECK(status_render_html(&pt, html, sizeof html) > 0);
            snprintf(want, sizeof want, "<tr><th>Last connection</th><td>%s, %u / %u bit/s</td></tr>", t[k].html,
                     (unsigned)t[k].bps, (unsigned)t[k].bps);
            CHECK(has(html, want));
        }
    }

    /* no log, no such call, no such port */
    CHECK_EQ_I(status_render_call_log(both, 1, 1, 0, html, sizeof html), STATUS_NO_CALL);
    CHECK_EQ_I(status_render_call_log(both, 1, 3, 0, html, sizeof html), STATUS_NO_CALL);
    CHECK_EQ_I(status_render_call_log(both, 2, 2, 0, html, sizeof html), STATUS_NO_CALL);
    CHECK_EQ_I(status_render_call_log(one, 2, 2, 0, html, sizeof html), STATUS_NO_CALL);
    CHECK_EQ_I(status_render_call_log(both, 0, 2, 0, html, sizeof html), STATUS_NO_CALL);
    CHECK_EQ_I(status_render_call_log(both, 3, 2, 0, html, sizeof html), STATUS_NO_CALL);

    /* the largest log fits the buffers of a page; too small is refused */
    full_log(&c);
    status_add_call(&p2, &c);
    n = status_render_call_log(both, 2, 1, 0, html, sizeof html);
    CHECK(n > 0 && n < STATUS_HTML_MAX);
    CHECK(has(html, "  ... 4294967295 changes not kept\n"));
    printf("  largest call log: %d octets of text", n);
    n = status_render_call_log(both, 2, 1, 1, html, sizeof html);
    CHECK(n > 0 && n < STATUS_HTML_MAX && json_ok(html));
    printf(", %d of JSON\n", n);
    CHECK_EQ_I(status_render_call_log(both, 2, 1, 0, html, 100), -1);
    /* a full history of such calls still fits status.json */
    for (n = 0; n < STATUS_MAX_CALLS; n++) status_add_call(&p2, &c);
    p2.calls_total = 4294967295u;
    for (n = 0; n < STATUS_MAX_CALLS; n++) p2.calls[n].number = 4294967295u;
    n = status_render_json(&p2, json, sizeof json);
    CHECK(n > 0 && n < STATUS_JSON_MAX && json_ok(json));
}

/* V.32terbo is V.32bis with two more rates: named V.32terbo above 14400 in
 * the call lists (and in the daemon's log, status_mod_name), V.32bis at or
 * below, and as v32bis in JSON either way. V.FC and V.32terbo offered: in
 * the call's log, fastest first */
static void test_terbo_name(void)
{
    static status_t p;
    const status_t *one[STATUS_PORTS] = { &p, NULL, NULL };
    st_call_t c;
    status_init(&p);
    memset(&c, 0, sizeof c);
    c.start_time = 1700002000u; c.duration_s = 60; c.end = ST_END_CALLER_HANGUP; c.tel_result = ST_TEL_ANSWERED;
    c.modulation = ST_MOD_V32BIS; c.down_bps = c.up_bps = 19200;
    status_add_call(&p, &c);
    CHECK(status_render_calls(one, html, sizeof html) > 0);
    CHECK(has(html, ", 19200 / ") && has(html, "bit/s\">V.32terbo<br>"));
    CHECK(!has(html, "V.32bis</td>"));
    CHECK(status_render_html(&p, html, sizeof html) > 0);
    CHECK(has(html, "V.32terbo"));                          /* the recent calls on the status page */
    c.start_time++; c.down_bps = c.up_bps = 14400;
    status_add_call(&p, &c);
    CHECK(status_render_calls(one, html, sizeof html) > 0);
    CHECK(has(html, ", 14400 / ") && has(html, "bit/s\">V.32bis<br>"));
    CHECK(has(html, ", 19200 / ") && has(html, "bit/s\">V.32terbo<br>"));
    CHECK(status_render_json(&p, html, sizeof html) > 0);
    CHECK(!has(html, "terbo"));
    CHECK_EQ_I(strcmp(status_mod_name(ST_MOD_V32BIS, 16800), "V.32terbo"), 0);
    CHECK_EQ_I(strcmp(status_mod_name(ST_MOD_V32BIS, 14400), "V.32bis"), 0);
    CHECK_EQ_I(strcmp(status_mod_name(ST_MOD_V34, 33600), "V.34"), 0);
    CHECK_EQ_I(strcmp(status_mod_name(ST_MOD_VFC, 28800), "V.FC"), 0);
    CHECK_EQ_I(strcmp(status_mod_name(ST_MOD_V90, 50000), "V.90"), 0);
    CHECK_EQ_I(strcmp(status_mod_name(ST_MOD_NONE, 0), "none"), 0);
    CHECK_EQ_I(strcmp(status_mod_name(99, 0), "unknown"), 0);

    /* what was offered, V.FC and V.32terbo between V.34 and V.32bis */
    status_init(&p);
    c.start_time++; c.modulation = ST_MOD_VFC; c.down_bps = c.up_bps = 28800;
    c.neg.valid = 1; c.neg.stage = "data"; c.neg.modulation = "V.FC";
    c.neg.offered = (1u << ST_MOD_V34) | (1u << ST_MOD_VFC) | (1u << ST_MOD_V32TERBO) | (1u << ST_MOD_V32BIS);
    status_add_call(&p, &c);
    CHECK(status_render_call_log(one, 1, 1, 0, html, sizeof html) > 0);
    CHECK(has(html, "\nOffered: V.34, V.FC, V.32terbo, V.32bis\n"));
    CHECK(status_render_call_log(one, 1, 1, 1, json, sizeof json) > 0);
    CHECK(has(json, "\"offered\":[\"v34\",\"vfc\",\"v32terbo\",\"v32bis\"]"));
    CHECK(status_render_calls(one, html, sizeof html) > 0);
    CHECK(has(html, ", 28800 / ") && has(html, "bit/s\">V.FC<br>"));
}

/* the start-up recorder on the status page: the line says it records, the
 * box says on which lines and how the last upload went; and the call's
 * export as the recording's diagnostics carry it, without the number dialed */
static void test_startup_rec(void)
{
    static status_t s;
    static char one[STATUS_JSON_MAX];
    st_call_t c;
    int n;

    status_init(&s);
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(has(json, "\"startup_recording\":false,"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(!has(html, "<tr><th>Start-up Recording</th><td>on (for diagnosis)</td></tr>"));
    CHECK(has(html, "Start-up recording</th><td>Off"));
    CHECK(has(html, "Last upload</th><td>None"));
    s.startup_rec = 1;
    status_diag("line 1", "try 1 of 3 failed at 12:34 UTC, again in 60 s: the server answered 500 <x>");
    CHECK(status_render_json(&s, json, sizeof json) > 0);
    CHECK(json_ok(json));
    CHECK(has(json, "\"startup_recording\":true,"));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "Automatic reports</th><td>Off"));
    CHECK(has(html, "Start-up recording</th><td>line 1 &middot; In memory"));
    CHECK(has(html, "<tr><th>Last upload</th><td>try 1 of 3 failed at 12:34 UTC, again in 60 s: the server answered 500 &lt;x&gt;</td></tr>"));
    status_diag(NULL, NULL);

    memset(&c, 0, sizeof c);
    c.start_time = 1700000000u; c.duration_s = 12;
    strcpy(c.dialed, "5551234");
    c.tel_result = ST_TEL_ANSWERED; c.end = ST_END_CALLER_HANGUP;
    c.neg.valid = 1;
    status_add_call(&s, &c);
    n = status_call_json_private(status_call(&s, 0), 2, one, sizeof one);
    CHECK(n > 0 && n == (int)strlen(one));
    CHECK(json_ok(one));
    CHECK(!has(one, "5551234") && !has(one, "\"dialed\""));
    CHECK(has(one, "\"port\":2,") && one[n - 1] == '}');
    /* the Call Log's own export still has it */
    {
        const status_t *ports[STATUS_PORTS] = { &s, NULL, NULL };
        CHECK(status_render_call_log(ports, 1, 1, 1, one, sizeof one) > 0);
        CHECK(has(one, "\"dialed\":\"5551234\""));
    }
    CHECK_EQ_I(status_call_json_private(status_call(&s, 0), 2, one, 8), -1);
}

/* who called whom: the Call column, the state of both lines, the glance box */
static void test_call_source(void)
{
    static const struct { int source, line; const char *user, *words; } from[] = {
        { ST_SRC_NONE, 0, "", "<td>202 from line 2</td>" },
        { ST_SRC_LINE, 1, "", "<td>202 from line 1</td>" },
        { ST_SRC_SERIAL, 1, "", "<td>202 from serial port, line 1</td>" },
        { ST_SRC_SERVER, 0, "", "<td>202 from server</td>" },
        { ST_SRC_SERVER, 1, "", "<td>202 from server, as line 1</td>" },
        { ST_SRC_CALLBACK, 0, "a<b", "<td>202 from server, callback to a&lt;b</td>" },
        { 77, 0, "", "<td>202 from unknown</td>" },
    };
    status_t a, b;
    const status_t *two[3] = { &a, &b, NULL };
    st_call_t c;
    size_t i;
    for (i = 0; i < sizeof from / sizeof from[0]; i++) {
        status_init(&a); status_init(&b); memset(&c, 0, sizeof c);
        strcpy(c.dialed, "202"); c.source = from[i].source; c.source_line = from[i].line; strcpy(c.back_user, from[i].user);
        c.outgoing = from[i].source != ST_SRC_NONE;
        status_add_call(&b, &c);
        CHECK(status_render_calls(two, html, sizeof html) > 0); CHECK(has(html, from[i].words));
        CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, from[i].words));
        CHECK(status_render_json(&b, json, sizeof json) > 0 && json_ok(json));
        CHECK_EQ_I(has(json, "\"source\":"), from[i].source > 0 && from[i].source < ST_SRC_COUNT);
    }
    CHECK(!has(json, "source"));
    b.calls[0].source = ST_SRC_NONE; b.calls[0].outgoing = 0; b.calls[0].ml_line = 1;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "<td>202 from line 2<br><small>Multilink with line 1</small></td>"));
    /* the end of a callback's first call, and of a try without an answer */
    b.calls[0].ml_line = 0; b.calls[0].back_state = ST_BACK_AGREED; b.calls[0].end = ST_END_PPP_CLOSED;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "<td>callback agreed</td>") && !has(html, "closed by peer"));
    CHECK(status_render_json(&b, json, sizeof json) > 0 && json_ok(json) && has(json, "\"callback_end\":\"callback agreed\""));
    b.calls[0].back_state = ST_BACK_GIVEN_UP; b.calls[0].back_why = ST_WHY_CANCELLED;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "<td>callback agreed</td>"));
    b.calls[0].back_state = ST_BACK_UNUSED; b.calls[0].back_why = ST_WHY_DECLINED;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "closed by peer") && !has(html, "callback agreed") && !has(html, "the client declined"));
    CHECK(status_render_json(&b, json, sizeof json) > 0 && json_ok(json) && !has(json, "callback_end"));
    /* a refused one, and a callback that came to nothing, with the reason */
    b.calls[0].back_state = ST_BACK_REFUSED; b.calls[0].back_why = ST_WHY_USER; b.calls[0].back_line = 2; strcpy(b.calls[0].back_user, "a<b");
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "<td>callback refused: already one for a&lt;b</td>"));
    b.calls[0].back_why = ST_WHY_NUMBER;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "<td>callback refused: not the number of line 2</td>"));
    b.calls[0].back_state = ST_BACK_FAILED; b.calls[0].back_why = ST_WHY_NO_MODEM; b.calls[0].end = ST_END_TRAIN_FAILED;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "<td>callback failed: no connection with a modem</td>"));
    CHECK(status_render_json(&b, json, sizeof json) > 0 && json_ok(json) && has(json, "\"callback_end\":\"callback failed: no connection with a modem\""));
    b.calls[0].tel_result = ST_TEL_NO_ANSWER; b.calls[0].back_try = 2;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0); CHECK(has(html, "<td>no answer, try 2 of 3</td>"));

    /* a computer on line 1's serial port calls line 2 */
    status_init(&a); status_init(&b); status_side(&a, &b);
    a.dial.role = ST_DIAL_CALLS; b.dial.role = ST_DIAL_CALLED; a.dial.called = b.dial.called = &b;
    a.dial.source = b.dial.source = ST_SRC_SERIAL; a.dial.source_line = b.dial.source_line = 1;
    strcpy(a.dial.number, "202"); strcpy(b.dial.number, "202"); strcpy(b.dial.from, "201");
    b.line = ST_LINE_RUNG; b.can_hang_up = 1; b.calls_total = 4;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "aria-label=\"Hang up Line 1\"></form>Calling 202 from serial port, line 1</td>"));
    CHECK(has(html, "aria-label=\"Hang up Line 2\"></form>Ringing, call from serial port, line 1 (201)</td>"));
    CHECK_EQ_I(count_of(html, "name=port value=2><input type=hidden name=call value=5>"), 2);
    CHECK(has(html, "<span>Line 1</span><span>Calling</span>") && has(html, "<span>Line 2</span><span>Ringing</span>"));
    b.line = ST_LINE_CONNECTED;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK_EQ_I(count_of(html, "</form><i class=led></i>Connected, 202 from serial port, line 1"), 2);
    CHECK(has(html, "<span>Line 1</span><span>Connected</span>"));
    b.line = ST_LINE_TRAINING;
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "Training, 202 from serial port, line 1</td>"));
    status_side(NULL, NULL);
}

/* Status > Lines: the Hang up button of a line whose call can be ended
 * (status_t.can_hang_up, srv_can_hangup), naming the line and the number
 * the call will have; and how such a call reads once it is over */
static void test_hang_up(void)
{
    status_t a, b;
    const status_t *two[2] = { &a, &b };
    st_call_t c;
    status_init(&a); status_init(&b);
    a.line = ST_LINE_CONNECTED; a.calls_total = 6; a.can_hang_up = 1;
    b.line = ST_LINE_BUSY; b.calls_total = 2;           /* nothing to end */
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "<tr><td><a href=/#statusDetails>Line 1</a></td><td>"
                    "<form class=hup method=post action=/hangup><input type=hidden name=port value=1><input type=hidden name=call value=7>"
                    "<input type=submit value=\"Hang up\" title=\"Hang up Line 1\" aria-label=\"Hang up Line 1\"></form>"
                    "<i class=led></i>Connected</td>"));
    CHECK(has(PAGE_STYLE, "form.hup{float:right;") && has(PAGE_STYLE, "color:var(--warning)"));
    CHECK(has(html, "<tr><td><a href=/port2#statusDetails>Line 2</a></td><td>Busy tone</td>"));
    CHECK(!has(html, "name=port value=2>"));
    a.can_hang_up = 0; b.can_hang_up = 1; b.line = ST_LINE_RINGING;
    CHECK(status_render_ports(two, 1, html, sizeof html) > 0);
    CHECK(has(html, "<td><form class=hup method=post action=/hangup><input type=hidden name=port value=2><input type=hidden name=call value=3>"
                    "<input type=submit value=\"Hang up\" title=\"Hang up Line 2\" aria-label=\"Hang up Line 2\"></form>Calling</td>"));
    CHECK(!has(html, "name=port value=1>"));
    /* with the script the button asks first, in a dialog (/ui.js); without
     * it the form posts as it is */
    CHECK(has(PAGE_JS, "b.form.getAttribute('action')==='/hangup')sure(e,b)")
          && has(PAGE_JS, "'Are you sure you want to hang up?'") && has(PAGE_JS, "y=button('Yes',p);y.className='hup'")
          && has(PAGE_JS, "button('No',p)") && has(PAGE_JS, "b.form.submit()"));
    CHECK(status_render_json(&b, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"line\":\"ringing\",\"can_hang_up\":true,"));
    CHECK(status_render_json(&a, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"line\":\"connected\",\"can_hang_up\":false,"));
    CHECK(status_render_html(&a, html, sizeof html) > 0 && !has(html, "/hangup"));    /* one port, nothing to end */

    /* over: an answered call, then one ended before the answer */
    memset(&c, 0, sizeof c);
    c.end = ST_END_OPERATOR; c.modulation = ST_MOD_V34; c.down_bps = 28800; c.up_bps = 26400;
    status_add_call(&a, &c);
    a.line = ST_LINE_IDLE;
    CHECK(status_render_json(&a, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"tel_result\":\"answered\",") && has(json, "\"end\":\"operator_hangup\""));
    CHECK(status_render_ports(two, 0, html, sizeof html) > 0);
    CHECK(has(html, "<td>7</td><td>hung up from the web page</td></tr>"));     /* Lines: last result */
    memset(&c, 0, sizeof c);
    c.tel_result = ST_TEL_OPERATOR; c.end = ST_END_OPERATOR;
    status_add_call(&b, &c);
    CHECK(status_render_json(&b, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"tel_result\":\"operator\",") && has(json, "\"end\":\"operator_hangup\""));
    CHECK(status_render_ports(two, 1, html, sizeof html) > 0);
    CHECK(has(html, "<td>3</td><td>hung up from the web page</td></tr>"));
}

/* a call that ended because encryption was required and not agreed */
static void test_encryption_end(void)
{
    status_t s;
    st_call_t c;

    status_init(&s);
    memset(&c, 0, sizeof c);
    c.end = ST_END_ENCRYPTION; c.modulation = ST_MOD_V34; c.down_bps = 28800; c.up_bps = 26400;
    status_add_call(&s, &c);
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"tel_result\":\"answered\",") && has(json, "\"end\":\"encryption_required\""));
    CHECK(status_render_html(&s, html, sizeof html) > 0);
    CHECK(has(html, "encryption required, not agreed"));
    c.end = ST_END_LINE_FAULT;
    status_add_call(&s, &c);
    CHECK(status_render_json(&s, json, sizeof json) > 0 && json_ok(json) && has(json, "\"end\":\"line_fault\""));
    CHECK(status_render_html(&s, html, sizeof html) > 0 && has(html, "line fault"));
    {
        sbuf_t b;
        c.tel_result = ST_TEL_ABANDONED;    /* before the answer too */
        sb_init(&b, html, sizeof html); status_outcome(&b, &c);
        CHECK(sb_end(&b) > 0 && !strcmp(html, "line fault"));
    }
}

/* every text of a callback, and those that anybody can put into it */
static void back_says(const st_back_t *v, int how, const char *want)
{
    char t[600]; sbuf_t b;
    sb_init(&b, t, sizeof t); status_back_words(&b, v, how); CHECK(sb_end(&b) >= 0);
    CHECK(!strcmp(t, want)); if (strcmp(t, want)) printf("    \"%s\", want \"%s\"\n", t, want);
}
static void test_back_words(void)
{
    static const struct { int state, why, tries; const char *page, *brief; } T[] = {
        { ST_BACK_AGREED, 0, 0, "Callback agreed, alice at 5551234 on line 2", NULL },
        { ST_BACK_WAITING, 0, 0, "Waiting to call back alice at 5551234 on line 2, in 5 s", NULL },
        { ST_BACK_WAITING, ST_WHY_BUSY, 1, "Waiting to call back alice at 5551234 on line 2, try 2 of 3 in 5 s (line in use)", "Waiting to call back alice at 5551234 on line 2, try 2 of 3 in 5 s" },
        { ST_BACK_WAITING, ST_WHY_NO_ANSWER, 2, "Waiting to call back alice at 5551234 on line 2, try 3 of 3 in 5 s (no answer)", "Waiting to call back alice at 5551234 on line 2, try 3 of 3 in 5 s" },
        { ST_BACK_WAITING, ST_WHY_FAULT, 1, "Waiting to call back alice at 5551234 on line 2, try 2 of 3 in 5 s (line fault)", "Waiting to call back alice at 5551234 on line 2, try 2 of 3 in 5 s" },
        { ST_BACK_CALLING, 0, 1, "Calling back alice at 5551234 on line 2", NULL },
        { ST_BACK_CALLING, 0, 2, "Calling back alice at 5551234 on line 2, try 2 of 3", NULL },
        { ST_BACK_LOGIN, 0, 1, "Called back alice at 5551234 on line 2, logging in", NULL },
        { ST_BACK_UP, 0, 1, "Connected, called back alice at 5551234 on line 2", NULL },
        { ST_BACK_DONE, 0, 1, "Called back alice at 5551234 on line 2", NULL },
        { ST_BACK_UNUSED, ST_WHY_NOT_ASKED, 0, "No callback: the client did not ask", NULL },
        { ST_BACK_UNUSED, ST_WHY_DECLINED, 0, "No callback: the client declined", NULL },
        { ST_BACK_REFUSED, ST_WHY_CALLING_OFF, 0, "Callback refused: Calling is off", NULL },
        { ST_BACK_REFUSED, ST_WHY_NO_RING, 0, "Callback refused: line 2 cannot ring", NULL },
        { ST_BACK_REFUSED, ST_WHY_FAULT, 0, "Callback refused: line fault", NULL },
        { ST_BACK_REFUSED, ST_WHY_SATURN, 0, "Callback refused: line 2 is a Saturn line", NULL },
        { ST_BACK_REFUSED, ST_WHY_USER, 0, "Callback refused: already one for alice", NULL },
        { ST_BACK_REFUSED, ST_WHY_LINE, 0, "Callback refused: already one on line 2", NULL },
        { ST_BACK_REFUSED, ST_WHY_MANY, 0, "Callback refused: 5 in ten minutes reached", NULL },
        { ST_BACK_REFUSED, ST_WHY_NUMBER, 0, "Callback refused: 5551234 is not the number of line 2 (202)", NULL },
        { ST_BACK_REFUSED, ST_WHY_CLIENT, 0, "Callback refused: the client did not agree to it", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_NO_ANSWER, 3, "Callback given up: no answer after 3 tries", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_BUSY, 3, "Callback given up: line in use, 3 tries", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_STAYED, 0, "Callback given up: the client did not hang up", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_TURNED_OFF, 0, "Callback given up: callback was turned off", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_CANCELLED, 0, "Callback given up: cancelled here", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_ENDED_HERE, 1, "Callback given up: call ended here", NULL },
        { ST_BACK_GIVEN_UP, ST_WHY_FAULT, 3, "Callback given up: line fault", NULL },
        { ST_BACK_FAILED, ST_WHY_OTHER_USER, 1, "Callback failed: another user logged in", NULL },
        { ST_BACK_FAILED, ST_WHY_LOGIN, 1, "Callback failed: login refused", NULL },
        { ST_BACK_FAILED, ST_WHY_NO_MODEM, 1, "Callback failed: no connection with a modem", NULL },
        { ST_BACK_FAILED, ST_WHY_NO_PPP, 1, "Callback failed: PPP did not come up", NULL },
        { ST_BACK_FAILED, ST_WHY_ENDED_HERE, 1, "Callback failed: call ended here", NULL } };
    st_back_t v;
    char seen[ST_BACK_COUNT] = { 0 }, why[ST_WHY_COUNT] = { 0 };
    size_t i;
    memset(&v, 0, sizeof v); v.line = 2; v.in_s = 5; strcpy(v.user, "alice"); strcpy(v.number, "5551234"); strcpy(v.line_number, "202"); v.source = ST_BACKSRC_CLIENT;
    for (i = 0; i < sizeof T / sizeof *T; i++) {
        v.state = T[i].state; v.why = T[i].why; v.tries = T[i].tries; seen[v.state] = why[v.why] = 1;
        back_says(&v, ST_WORDS_PAGE, T[i].page); back_says(&v, ST_WORDS_BRIEF, T[i].brief ? T[i].brief : T[i].page);
    }
    for (i = 1; i < ST_BACK_COUNT; i++) CHECK(seen[i]);
    for (i = 1; i < ST_WHY_COUNT; i++) CHECK(why[i]);
    /* the number: an ID, the line's own, none; a line without a number */
    v.state = ST_BACK_CALLING; v.why = 0; v.tries = 1; v.is_id = 1; back_says(&v, ST_WORDS_PAGE, "Calling back alice at ID 5551234 on line 2");
    v.number[0] = 0; v.is_id = 0; back_says(&v, ST_WORDS_PAGE, "Calling back alice at 202 on line 2");
    { st_back_t w = v; w.state = ST_BACK_REFUSED; w.why = ST_WHY_NUMBER; w.line = 0; strcpy(w.number, "5551234"); back_says(&w, ST_WORDS_PAGE, "Callback refused: 5551234 is not the number of a line"); w.number[0] = 0; back_says(&w, ST_WORDS_ENDED, "callback refused: not the number of a line"); }
    v.line_number[0] = 0; back_says(&v, ST_WORDS_PAGE, "Calling back alice on line 2"); back_says(&v, ST_WORDS_LOG, "calling back \"alice\" on line 2");
    strcpy(v.number, "5551234"); v.state = ST_BACK_REFUSED; v.why = ST_WHY_NUMBER; back_says(&v, ST_WORDS_PAGE, "Callback refused: line 2 has no number");
    /* any octets */
    v.state = ST_BACK_CALLING; v.why = 0; strcpy(v.user, "<i>\"\x01"); strcpy(v.number, "&\xff" "\n%u%l");
    back_says(&v, ST_WORDS_LOG, "calling back \"<i>\"\\x01\" at &\\xff\\x0a%u%l on line 2");
    v.state = 99; back_says(&v, ST_WORDS_LOG, "unknown") ;
}

/* a callback on the page of the lines, in the front panel and in status.json */
static st_back_t back[2];
static const status_t *back_line[2];
static const st_back_t *back_of(const status_t *s) { return s == back_line[0] ? &back[0] : s == back_line[1] ? &back[1] : NULL; }
static void test_back_line(void)
{
    static status_t p1, p2;
    const status_t *both[2] = { &p1, &p2 };
    st_back_t *v = &back[1];
    int n;
    status_init(&p1); status_init(&p2); memset(back, 0, sizeof back); back_line[0] = &p1; back_line[1] = &p2; status_side(&p1, &p2);
    status_callbacks(back_of);
    CHECK(status_render_ports(both, 0, html, sizeof html) > 0 && !has(html, "allback") && !has(html, "value=Cancel"));
    CHECK(status_render_json(&p2, json, sizeof json) > 0 && json_ok(json) && has(json, "\"callback\":null,"));
    v->line = 2; v->first = 8; v->second = 9; strcpy(v->user, "alice"); strcpy(v->number, "5551234"); v->source = ST_BACKSRC_CLIENT;
    /* the first call is still up */
    p2.calls_total = 7; p2.line = ST_LINE_CONNECTED; p2.can_hang_up = 1; v->state = ST_BACK_AGREED;
    CHECK(status_render_ports(both, 0, html, sizeof html) > 0); CHECK(has(html, "Hang up Line 2\"></form><i class=led></i>Callback agreed, alice at 5551234 on line 2</td>"));
    /* it waits: a button cancels it, the reason of the last try is on the line's own part */
    p2.calls_total = 8; p2.line = ST_LINE_IDLE; p2.can_hang_up = 0; v->state = ST_BACK_WAITING; v->in_s = 30; v->tries = 1; v->why = ST_WHY_BUSY;
    CHECK_EQ_I(status_back_waits(&p2), 1); CHECK_EQ_I(status_back_waits(&p1), 0);
    CHECK(status_render_ports(both, 0, html, sizeof html) > 0);
    CHECK(has(html, "<input type=hidden name=port value=2><input type=hidden name=call value=9><input type=submit value=Cancel title=\"Cancel the callback on Line 2\" aria-label=\"Cancel the callback on Line 2\"></form>"
                    "<i class=led></i>Waiting to call back alice at 5551234 on line 2, try 2 of 3 in 30 s</td>"));
    CHECK(has(html, "<span>Line 2</span><span>Waiting</span>") && has(html, "<span>Line 1</span><span>On hook</span>"));
    CHECK(status_render_ports(both, 1, html, sizeof html) > 0); CHECK(has(html, "try 2 of 3 in 30 s (line in use)</td>"));
    CHECK(status_render_json(&p2, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"callback\":{\"state\":\"waiting\",\"text\":\"waiting to call back \\\"alice\\\" at 5551234 on line 2, try 2 of 3 in 30 s (line in use)\",\"source\":\"client\",\"required\":false,\"tries\":1,\"in_s\":30},"));
    /* another call has the line meanwhile */
    p2.line = ST_LINE_RUNG; p2.can_hang_up = 1; CHECK_EQ_I(status_back_waits(&p2), 0);
    CHECK(status_render_ports(both, 0, html, sizeof html) > 0); CHECK(!has(html, "alice") && !has(html, "value=Cancel") && !has(html, "<span>Waiting</span>"));
    /* the callback itself */
    v->state = ST_BACK_CALLING; v->why = 0; CHECK(status_render_ports(both, 0, html, sizeof html) > 0); CHECK(has(html, "</form>Calling back alice at 5551234 on line 2</td>"));
    p2.line = ST_LINE_CONNECTED; p2.modulation = ST_MOD_V34; p2.down_bps = p2.up_bps = 33600; v->state = ST_BACK_UP;
    CHECK(status_render_ports(both, 1, html, sizeof html) > 0);
    CHECK(has(html, "</form><i class=led></i>Connected, called back alice at 5551234 on line 2</td>") && !has(html, "<td>Connected<"));
    p2.calls_total = 9; CHECK(status_render_ports(both, 0, html, sizeof html) > 0); CHECK(!has(html, "alice"));       /* a later call */
    /* everything at its longest */
    worst(&p2); p2.line = ST_LINE_IDLE; p2.dial.role = 0; v->state = ST_BACK_WAITING; v->tries = 2; v->why = ST_WHY_NO_ANSWER; v->is_id = 1;
    memset(v->user, 0xff, sizeof v->user - 1); memset(v->number, '"', sizeof v->number - 1);
    for (n = 0; n < STATUS_MAX_CALLS; n++) {
        st_call_t *c = &p2.calls[n];
        memset(c->dialed, '<', sizeof c->dialed); c->tel_result = ST_TEL_ANSWERED;
        c->back_state = ST_BACK_REFUSED; c->back_why = ST_WHY_USER; c->back_line = 2; memset(c->back_user, 0xff, sizeof c->back_user);
    }
    n = status_render_ports(both, 1, html, sizeof html); CHECK(n > 0);
    n = status_render_json(&p2, json, sizeof json); CHECK(n > 0 && json_ok(json)); CHECK(!has(json, "\"text\":\"\""));
    printf("  status.json with callbacks at their longest: %d of %d bytes\n", n, STATUS_JSON_MAX);
    status_callbacks(NULL);
}

/* A connection over both lines is shown at each of them, with the speed of
 * both together, and at the one that is left when the other has ended. */
static void test_multilink(void)
{
    static status_t p1, p2;
    const status_t *both[2] = { &p1, &p2 };
    status_init(&p1); status_init(&p2);
    p1.line = p2.line = ST_LINE_CONNECTED; p1.modulation = p2.modulation = ST_MOD_V34;
    p1.down_bps = p1.up_bps = p2.down_bps = 33600; p2.up_bps = 31200;
    CHECK(status_render_ports(both, 0, html, sizeof html) > 0 && !has(html, "Multilink"));
    CHECK(status_render_json(&p1, json, sizeof json) > 0 && json_ok(json) && has(json, "\"multilink\":null"));
    p1.ml_lines = p2.ml_lines = 3; p1.ml_down_bps = p2.ml_down_bps = 67200; p1.ml_up_bps = p2.ml_up_bps = 64800;
    CHECK(status_render_ports(both, 0, html, sizeof html) > 0);
    CHECK(has(html, ">Line 1</a></td><td><i class=led></i>Connected, V.34 33600 / 33600<small>"));
    CHECK(has(html, "<small><a href=/ppp/status>Multilink: lines 1 and 2, 67200 / 64800 together</a></small></td>"));
    CHECK(has(html, "</i>Connected, V.34 33600 / 31200<small><a href=/ppp/status2>Multilink: lines 1 and 2, 67200 / 64800 together</a></small></td>"));
    CHECK(status_render_json(&p1, json, sizeof json) > 0 && json_ok(json));
    CHECK(has(json, "\"multilink\":{\"lines\":[1,2],\"down_bps\":67200,\"up_bps\":64800}"));
    status_init(&p1);
    p2.ml_lines = 2; p2.ml_down_bps = 33600; p2.ml_up_bps = 31200;
    CHECK(status_render_ports(both, 1, html, sizeof html) > 0);
    CHECK(has(html, "<small><a href=/ppp/status2>Multilink: 1 of 2 lines, 33600 / 31200</a></small></td>") && !has(html, "status>Multilink"));
    CHECK(status_render_json(&p2, json, sizeof json) > 0 && json_ok(json) && has(json, "\"multilink\":{\"lines\":[2],"));
    {
        st_call_t c;
        const status_t *three[STATUS_PORTS] = { &p1, &p2 };
        memset(&c, 0, sizeof c);
        c.neg.valid = 1; c.modulation = ST_MOD_V34; c.ml_line = 1; status_add_call(&p2, &c);
        CHECK(status_render_json(&p2, json, sizeof json) > 0 && json_ok(json) && has(json, "\"multilink_line\":1"));
        CHECK(status_render_call_log(three, 2, 1, 0, html, sizeof html) > 0 && has(html, "\nMultilink with line 1\n"));
        CHECK(status_render_calls(three, html, sizeof html) > 0 && has(html, "from line 2<br><small>Multilink with line 1</small></td>"));
        c.ml_line = 0; status_add_call(&p2, &c);
        CHECK(status_render_call_log(three, 2, 2, 0, html, sizeof html) > 0 && !has(html, "Multilink"));
    }
}

int main(void)
{
    test_back_words(); test_back_line();
    test_multilink();
    test_call_source();
    test_hang_up();
    test_encryption_end();
    test_startup_rec();
    test_terbo_name();
    test_report();
    test_call_log();
    test_ports();
    test_history();
    test_checker();
    test_idle();
    test_values();
    test_serial();
    test_enums();
    test_escaping();
    test_calls();
    test_fax_link();
    test_bounds();
    T_REPORT("test_status");
}
