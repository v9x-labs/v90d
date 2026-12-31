/* The PPP pages (ppppage.h): the table of options, the counters,
 * callback and the log, from a session whose state is set here.
 *   test_ppppage           the checks
 *   test_ppppage DIR       and the pages as files in DIR */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "../ppplog.c"
#undef S
#include "../ppppage.c"

static srv_t line[2];
static st_back_t cb[2];
const st_back_t *callback_view(int port) { return &cb[port]; }

static char h[HTTPD_BODY_MAX];
static const char *dir;
static void save(const char *name)
{
    char path[300]; FILE *f;
    if (!dir) return;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "w"); CHECK(f != NULL);
    if (f) {
        const char *m = strstr(h, "<main>");
        size_t n = m ? (size_t)(m - h) + 6 : 0;
        fwrite(h, 1, n, f); fputs("<p><b>Example figures</b></p>", f); fputs(h + n, f);
        fclose(f);
    }
}

static void savetext(const char *name)
{
    char path[300]; FILE *f;
    if (!dir) return;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "w"); CHECK(f != NULL);
    if (f) { fputs(h, f); fclose(f); }
}

/* the cells of the row whose name begins with `name`, tags left out, "|" between them */
static const char *cells(const char *name)
{
    static char out[600];
    char key[80]; const char *p, *e; size_t n = 0; int tag = 0;
    snprintf(key, sizeof key, "<tr><th>%s", name);
    out[0] = 0;
    p = strstr(h, key); if (!p) return "(no row)";
    p = strstr(p, "</th>") + 5; e = strstr(p, "</tr>");
    for (; p < e && n + 1 < sizeof out; p++) {
        if (!strncmp(p, "</td>", 5)) out[n++] = '|';
        if (*p == '<') tag = 1;
        if (!tag) out[n++] = *p;
        if (*p == '>') tag = 0;
    }
    out[n] = 0;
    return out;
}
static void is(int at, const char *name, const char *want)
{
    const char *got = cells(name);
    CHECK(!strcmp(got, want));
    if (strcmp(got, want)) printf("    line %d, %s: %s\n      not: %s\n", at, name, got, want);
}
#define IS(name, want) is(__LINE__, name, want)
#define PAGE(p) CHECK(ppppage_render(NULL, HTTPD_PPP_STATUS, (p) + 1, 0, 0, h, sizeof h) > 0)

/* a call on line 1 with a client that asked for much, as the server is set by default */
static ppp_t *begin(ppp_config_t *c)
{
    srv_t *s = &line[0]; ppp_t *p = &s->dce.ppp;
    memset(line, 0, sizeof line);
    ppp_config_default(c);
    c->auth = PPP_AUTH_MSCHAPV2 | PPP_AUTH_MSCHAPV1 | PPP_AUTH_CHAP;
    c->our_ip = PPP_IP4(192, 0, 2, 1); c->peer_ip = PPP_IP4(192, 0, 2, 10); c->dns1 = c->our_ip;
    ppp_init(p, c);
    s->in_call = 1; s->clock = 1798554328u; s->status.calls_total = 11; s->call_start = 1798554066u;
    s->status.modulation = ST_MOD_V34; s->status.down_bps = 28800; s->status.up_bps = 26400;
    p->phase = PPP_PHASE_NETWORK; p->b->ipcp.state = PPP_FSM_OPENED; p->lcp.state = PPP_FSM_OPENED;
    p->auth_proto = PPP_AUTH_MSCHAPV2; p->auth_done = p->auth_ok = 1; p->mppe_have = 1;
    p->cnt.auth_result = 1; strcpy(p->peer_name, "guest");
    p->b->peer_ip = c->peer_ip; p->uptime_ms = 252600; p->cnt.ip_up_ms = 2600; p->cnt.our_mru = p->cnt.peer_mru = 1500;
    p->rx_pfc = p->rx_acfc = p->tx_pfc = p->tx_acfc = 1;
    p->b->cnt.vj_tx_slots = p->b->cnt.vj_rx_slots = 16;
    p->b->cnt.comp_tx = p->b->cnt.comp_rx = PPP_COMP_MPPE; p->b->cnt.mppe_keybits = 128; p->b->cnt.mppe_stateful = p->b->cnt.mppe_mppc = 3;
    return p;
}

static void test_words(void)
{
    ppp_config_t c; const char *m; int k;
    static const struct { int why, required, source, is_id; const char *number, *has[3]; } T[ST_BACK_COUNT] = {
        [ST_BACK_NONE] = { 0, 0, 0, 0, "", { "" } },
        [ST_BACK_AGREED] = { 0, 0, ST_BACKSRC_CLIENT, 0, "5551234", { "Callback agreed, guest3 at 5551234 on line 1</td>", "Source</th><td>Client<", "call 12, under way" } },
        [ST_BACK_WAITING] = { ST_WHY_NO_ANSWER, 1, ST_BACKSRC_RADIUS, 0, "5551234", { "Waiting to call back guest3 at 5551234 on line 1, try 2 of 3 in 30 s (no answer)</td>", ">Required<", ">Users<" } },
        [ST_BACK_CALLING] = { 0, 2, ST_BACKSRC_RADIUS, 1, "<sales>", { "Calling back guest3 at ID &lt;sales&gt; on line 1, for 00:04", ">ID &lt;sales&gt;<", ">RADIUS<" } },
        [ST_BACK_LOGIN] = { 0, 0, 0, 0, "", { "Called back guest3 at 202 on line 1, logging in &middot; 14:20:31", ">Line<", "Line 1, call 13" } },
        [ST_BACK_UP] = { 0, 0, 0, 0, "", { "<i class=led></i>Connected, called back guest3 at 202 on line 1", ">Optional<", "1 of 3" } },
        [ST_BACK_DONE] = { 0, 0, 0, 0, "", { ">Called back guest3 at 202 on line 1", "" } },
        [ST_BACK_UNUSED] = { ST_WHY_DECLINED, 0, 0, 0, "", { "No callback: the client declined &middot; 14:20:31", "" } },
        [ST_BACK_REFUSED] = { ST_WHY_NUMBER, 0, ST_BACKSRC_CLIENT, 0, "5551234", { "<span class=fail>Callback refused: 5551234 is not the number of line 1 (202)</span>", "" } },
        [ST_BACK_GIVEN_UP] = { ST_WHY_BUSY, 0, 0, 0, "", { "<span class=fail>Callback given up: line in use, 1 tries</span>", "" } },
        [ST_BACK_FAILED] = { ST_WHY_OTHER_USER, 0, 0, 0, "", { "<span class=fail>Callback failed: another user logged in</span>", "" } } };
    size_t i;
    for (k = ST_BACK_NONE; k < ST_BACK_COUNT; k++) {
        begin(&c); memset(&cb[0], 0, sizeof cb[0]);
        cb[0].state = k; cb[0].why = T[k].why; cb[0].line = 1; cb[0].source = T[k].source; cb[0].is_id = T[k].is_id; cb[0].required = T[k].required; cb[0].asked = 7;
        strcpy(cb[0].user, "guest3"); strcpy(cb[0].number, T[k].number); strcpy(cb[0].line_number, "202");
        cb[0].first = 12; cb[0].second = 13; cb[0].tries = 1; cb[0].in_s = 30; cb[0].for_s = 4; cb[0].at_utc = 1798554031u;
        PAGE(0);
        m = strstr(h, "<main>"); CHECK(m != NULL); if (!m) return;
        CHECK(!strstr(m, "aller") && !strstr(m, "PPP server") && !strstr(m, "PPP client"));
        CHECK(!strstr(m, " box") && !strstr(m, "Box") && !strstr(m, "Why"));
        if (!k) CHECK(strstr(m, "Connected since 14:21:18 UTC, for 04:10") != NULL);
        CHECK_EQ_I(strstr(m, "<section id=callback>") != NULL, k != ST_BACK_NONE);
        for (i = 0; i < 3 && T[k].has[i]; i++) { CHECK(strstr(m, T[k].has[i]) != NULL); if (!strstr(m, T[k].has[i])) printf("    \"%s\" in state %d\n", T[k].has[i], k); }
    }
    /* no call, and a call without PPP */
    begin(&c); line[0].in_call = 0; PAGE(0);
    CHECK(strstr(h, "No call") && !strstr(h, "<h2>Counters") && !strstr(h, "Last call"));
    PAGE(1); CHECK(strstr(h, "Line 2 &middot; Session") && strstr(h, "<a href=/ppp/status>Line 1</a>"));
    begin(&c); line[0].dce.ppp.phase = PPP_PHASE_DEAD; line[0].dce.ppp.cnt.our_mru = 0; PAGE(0); CHECK(strstr(h, "No PPP in this call") != NULL);
    CHECK_EQ_I(ppppage_render(NULL, HTTPD_PPP_STATUS, 3, 0, 0, h, sizeof h), STATUS_NO_CALL);
}

/* a connection of both lines, seen from line 2: line 1 is in its call 12, line 2 in its call 4 */
static void test_links(void)
{
    ppp_config_t c; ppp_t *p = begin(&c), *q = &line[1].dce.ppp;
    c.multilink = 1; p->cfg.multilink = 1; p->mp_mrru = 1500;
    PAGE(0); CHECK(!strstr(h, "<h2>Links") && strstr(h, "Line 1 &middot; Session"));
    ppp_init(q, &c);
    q->phase = PPP_PHASE_NETWORK; q->lcp.state = PPP_FSM_OPENED; q->auth_ok = q->auth_done = 1; q->mp_mrru = 1500;
    strcpy(q->peer_name, "guest"); q->uptime_ms = 200000; q->cnt.ip_up_ms = 3000; q->cnt.our_mru = q->cnt.peer_mru = 1500; q->cnt.auth_result = 1;
    q->b = p->b; p->b->links[1] = q; p->b->n_links = 2;
    line[1].in_call = 1; line[1].clock = line[0].clock; line[1].status.calls_total = 3; line[1].status.down_bps = 14400; line[1].status.up_bps = 12000;
    line[0].with_call = 4; line[1].with_call = 12;
    p->tx_octets = 3000; p->rx_octets = 700; q->tx_octets = 1000; q->rx_octets = 300; q->rx.bad_fcs = 2; q->older_ms = 53000;
    p->b->cnt.mp_rx = 98; p->b->cnt.mp_lost = 2;
    PAGE(1);
    IS("Line 1", "Since 14:21:18 UTC|28800 / 26400|3000 (75 %)|700 (70 %)|0|"); IS("Line 2", "Since 14:22:11 UTC|14400 / 12000|1000 (25 %)|300 (30 %)|2|");
    CHECK(strstr(h, "Lines 1 and 2 &middot; Session") && strstr(h, "guest, local list accepted on each link"));
    CHECK(strstr(h, "Connected since 14:21:18 UTC, for 04:10") != NULL);
    IS("Links", "2 of 2 allowed|"); IS("Speed together", "43200 / 38400 bit/s|"); IS("Fragments lost", "2 of 100 from the client|");
    CHECK(strstr(h, "Both modems carry parts") != NULL); save("links.html");
    /* line 1 has gone */
    p->b->n_links = 1; p->b->links[0] = q; line[0].in_call = 0; line[0].status.calls_total = 12;
    p->b->link = q;
    line[0].status.n_calls = line[0].status.call_next = 1; line[0].status.calls[0].number = 12; line[0].status.calls[0].start_time = 1798554066u;
    line[0].status.calls[0].duration_s = 300; line[0].status.calls[0].end = ST_END_CALLER_HANGUP;
    line[0].status.calls[0].down_bps = 28800; line[0].status.calls[0].up_bps = 26400;
    PAGE(1);
    IS("Links", "1 of 2 allowed|"); IS("Speed together", "14400 / 12000 bit/s|");
    IS("Line 1", "Ended 14:26:06 UTC: the client hung up|28800 / 26400|3000 (75 %)|700 (70 %)|0|");
    save("links-one.html");
    /* the line is made ready for its next call: the figures are being cleared */
    line[0].dce_clean = 4096; PAGE(1); IS("Line 1", "Ended 14:26:06 UTC: the client hung up|28800 / 26400|&mdash;|&mdash;|&mdash;|");
    line[0].dce_clean = 0;
    /* its line is in another call: what it carried is no longer known */
    line[0].in_call = 1; PAGE(1); IS("Line 1", "Ended 14:26:06 UTC: the client hung up|28800 / 26400|&mdash;|&mdash;|&mdash;|");
    IS("Line 2", "Since 14:22:11 UTC|14400 / 12000|1000 (100 %)|300 (100 %)|2|");
}

static void test_counters(void)
{
    ppp_config_t c; ppp_t *p = begin(&c); ppp_counters_t *k = &p->cnt, *b = &p->b->cnt;
    b->comp_tx_in = 300; b->comp_tx_out = 200; PAGE(0); CHECK(strstr(h, "300 octets sent as 200, 1.5 to 1</td>") != NULL);
    IS("Bad frames", "Counted by the client|0|"); IS("Echo", "0 sent, 0 answered|0|"); IS("Largest TCP segment", "&mdash;|&mdash;|");
    b->tx_ip = 4611; b->rx_ip = 3790; b->comp_tx = b->comp_rx = PPP_COMP_MPPC;
    b->comp_tx_in = 2913400; b->comp_tx_out = 1387300; b->comp_rx_in = 317600; b->comp_rx_out = 412900;
    b->vj_tx_comp = 4102; b->vj_tx_uncomp = 128; b->vj_rx_comp = 3370; b->vj_rx_uncomp = 142; b->vj_errors = 1; b->mss = 1456;
    p->rx.bad_fcs = 2; p->rx.aborts = 1; b->comp_tx_resets = 1; b->comp_rx_errors = 3; b->comp_tx_purged = 2; b->comp_rx_dropped = 4;
    p->lcp.again = 1; k->echo_tx = 48; k->echo_rx = 48; k->echo_ms = 182;
    PAGE(0);
    IS("IP packets", "4611|3790|");
    CHECK(strstr(h, "2913400 octets sent as 1387300, 2.1 to 1</td>") && strstr(h, "412900 octets received as 317600, 1.3 to 1</td>"));
    CHECK(strstr(h, "4102 of 4230 TCP packets</td>") && strstr(h, "3370 of 3512 TCP packets, 1 dropped</td>"));
    IS("Largest TCP segment", "1456 octets|1456 octets|");
    IS("Bad frames", "Counted by the client|3: checksum 2, broken off 1|");
    IS("Resets after a loss", "1 asked by the client|3 asked by the server|");
    IS("Packets dropped until in step", "2|4|"); IS("Requests sent again", "1|0|");
    IS("Echo", "48 sent, 48 answered, last after 182 ms|0|");
    /* figures as large as they get, and the page still fits */
    memset(k, 0xff, sizeof *k); memset(b, 0xff, sizeof *b); b->comp_tx = b->comp_rx = PPP_COMP_DEFLATE; k->auth_result = 1; memset(p->peer_name, '<', PPP_NAME_MAX);
    memset(&cb[0], 0, sizeof cb[0]); cb[0].state = ST_BACK_WAITING; cb[0].line = 1; cb[0].why = ST_WHY_BUSY; cb[0].tries = 2; memset(cb[0].user, '&', CFG_NAME_MAX); memset(cb[0].number, 0xff, sizeof cb[0].number - 1);
    PAGE(0); printf("  largest status page %d of %d octets\n", (int)strlen(h), HTTPD_BODY_MAX);
}

static int add_port;
static void add(uint32_t call, int out, uint32_t ms, uint16_t proto, uint8_t code, uint8_t id, const char *hex)
{
    uint8_t p[300]; size_t n = 4; unsigned v;
    while (*hex) { if (*hex == ' ') { hex++; continue; } sscanf(hex, "%2x", &v); p[n++] = (uint8_t)v; hex += 2; }
    p[0] = code; p[1] = id; p[2] = 0; p[3] = (uint8_t)n;
    ppplog_add(add_port, call, out, ms, proto, p, n);
}
/* a client's exchange, from the first request to IP */
static void exchange(uint32_t call)
{
    add(call, 0, 212, 0xc021, 1, 0, "0506 11223344 0702 0802 0d0306 1104064e 1309030102030405 06");
    add(call, 1, 214, 0xc021, 1, 1, "020600000000 0305c22381 0506 55667788 0702 0802");
    add(call, 1, 215, 0xc021, 4, 0, "0d0306 1104064e 130903010203040506");
    add(call, 0, 431, 0xc021, 2, 1, "020600000000 0305c22381 0506 55667788 0702 0802");
    add(call, 0, 446, 0xc021, 1, 1, "0506 11223344 0702 0802");
    add(call, 1, 447, 0xc021, 2, 1, "0506 11223344 0702 0802");
    add(call, 1, 449, 0xc223, 1, 1, "10 53656372657453656372657453656372 76396f73");
    add(call, 0, 702, 0xc223, 2, 1, "31 5365637265745365637265745365637253656372657453656372 6775657374");
    add(call, 1, 704, 0xc223, 3, 1, "533d5365637265740a");
    add(call, 0, 1140, 0x80fd, 1, 3, "1206000000e1"); add(call, 1, 1141, 0x80fd, 1, 1, "120601000041"); add(call, 1, 1142, 0x80fd, 3, 3, "120600000041");
    add(call, 0, 1158, 0x8021, 1, 4, "0206002d0f01 030600000000 810600000000 830600000000"); add(call, 1, 1159, 0x8021, 1, 1, "0206002d0f01 0306c0000201");
    add(call, 1, 1160, 0x8021, 4, 4, "830600000000"); add(call, 0, 1365, 0x80fd, 3, 1, "120600000041"); add(call, 1, 1366, 0x80fd, 1, 2, "120600000041");
    add(call, 0, 1371, 0x80fd, 1, 5, "120600000041"); add(call, 1, 1372, 0x80fd, 2, 5, "120600000041"); add(call, 0, 1390, 0x8021, 2, 1, "0206002d0f01 0306c0000201");
    add(call, 0, 1402, 0x8021, 1, 6, "0206002d0f01 030600000000 810600000000"); add(call, 1, 1403, 0x8021, 3, 6, "0306c000020a 8106c0000201");
    add(call, 0, 1590, 0x80fd, 2, 2, "120600000041"); add(call, 0, 1618, 0x8021, 1, 7, "0206002d0f01 0306c000020a 8106c0000201"); add(call, 1, 1619, 0x8021, 2, 7, "0206002d0f01 0306c000020a 8106c0000201");
    add(call, 1, 60000, 0xc021, 9, 9, "55667788"); add(call, 0, 60182, 0xc021, 10, 9, "11223344");
}

/* a row of the result in the download: what the client asked, what the server asked, the result */
static int row(uint32_t call, const char *label, const char *client, const char *server, const char *result)
{
    char line[300];
    int ok;
    snprintf(line, sizeof line, "\n%-23s %-23s %-23s %s\n", label, client, server, result);
    ok = ppppage_render(NULL, HTTPD_PPP_TEXT, 1, call, 0, h, sizeof h) > 0 && strstr(h, line) != NULL;
    if (!ok) printf("    no %s%.3000s\n", line, h);
    return ok;
}
static void test_result(void)
{
    ppp_config_t c;
    begin(&c); line[0].status.calls_total = 13;
    add(14, 0, 1, 0xc021, 1, 1, "050611223344");
    CHECK(row(14, "MTU (MRU)", "-", "-", "Not asked, 1500 by default")); CHECK(row(14, "Magic", "yes", "-", "No answer")); CHECK(row(14, "Method", "-", "-", "Not asked"));
    CHECK(row(14, "PFC, ACFC", "-", "-", "Not asked")); CHECK(row(14, "WINS 1, 2", "-", "-", "Not asked")); CHECK(row(14, "Link quality (LQR)", "-", "-", "Not asked"));
    CHECK(!strstr(h, "MTU not")); CHECK(!strstr(h, "Client software") && !strstr(h, "Other protocols") && !strstr(h, "draft") && !strstr(h, "Login of the server"));
    /* a Nak of the login that the next request follows, then a wrong password */
    add(14, 1, 2, 0xc021, 1, 1, "0305c22381"); CHECK(row(14, "Method", "-", "MS-CHAP v2", "No answer"));
    add(14, 0, 3, 0xc021, 3, 1, "0304c023"); add(14, 1, 4, 0xc021, 1, 2, "0304c023"); add(14, 0, 5, 0xc021, 2, 2, "0304c023");
    CHECK(row(14, "Method", "PAP", "MS-CHAP v2, PAP", "No answer, PAP, login not finished"));
    add(14, 0, 6, 0xc023, 1, 1, "0161"); add(14, 1, 7, 0xc023, 3, 1, "00"); CHECK(row(14, "Method", "PAP", "MS-CHAP v2, PAP", "Refused, PAP, by server: name or password"));
    CHECK(strstr(h, "\n          MTU not sent: 1500 by default       MTU not sent: 1500 by default\n\nPAP, login\n") != NULL);
    add(14, 1, 8, 0xc023, 2, 2, "00"); CHECK(row(14, "Method", "PAP", "MS-CHAP v2, PAP", "Changed, PAP, user guest accepted"));
    /* sizes that differ, and one that is turned down */
    add(14, 0, 9, 0xc021, 1, 3, "01040240"); CHECK(row(14, "MTU (MRU)", "576", "-", "No answer, 1500 by default"));
    CHECK(strstr(h, "MTU not agreed: 1500 by default     MTU not sent") != NULL);
    add(14, 1, 10, 0xc021, 2, 3, "01040240"); CHECK(row(14, "MTU (MRU)", "576", "-", "Granted, 576 to client, 1500 from client"));
    CHECK(strstr(h, "\n                                              MTU not sent: 1500 by default\n") != NULL);
    add(14, 1, 10, 0xc021, 1, 4, "01040240"); add(14, 0, 10, 0xc021, 2, 4, "01040240"); CHECK(row(14, "MTU (MRU)", "576", "576", "Granted, 576")); CHECK(!strstr(h, "by default"));
    /* options of the link: turned down for their reasons, one way only, and one that is not known */
    add(14, 0, 10, 0xc021, 1, 5, "0206000a0000 0408c02500000064 0702 0802 0304c023 0d0306 1104064e 1202 0903ff");
    add(14, 1, 10, 0xc021, 4, 5, "0408c02500000064 0702 0304c023 0d0306 1104064e 1202 0903ff");
    CHECK(row(14, "Link quality (LQR)", "yes", "-", "Refused, by server: not supported")); CHECK(row(14, "Callback (CBCP)", "CBCP", "-", "Refused, by server: callback is off"));
    CHECK(row(14, "Multilink (MRRU)", "1614", "-", "Refused, by server: multilink is off")); CHECK(row(14, "Option 9", "1 octets", "-", "Refused, by server: not supported"));
    CHECK(row(14, "PFC", "yes", "-", "Refused, by server: turned off")); CHECK(row(14, "ACFC", "yes", "-", "No answer")); CHECK(row(14, "Login of the server", "PAP", "-", "Refused, by server: not supported"));
    add(14, 0, 10, 0xc021, 1, 6, "0206000a0000 0802"); add(14, 1, 10, 0xc021, 2, 6, "0206000a0000 0802"); CHECK(row(14, "ACFC", "yes", "-", "Granted, to client only"));
    CHECK(row(14, "ACCM", "000a0000", "-", "Granted, 000a0000 to client only"));
    add(14, 1, 10, 0xc021, 1, 7, "0802"); add(14, 0, 10, 0xc021, 4, 7, "0802"); CHECK(row(14, "ACFC", "yes", "yes", "Granted, to client only; from client refused by client"));
    /* DNS and WINS refused; header compression in the older form, one way */
    add(14, 0, 11, 0x8021, 1, 1, "0204002d 030600000000 810600000000 820600000000 830600000000 840600000000");
    add(14, 1, 12, 0x8021, 4, 1, "810600000000 820600000000 830600000000 840600000000");
    CHECK(row(14, "DNS 1", "0.0.0.0", "-", "Refused, by server: none set") && row(14, "WINS 1, 2", "0.0.0.0", "-", "Refused, by server: none set")); CHECK(row(14, "Client IP", "0.0.0.0", "-", "No answer"));
    add(14, 0, 13, 0x8021, 1, 2, "0204002d 030600000000"); add(14, 1, 14, 0x8021, 3, 2, "03060a404002");
    add(14, 0, 15, 0x8021, 1, 3, "0204002d 03060a404002"); add(14, 1, 16, 0x8021, 2, 3, "0204002d 03060a404002");
    CHECK(row(14, "Client IP", "0.0.0.0", "-", "Changed, 10.64.64.2")); CHECK(row(14, "DNS 2", "0.0.0.0", "-", "Refused, by server: none set"));
    CHECK(row(14, "VJ header compression", "16", "-", "Granted, to client only"));
    /* a WINS server that is set, given with a Nak: the two rows part */
    add(14, 0, 16, 0x8021, 1, 4, "820600000000"); add(14, 1, 16, 0x8021, 3, 4, "8206c0000207");
    add(14, 0, 16, 0x8021, 1, 5, "0204002d 03060a404002 8206c0000207"); add(14, 1, 16, 0x8021, 2, 5, "0204002d 03060a404002 8206c0000207");
    CHECK(row(14, "WINS 1", "0.0.0.0", "-", "Changed, 192.0.2.7") && row(14, "WINS 2", "0.0.0.0", "-", "Refused, by server: none set"));
    /* the client does not know the compression protocol, and asks for others that the server does not */
    add(14, 1, 17, 0x80fd, 1, 1, "120601000041 1a047800"); add(14, 0, 18, 0xc021, 8, 9, "80fd");
    CHECK(row(14, "MPPE", "-", "128 stateless", "Refused, by client: CCP not supported") && row(14, "Deflate", "-", "32768", "Refused, by client: CCP not supported"));
    add(14, 0, 19, 0x8057, 1, 1, "010a0000000000000001"); CHECK(row(14, "IPv6 (IPv6CP)", "yes", "-", "No answer"));
    add(14, 1, 19, 0xc021, 8, 10, "8057 0101 000e"); add(14, 1, 19, 0xc021, 8, 11, "802b 0101 000e");
    CHECK(row(14, "IPv6 (IPv6CP)", "yes", "-", "Refused, by server: not supported") && row(14, "Protocol 802b", "yes", "-", "Refused, by server: not supported"));
    /* of what the client says of itself the version alone; the computer's name stays out */
    add(14, 0, 20, 0xc021, 12, 2, "00000000 4d53524153 2d30 2d484f4d455043"); CHECK(row(14, "ACCM", "000a0000", "-", "Granted, 000a0000 to client only") && !strstr(h, "HOMEPC") && !strstr(h, "Client software"));
    add(14, 0, 20, 0xc021, 12, 3, "00000000 4d535241535635 2e3130"); CHECK(row(14, "Client software", "MSRASV5.10", "-", "Info"));
    CHECK(strstr(h, "Identification MSRASV5.10\n") && strstr(h, "Identification Text 14 octets\n"));
    /* the refusal stands under the protocol that it is about, and in its filter */
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 14, PPPLOG_CCP, h, sizeof h) > 0 && strstr(h, "<b class=rej>Protocol-Reject</b> CCP</td><td></td></tr>"));
    CHECK(strstr(h, "CCP, compression") && !strstr(h, "LCP, link") && strstr(h, "2 of ") && strstr(h, "<details class=adv open><summary>All messages"));
    /* compressors: one is taken, the others are not; none with encryption */
    add(14, 1, 21, 0xc021, 1, 9, "0305c22381"); add(14, 0, 21, 0xc021, 2, 9, "0305c22381");
    add(14, 0, 21, 0x80fd, 1, 1, "1a047800 18047800 15032f 1206000000e1"); add(14, 1, 21, 0x80fd, 4, 1, "1a047800 18047800 15032f");
    CHECK(row(14, "Deflate draft", "32768", "-", "Refused, by server: not with encryption") && row(14, "BSD Compress", "yes", "-", "Refused, by server: not supported"));
    add(14, 0, 21, 0x80fd, 1, 2, "1206000000e1"); add(14, 1, 21, 0x80fd, 3, 2, "120600000041"); add(14, 0, 21, 0x80fd, 1, 3, "120600000041"); add(14, 1, 21, 0x80fd, 2, 3, "120600000041");
    CHECK(row(14, "MPPE", "128/56/40 stateful", "128 stateless", "Changed, 128 stateful to client only; from client refused by client: CCP not supported"));
    CHECK(row(14, "MPPC", "yes", "yes", "Granted, to client only; from client refused by client: CCP not supported"));
}
/* the link numbers of BAP, and the line that came by a request */
static void test_bandwidth(void)
{
    static const char *const both = "Bandwidth (BAP)", *const four = "link number 4", *const one = "link number 1";
    ppp_config_t c;
    status_t *t = &line[0].status;
    st_call_t e;

    begin(&c); t->calls_total = 13; line[0].in_call = 1;
    add(14, 0, 1, 0xc021, 1, 1, "17040004"); CHECK(row(14, both, four, "-", "No answer"));
    add(14, 1, 2, 0xc021, 2, 1, "17040004"); add(14, 1, 3, 0xc021, 1, 1, "17040001"); add(14, 0, 4, 0xc021, 2, 1, "17040001");
    CHECK(row(14, both, four, one, "Granted"));
    /* a second line that the client did not ask for, a request that is refused, and one that is granted */
    line[0].with_call = 3; CHECK(row(14, both, four, one, "Granted"));
    add(14, 0, 5, 0xc02d, 3, 1, "0105003804"); add(14, 1, 6, 0xc02d, 4, 1, "01"); CHECK(row(14, both, four, one, "Granted"));
    add(14, 0, 7, 0xc02d, 3, 2, "0105003804"); add(14, 1, 8, 0xc02d, 4, 2, "00"); CHECK(row(14, both, four, one, "Granted, line 2 added"));
    line[0].with_call = 0; CHECK(row(14, both, four, one, "Granted"));
    /* the same from the call log */
    memset(&e, 0, sizeof e); e.ml_line = 2; line[0].in_call = 0; status_add_call(t, &e); CHECK_EQ_I(t->calls_total, 14);
    CHECK(row(14, both, four, one, "Granted, line 2 added"));
    add(14, 0, 9, 0xc02d, 5, 3, "05040002"); add(14, 1, 9, 0xc02d, 6, 3, "00"); CHECK(row(14, both, four, one, "Granted, line 2 added"));
}

/* the row of the MRRU, in the logs of both lines */
static void test_mrru(void)
{
    static const struct { const char *client, *server, *asked[2], *note; } T[] = {
        { "1104064e", "1104064e", { "1614", "1614" }, "Granted, packets up to 1614" },
        { "110405dc", "1104064e", { "1500", "1614" }, "Granted, packets up to 1500 to client, 1614 from client" } };
    ppp_config_t c;
    unsigned i;
    int p;
    for (i = 0; i < 2; i++) {
        const uint32_t call = 500 + i;
        begin(&c);
        for (p = 0; p < 2; p++) {
            char want[200];
            add_port = p; line[p].status.calls_total = call - 1; line[p].in_call = 1; line[p].with_call = call;
            add(call, 0, 1, 0xc021, 1, 1, T[i].client); add(call, 1, 2, 0xc021, 2, 1, T[i].client);
            add(call, 1, 2, 0xc021, 1, 1, T[i].server); add(call, 0, 3, 0xc021, 2, 1, T[i].server);
            snprintf(want, sizeof want, "\n%-23s %-23s %-23s %s\n", "Multilink (MRRU)", T[i].asked[0], T[i].asked[1], T[i].note);
            CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, p + 1, call, 0, h, sizeof h) > 0 && strstr(h, want));
        }
        add_port = 0;
    }
}

/* a negotiation as it was recorded: the client asks for encryption and compression at once and tells its version */
static void version_client(uint32_t call)
{
    add(call, 1, 10, 0xc021, 1, 1, "020600000000 0305c22381 0506cfe499de 0702 0802"); add(call, 0, 20, 0xc021, 1, 0, "020600000000 050620317174 0702 0802 0d0306");
    add(call, 1, 20, 0xc021, 4, 0, "0d0306"); add(call, 0, 30, 0xc021, 1, 1, "020600000000 050620317174 0702 0802"); add(call, 1, 30, 0xc021, 2, 1, "020600000000 050620317174 0702 0802");
    add(call, 1, 3010, 0xc021, 1, 1, "020600000000 0305c22381 0506cfe499de 0702 0802"); add(call, 0, 3020, 0xc021, 2, 1, "020600000000 0305c22381 0506cfe499de 0702 0802");
    add(call, 1, 3020, 0xc223, 1, 1, "00"); add(call, 0, 3020, 0xc021, 12, 2, "20317174 4d535241535635 2e3130"); add(call, 0, 3020, 0xc021, 12, 3, "20317174 4d53524153 2d30 2d484f4d455043");
    add(call, 0, 3020, 0xc223, 2, 1, "00"); add(call, 1, 3020, 0xc223, 3, 1, "00"); add(call, 1, 3020, 0x8021, 1, 1, "0306c0000201"); add(call, 1, 3020, 0x80fd, 1, 1, "120601000040");
    add(call, 0, 3020, 0x80fd, 1, 4, "1206000000e1"); add(call, 1, 3020, 0x80fd, 3, 4, "120600000041"); add(call, 1, 3020, 0x80fd, 1, 2, "120600000041");
    add(call, 0, 3030, 0x8021, 1, 5, "0206002d0f01 030600000000 810600000000 820600000000 830600000000 840600000000");
    add(call, 1, 3030, 0x8021, 4, 5, "0206002d0f01 820600000000 830600000000 840600000000"); add(call, 0, 3030, 0x8021, 2, 1, "0306c0000201");
    add(call, 0, 3030, 0x80fd, 3, 1, "120600000040"); add(call, 0, 3030, 0x80fd, 1, 6, "120600000041"); add(call, 1, 3030, 0x80fd, 2, 6, "120600000041"); add(call, 0, 3030, 0x80fd, 2, 2, "120600000041");
    add(call, 0, 3030, 0x8021, 1, 7, "030600000000 810600000000"); add(call, 1, 3030, 0x8021, 3, 7, "0306c0000202 8106c0000201");
    add(call, 0, 3030, 0x8021, 1, 8, "0306c0000202 8106c0000201"); add(call, 1, 3030, 0x8021, 2, 8, "0306c0000202 8106c0000201");
}
static void test_version(void)
{
    ppp_config_t c; st_call_t e; begin(&c); line[0].status.calls_total = 19; version_client(20);
    CHECK(row(20, "MTU (MRU)", "-", "-", "Not asked, 1500 by default")); CHECK(row(20, "ACCM", "0", "0", "Granted, none escaped")); CHECK(row(20, "Magic", "yes", "yes", "Granted"));
    CHECK(row(20, "PFC, ACFC", "yes", "yes", "Granted, both ways")); CHECK(row(20, "Callback (CBCP)", "CBCP", "-", "Refused, by server: callback is off"));
    CHECK(row(20, "Client software", "MSRASV5.10", "-", "Info")); CHECK(row(20, "Method", "-", "MS-CHAP v2", "Granted, user guest accepted"));
    CHECK(row(20, "Client IP", "0.0.0.0", "-", "Changed, 192.0.2.2")); CHECK(row(20, "Server IP", "-", "192.0.2.1", "Granted")); CHECK(row(20, "DNS 1", "0.0.0.0", "-", "Changed, 192.0.2.1"));
    CHECK(row(20, "DNS 2", "0.0.0.0", "-", "Refused, by server: none set")); CHECK(row(20, "VJ header compression", "16", "-", "Refused, by server: turned off"));
    CHECK(row(20, "MPPE", "128/56/40 stateful", "128 stateless", "Changed, 128 stateful")); CHECK(row(20, "MPPC", "yes", "yes", "Granted, both ways"));
    CHECK(!strstr(h, "HOMEPC")); savetext("version.txt");
    /* the same on a call that the server placed, during the call and after it */
    line[0].originate = 1; CHECK(row(20, "Callback (CBCP)", "CBCP", "-", "Refused, by server: the server called"));
    memset(&e, 0, sizeof e); e.outgoing = 1; status_add_call(&line[0].status, &e); line[0].in_call = line[0].originate = 0;
    CHECK(row(20, "Callback (CBCP)", "CBCP", "-", "Refused, by server: the server called"));
}

/* a past call keeps its table, its figures and its user; the status page shows it until the next call */
static void test_past(void)
{
    ppp_config_t c; ppp_t *p; st_call_t e; int i; ppplog_sum_t f; char user[PPP_NAME_MAX + 1];
    ppplog_init(NULL); p = begin(&c); line[0].status.calls_total = 11;
    p->cnt.ip_up_ms = 3030; p->b->cnt.tx_ip = 4611; p->b->cnt.rx_ip = 3790; p->rx.bad_fcs = 2; p->b->cnt.comp_tx_resets = 1; p->b->cnt.comp_rx_errors = 3;
    exchange(11); version_client(12);
    PAGE(0); CHECK(strstr(h, "<h2>Options<a href=\"/ppp/log?port=1&amp;call=12\">All messages</a></h2>") && strstr(h, "user guest accepted") && !strstr(h, "Last call"));
    memset(&e, 0, sizeof e); e.start_time = 1798554066u; e.duration_s = 262; e.end = ST_END_CALLER_HANGUP;
    ppp_lower_down(p); status_add_call(&line[0].status, &e); line[0].in_call = 0; ppppage_ended(0);
    /* the line's figures and names are an other call's from now on */
    memset(p, 0, sizeof *p);
    PAGE(0); save("ended.html");
    CHECK(strstr(h, "<h2><span>Last call, ended 14:25:28 UTC, guest, up after 3.0 s</span><a href=\"/ppp/log?port=1&amp;call=12\">All messages</a></h2>") != NULL);
    CHECK(strstr(h, "user guest accepted") && strstr(h, "<th>IP packets to client</th><td>4611</td><th>IP packets from client</th><td>3790</td>") && strstr(h, "<th>Bad frames</th><td>2</td>"));
    CHECK(strstr(h, "1 by client, 3 by server") && strstr(h, "<th>Duration</th><td>04:22</td>") && strstr(h, "<th>End</th><td>client hung up</td>") && !strstr(h, "<h2>Counters"));
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, 0, h, sizeof h) > 0 && strstr(h, "Line 1, call 12, guest, 2026-12-29 14:21:06 UTC, up after 3.0 s") && strstr(h, "4611")); save("past.html");
    CHECK(strstr(h, "call=11\">&lsaquo; Call 11</a>") && !strstr(h, "&rsaquo;</a>")); CHECK(strstr(h, "<details class=adv><summary>All messages (28)</summary>") != NULL);
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 11, 0, h, sizeof h) > 0 && strstr(h, "call=12\">Call 12 &rsaquo;</a>") && !strstr(h, "&lsaquo;"));
    /* a later call without PPP: the last one with it stays; another day has its date */
    e.start_time += 86400u; status_add_call(&line[0].status, &e); ppppage_ended(0); line[0].clock = e.start_time + 300u;
    PAGE(0); CHECK(strstr(h, "Last call with PPP, ended 2026-12-29 14:25:28 UTC, guest") != NULL);
    /* a login that was not accepted leaves no name */
    p = begin(&c); line[0].status = (status_t){ .calls_total = 20 }; p->auth_ok = 0; p->cnt.auth_result = 2; exchange(21); ppp_lower_down(p); status_add_call(&line[0].status, &e); line[0].in_call = 0; ppppage_ended(0);
    CHECK(ppplog_sum(0, 21, user) != NULL); CHECK(!user[0]); PAGE(0); CHECK(!strstr(h, "guest") && strstr(h, "Last call, ended"));
    CHECK(status_render_calls((const status_t *const[STATUS_PORTS]){ &line[0].status, NULL, NULL }, h, sizeof h) > 0);
    /* the name is no message, and a log that lost some says so */
    memset(&f, 0, sizeof f);
    for (i = 0; i < 400; i++) add(22, 1, 5, 0x8021, 1, 1, "0306c0000201");
    ppplog_end(0, 22, &f, "alice"); { size_t at = 0; ppplog_line_t l; unsigned n = 0; while (ppplog_next(0, 22, &at, &l)) n++; CHECK_EQ_I(n, ppplog_count(0, 22)->lines); }
    CHECK(ppplog_sum(0, 22, user) != NULL && !strcmp(user, "alice"));
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 22, 0, h, sizeof h) > 0 && strstr(h, "Messages were lost for want of memory: values may be missing."));
}

/* ---- a callback: call 9 on line 2 agrees on it, call 10 is it ---- */

/* the link and the login of both calls; the client refuses multilink in the first form of its answer */
static void back_link(uint32_t call, int asks)
{
    add(call, 1, 10, 0xc021, 1, 1, "020600000000 0305c22381 0506 55667788 0702 0802 110405dc 130903 0a0b0c0d0e0f");
    add(call, 0, 200, 0xc021, 4, 1, "110405dc");
    add(call, 1, 201, 0xc021, 1, 2, "020600000000 0305c22381 0506 55667788 0702 0802"); add(call, 0, 390, 0xc021, 2, 2, "020600000000 0305c22381 0506 55667788 0702 0802");
    add(call, 0, 391, 0xc021, 1, 1, asks ? "020600000000 0506 11223344 0702 0802 0d0306" : "020600000000 0506 11223344 0702 0802");
    add(call, 1, 392, 0xc021, 2, 1, asks ? "020600000000 0506 11223344 0702 0802 0d0306" : "020600000000 0506 11223344 0702 0802");
    add(call, 1, 393, 0xc223, 1, 1, "00"); add(call, 0, 600, 0xc223, 2, 1, "00"); add(call, 1, 602, 0xc223, 3, 1, "00");
}
/* the client's answer to the offer of CBCP, and its Ack */
static void back_cbcp(uint32_t call, const char *answer)
{
    add(call, 1, 603, 0xc029, 1, 1, "0102 0205000100 030300"); add(call, 0, 820, 0xc029, 2, 1, answer); add(call, 1, 821, 0xc029, 3, 1, answer);
    add(call, 0, 1010, 0xc021, 5, 3, ""); add(call, 1, 1011, 0xc021, 6, 3, "");
}
static st_call_t *kept_call(uint32_t number)
{
    status_t *t = &line[1].status; st_call_t e;
    memset(&e, 0, sizeof e); e.start_time = 1798554066u + 60u * number; e.duration_s = 12; e.end = ST_END_PPP_CLOSED; e.tel_result = ST_TEL_ANSWERED;
    t->calls_total = number - 1; status_add_call(t, &e);
    return &t->calls[(t->call_next + STATUS_MAX_CALLS - 1) % STATUS_MAX_CALLS];
}
/* call 9 with that answer and end, on a line whose number is 202 */
static st_call_t *first_call(const char *answer, int state, int why)
{
    st_call_t *c; ppplog_sum_t f;
    memset(line, 0, sizeof line); memset(cb, 0, sizeof cb); memset(&f, 0, sizeof f); ppplog_init(NULL); add_port = 1;
    back_link(9, 1); back_cbcp(9, answer); ppplog_end(1, 9, &f, "cbtest");
    c = kept_call(9); strcpy(c->back_user, "cbtest"); c->back_state = (uint8_t)state; c->back_why = (uint8_t)why; c->back_line = 2;
    return c;
}
static st_call_t *second_call(int result, int try)
{
    st_call_t *c = kept_call(10); ppplog_sum_t f;
    memset(&f, 0, sizeof f); f.up_ms = 1400;
    c->outgoing = 1; c->source = ST_SRC_CALLBACK; c->tel_result = result; c->back_try = try; c->link_port = 2; c->link_call = 9;
    strcpy(c->dialed, "202"); strcpy(c->back_user, "cbtest");
    line[1].status.calls[0].link_port = 2; line[1].status.calls[0].link_call = 10;
    if (result != ST_TEL_ANSWERED) return c;
    back_link(10, 0); add(10, 1, 603, 0x8021, 1, 1, "0306c0000201"); ppplog_end(1, 10, &f, "cbtest");
    return c;
}
/* the callback row of a call of line 2, in the file and in the page */
static void back_is(int at, uint32_t call, const char *asked, const char *file, const char *page)
{
    char want[400]; const char *got;
    snprintf(want, sizeof want, "\n%-23s %-23s %-23s %s\n", "Callback (CBCP)", asked, "-", file);
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 2, call, 0, h, sizeof h) > 0);
    CHECK(strstr(h, want) != NULL); if (!strstr(h, want)) printf("    line %d, no %s%.1600s\n", at, want, h);
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 2, call, 0, h, sizeof h) > 0);
    CHECK(strstr(h, page) != NULL); if (!strstr(h, page)) { got = strstr(h, "Callback (CBCP)"); printf("    line %d, no %s\n    in %.400s\n", at, page, got ? got : ""); }
}
static const char *result_of(const char *label)
{
    static char t[300]; const char *q; size_t n;
    if (ppppage_render(NULL, HTTPD_PPP_TEXT, 1, 14, 0, h, sizeof h) <= 0 || !(q = strstr(h, label))) return "none";
    q += 72; n = strcspn(q, "\n"); if (n >= sizeof t) n = sizeof t - 1;
    memcpy(t, q, n); t[n] = 0; return t;
}
#define RESULT(label, want) do { const char *got_ = result_of(label); CHECK(!strcmp(got_, want)); if (strcmp(got_, want)) printf("    line %d: %s\n", __LINE__, got_); } while (0)
#define BACK(call, asked, file, page) back_is(__LINE__, call, asked, file, page)
#define SET_BY_SERVER "030305"

static void test_callback_log(void)
{
    static const struct { int state, why; const char *result, *says; } T[] = {
        { ST_BACK_GIVEN_UP, ST_WHY_NO_ANSWER, "Granted", "callback given up: no answer after 3 tries" }, { ST_BACK_GIVEN_UP, ST_WHY_BUSY, "Granted", "callback given up: line in use, 3 tries" },
        { ST_BACK_GIVEN_UP, ST_WHY_STAYED, "Granted", "callback given up: the client did not hang up" }, { ST_BACK_GIVEN_UP, ST_WHY_TURNED_OFF, "Granted", "callback given up: callback was turned off" },
        { ST_BACK_GIVEN_UP, ST_WHY_CANCELLED, "Granted", "callback given up: cancelled here" }, { ST_BACK_GIVEN_UP, ST_WHY_ENDED_HERE, "Granted", "callback given up: call ended here" },
        { ST_BACK_GIVEN_UP, ST_WHY_FAULT, "Granted", "callback given up: line fault" }, { ST_BACK_GIVEN_UP, ST_WHY_CALLING_OFF, "Granted", "callback given up: Calling is off" },
        { ST_BACK_REFUSED, ST_WHY_CLIENT, "Refused", "callback refused: the client did not agree to it" }, { ST_BACK_REFUSED, ST_WHY_MANY, "Refused", "callback refused: 5 in ten minutes reached" },
        { ST_BACK_REFUSED, ST_WHY_NUMBER, "Refused", "callback refused: not the number of line 2" }, { ST_BACK_REFUSED, ST_WHY_NO_RING, "Refused", "callback refused: line 2 cannot ring" },
        { ST_BACK_UNUSED, ST_WHY_DECLINED, "Granted", "no callback: the client declined" }, { ST_BACK_UNUSED, ST_WHY_CALLING_OFF, "Granted", "no callback: Calling is off" } };
    static const int lost[] = { ST_WHY_OTHER_USER, ST_WHY_LOGIN, ST_WHY_NO_PPP, ST_WHY_FAULT, ST_WHY_ENDED_HERE, ST_WHY_NO_MODEM };
    static const char *const failed[] = { "another user logged in", "login refused", "PPP did not come up", "line fault", "call ended here", "no connection with a modem" };
    char file[300], page[300], user[] = "a<b&c";
    st_call_t *c, e; size_t i;

    /* agreed; the callback comes later. The packets have no number, the line below the Ack has */
    first_call(SET_BY_SERVER, ST_BACK_AGREED, 0);
    cb[1].state = ST_BACK_WAITING; cb[1].first = 9; cb[1].line = 2; strcpy(cb[1].line_number, "202");
    BACK(9, "CBCP", "Granted, calls 202, the line's number", "<span class=\"b ack\">Granted</span> calls 202, the line&#39;s number</td>");
    CHECK(strstr(h, "Number set by the server, Delay <b>5 s</b></td></tr>\n<tr class=d><td></td><td></td><td>calls 202, the line&#39;s number</td></tr>") != NULL);
    /* only the Ack has the line */
    { const char *m = strstr(h, "id=messages"); CHECK(m && (m = strstr(m, "calls 202")) != NULL && !strstr(m + 1, "calls 202")); }
    CHECK(strstr(h, "1 Not used</span>") != NULL && strstr(h, "<span class=\"b no\">Not used</span> no multilink</td>") != NULL);
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 2, 9, 0, h, sizeof h) > 0 && strstr(h, "1 Not used") && strstr(h, "Not used, no multilink\n") && strstr(h, "Delay 5 s\n                                              calls 202, the line's number\n"));
    CHECK(strstr(h, "PPP log, Line 2, call 9, cbtest, ") != NULL);
    /* a number from RADIUS, an ID, and one from the client; nothing of them is a tag */
    cb[1].source = ST_BACKSRC_RADIUS; strcpy(cb[1].number, "5550177"); BACK(9, "CBCP", "Granted, calls 5550177, RADIUS", "calls 5550177, RADIUS</td>");
    cb[1].is_id = 1; strcpy(cb[1].number, "<b>&\xff"); BACK(9, "CBCP", "Granted, calls ID <b>&?, RADIUS", "calls ID &lt;b&gt;&amp;?, RADIUS</td>");
    cb[1].is_id = 0; cb[1].source = ST_BACKSRC_CLIENT; strcpy(cb[1].number, "555-0102"); BACK(9, "CBCP", "Granted, calls 555-0102, the client's number", "calls 555-0102, the client&#39;s number</td>");
    /* a number in the packets stands there, and is known without the line's last callback too */
    first_call("020d050135 35352d30313032 00", ST_BACK_AGREED, 0);
    BACK(9, "CBCP", "Granted, calls 555-0102, the client's number", "Client's number <b>555-0102</b>, Delay <b>5 s</b></td></tr>\n<tr class=g>");
    /* nothing is known of the number */
    first_call(SET_BY_SERVER, ST_BACK_AGREED, 0); cb[1].state = ST_BACK_UP; cb[1].first = 3; strcpy(cb[1].line_number, "777");
    BACK(9, "CBCP", "Granted", "Granted</span> </td>"); CHECK(!strstr(h, "calls 777") && !strstr(h, "<td>calls "));

    /* the callback has a log: each names the other */
    c = second_call(ST_TEL_ANSWERED, 1);
    BACK(9, "CBCP", "Granted, calls 202, the line's number; called back in call 10", "; called back in <a href=\"/ppp/log?port=2&amp;call=10\">call 10</a></td>"); save("callback-first.html");
    BACK(10, "-", "Info, callback agreed in call 9", "<span class=\"b no\">Info</span> callback agreed in <a href=\"/ppp/log?port=2&amp;call=9\">call 9</a></td>"); save("callback-second.html");
    CHECK(strstr(h, "Line 2, call 10, callback to cbtest, 20") != NULL);
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 2, 9, 0, h, sizeof h) > 0); savetext("callback-first.txt");
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 2, 10, 0, h, sizeof h) > 0 && strstr(h, "PPP log, Line 2, call 10, callback to cbtest, 20")); savetext("callback-second.txt");
    CHECK(!strstr(h, "calls 202"));
    c->tel_result = ST_TEL_IDLE; BACK(9, "CBCP", "Granted, calls 202, the line's number; called back in call 10", "; called back in <a href"); c->tel_result = ST_TEL_ANSWERED;
    /* it came to nothing after the answer */
    for (i = 0; i < sizeof lost / sizeof *lost; i++) {
        c->back_state = ST_BACK_FAILED; c->back_why = (uint8_t)lost[i]; c->back_line = 2;
        snprintf(file, sizeof file, "Granted, calls 202, the line's number; called back in call 10; callback failed: %s", failed[i]);
        snprintf(page, sizeof page, "call 10</a>; callback failed: %s</td>", failed[i]); BACK(9, "CBCP", file, page);
    }
    /* names as tags, and a long one */
    strcpy(c->back_user, user); CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 2, 10, 0, h, sizeof h) > 0 && strstr(h, "callback to a&lt;b&amp;c, ") && !strstr(h, user));
    memset(c->back_user, 'c', STATUS_DIALED_MAX); c->back_user[STATUS_DIALED_MAX] = 0;
    { ppplog_sum_t f; char longer[STATUS_DIALED_MAX + 9]; memset(&f, 0, sizeof f); memset(longer, 'c', sizeof longer - 1); longer[sizeof longer - 1] = 0; ppplog_init(NULL); back_link(10, 0); ppplog_end(1, 10, &f, longer);
      snprintf(page, sizeof page, "callback to %s, ", longer); CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 2, 10, 0, h, sizeof h) > 0 && strstr(h, page)); }
    /* the first call's log is gone: its number without a link */
    CHECK(strstr(h, "Info</span> callback agreed in call 9</td>") != NULL);
    /* the client asks for a callback in the callback */
    add(10, 0, 700, 0xc021, 1, 7, "0d0306"); add(10, 1, 701, 0xc021, 4, 7, "0d0306");
    BACK(10, "CBCP", "Refused, by server; callback agreed in call 9", "by server; callback agreed in call 9</td>");
    /* the call has left the call log: nothing is guessed */
    line[1].status.n_calls = 0; CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 2, 10, 0, h, sizeof h) > 0 && !strstr(h, "callback to") && !strstr(h, "agreed in"));

    /* a try without an answer, which has no log */
    first_call(SET_BY_SERVER, ST_BACK_AGREED, 0); second_call(ST_TEL_NO_ANSWER, 2);
    BACK(9, "CBCP", "Granted, calls 202, the line's number; no answer in call 10, try 2 of 3", "; no answer in call 10, try 2 of 3</td>");
    line[1].status.calls[0].back_state = ST_BACK_GIVEN_UP; line[1].status.calls[0].back_why = ST_WHY_NO_ANSWER;
    BACK(9, "CBCP", "Granted, calls 202, the line's number; callback given up: no answer after 3 tries", "number; callback given up: no answer after 3 tries</td>");
    /* every end of the first call's part */
    for (i = 0; i < sizeof T / sizeof *T; i++) {
        first_call(T[i].why == ST_WHY_DECLINED ? "0102" : SET_BY_SERVER, T[i].state, T[i].why);
        snprintf(file, sizeof file, "%s, %s", T[i].result, T[i].says); snprintf(page, sizeof page, "</span> %s</td>", T[i].says); BACK(9, "CBCP", file, page);
        CHECK(!strstr(h, "calls 777") && !strstr(h, "<td>calls "));
    }
    /* no callback chosen, by a client whose user may not have one or may */
    first_call("0102", 0, 0); BACK(9, "CBCP", "Granted, no callback", "Granted</span> no callback</td>");
    CHECK(!strstr(h, "<tr class=d><td></td><td></td><td>calls"));
    /* a client that did not ask, for a user who must be called back */
    first_call(SET_BY_SERVER, ST_BACK_AGREED, 0); ppplog_init(NULL); back_link(9, 0);
    cb[1].state = ST_BACK_WAITING; cb[1].first = 9; strcpy(cb[1].line_number, "202");
    BACK(9, "-", "Info, calls 202, the line's number", "Info</span> calls 202, the line&#39;s number</td>");

    /* the callback was on line 1, whose calls have numbers of their own */
    first_call("020d050135 35352d30313032 00", ST_BACK_AGREED, 0); line[1].status.calls[0].back_line = 1; line[1].status.calls[0].link_port = 1; line[1].status.calls[0].link_call = 4;
    c = second_call(ST_TEL_ANSWERED, 1); e = *c; line[0].status.calls_total = 3; status_add_call(&line[0].status, &e); line[1].status.calls[0].link_port = 1; line[1].status.calls[0].link_call = 4;
    add_port = 0; back_link(4, 0); add_port = 1; line[1].status.calls_total = 9;
    BACK(9, "CBCP", "Granted, calls 555-0102 on line 1, the client's number; called back in line 1, call 4", "called back in <a href=\"/ppp/log?port=1&amp;call=4\">line 1, call 4</a></td>");
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 4, 0, h, sizeof h) > 0 && strstr(h, "Line 1, call 4, callback to cbtest") && strstr(h, "callback agreed in <a href=\"/ppp/log?port=2&amp;call=9\">line 2, call 9</a></td>"));

    /* both while they are under way */
    first_call(SET_BY_SERVER, 0, 0); line[1].status = (status_t){ .calls_total = 8 }; line[1].in_call = 1; line[1].back_state = ST_BACK_AGREED;
    cb[1].state = ST_BACK_AGREED; cb[1].first = 9; strcpy(cb[1].line_number, "202");
    BACK(9, "CBCP", "Granted, calls 202, the line's number", "calls 202, the line&#39;s number</td>");
    first_call(SET_BY_SERVER, ST_BACK_AGREED, 0); line[1].status.calls[0].link_port = 2; line[1].status.calls[0].link_call = 10; back_link(10, 0);
    line[1].in_call = 1; line[1].back_try = 1; line[1].link_port = 2; line[1].link_call = 9; strcpy(line[1].back_user, "cbtest");
    BACK(10, "-", "Info, callback agreed in call 9", "callback agreed in <a href"); CHECK(strstr(h, "Line 2, call 10, callback to cbtest") != NULL);
    BACK(9, "CBCP", "Granted, called back in call 10", "Granted</span> called back in <a href");
    memset(line, 0, sizeof line); memset(cb, 0, sizeof cb); ppplog_init(NULL); add_port = 0;
}

/* Short sequence: asked for after the client's Nak, and left out with multilink */
static void test_not_used(void)
{
    ppp_config_t c; begin(&c); line[0].status.calls_total = 13; ppplog_init(NULL);
    add(14, 1, 1, 0xc021, 1, 1, "110405dc 130903 0a0b0c0d0e0f"); add(14, 0, 2, 0xc021, 3, 1, "110405dc 1202"); add(14, 1, 3, 0xc021, 1, 2, "110405dc 1202 130903 0a0b0c0d0e0f");
    add(14, 0, 4, 0xc021, 4, 2, "110405dc"); add(14, 1, 5, 0xc021, 1, 3, "0702"); add(14, 0, 6, 0xc021, 2, 3, "0702");
    CHECK(row(14, "Multilink (MRRU)", "-", "1500", "Refused, by client")); CHECK(row(14, "Short sequence", "-", "yes", "Not used, no multilink")); CHECK(row(14, "Endpoint", "-", "6 octets", "Not used, no multilink"));
    CHECK(strstr(h, "2 Not used") != NULL);
    /* with multilink there is another reason, which the log does not have */
    add(14, 1, 7, 0xc021, 1, 4, "110405dc 1202"); add(14, 0, 8, 0xc021, 2, 4, "110405dc 1202"); CHECK(row(14, "Endpoint", "-", "6 octets", "Not used"));
}

/* the client ends CCP, or says nothing; and the sizes of multilink */
static void test_ended(void)
{
    static const struct { int code; const char *says; } T[] = { { 5, "Refused, by client: ended CCP" }, { 6, "Refused, by client: ended CCP" }, { 0, "No answer" } };
    ppp_config_t c; size_t i;
    begin(&c); line[0].status.calls_total = 13;
    for (i = 0; i < 3; i++) {
        ppplog_init(NULL);
        if (T[i].code == 6) { add(14, 0, 1, 0x80fd, 5, 9, ""); add(14, 1, 2, 0x80fd, 6, 9, ""); }
        add(14, 1, 10, 0x80fd, 1, 1, "18047800"); if (T[i].code) add(14, 0, 20, 0x80fd, T[i].code, 1, "");
        RESULT("Deflate draft", T[i].says);
        /* asked again and answered with nothing: it is still the client that ended CCP */
        add(14, 1, 30, 0x80fd, 1, 2, "18047800"); RESULT("Deflate draft", T[i].says);
        add(14, 0, 40, 0x80fd, 2, 2, "18047800"); RESULT("Deflate draft", "Granted, from client only");
    }
    /* the server ended it itself, and the client only confirms */
    ppplog_init(NULL); add(14, 1, 10, 0x80fd, 1, 1, "18047800"); add(14, 1, 20, 0x80fd, 5, 2, ""); add(14, 0, 30, 0x80fd, 6, 2, "");
    RESULT("Deflate draft", "No answer");
    ppplog_init(NULL); add(14, 1, 10, 0xc021, 1, 1, "110405dc"); add(14, 0, 20, 0xc021, 2, 1, "110405dc");
    RESULT("Multilink (MRRU)", "Granted, packets up to 1500 from client only");
    add(14, 0, 30, 0xc021, 1, 1, "1104064e"); add(14, 1, 40, 0xc021, 2, 1, "1104064e");
    RESULT("Multilink (MRRU)", "Granted, packets up to 1614 to client, 1500 from client");
    add(14, 0, 50, 0xc021, 1, 2, "110405dc"); add(14, 1, 60, 0xc021, 2, 2, "110405dc");
    RESULT("Multilink (MRRU)", "Changed, packets up to 1500");
}

/* a client that asks for little, with a server that offers Deflate */
static void small_client(uint32_t call)
{
    add(call, 0, 242, 0xc021, 1, 1, "020600000000 050611223344"); add(call, 1, 242, 0xc021, 1, 1, "020600000000 0305c22381 0506 55667788 0702 0802");
    add(call, 1, 242, 0xc021, 2, 1, "020600000000 050611223344"); add(call, 0, 373, 0xc021, 4, 1, "0702 0802");
    add(call, 1, 373, 0xc021, 1, 2, "020600000000 0305c22381 0506 55667788"); add(call, 0, 494, 0xc021, 2, 2, "020600000000 0305c22381 0506 55667788");
    add(call, 1, 494, 0xc223, 1, 1, "00"); add(call, 0, 632, 0xc223, 2, 1, "00"); add(call, 1, 632, 0xc223, 3, 1, "00");
    add(call, 1, 632, 0x8021, 1, 1, "0306c0000201 0206002d0f01"); add(call, 0, 772, 0x8021, 1, 1, "030600000000"); add(call, 1, 772, 0x8021, 3, 1, "0306c000020a");
    add(call, 0, 774, 0x8021, 4, 1, "0206002d0f01"); add(call, 1, 774, 0x8021, 1, 2, "0306c0000201"); add(call, 0, 891, 0x8021, 1, 2, "0306c000020a");
    add(call, 1, 891, 0x8021, 2, 2, "0306c000020a"); add(call, 0, 893, 0x8021, 2, 2, "0306c0000201");
    add(call, 1, 3632, 0x80fd, 1, 1, "1a044800"); add(call, 0, 4321, 0xc021, 8, 2, "80fd 0101 0008");
}

static void test_log(void)
{
    ppp_config_t c; int i; const char *m;
    st_call_t old; memset(&old, 0, sizeof old);
    ppplog_init(NULL); begin(&c); line[0].status.calls_total = 10; old.start_time = 1798553981u; old.duration_s = 20; status_add_call(&line[0].status, &old);
    exchange(11); exchange(12);
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, 0, h, sizeof h) > 0);
    CHECK(strstr(h, "Line 1, call 12, guest, 20") && strstr(h, "<tr><td>0.212</td><td><b>Request</b> Magic, PFC, ACFC, Callback <b>CBCP</b>, MRRU <b>1614</b>, Endpoint <b>6 octets</b></td><td></td></tr>"));
    CHECK(strstr(h, "<tr><th>DNS 1</th><td><b>0.0.0.0</b></td><td>&ndash;</td><td><span class=\"b nak\">Changed</span> 192.0.2.1</td></tr>") != NULL);
    CHECK(strstr(h, "<tr><th>WINS 1, 2</th><td>&ndash;</td><td>&ndash;</td><td><span class=\"b no\">Not asked</span> </td></tr>") != NULL);
    CHECK(strstr(h, "<tr><td>0.214</td><td></td><td><b>Request</b> ACCM <b>0 </b>(none escaped), Auth <b>MS-CHAP v2</b>") && strstr(h, "Echo requests: 1 sent, 1 answered"));
    CHECK(strstr(h, "25 messages.") != NULL); CHECK(!strstr(h, "Secret") && !strstr(h, "5365637265"));
    CHECK(strstr(h, "href=\"/ppp/log.txt?port=1&amp;call=12\" download=\"ppp-line1-call12.txt\""));
    m = strstr(h, "<main>"); CHECK(m && !strstr(m, "aller") && !strstr(m, " box") && !strstr(m, "PPP server") && !strstr(m, "PPP client"));
    save("log.html");
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, PPPLOG_CCP, h, sizeof h) > 0);
    CHECK(strstr(h, "8 of 25 messages.") && !strstr(h, "IPCP, addresses") && strstr(h, "group=3#messages\" class=sel>CCP"));
    save("log-ccp.html");
    /* an ended call has no user, but its time */
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 11, 0, h, sizeof h) > 0 && strstr(h, "Line 1, call 11, 2026-12-29 14:19:41 UTC") && !strstr(h, "guest"));
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 1, 12, 0, h, sizeof h) > 0);
    CHECK(strstr(h, "\n\n       s  Client                              Server\n\nLCP, link\n   0.212  Request    Magic, PFC, ACFC, Callback CBCP, MRRU 1614, Endpoint 6 octets\n"
                    "   0.214                                      Request    ACCM 0 (none escaped), Auth MS-CHAP v2, Magic, PFC, ACFC\n") != NULL);
    CHECK(!strncmp(h, "PPP log, Line 1, call 12, guest, 20", 35) && !strstr(h, "Secret")); savetext("log.txt");
    small_client(13); CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 13, 0, h, sizeof h) > 0); save("small.html");
    CHECK(strstr(h, "<tr class=d><td></td><td>MTU not sent: <b>1500</b> by default</td><td>MTU not sent: <b>1500</b> by default</td></tr>\n<tr class=g><td colspan=3>CHAP, login") != NULL);
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, PPPLOG_LCP, h, sizeof h) > 0 && strstr(h, "MTU not sent") && !strstr(h, "CHAP, login"));
    CHECK_EQ_I(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 9, 0, h, sizeof h), STATUS_NO_CALL);
    CHECK_EQ_I(ppppage_render(NULL, HTTPD_PPP_LOG, 2, 12, 0, h, sizeof h), STATUS_NO_CALL);
    CHECK_EQ_I(ppppage_render(NULL, HTTPD_PPP_LOG, 0, 12, 0, h, sizeof h), STATUS_NO_CALL);
    CHECK_EQ_I(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, PPPLOG_GROUPS, h, sizeof h), STATUS_NO_CALL);
    PAGE(0); CHECK(strstr(h, "<a href=\"/ppp/log?port=1&amp;call=12\">All messages</a>") != NULL);
    line[0].in_call = 0; line[0].status.calls_total = 11; PAGE(0); CHECK(strstr(h, "<a href=\"/ppp/log?port=1&amp;call=11\">All messages</a>") != NULL);
    /* a log that is full, of the shortest and of the longest lines */
    begin(&c);
    for (i = 0; i < 2000; i++) add(12, i & 1, (uint32_t)i * 1000u, 0x80fd, 14, (uint8_t)i, "");
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, 0, h, sizeof h) > 0); CHECK(strstr(h, "Lines lost here: ") != NULL);
    CHECK(strstr(h, "</html>") != NULL); printf("  short lines: page %d", (int)strlen(h));
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 1, 12, 0, h, sizeof h) > 0); CHECK(!strstr(h, "no room here")); printf(", download %d", (int)strlen(h));
    for (i = 0; i < 400; i++) add(12, 1, 4000000000u, 0x8021, 1, 200, "0206002d0f01 0306ffffffff 8106ffffffff 8306ffffffff 8206ffffffff 8406ffffffff 630301 640301 650301");
    CHECK(ppppage_render(NULL, HTTPD_PPP_LOG, 1, 12, 0, h, sizeof h) > 0 && strstr(h, "</html>")); printf("; long lines: page %d", (int)strlen(h));
    CHECK(ppppage_render(NULL, HTTPD_PPP_TEXT, 1, 12, 0, h, sizeof h) > 0); CHECK(!strstr(h, "no room here")); printf(", download %d of %d octets\n", (int)strlen(h), HTTPD_BODY_MAX);
}

/* a status page to look at; its figures are examples, and the file says so */
static void pages(void)
{
    ppp_config_t c; ppp_t *p = begin(&c); ppp_counters_t *k = &p->cnt, *b = &p->b->cnt;
    ppplog_init(NULL); version_client(12);
    p->uptime_ms = 1452600; line[0].clock = 1798555518u;
    b->tx_ip = 4611; b->rx_ip = 3790; b->vj_tx_slots = b->vj_rx_slots = 0;
    b->mss = 1456; p->rx.bad_fcs = 2; p->rx.aborts = 1; b->comp_tx_resets = 1; b->comp_rx_errors = 3; b->comp_tx_purged = 2; b->comp_rx_dropped = 4;
    b->comp_tx_in = 2913400; b->comp_tx_out = 1387300; b->comp_rx_in = 317600; b->comp_rx_out = 412900;
    p->lcp.again = 1; k->echo_tx = k->echo_rx = 48; k->echo_ms = 182;
    status_side(&line[0].status, &line[1].status); line[0].status.line = ST_LINE_CONNECTED;
    PAGE(0); save("status.html");
}

int main(int argc, char **argv)
{
    const srv_t *both[2] = { &line[0], &line[1] };
    if (argc > 1) dir = argv[1];
    ppppage_init(both, 2); ppplog_init(NULL);
    test_words(); test_counters(); test_links(); test_result(); test_bandwidth(); test_mrru(); test_version(); test_past(); test_log(); test_callback_log(); test_not_used(); test_ended(); pages();
    T_REPORT("test_ppppage");
}
