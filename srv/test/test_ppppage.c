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

static void add(uint32_t call, int out, uint32_t ms, uint16_t proto, uint8_t code, uint8_t id, const char *hex)
{
    uint8_t p[300]; size_t n = 4; unsigned v;
    while (*hex) { if (*hex == ' ') { hex++; continue; } sscanf(hex, "%2x", &v); p[n++] = (uint8_t)v; hex += 2; }
    p[0] = code; p[1] = id; p[2] = 0; p[3] = (uint8_t)n;
    ppplog_add(0, call, out, ms, proto, p, n);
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
    ppp_config_t c; begin(&c); line[0].status.calls_total = 19; version_client(20);
    CHECK(row(20, "MTU (MRU)", "-", "-", "Not asked, 1500 by default")); CHECK(row(20, "ACCM", "0", "0", "Granted, none escaped")); CHECK(row(20, "Magic", "yes", "yes", "Granted"));
    CHECK(row(20, "PFC, ACFC", "yes", "yes", "Granted, both ways")); CHECK(row(20, "Callback (CBCP)", "CBCP", "-", "Refused, by server: callback is off"));
    CHECK(row(20, "Client software", "MSRASV5.10", "-", "Info")); CHECK(row(20, "Method", "-", "MS-CHAP v2", "Granted, user guest accepted"));
    CHECK(row(20, "Client IP", "0.0.0.0", "-", "Changed, 192.0.2.2")); CHECK(row(20, "Server IP", "-", "192.0.2.1", "Granted")); CHECK(row(20, "DNS 1", "0.0.0.0", "-", "Changed, 192.0.2.1"));
    CHECK(row(20, "DNS 2", "0.0.0.0", "-", "Refused, by server: none set")); CHECK(row(20, "VJ header compression", "16", "-", "Refused, by server: turned off"));
    CHECK(row(20, "MPPE", "128/56/40 stateful", "128 stateless", "Changed, 128 stateful")); CHECK(row(20, "MPPC", "yes", "yes", "Granted, both ways"));
    CHECK(!strstr(h, "HOMEPC")); savetext("version.txt");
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
    test_words(); test_counters(); test_links(); test_result(); test_version(); test_past(); test_log(); pages();
    T_REPORT("test_ppppage");
}
