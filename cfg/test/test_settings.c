/* Tests for the settings form: the page (content, escaping, no secret in
 * it, bounded output) and the decoder of the posted body (every field,
 * the password rules, malformed bodies), and both together: what a browser
 * would post back from the rendered page gives the same config again. */
#include <string.h>
#include "test.h"
#include "page.h"
#include "settings.h"
#include "cfg_util.h"
#include "status.h"

static char html[SETTINGS_HTML_MAX];
static char body[4 * SETTINGS_BODY_MAX];
static char err[SETTINGS_MSG_MAX];

static int has(const char *hay, const char *needle) { return strstr(hay, needle) != NULL; }

static int apply(const cfg_t *cur, const char *b, cfg_t *out)
{
    strcpy(err, "?");
    return settings_apply(cur, b, strlen(b), out, err, sizeof err);
}

/* a config with users, like the one the daemon would run with */
static void base(cfg_t *c)
{
    cfg_default(c);
    c->auth = CFG_AUTH_LOGIN;
    c->n_users = 3;
    strcpy(c->users[0].name, "alice"); strcpy(c->users[0].secret, "SECRET-A");
    strcpy(c->users[1].name, "bob");   strcpy(c->users[1].secret, "SECRET-B");
    strcpy(c->users[2].name, "carol"); strcpy(c->users[2].secret, "");
    strcpy(c->line_number, "5551234");
    c->busy_chance = 10;
    c->mru = 576;                       /* not in the form: must survive */
    c->status_port = 8080;
}

/* ---- a browser, as far as forms go ----------------------------------------- */

/* text of attribute `attr` of the tag [tag, end) with the entities we emit
 * decoded; 0 if the tag has no such attribute */
static int attr_of(const char *tag, const char *end, const char *attr, char *out, size_t cap)
{
    char pat[32];
    const char *p;
    size_t n = 0, pl;
    snprintf(pat, sizeof pat, " %s=\"", attr);
    pl = strlen(pat);
    for (p = tag; p + pl <= end; p++)
        if (memcmp(p, pat, pl) == 0) break;
    if (p + pl > end) return 0;
    for (p += pl; p < end && *p != '"'; ) {
        static const struct { const char *e; char ch; } ent[] = {
            { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&#39;", '\'' } };
        size_t k;
        for (k = 0; k < 5; k++)
            if (strncmp(p, ent[k].e, strlen(ent[k].e)) == 0) break;
        if (n + 1 >= cap) break;
        if (k < 5) { out[n++] = ent[k].ch; p += strlen(ent[k].e); }
        else out[n++] = *p++;
    }
    out[n] = '\0';
    return 1;
}

static void put_enc(char *out, size_t cap, size_t *n, const char *z)
{
    static const char hx[] = "0123456789ABCDEF";
    for (; *z && *n + 4 < cap; z++) {
        unsigned ch = (unsigned char)*z;
        if ((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '*') out[(*n)++] = (char)ch;
        else if (ch == ' ') out[(*n)++] = '+';
        else { out[(*n)++] = '%'; out[(*n)++] = hx[ch >> 4]; out[(*n)++] = hx[ch & 15]; }
    }
}

/* What a browser posts when the form in `page` is submitted untouched:
 * every input and select in document order, checkboxes only when checked.
 * Returns the number of fields. */
static int submit(const char *page, char *out, size_t cap)
{
    const char *p = page, *form_end = strstr(page, "</form>");
    char name[64], val[512], type[32];
    size_t n = 0;
    int fields = 0;

    while (form_end && (p = strchr(p, '<')) != NULL && p < form_end) {
        const char *end = strchr(p, '>');
        int is_input = strncmp(p, "<input ", 7) == 0, is_select = strncmp(p, "<select ", 8) == 0;
        if (!end) break;
        if ((is_input || is_select) && attr_of(p, end, "name", name, sizeof name)) {
            int send = 1;
            val[0] = '\0';
            if (is_input) {
                if (!attr_of(p, end, "type", type, sizeof type)) strcpy(type, "text");
                attr_of(p, end, "value", val, sizeof val);
                if (strcmp(type, "submit") == 0) send = 0;
                if (strcmp(type, "checkbox") == 0) {
                    send = end - p > 9 && memcmp(end - 8, " checked", 8) == 0;
                }
            } else {
                const char *q = p, *sel_end = strstr(p, "</select>");
                send = 0;
                while (sel_end && (q = strstr(q + 1, "<option ")) != NULL && q < sel_end) {
                    const char *oe = strchr(q, '>');
                    if (oe && memcmp(oe - 9, " selected", 9) == 0) {
                        attr_of(q, oe, "value", val, sizeof val);
                        send = 1;
                    }
                }
            }
            if (send) {
                if (fields++) out[n++] = '&';
                put_enc(out, cap, &n, name);
                out[n++] = '=';
                put_enc(out, cap, &n, val);
            }
        }
        p = end;
    }
    out[n] = '\0';
    return fields;
}

/* ---- the page -------------------------------------------------------------- */

static void test_page(void)
{
    cfg_t c;
    int n;

    cfg_default(&c);
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    CHECK(n > 0);
    CHECK_EQ_I((int)strlen(html), n);
    CHECK(strncmp(html, "<!DOCTYPE html>", 15) == 0);
    CHECK(has(html, "</html>\n"));
    CHECK(has(html, "<title>V.9x-OS settings</title>"));
    CHECK(has(html, "<div class=name>" PAGE_LOGO "<div><strong>V.9x-OS</strong><small>Dial-up Access Server &middot; v90d</small></div>"));
    CHECK(has(html, "<a href=\"/\">Status</a>"));
    CHECK(has(html, "<link rel=\"stylesheet\" href=\"/ui.css?v=" V90D_VERSION "\">"));
    CHECK(has(html, "<a href=\"/line\">Phone Lines</a>") && !has(html, "href=\"/config\""));
    CHECK(has(html, "<small>1 to 10</small>"));
    CHECK(has(html, "<form method=\"post\" action=\"/settings\">"));
    CHECK(has(html, "<input type=\"submit\" class=action value=\"Save Settings\">"));
    /* self-contained, and it must not reload itself under the user's hands:
     * one script, the box's own file, nothing inline */
    CHECK(has(html, "<script src=\"/ui.js?v=" V90D_VERSION "\" defer></script>") && !has(html, "<script>"));
    CHECK(strstr(strstr(html, "src=") + 4, "src=") == NULL && !has(html, "url(") &&
          !has(html, "http:") && !has(html, "https:") && !has(html, "@import") &&
          !has(html, "http-equiv") && !has(html, "\xe2\x80\x94"));
    CHECK(!has(html, "saved") && !has(html, "Not saved"));

    /* defaults */
    CHECK(has(html, "<input type=\"text\" name=\"number\" size=\"22\" maxlength=\"20\" value=\"\">"));
    CHECK(has(html, "<option value=\"us\" selected>"));
    CHECK(has(html, "<option value=\"eu\">"));
    CHECK(has(html, "name=\"rings\" size=\"6\" maxlength=\"5\" value=\"1\">"));
    CHECK(has(html, "name=\"busy_chance\" size=\"6\" maxlength=\"5\" value=\"0\">"));
    CHECK(has(html, "name=\"drop_mean\" size=\"6\" maxlength=\"5\" value=\"0\">"));
    CHECK(has(html, "name=\"session_limit\" size=\"6\" maxlength=\"5\" value=\"0\">"));
    CHECK(has(html, "name=\"idle_timeout\" size=\"6\" maxlength=\"5\" value=\"0\">"));
    CHECK(has(html, "<option value=\"none\" selected>"));
    CHECK(has(html, "<option value=\"login\">"));
    CHECK(has(html, "<input type=\"hidden\" name=\"mods\" value=\"1\">"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v90\" value=\"1\" checked>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v34\" value=\"1\" checked> V.34</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v32bis\" value=\"1\" checked> V.32bis</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v22bis\" value=\"1\" checked>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v22\" value=\"1\" checked>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v21\" value=\"1\" checked>"));
    CHECK(has(html, "name=\"max_downstream\" size=\"6\" maxlength=\"5\" value=\"56000\">"));
    CHECK(has(html, "name=\"max_upstream\" size=\"6\" maxlength=\"5\" value=\"33600\">"));
    CHECK(has(html, "name=\"tx_level\" size=\"6\" maxlength=\"5\" value=\"-12\">"));
    CHECK(has(html, "<small>dBm0</small>"));
    CHECK(has(html, "<small>bit/s</small>"));
    /* V.92: a switch, on unless switched off */
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v92\" value=\"1\" checked> V.92</label>"));
    CHECK(has(html, "<div class=checkgrid>"));
    CHECK(has(html, "<input type=\"text\" name=\"user0\" size=\"24\" maxlength=\"63\" value=\"\">"));
    /* no user yet: the one new row, with its Add button */
    CHECK(!has(html, "name=\"user1\"") && !has(html, "name=\"user16\""));
    CHECK(has(html, "<tr class=\"new\"><td>New</td>") && has(html, "<p class=bottom><input class=secondary type=\"submit\" name=\"add\" value=\"Add User\" data-tpl="));
    CHECK(has(html, "<input type=\"password\" name=\"pass0\" size=\"24\" maxlength=\"64\""
                    " autocomplete=\"new-password\">"));
    CHECK(!has(html, "name=\"pass1\""));
    CHECK(has(html, "<input type=\"password\" name=\"admin_password\" size=\"24\" maxlength=\"64\""
                    " autocomplete=\"new-password\">"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"admin_clear\" value=\"1\">"));
    CHECK(has(html, "No password is set"));

    /* other values */
    base(&c);
    c.line_tones = CFG_TONES_EU;
    c.rings = 4; c.drop_mean_min = 45; c.session_limit_min = 120; c.idle_timeout_min = 10;
    c.modulations = CFG_MOD_V22BIS | CFG_MOD_V21;
    c.max_down = 2400; c.max_up = 1200;
    strcpy(c.admin_password, "ADMIN-SECRET");
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    CHECK(n > 0);
    CHECK(has(html, "name=\"number\" size=\"22\" maxlength=\"20\" value=\"5551234\">"));
    CHECK(has(html, "<option value=\"us\">") && has(html, "<option value=\"eu\" selected>"));
    CHECK(has(html, "name=\"rings\" size=\"6\" maxlength=\"5\" value=\"4\">"));
    CHECK(has(html, "name=\"busy_chance\" size=\"6\" maxlength=\"5\" value=\"10\">"));
    CHECK(has(html, "name=\"drop_mean\" size=\"6\" maxlength=\"5\" value=\"45\">"));
    CHECK(has(html, "name=\"session_limit\" size=\"6\" maxlength=\"5\" value=\"120\">"));
    CHECK(has(html, "name=\"idle_timeout\" size=\"6\" maxlength=\"5\" value=\"10\">"));
    CHECK(has(html, "<option value=\"none\">") && has(html, "<option value=\"login\" selected>"));
    CHECK(has(html, "name=\"mod_v90\" value=\"1\">"));
    CHECK(has(html, "name=\"mod_v22bis\" value=\"1\" checked>"));
    CHECK(has(html, "name=\"mod_v22\" value=\"1\">"));
    CHECK(has(html, "name=\"mod_v21\" value=\"1\" checked>"));
    CHECK(has(html, "name=\"max_downstream\" size=\"6\" maxlength=\"5\" value=\"2400\">"));
    CHECK(has(html, "name=\"max_upstream\" size=\"6\" maxlength=\"5\" value=\"1200\">"));
    c.v92 = 1;
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v92\" value=\"1\" checked> V.92</label>"));
    c.v92 = 0;
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    CHECK(has(html, "name=\"user0\" size=\"24\" maxlength=\"63\" value=\"alice\">"));
    CHECK(has(html, "name=\"user1\" size=\"24\" maxlength=\"63\" value=\"bob\">"));
    CHECK(has(html, "name=\"user2\" size=\"24\" maxlength=\"63\" value=\"carol\">"));
    CHECK(!has(html, "name=\"user3\""));                     /* no empty row until Add asks for one */
    CHECK(has(html, "A password is set"));
    /* no secret is ever in the page, and no password field has a value */
    CHECK(!has(html, "SECRET"));
    {
        const char *p = html;
        int pw = 0, with_value = 0;
        while ((p = strstr(p, "<input type=\"password\"")) != NULL) {
            const char *e = strchr(p, '>'), *v = strstr(p, "value");
            pw++;
            if (!e || (v && v < e)) with_value++;
            p++;
        }
        CHECK_EQ_I(pw, 3 + 1 + 1);          /* the three users, the admin password, the template of a new row */
        CHECK_EQ_I(with_value, 0);
    }

    /* notices */
    CHECK(settings_render_html(&c, 1, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<p><b>Settings saved.</b></p>"));
    CHECK(!has(html, "Not saved"));
    CHECK(settings_render_html(&c, 0, "[ppp] user 'x<y>&\"q\"': a new user needs a password\x01\xff",
                               html, sizeof html) > 0);
    CHECK(has(html, "<p><b>Not saved:</b> [ppp] user &#39;x&lt;y&gt;&amp;&quot;q&quot;&#39;: a new user"
                    " needs a password\\x01\\xff</p>"));
    CHECK(!has(html, "Settings saved"));
    CHECK(!has(html, "x<y>"));
}

static void test_escaping(void)
{
    cfg_t c;
    const char *p;
    int i, k, zone;

    /* markup in a user name and in a number that came from a bad post */
    base(&c);
    strcpy(c.users[0].name, "\"><script>alert('x')</script>&");
    strcpy(c.line_number, "\"><b>&'");
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "<script>") && !has(html, "<b>&") && !has(html, "alert('"));
    CHECK(has(html, "name=\"user0\" size=\"24\" maxlength=\"63\" value=\"&quot;&gt;&lt;script&gt;"
                    "alert(&#39;x&#39;)&lt;/script&gt;&amp;\">"));
    CHECK(has(html, "name=\"number\" size=\"22\" maxlength=\"20\" value=\"&quot;&gt;&lt;b&gt;&amp;&#39;\">"));

    /* a UTF-8 name goes out as it is; the browser sends the same octets */
    base(&c);
    strcpy(c.users[1].name, "jos\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80");
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"user1\" size=\"24\" maxlength=\"63\" value=\"jos\xc3\xa9 \xe2\x82\xac \xf0\x9f\x98\x80\">"));

    /* names a browser would not send back the same get no name input: the
     * row is shown as text and stays as it is */
    {
        static const char *const odd[] = {
            "caf\xe9",                  /* Latin-1, not UTF-8 */
            "a\x01z",                  /* control octet */
            "tab\there",
            "del\x7f",
            "\xc3",                     /* cut short */
            "\xc0\xaf",                 /* overlong */
            "\xe0\x80\xaf",             /* overlong */
            "\xed\xa0\x80",             /* surrogate */
            "\xf4\x90\x80\x80",         /* beyond U+10FFFF */
            "\xf8\x88\x80\x80\x80",     /* five-octet form */
            "\x80",                     /* lone continuation */
            "ok\xe2\x82",               /* cut short at the end */
        };
        for (i = 0; i < (int)(sizeof odd / sizeof odd[0]); i++) {
            base(&c);
            strcpy(c.users[1].name, odd[i]);
            CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
            CHECK(!has(html, "name=\"user1\""));
            CHECK(has(html, "name=\"user0\"") && has(html, "name=\"user2\"") && has(html, "name=\"pass1\""));
            for (p = html; *p; p++)
                if (!(*p == '\n' || (*p >= 0x20 && *p <= 0x7e))) break;
            CHECK(*p == '\0');                  /* such a page is pure ASCII */
        }
        base(&c);
        strcpy(c.users[1].name, "a<\x01\xff>");
        CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, "<td>a&lt;\\x01\\xff&gt; <i>(change it in the config file)</i></td>"));
    }

    /* fields without their NUL are read to their end and no further */
    base(&c);
    memset(c.users[0].name, 'N', sizeof c.users[0].name);
    memset(c.line_number, '7', sizeof c.line_number);
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    p = strstr(html, "name=\"user0\" size=\"24\" maxlength=\"63\" value=\"");
    CHECK(p != NULL);
    if (p) { p = strstr(p, "value=\"") + 7; CHECK_EQ_I(strspn(p, "N"), 64); CHECK(p[64] == '"'); }
    p = strstr(html, "name=\"number\" size=\"22\" maxlength=\"20\" value=\"");
    CHECK(p != NULL);
    if (p) { p = strstr(p, "value=\"") + 7; CHECK_EQ_I(strspn(p, "7"), 21); CHECK(p[21] == '"'); }

    /* fields outside their range do not index anything */
    base(&c);
    c.dc.server = c.dc.prefixes = 9;
    c.line_tones = 7; c.auth = -3; c.lan_dhcp = 5; c.service = 9; c.dc_now = c.dc_lan = c.dc_upnp = c.dc_iwango = c.sat_match = 9; c.v92 = 9; c.x2 = 9; c.k56 = 9; c.v42 = 9; c.v42bis = 9; c.bell103 = 9; c.bell212a = 9; c.v23 = 9; c.mnp = 9; c.hst = 9; c.v8 = 9; c.mppe = 9; c.logins = c.mppe_bits = -1; c.deflate = c.mppc = c.give_dns = c.vj = c.field_compression = 9; c.mschap1_lm_ok = 9; c.callback = c.callback_number = 9; c.multilink = 9; c.update_check = 9; c.dns_relay = 9; c.ipv6 = 9; c.ntp = c.ntp_serve = 9; c.n_users = 1000; c.modulations = 0xffffffffu;
    c.rings = -2147483647 - 1; c.max_down = 2147483647;
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"rings\" size=\"6\" maxlength=\"5\" value=\"-2147483648\">"));
    /* the time zone, which is one of the list; each user's callback is off and
     * links has one of two values; nothing else has any */
    for (p = html, i = k = 0, zone = 0; (p = strstr(p, " selected>")) != NULL; p++) {
        if (!strncmp(p, " selected>UTC<", 14)) zone++;
        else if (!strncmp(p, " selected>Off<", 14)) k++;
        else { i++; CHECK(p[-2] == '1' && p[10] == '1'); }
    }
    CHECK_EQ_I(i, CFG_MAX_USERS + 1); CHECK_EQ_I(k, CFG_MAX_USERS + 1); CHECK_EQ_I(zone, 1);
    c.n_users = -5;
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"user0\" size=\"24\" maxlength=\"63\" value=\"\">"));
}

static void worst(cfg_t *c)
{
    int i;
    cfg_default(c);
    c->n_users = CFG_MAX_USERS;
    for (i = 0; i < CFG_MAX_USERS; i++) {
        memset(c->users[i].name, '"', CFG_NAME_MAX);        /* 6 characters each */
        c->users[i].name[0] = (char)('a' + i);
        memset(c->users[i].secret, 's', CFG_SECRET_MAX);
        c->users[i].back = CFG_BACK_REQUIRED;
    }
    memset(c->line_number, '"', CFG_NUMBER_MAX);
    c->rings = c->busy_chance = c->drop_mean_min = c->session_limit_min = -2147483647 - 1;
    c->idle_timeout_min = c->max_down = c->max_up = c->tx_level = -2147483647 - 1;
    memset(c->admin_password, 'p', CFG_SECRET_MAX);
    { int k; for (k = 0; k < CFG_NETS_MAX; k++) { c->serial_allow[k].addr = 0xC0A86480u + ((uint32_t)k << 8); c->serial_allow[k].mask = 0xFFFFFF80u; } }
    memcpy(c->port2.serial_allow, c->serial_allow, sizeof c->serial_allow);
    c->serial_port = 65533; c->port2.serial_port = 65534;
    { int k; for (k = 0; k < CFG_NUMS_MAX; k++) { memset(c->serial_numbers[k], '5', CFG_SVC_NUMBER_MAX); c->serial_numbers[k][0] = (char)('1' + k % 9); c->serial_numbers[k][1] = (char)('1' + k / 9); } }
    memcpy(c->port2.serial_numbers, c->serial_numbers, sizeof c->serial_numbers);
}

static void test_bounds(void)
{
    static char ref[SETTINGS_HTML_MAX], g[SETTINGS_HTML_MAX + 16];
    char msg[SETTINGS_MSG_MAX];
    cfg_t c;
    int n, cap;

    worst(&c);
    memset(msg, '"', sizeof msg - 1); msg[sizeof msg - 1] = '\0';
    n = settings_render_html(&c, 1, msg, ref, sizeof ref);
    CHECK(n > 0 && n < SETTINGS_HTML_MAX);
    printf("  worst-case settings page %d of %d bytes\n", n, SETTINGS_HTML_MAX);
    for (cap = 0; cap <= n + 1; cap++) {
        int r, ok = 1;
        memset(g + (cap > 64 ? cap - 64 : 0), '#', 64 + 16);
        r = settings_render_html(&c, 1, msg, g, (size_t)cap);
        if (cap <= n && r != -1) ok = 0;
        if (cap == n + 1 && r != n) ok = 0;
        if (g[cap] != '#' || g[cap + 1] != '#') ok = 0;
        if (cap > 0 && memchr(g, '\0', (size_t)cap) == NULL) ok = 0;
        if (cap > 0 && strncmp(g, ref, strlen(g)) != 0) ok = 0;
        if (!ok) { CHECK(ok); printf("  cap %d r %d\n", cap, r); break; }
    }
    CHECK(cap == n + 2);
}

/* ---- the decoder ----------------------------------------------------------- */

/* the Ethernet section: how the box gets its LAN address */
static void test_ethernet(void)
{
    cfg_t c, out;
    int n;

    base(&c);
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    CHECK(n > 0);
    /* the password the image ships with is pointed out */
    strcpy(c.admin_password, "admin");
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "still the factory password"));
    strcpy(c.admin_password, "admin2");
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "still the factory password") && has(html, "A password is set"));
    base(&c);
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<h2>Ethernet</h2>"));
    CHECK(has(html, "<select name=\"lan\"><option value=\"dhcp\" selected>DHCP</option>"
                    "<option value=\"static\">Static address</option></select>"));
    CHECK(has(html, "<input type=\"text\" name=\"address\" size=\"16\" maxlength=\"15\" value=\"192.168.1.2\">"));
    CHECK(has(html, "name=\"netmask\" size=\"16\" maxlength=\"15\" value=\"255.255.255.0\">"));
    CHECK(has(html, "name=\"gateway\" size=\"16\" maxlength=\"15\" value=\"\">"));
    CHECK(has(html, "name=\"dns1\" size=\"16\" maxlength=\"15\" value=\"9.9.9.9\">"));
    CHECK(has(html, "name=\"dns2\" size=\"16\" maxlength=\"15\" value=\"1.1.1.1\">"));
    CHECK(has(html, "next restart"));
    /* the service of the port: the Internet unless asked, one choice per port */
    CHECK(has(html, "<select name=\"service\">"));
    CHECK(has(html, "<option value=\"internet\" selected>"));
    CHECK(has(html, "Protoweb")); CHECK(has(html, "Dreamcast"));
    CHECK(!has(html, "name=\"archive\""));
    CHECK_EQ_I(apply(&c, "service=archive", &out), SETTINGS_OK);
    CHECK_EQ_I(out.service, CFG_SERVICE_ARCHIVE); CHECK_EQ_I(out.port2.service, CFG_SERVICE_INTERNET);
    n = settings_render_html(&out, 0, NULL, html, sizeof html);
    CHECK(has(html, "<option value=\"archive\" selected>"));
    CHECK_EQ_I(apply(&c, "port=2&service=dreamcast", &out), SETTINGS_OK);
    CHECK_EQ_I(out.service, CFG_SERVICE_INTERNET); CHECK_EQ_I(out.port2.service, CFG_SERVICE_DREAMCAST);
    /* PPP encryption has no setting since 0.14 (given when the caller asks):
     * no such field on the page, and a post of one is not taken */
    c.n_users = 1; strcpy(c.users[0].name, "u"); strcpy(c.users[0].secret, "p");
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    CHECK(!has(html, "name=\"encryption\""));
    CHECK(!has(html, "name=\"compression\"") && has(html, "name=\"mppe\""));
    CHECK(apply(&c, "encryption=on", &out) != SETTINGS_OK);
    c.service = CFG_SERVICE_ARCHIVE;
    CHECK_EQ_I(apply(&c, "service=internet", &out), SETTINGS_OK);
    CHECK_EQ_I(out.service, CFG_SERVICE_INTERNET);
    CHECK_EQ_I(apply(&c, "rings=2", &out), SETTINGS_OK);       /* absent: kept */
    CHECK_EQ_I(out.service, CFG_SERVICE_ARCHIVE);
    c.service = CFG_SERVICE_INTERNET;
    CHECK_EQ_I(apply(&c, "service=netlink", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line] service: 'netlink' is not one of: internet, archive, dreamcast, saturn, webtv") == 0);
    CHECK_EQ_I(apply(&c, "service=webtv", &out), SETTINGS_OK);
    CHECK_EQ_I(out.service, CFG_SERVICE_WEBTV);
    CHECK_EQ_I(apply(&c, "service=saturn", &out), SETTINGS_OK);
    CHECK_EQ_I(out.service, CFG_SERVICE_SATURN);
    n = settings_render_html(&out, 0, NULL, html, sizeof html);
    CHECK(has(html, "<option value=\"saturn\" selected>"));
    /* three switches for a console's port, off unless asked, one set per port */
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    CHECK(has(html, "<select name=\"dreamcast_now\">")); CHECK(has(html, "<select name=\"dreamcast_lan\">"));
    CHECK(has(html, "<select name=\"dreamcast_upnp\">"));
    CHECK(has(html, "Dreamcast Now"));
    CHECK_EQ_I(apply(&c, "dreamcast_now=on&dreamcast_upnp=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.dc_now, 1); CHECK_EQ_I(out.dc_lan, 0); CHECK_EQ_I(out.dc_upnp, 1); CHECK_EQ_I(out.port2.dc_now, 0);
    CHECK_EQ_I(apply(&c, "port=2&dreamcast_lan=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.dc_lan, 0); CHECK_EQ_I(out.port2.dc_lan, 1);
    CHECK_EQ_I(apply(&c, "dreamcast_lan=perhaps", &out), SETTINGS_INVALID);
    CHECK(has(html, "<select name=\"dreamcast_iwango\">"));
    CHECK_EQ_I(apply(&c, "port=2&dreamcast_iwango=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.dc_iwango, 0); CHECK_EQ_I(out.port2.dc_iwango, 1);
    CHECK_EQ_I(apply(&c, "dreamcast_iwango=yes", &out), SETTINGS_INVALID);
    /* V.92: the same kind of switch, on the modem page */
    CHECK_EQ_I(apply(&c, "mod_v92=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.v92, 1); CHECK_EQ_I(out.service, CFG_SERVICE_INTERNET);
    c.v92 = 1;
    CHECK_EQ_I(apply(&c, "mod_v92=0", &out), SETTINGS_OK);
    CHECK_EQ_I(out.v92, 0);
    CHECK_EQ_I(apply(&c, "rings=2", &out), SETTINGS_OK);         /* absent: kept */
    CHECK_EQ_I(out.v92, 1);
    c.v92 = 0;
    CHECK_EQ_I(apply(&c, "mod_v92=maybe", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem] mod_v92: 'maybe' is not 0 or 1") == 0);
    CHECK_EQ_I(apply(&c, "mod_v92=1&mod_v92=0", &out), SETTINGS_BAD);
    /* v92 = on without v90 in the list is valid (it just has no effect) */
    CHECK_EQ_I(apply(&c, "mod_v92=1&mods=1&mod_v34=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.v92, 1); CHECK_EQ_I(out.modulations, CFG_MOD_V34);
    /* upstream above 33600 is for V.92 */
    CHECK_EQ_I(apply(&c, "max_upstream=48000", &out), SETTINGS_OK);
    CHECK_EQ_I(out.max_up, 48000);
    n = settings_render_html(&c, 0, NULL, html, sizeof html);
    /* the way to restart: a form of its own, after the settings form */
    CHECK(strstr(html, "<form method=\"post\" action=\"/restart\">") > strstr(html, "</form>"));
    CHECK(has(html, "<input type=\"submit\" value=\"Restart\">"));

    CHECK_EQ_I(apply(&c, "lan=static&address=192.168.7.9&netmask=255.255.255.0&gateway=192.168.7.1"
                         "&dns1=8.8.8.8&dns2=&wins1=192.168.7.3&wins2=", &out), SETTINGS_OK);
    CHECK_EQ_I(out.lan_dhcp, 0);
    CHECK(out.lan_addr == 0xC0A80709u && out.lan_netmask == 0xFFFFFF00u && out.lan_gateway == 0xC0A80701u);
    CHECK(out.dns[0] == 0x08080808u && out.dns[1] == 0);
    CHECK(out.wins[0] == 0xC0A80703u && out.wins[1] == 0);
    n = settings_render_html(&out, 0, NULL, html, sizeof html);
    CHECK(has(html, "<option value=\"static\" selected>"));
    CHECK(has(html, "name=\"gateway\" size=\"16\" maxlength=\"15\" value=\"192.168.7.1\">"));
    CHECK(has(html, "name=\"dns2\" size=\"16\" maxlength=\"15\" value=\"\">"));
    CHECK(has(html, "name=\"wins1\" size=\"16\" maxlength=\"15\" value=\"192.168.7.3\">"));
    CHECK(has(html, "name=\"wins2\" size=\"16\" maxlength=\"15\" value=\"\">"));
    /* blanks around an address, one field alone */
    CHECK_EQ_I(apply(&c, "gateway=+192.168.1.1+", &out), SETTINGS_OK);
    CHECK(out.lan_gateway == 0xC0A80101u && out.lan_dhcp == 1);
    c = out;
    CHECK_EQ_I(apply(&c, "gateway=", &out), SETTINGS_OK);
    CHECK(out.lan_gateway == 0);
    base(&c);

    /* not acceptable */
    CHECK_EQ_I(apply(&c, "address=192.168.1", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[network] address: '192.168.1' is not an IPv4 address") == 0);
    CHECK_EQ_I(apply(&c, "address=", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "lan=auto", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[network] lan: 'auto' is not one of: dhcp, static") == 0);
    CHECK_EQ_I(apply(&c, "lan=static&address=192.168.7.9&gateway=10.0.0.1", &out), SETTINGS_INVALID);
    CHECK(strstr(err, "gateway: 10.0.0.1 is not in the network of address 192.168.7.9") != NULL);
    CHECK_EQ_I(apply(&c, "netmask=255.0.255.0", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "dns1=999.1.1.1", &out), SETTINGS_INVALID);
}

/* the settings are spread over five pages, each with its own form */
/* the Consoles tab: the dreamcast switches and the saturn matchmaking
 * switch on one page per port (/dreamcast, /dreamcast2), shown only while a
 * port uses the dreamcast or saturn service */
static void test_consoles_page(void)
{
    cfg_t c, out;

    CHECK_EQ_I(settings_page_of("/dreamcast", 10), SETTINGS_CONSOLES);
    CHECK_EQ_I(settings_page_of("/dreamcast2", 11), SETTINGS_CONSOLES2);
    CHECK(strcmp(settings_page_path(SETTINGS_CONSOLES2), "/dreamcast2") == 0);
    /* no console port: no tab */
    base(&c);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<option value=\"webtv\">WebTV: for a WebTV or MSN TV box</option>"));
    CHECK(!has(html, "/dreamcast"));
    /* a saturn port alone brings the tab up too */
    c.port2.service = CFG_SERVICE_SATURN;
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(settings_render_page(&c, SETTINGS_PROFILES, 0, NULL, html, sizeof html) > 0 && has(html, "<a href=\"/dreamcast\">Consoles</a>"));   /* beside the Services pages */
    base(&c);
    c.service = CFG_SERVICE_DREAMCAST; c.dc_lan = 1;
    c.port2.service = CFG_SERVICE_SATURN; c.port2.sat_match = 1;
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "name=\"dreamcast_now\"")); CHECK(!has(html, "name=\"saturn_matchmaking\""));
    CHECK(settings_render_page(&c, SETTINGS_PROFILES, 0, NULL, html, sizeof html) > 0 && has(html, "<a href=\"/dreamcast\">Consoles</a>"));   /* beside the Services pages */
    /* the page itself: both sections, the Dreamcast switches and the Saturn one */
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<b>Consoles</b>")); CHECK(!has(html, "<a href=\"/dreamcast\">Consoles</a>"));
    CHECK(has(html, "<div class=tabs><a class=sel aria-current=page>Line 1</a> <a href=\"/dreamcast2\">Line 2</a></div>"));
    CHECK(has(html, "<form method=\"post\" action=\"/dreamcast\">"));
    CHECK(has(html, "<h2>Dreamcast</h2>")); CHECK(has(html, "<h2>Saturn</h2>"));
    CHECK(has(html, "<select name=\"dreamcast_now\">")); CHECK(has(html, "<select name=\"dreamcast_lan\">"));
    CHECK(has(html, "<select name=\"dreamcast_upnp\">")); CHECK(has(html, "<select name=\"dreamcast_iwango\">"));
    CHECK(has(html, "<select name=\"saturn_matchmaking\">")); CHECK(has(html, "saturn.dreampipe.net"));
    CHECK(has(html, "<option value=\"on\" selected>On: the console gets an address"));   /* dc_lan on */
    CHECK(has(html, "The service of this port is Dreamcast"));
    CHECK(has(html, "The service of this port is not Saturn"));
    CHECK(!has(html, "name=\"service\"")); CHECK(!has(html, "name=\"number\""));
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<div class=tabs><a href=\"/dreamcast\">Line 1</a> <a class=sel aria-current=page>Line 2</a></div>"));
    CHECK(has(html, "<input type=\"hidden\" name=\"port\" value=\"2\">"));
    CHECK(has(html, "The service of this port is Saturn"));
    CHECK(has(html, "The service of this port is not Dreamcast"));
    CHECK(has(html, "name=\"dreamcast_server\"") && has(html, "value=\"live\" selected>Dreamcast Live"));
    CHECK(has(html, "value=\"dcnet\">DC-Net") && has(html, "name=\"dreamcast_host\""));
    CHECK_EQ_I(apply(&c, "port=2&dreamcast_server=other&dreamcast_host=lan.example&dreamcast_port=4567&dreamcast_prefixes=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.dc.server, CFG_DC_LIVE);
    CHECK_EQ_I(out.port2.dc.server, CFG_DC_OTHER);
    CHECK_EQ_I(out.port2.dc.port, 4567);
    CHECK_EQ_I(out.port2.dc.prefixes, 1);
    CHECK(!strcmp(out.port2.dc.host, "lan.example"));
    CHECK_EQ_I(apply(&c, "dreamcast_server=dcnet&dreamcast_host=&dreamcast_port=7654", &out), SETTINGS_OK);
    CHECK_EQ_I(out.dc.server, CFG_DC_NET);
    CHECK_EQ_I(apply(&c, "dreamcast_server=other&dreamcast_host=http://example", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "dreamcast_server=other&dreamcast_host=", &out), SETTINGS_INVALID);
    /* posts change only their own switches */
    CHECK_EQ_I(apply(&c, "dreamcast_now=on&dreamcast_upnp=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.dc_now, 1); CHECK_EQ_I(out.dc_upnp, 1); CHECK_EQ_I(out.service, CFG_SERVICE_DREAMCAST);
    CHECK_EQ_I(apply(&c, "port=2&saturn_matchmaking=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.sat_match, 1);
    CHECK_EQ_I(apply(&c, "saturn_matchmaking=maybe", &out), SETTINGS_INVALID);
}

/* port 2 has a Line and a Modem page of its own */
/* a one-port box (an HT801): the Line, Modem and Dreamcast pages show no
 * Port 2 switch, and the port-2 paths do not resolve */
static void test_one_port(void)
{
    cfg_t c, out;

    base(&c); c.service = CFG_SERVICE_DREAMCAST;
    settings_set_two_ports(0);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "Port 2")); CHECK(!has(html, "/line2"));
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "/modem2"));
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "/dreamcast2"));
    CHECK_EQ_I(settings_page_of("/line2", 6), -1);
    CHECK_EQ_I(settings_page_of("/modem2", 7), -1);
    CHECK_EQ_I(settings_page_of("/dreamcast2", 11), -1);
    CHECK_EQ_I(settings_page_of("/line", 5), SETTINGS_LINE);     /* port 1 still there */
    /* a port=2 post is refused on a one-port box */
    CHECK_EQ_I(apply(&c, "port=2&rings=3", &out), SETTINGS_BAD);
    settings_set_two_ports(1);                                  /* back for the other tests */
}

/* a box that cannot ring: no choice for it, and what the file has is kept */
static void test_no_ringing(void)
{
    static const char *const none[] = { "/calling", "Calling", "Ringing", "cadence", "ring_frequency", "caller_id", "Caller ID", "send_date" };
    cfg_t c, out; int k, standby; unsigned i;

    base(&c); c.cid_date = 0; c.ring_cadence = CFG_CADENCE_EU;
    for (standby = 0; standby < 2; standby++) {
        settings_set_ringing(0, standby, 1);
        CHECK_EQ_I(settings_page_of("/calling", 8), -1);
        for (k = 0; k < 3; k++) {
            CHECK(settings_render_page(&c, k == 0 ? SETTINGS_LINE : k == 1 ? SETTINGS_LINE2 : SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
            for (i = 0; i < sizeof none / sizeof none[0]; i++) CHECK(!has(html, none[i]));
            CHECK(!has(html, "Ring line 1"));
            CHECK_EQ_I(!!has(html, "Standby voltage"), k < 2 && standby);
            CHECK_EQ_I(!!has(html, "<h2>Voltage</h2>"), k < 2 && standby);
        }
        CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
        CHECK(submit(html, body, sizeof body) > 0);
        CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    }
    /* a box that rings at 20 Hz alone has no choice of it, and keeps what the file has */
    c.ring_25hz = 1; settings_set_ringing(1, 1, 0);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"cadence\"")); CHECK(!has(html, "ring_frequency")); CHECK(!has(html, "Ring frequency"));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    settings_set_ringing(1, 1, 1);
    CHECK_EQ_I(settings_page_of("/calling", 8), SETTINGS_CALLING);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    for (i = 0; i < sizeof none / sizeof none[0]; i++) CHECK(has(html, none[i]));
}

/* The Dialplan page, the longest, as the daemon shows it: with the left
 * side of both lines, the model and a look of its own, 16 rows and an error.
 * A post it refuses comes back as it was typed, quotes and all. */
static size_t no_rows(const cfg_t *c, char *buf, size_t cap, int *shown, int *left) { (void)c; (void)buf; (void)cap; *shown = 0; *left = 99999; return 0; }
/* every row with a mark for each line, as long as they come */
static int long_marks(const cfg_t *c, int row, int i, settings_mark_t m[SETTINGS_MARKS])
{
    static const settings_mark_t mark = { SETTINGS_MARK_WITHOUT1, 1, SETTINGS_BY_SERIAL, 17, 1, 15, 1, "*#*#*#*#*#*#*#*#*#*#" };
    (void)c; (void)row; (void)i;
    m[0] = m[1] = mark; m[1].line = 2;
    return 2;
}
static int many_numbers(const cfg_t *c, int i, settings_number_t *n)
{
    static const settings_number_t one = { "protoweb", "7768693200", "WebTV, toll-free", "/network", 3, NULL };
    (void)c;
    *n = one;
    return i < 7;
}
static int begun;
static void count_begin(const cfg_t *c) { (void)c; begun++; }
static void test_numbers_page_fits(void)
{
    static status_t st[2];
    char msg[SETTINGS_MSG_MAX];
    cfg_t c;
    int i, n;

    worst(&c);
    for (i = 0; i < 2; i++) {
        memset(&st[i], 0xff, sizeof st[i]);
        st[i].line = ST_LINE_HANGUP; st[i].modulation = ST_MOD_V32TERBO;
        st[i].v42 = ST_V42_DETECT; st[i].ppp = ST_PPP_AUTHENTICATE;
        memset(st[i].peer_name, '"', sizeof st[i].peer_name);
        st[i].n_calls = 0;
    }
    c.n_services = CFG_MAX_SERVICES;
    for (i = 0; i < CFG_MAX_SERVICES; i++) {
        cfg_service_t *e = &c.services[i];
        memset(e->number, '"', sizeof e->number - 1);
        memset(e->host, '"', sizeof e->host - 1);
        memset(e->name, '"', sizeof e->name - 1);
        e->port = 65535; e->profile = 1;
    }
    memset(msg, '"', sizeof msg - 1); msg[sizeof msg - 1] = '\0';
    status_side(&st[0], &st[1]); status_model("Grandstream HT802"); page_theme = 2;
    settings_set_svc_rows(no_rows); settings_set_fxo(1); settings_set_two_ports(1);
    n = settings_render_page(&c, SETTINGS_SERVICES, 0, msg, html, sizeof html);
    printf("  worst-case Dialplan page %d of %d bytes\n", n, SETTINGS_HTML_MAX);
    CHECK(n > 0 && n < SETTINGS_HTML_MAX);
    /* the settings in use, with marks: a number and a host have no character
     * that grows in HTML */
    for (i = 0; i < CFG_MAX_SERVICES; i++) {
        cfg_service_t *e = &c.services[i];
        memset(e->number, '5', sizeof e->number - 1);
        memset(e->host, 'h', sizeof e->host - 1);
    }
    strcpy(c.fax_number, "555555555555555");
    c.call_on = 1; c.service = c.port2.service = CFG_SERVICE_INTERNET;
    strcpy(c.call_number[0], "444444444444444"); strcpy(c.call_number[1], "333333333333333");
    for (i = 0; i < 2 * CFG_ALSO_MAX; i++) memset(c.call_also[i / CFG_ALSO_MAX][i % CFG_ALSO_MAX], '1', CFG_SVC_NUMBER_MAX);
    settings_set_numbers(many_numbers); settings_set_marks(long_marks, count_begin); begun = 0;
    n = settings_render_page(&c, SETTINGS_SERVICES, 1, NULL, html, sizeof html);
    printf("  longest Dialplan page with marks %d of %d bytes\n", n, SETTINGS_HTML_MAX);
    CHECK(n > 0 && n < SETTINGS_HTML_MAX && begun == 1);
    CHECK(has(html, "<tr id=call1>") && has(html, "<tr id=call2>"));
    CHECK(has(html, "Line 2: only without 1 in front: <a href=/line2>*#*#*#*#*#*#*#*#*#*#</a> (serial port, Line 2) and 15 more connect first</small>"));
    settings_set_numbers(NULL); settings_set_marks(NULL, NULL);
    page_side = NULL; page_model = NULL; page_theme = 0;
    settings_set_svc_rows(NULL); settings_set_fxo(0);
}

/* a box with an FXO line (the HT813): a Modem (FXO) page for the dial-out
 * modem, and the phone ports' Modem page called Modem (FXS); without one
 * neither, and /dialout does not resolve */
static void test_dialout_page(void)
{
    static char ref[SETTINGS_HTML_MAX];
    cfg_t c, out;
    int n;

    base(&c);
    CHECK_EQ_I(settings_page_of("/dialout", 8), -1);
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<h2>Modem</h2>")); CHECK(!has(html, "Modem (FX"));
    CHECK(settings_render_page(&c, SETTINGS_DIALOUT, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "fxo_raw_port"));

    settings_set_fxo(1);
    CHECK_EQ_I(settings_page_of("/dialout", 8), SETTINGS_DIALOUT);
    CHECK(strcmp(settings_page_path(SETTINGS_DIALOUT), "/dialout") == 0);
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<h2>Modem (FXS)</h2>"));
    CHECK(has(html, ">Modem (FXS)</a>"));         /* the dial-out page sits with the phone lines */
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0 && has(html, "<a href=\"/dialout\">Modem (FXO)</a>"));
    CHECK(!has(html, "fxo_raw_port"));
    CHECK(settings_render_page(&c, SETTINGS_DIALOUT, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<h2>Modem (FXO)</h2>")); CHECK(has(html, ">Modem (FXO)</a>"));
    CHECK(has(html, "action=\"/dialout\""));
    CHECK(has(html, "name=\"fxo_raw_port\" size=\"6\" maxlength=\"5\" value=\"0\">"));
    CHECK(has(html, "name=\"fxo_rfc2217_port\" size=\"6\" maxlength=\"5\" value=\"0\">"));
    CHECK(!has(html, "Modulations"));                    /* the modem's own: AT commands */
    CHECK(!has(html, "name=\"max_downstream\""));

    /* its post: the ports */
    CHECK_EQ_I(apply(&c, "fxo_raw_port=2218&fxo_rfc2217_port=2217", &out), SETTINGS_OK);
    CHECK_EQ_I(out.do_raw_port, 2218); CHECK_EQ_I(out.do_rfc2217_port, 2217);
    CHECK_EQ_I(apply(&c, "fxo_raw_port=0&fxo_rfc2217_port=0", &out), SETTINGS_OK);
    CHECK_EQ_I(out.do_raw_port, 0); CHECK_EQ_I(out.do_rfc2217_port, 0);
    CHECK_EQ_I(apply(&c, "fxo_raw_port=8080", &out), SETTINGS_INVALID);
    CHECK(has(err, "raw_port: 8080 is the status port"));
    CHECK_EQ_I(apply(&c, "fxo_raw_port=2217&fxo_rfc2217_port=2217", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "fxo_raw_port=two", &out), SETTINGS_INVALID);

    /* the page of all settings has no room for it, and stays in bounds */
    {
        cfg_t w; char msg[SETTINGS_MSG_MAX];
        worst(&w);
        memset(msg, '"', sizeof msg - 1); msg[sizeof msg - 1] = '\0';
        n = settings_render_html(&w, 1, msg, ref, sizeof ref);
        CHECK(n > 0 && n < SETTINGS_HTML_MAX);
        CHECK(!has(ref, "fxo_raw_port"));
    }
    settings_set_fxo(0);                                        /* back for the other tests */
}

/* the RADIUS page (/radius, under Users), and the Users page's line about it */

/* the Modem page's switches for error control and the older modulations
 * (0.17.2): shown with their values, and a post sets them */
static void test_modem_switches(void)
{
    cfg_t c, out;
    char err[256];
    const char *p, *q;
    base(&c);
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    /* every modulation is a box of the one row, fastest first */
    p = strstr(html, "name=\"mod_v92\""); q = strstr(html, "name=\"mod_hst\"");
    CHECK(p != NULL && q != NULL && p < q);
    CHECK(p && q && strstr(p, "name=\"mod_v90\"") < q && strstr(p, "name=\"mod_k56\"") < q && strstr(p, "name=\"mod_v23\"") < q);
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_bell103\" value=\"1\" checked> Bell 103</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_bell212a\" value=\"1\" checked> Bell 212A</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_v23\" value=\"1\"> V.23</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_hst\" value=\"1\"> HST</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_x2\" value=\"1\"> x2</label>"));
    CHECK(!has(html, "<select name=\"v92\"")); CHECK(!has(html, "<select name=\"hst\""));
    /* error control stays switches */
    CHECK(has(html, "<select name=\"v42\"><option value=\"off\">Off</option><option value=\"on\" selected>"));
    CHECK(has(html, "<select name=\"v42bis\">"));
    CHECK(has(html, "<select name=\"mnp\"><option value=\"off\" selected>"));
    CHECK(has(html, "<select name=\"v8\"><option value=\"off\">Off</option>"));
    CHECK(has(html, "<option value=\"on\" selected>Automatic negotiation"));
    /* the whole row posted: what is not checked is off */
    CHECK_EQ_I(settings_apply(&c, "mods=1&mod_v34=1&mod_v23=1&mod_hst=1&mnp=on", 43, &out, err, sizeof err), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_V34);
    CHECK_EQ_I(out.bell103, 0); CHECK_EQ_I(out.bell212a, 0); CHECK_EQ_I(out.v92, 0);
    CHECK_EQ_I(out.v23, 1); CHECK_EQ_I(out.mnp, 1); CHECK_EQ_I(out.hst, 1);
    /* one box alone: the others kept */
    CHECK_EQ_I(settings_apply(&c, "mod_bell103=0", 13, &out, err, sizeof err), SETTINGS_OK);
    CHECK_EQ_I(out.bell103, 0); CHECK_EQ_I(out.bell212a, 1); CHECK_EQ_I(out.v92, c.v92);
    /* HST needs V.42: the config's rule refuses the pair */
    CHECK(settings_apply(&c, "v42=off&v42bis=off&mod_hst=1", 28, &out, err, sizeof err) != SETTINGS_OK);
    CHECK(has(err, "hst = on needs v42 = on"));

    /* V.FC and V.32terbo: boxes of the same row, between V.34 and V.32bis */
    p = strstr(html, "name=\"mod_v34\""); q = strstr(html, "name=\"mod_v32bis\"");
    CHECK(p && q && strstr(p, "name=\"mod_vfc\"") < q && strstr(p, "name=\"mod_terbo\"") < q);
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_vfc\" value=\"1\"> V.FC</label>"));
    CHECK(has(html, "<input type=\"checkbox\" name=\"mod_terbo\" value=\"1\"> V.32terbo</label>"));
    CHECK_EQ_I(settings_apply(&c, "mod_vfc=1&mod_terbo=1", 21, &out, err, sizeof err), SETTINGS_OK);
    CHECK_EQ_I(out.opts, c.opts | CFG_OPT(CFG_OPT_VFC) | CFG_OPT(CFG_OPT_TERBO));
    CHECK_EQ_I(out.modulations, c.modulations);
    {
        cfg_t on = c;
        on.opts |= CFG_OPT(CFG_OPT_VFC) | CFG_OPT(CFG_OPT_TERBO);
        CHECK(settings_render_page(&on, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, "name=\"mod_vfc\" value=\"1\" checked> V.FC</label>"));
        CHECK(has(html, "name=\"mod_terbo\" value=\"1\" checked> V.32terbo</label>"));
        /* the whole row posted without them: off */
        CHECK_EQ_I(apply(&on, "mods=1&mod_v90=1&mod_v34=1&mod_v32bis=1", &out), SETTINGS_OK);
        CHECK_EQ_I(out.opts, c.opts);
        /* one box alone: the other kept */
        CHECK_EQ_I(apply(&on, "mod_vfc=0", &out), SETTINGS_OK);
        CHECK_EQ_I(out.opts, c.opts | CFG_OPT(CFG_OPT_TERBO));
        /* V.32terbo rides on V.32bis */
        CHECK_EQ_I(settings_apply(&on, "mod_v32bis=0", 12, &out, err, sizeof err), SETTINGS_INVALID);
        CHECK(has(err, "terbo = on needs v32bis in modulations"));
        CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    }

    /* the further switches: an on / off select each, under the row's table */
    {
        int i, n = 0;
        for (i = 0; i < CFG_OPT_COUNT; i++) {
            char sel[64];
            if (i == CFG_OPT_VFC || i == CFG_OPT_TERBO || i == CFG_OPT_STARTUP_REC) {
                snprintf(sel, sizeof sel, "<select name=\"%s\"", cfg_opt_key(i));
                CHECK(!has(html, sel));
                continue;
            }
            snprintf(sel, sizeof sel, "<select name=\"%s\"><option value=\"off\"%s>", cfg_opt_key(i),
                     (CFG_OPT_DEFAULTS >> i) & 1u ? "" : " selected");
            if (!has(html, sel)) printf("    no %s\n", sel);
            CHECK(has(html, sel));
            n++;
        }
        CHECK_EQ_I(n, CFG_OPT_COUNT - 3);
    }
    CHECK(has(html, "<section><h2>Line repair</h2>"));
    CHECK(has(html, "<section><h2>Advanced</h2>"));
    CHECK(has(html, "<section><h2>HST and V.23</h2>"));
    CHECK(has(html, "<section><h2>WebTV adaptations</h2>"));
    CHECK(has(html, "V.FC: WebTV adaptations") && has(html, "name=\"vfc_webtv\"") && !has(html, "WebTV training layout"));
    CHECK(has(html, "V.92: old upload limit (42666)") && has(html, "name=\"v92_up_lc\""));
    CHECK_EQ_I(apply(&c, "echo_search=off&quick_connect=off&v34_3429=off&up_slip=on&v32_slip=on&v90_slip=on"
                         "&retrain_clean=on&v92_rate_up=on&click_reneg=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, CFG_OPT(CFG_OPT_UP_SLIP) | CFG_OPT(CFG_OPT_V32_SLIP) | CFG_OPT(CFG_OPT_V90_SLIP)
                         | CFG_OPT(CFG_OPT_RETRAIN_CLEAN) | CFG_OPT(CFG_OPT_V92_RATE_UP) | CFG_OPT(CFG_OPT_CLICK_RENEG)
                         | CFG_OPT(CFG_OPT_VFC_WEBTV) | CFG_OPT(CFG_OPT_WIDE_BAND) | CFG_OPT(CFG_OPT_STARTUP_REC));
    /* the WebTV adaptations: on by default, off from the page */
    CHECK_EQ_I(apply(&c, "vfc_webtv=off", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, CFG_OPT_DEFAULTS & ~CFG_OPT(CFG_OPT_VFC_WEBTV));
    /* the old V.92 upload limit: off by default, on from the page */
    CHECK(!(CFG_OPT_DEFAULTS & CFG_OPT(CFG_OPT_V92_UP_LC)));
    CHECK_EQ_I(apply(&c, "v92_up_lc=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, CFG_OPT_DEFAULTS | CFG_OPT(CFG_OPT_V92_UP_LC));
    /* (libv90modem 0.8.14) V.23 tried early: off by default, on from the
     * page, in the HST and V.23 section after the V.23 direction */
    CHECK(!(CFG_OPT_DEFAULTS & CFG_OPT(CFG_OPT_V23_EARLY)));
    CHECK(has(html, "<th>V.23: try early (8 s into the V.22bis wait)</th>") && has(html, "name=\"v23_early\""));
    CHECK(strstr(html, "name=\"v23_caller_fwd\"") < strstr(html, "name=\"v23_early\"")
          && strstr(html, "name=\"v23_early\"") < strstr(html, "<section><h2>WebTV adaptations</h2>"));
    CHECK(has(html, "Off: V.23 last, some 33 s after our answer tone"));
    CHECK(has(html, "<a class=nested href=#advanced>Advanced</a>"));
    CHECK_EQ_I(apply(&c, "v23_early=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, CFG_OPT_DEFAULTS | CFG_OPT(CFG_OPT_V23_EARLY));
    CHECK_EQ_I(apply(&c, "v23_early=off", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, CFG_OPT_DEFAULTS);
    CHECK_EQ_I(apply(&c, "x2_retrain=on&x2_alaw=on&x2_up31200=on&k56_v1=on&k56_real=on&k56_alaw=on"
                         "&v23_half=on&v23_caller_fwd=on&hst_adapt=on&hst_full_level=on&hst_fwd_full=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, CFG_OPT_DEFAULTS | CFG_OPT(CFG_OPT_X2_RETRAIN) | CFG_OPT(CFG_OPT_X2_ALAW) | CFG_OPT(CFG_OPT_X2_UP31200)
                         | CFG_OPT(CFG_OPT_K56_V1) | CFG_OPT(CFG_OPT_K56_REAL) | CFG_OPT(CFG_OPT_K56_ALAW)
                         | CFG_OPT(CFG_OPT_V23_HALF) | CFG_OPT(CFG_OPT_V23_CALLER_FWD) | CFG_OPT(CFG_OPT_HST_ADAPT)
                         | CFG_OPT(CFG_OPT_HST_FULL_LEVEL) | CFG_OPT(CFG_OPT_HST_FWD_FULL));
    /* K56flex version 1 with version 2 alone: refused */
    CHECK_EQ_I(settings_apply(&c, "k56_v1=on&k56_v2_only=on", 24, &out, err, sizeof err), SETTINGS_INVALID);
    CHECK(has(err, "k56_v1 = on does nothing with k56_v2_only = on"));
    /* each posted once at most */
    CHECK_EQ_I(apply(&c, "echo_search=off&echo_search=on", &out), SETTINGS_BAD);
    /* port 2's are its own */
    CHECK_EQ_I(apply(&c, "port=2&exact_mode=bell212a", &out), SETTINGS_OK);
    CHECK_EQ_I(out.exact_mode, CFG_EXACT_AUTO);
    CHECK_EQ_I(out.port2.exact_mode, CFG_EXACT_BELL212A);
    CHECK(settings_render_page(&out, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "Answer mode") && has(html, "Incoming calls are set to <b>Bell 212A</b>"));
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.exact_mode, CFG_EXACT_BELL212A);
    CHECK_EQ_I(apply(&c, "port=2&v34_precoding=28800", &out), SETTINGS_OK);
    CHECK_EQ_I(out.v34_precoding, CFG_V34PRE_ON);
    CHECK_EQ_I(out.port2.v34_precoding, CFG_V34PRE_28800);
    CHECK(settings_render_page(&out, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"v34_precoding\""));
    CHECK_EQ_I(apply(&c, "v34_precoding=1", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "port=2&hst_adapt=on&mod_vfc=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.opts, c.opts);
    CHECK_EQ_I(out.port2.opts, c.port2.opts | CFG_OPT(CFG_OPT_HST_ADAPT) | CFG_OPT(CFG_OPT_VFC));
    /* the Modem page posted untouched gives the config back, switches and all */
    c.opts = CFG_OPT(CFG_OPT_TERBO) | CFG_OPT(CFG_OPT_HST_ADAPT) | CFG_OPT(CFG_OPT_V23_HALF) | CFG_OPT(CFG_OPT_V23_EARLY);
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* not on the all-in-one page of scripts, whose post leaves them be */
    CHECK(settings_render_page(&c, SETTINGS_ALL, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "name=\"echo_search\"") && !has(html, "Line repair"));
    CHECK(has(html, "name=\"mod_terbo\" value=\"1\" checked>"));
}
static void test_radius_page(void)
{
    static char ref[SETTINGS_HTML_MAX];
    cfg_t c, out;
    int n, i;

    base(&c);
    CHECK_EQ_I(settings_page_of("/radius", 7), SETTINGS_RADIUS);
    CHECK(strcmp(settings_page_path(SETTINGS_RADIUS), "/radius") == 0);
    n = settings_render_page(&c, SETTINGS_RADIUS, 0, NULL, html, sizeof html);
    CHECK(n > 0 && n == (int)strlen(html));
    CHECK(has(html, "<title>" PAGE_NAME " RADIUS</title>"));
    CHECK(has(html, "<h2>RADIUS</h2>"));
    CHECK(has(html, "<form method=\"post\" action=\"/radius\">"));
    /* in the Users section: its tab is on, its menu has both pages */
    CHECK(has(html, "<a class=\"sel\" href=\"/profiles\">Services</a>"));
    CHECK(has(html, "<a href=\"/dreamcast\">Consoles</a><a class=\"sel\" aria-current=page href=\"/radius\">RADIUS</a>"));
    CHECK(has(html, "<select name=\"radius\"><option value=\"off\" selected>"));
    CHECK(has(html, "name=\"radius_server\" size=\"16\" maxlength=\"15\" value=\"\">"));
    CHECK(has(html, "name=\"radius_port\" size=\"6\" maxlength=\"5\" value=\"1812\">"));
    CHECK(has(html, "<input type=\"password\" name=\"radius_secret\" size=\"24\" maxlength=\"64\" autocomplete=\"new-password\">"));
    CHECK(has(html, "name=\"radius_timeout\" size=\"6\" maxlength=\"5\" value=\"3\">"));
    CHECK(has(html, "name=\"radius_tries\" size=\"6\" maxlength=\"5\" value=\"2\">"));
    /* the BlastRADIUS defence: on unless turned off, and the page says to keep it */
    CHECK(has(html, "<select name=\"radius_require_message_authenticator\"><option value=\"off\">Off: only for an old server that cannot send it</option><option value=\"on\" selected>"));
    CHECK(has(html, "keep it on; turn it off only for an old server that cannot send it"));
    CHECK(has(html, "No secret is set"));
    CHECK(has(html, "goes to the RADIUS server first"));
    CHECK(has(html, "the user list on the Users page decides"));
    CHECK(!has(html, "name=\"user0\"") && !has(html, "name=\"admin_password\""));
    CHECK(has(html, "<input type=\"submit\" class=action value=\"Save Settings\">"));
    /* the untouched page posts back to the same config */
    CHECK(submit(html, body, sizeof body) == 10);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);

    /* turned on: address, port, secret, timeout and tries */
    CHECK_EQ_I(apply(&c, "radius=on&radius_server=192.168.1.10&radius_port=1645&radius_secret=t%26p+s"
                         "&radius_timeout=5&radius_tries=3", &out), SETTINGS_OK);
    CHECK_EQ_I(out.radius_on, 1); CHECK(out.radius_addr == 0xC0A8010Au); CHECK_EQ_I(out.radius_port, 1645);
    CHECK(strcmp(out.radius_secret, "t&p s") == 0);
    CHECK_EQ_I(out.radius_timeout, 5); CHECK_EQ_I(out.radius_tries, 3);
    c = out;
    /* the secret is never shown back; the page says one is set */
    n = settings_render_page(&c, SETTINGS_RADIUS, 0, NULL, html, sizeof html);
    CHECK(n > 0 && !has(html, "t&amp;p") && !has(html, "t&p"));
    CHECK(has(html, "A secret is set. Empty: keep it."));
    CHECK(has(html, "<option value=\"on\" selected>"));
    CHECK(has(html, "value=\"192.168.1.10\">"));
    /* posted back untouched (an empty secret field): the secret is kept */
    CHECK(submit(html, body, sizeof body) == 10);
    { const char *q = strstr(body, "radius_secret="); CHECK(q && (q[14] == '&' || q[14] == 0)); }
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* a new one replaces it */
    CHECK_EQ_I(apply(&c, "radius_secret=other", &out), SETTINGS_OK);
    CHECK(strcmp(out.radius_secret, "other") == 0);
    /* off again: the server and secret stay for later */
    CHECK_EQ_I(apply(&c, "radius=off", &out), SETTINGS_OK);
    CHECK_EQ_I(out.radius_on, 0); CHECK(out.radius_addr == 0xC0A8010Au); CHECK(strcmp(out.radius_secret, "t&p s") == 0);

    /* what is refused, and why, named as the config file names it */
    base(&c);
    CHECK_EQ_I(apply(&c, "radius=on", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] server: needed with enabled = on"));
    CHECK_EQ_I(apply(&c, "radius=on&radius_server=10.0.0.5", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] secret: needed with enabled = on"));
    CHECK_EQ_I(apply(&c, "radius_server=10.0.0", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] server: '10.0.0' is not an IPv4 address"));
    CHECK_EQ_I(apply(&c, "radius_server=127.0.0.1", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] server: 127.0.0.1 is not a usable host address"));
    CHECK_EQ_I(apply(&c, "radius_port=0", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] port: 0 is out of range 1..65535"));
    CHECK_EQ_I(apply(&c, "radius_port=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] port: 'x' is not a number"));
    CHECK_EQ_I(apply(&c, "radius_timeout=11", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] timeout: 11 is out of range 1..10"));
    CHECK_EQ_I(apply(&c, "radius_tries=0", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] tries: 0 is out of range 1..5"));
    CHECK_EQ_I(apply(&c, "radius=maybe", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] enabled: 'maybe' is not one of: on, off"));
    CHECK_EQ_I(apply(&c, "radius_accounting=on&radius_accounting_port=1646&radius_accounting_interval=15", &out), SETTINGS_OK);
    CHECK(out.radius_acct == 1 && out.radius_acct_port == 1646 && out.radius_acct_every == 15);
    CHECK_EQ_I(apply(&c, "radius_accounting_interval=1441", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] accounting_interval: 1441 is out of range 0..1440"));
    CHECK_EQ_I(apply(&c, "radius_require_message_authenticator=off", &out), SETTINGS_OK);
    CHECK_EQ_I(out.radius_require_ma, 0);
    CHECK_EQ_I(apply(&c, "radius_require_message_authenticator=no", &out), SETTINGS_INVALID);
    CHECK(has(err, "[radius] require_message_authenticator: 'no' is not one of: on, off"));
    {
        char b[200]; int k = snprintf(b, sizeof b, "radius_secret=");
        for (i = 0; i < CFG_SECRET_MAX + 1; i++) b[k++] = 'z';
        b[k] = 0;
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_INVALID);
        CHECK(has(err, "[radius] secret: longer than 64 octets"));
    }
    /* the error page shows what was posted, the secret never */
    CHECK_EQ_I(apply(&c, "radius=on&radius_secret=hush", &out), SETTINGS_INVALID);
    CHECK(settings_render_page(&out, SETTINGS_RADIUS, 0, err, html, sizeof html) > 0);
    CHECK(!has(html, "hush"));
    /* with RADIUS on, a login with no user of ours may stand */
    c.n_users = 0;
    CHECK_EQ_I(apply(&c, "radius=on&radius_server=10.0.0.5&radius_secret=k", &out), SETTINGS_OK);

    /* the Users page says whether RADIUS is on, and leads there */
    base(&c);
    CHECK(settings_render_page(&c, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<th>RADIUS</th><td>Disabled</td>"));
    CHECK(has(html, "aria-current=page href=\"/users\">Users</a>"));
    c.radius_on = 1; c.radius_addr = 0x0A000005u; strcpy(c.radius_secret, "k");
    CHECK(settings_render_page(&c, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "Enabled &middot; 10.0.0.5"));
    CHECK(!has(html, "name=\"radius_secret\""));
    /* the Users page's post leaves RADIUS alone */
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* auth none: the page says the server is not asked */
    c.auth = CFG_AUTH_NONE;
    CHECK(settings_render_page(&c, SETTINGS_RADIUS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "is not needed just now: nobody logs in"));
    /* not on the page of all settings, which stays in bounds */
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "name=\"radius_server\""));

    /* the largest page and post: in bounds */
    {
        cfg_t w; char msg[SETTINGS_MSG_MAX];
        worst(&w);
        w.radius_on = 1; w.radius_addr = 0xDFFFFFFEu; w.radius_port = 65535;
        w.radius_timeout = 10; w.radius_tries = 5; w.radius_acct_port = 65535; w.radius_acct_every = 1440; memset(w.radius_secret, 's', CFG_SECRET_MAX);
        memset(msg, '"', sizeof msg - 1); msg[sizeof msg - 1] = '\0';
        n = settings_render_page(&w, SETTINGS_RADIUS, 1, msg, ref, sizeof ref);
        CHECK(n > 0 && n < SETTINGS_HTML_MAX);
        printf("  worst-case RADIUS page %d of %d bytes\n", n, SETTINGS_HTML_MAX);
        n = settings_render_page(&w, SETTINGS_USERS, 1, msg, ref, sizeof ref);
        CHECK(n > 0 && n < SETTINGS_HTML_MAX);
        n = settings_render_html(&w, 1, msg, ref, sizeof ref);
        CHECK(n > 0 && n < SETTINGS_HTML_MAX);
    }
    {
        char b[SETTINGS_BODY_MAX + 1]; int k;
        k = snprintf(b, sizeof b, "radius=off&radius_server=223.255.255.254&radius_port=65535"
                                  "&radius_timeout=10&radius_tries=5&radius_require_message_authenticator=off"
                                  "&radius_secret=");
        for (i = 0; i < CFG_SECRET_MAX; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%%22");
        CHECK(k <= SETTINGS_BODY_MAX);
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_OK);
        CHECK_EQ_I(strspn(out.radius_secret, "\""), CFG_SECRET_MAX);
    }
}

    /* Consent is independent of the recorder and cannot expose a token. */

/* the Fax page (/fax, under Status) */
static size_t fax_cap;
static size_t fax_list(char *buf, size_t cap)
{
    static const char t[] = "<section id=faxes>two faxes</section>\n";
    fax_cap = cap;
    memcpy(buf, t, sizeof t - 1);
    return sizeof t - 1;
}
static size_t fax_full(char *buf, size_t cap) { memset(buf, 'x', cap); return cap; }
static void test_fax_page(void)
{
    cfg_t c, out;
    const char *list, *form;
    int n;

    base(&c);
    strcpy(c.admin_password, "own");
    CHECK_EQ_I(settings_page_of("/fax", 4), SETTINGS_FAX);
    CHECK(strcmp(settings_page_path(SETTINGS_FAX), "/fax") == 0);
    n = settings_render_page(&c, SETTINGS_FAX, 0, NULL, html, sizeof html);
    CHECK(n > 0 && n == (int)strlen(html));
    CHECK(has(html, "<h1>Fax</h1>"));
    CHECK(has(html, "aria-current=page href=\"/fax\">Fax</a>"));
    CHECK(has(html, "name=\"fax_number\" size=\"16\" maxlength=\"15\" value=\"\">"));
    CHECK(has(html, "name=\"fax_id\" size=\"22\" maxlength=\"20\" value=\"+1 800 555 0199\">"));
    CHECK(has(html, "<option value=\"14400\" selected>") && has(html, "<option value=\"2400\">"));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);

    /* the received faxes stand before the form, and never crowd it out */
    settings_set_fax(fax_list);
    CHECK(settings_render_page(&c, SETTINGS_FAX, 0, NULL, html, sizeof html) > 0);
    list = strstr(html, "two faxes"); form = strstr(html, "<form method=\"post\" action=\"/fax\">");
    CHECK(list && form && list < form);
    CHECK(fax_cap > 24000);
    settings_set_fax(fax_full);
    strcpy(c.fax_number, "123456789012345"); strcpy(c.fax_id, "+123 456 789 012 345");
    CHECK(settings_render_page(&c, SETTINGS_FAX, 0, "a message", html, sizeof html) > 0);
    CHECK(has(html, "value=\"123456789012345\">") && has(html, "</html>"));
    settings_set_fax(NULL);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "fax_number"));

    base(&c);
    strcpy(c.admin_password, "own");
    CHECK_EQ_I(apply(&c, "fax_number=329&fax_id=%2B1+555+329&fax_speed=9600", &out), SETTINGS_OK);
    CHECK(!strcmp(out.fax_number, "329") && !strcmp(out.fax_id, "+1 555 329"));
    CHECK_EQ_I(out.fax_max, 9600);
    c = out;
    CHECK_EQ_I(apply(&c, "fax_number=+330+", &out), SETTINGS_OK);     /* blanks around it */
    CHECK(!strcmp(out.fax_number, "330"));
    CHECK_EQ_I(apply(&c, "fax_number=", &out), SETTINGS_OK);
    CHECK(!out.fax_number[0] && !strcmp(out.fax_id, "+1 555 329"));
    CHECK_EQ_I(apply(&c, "fax_number=12", &out), SETTINGS_INVALID);
    CHECK(has(err, "[fax] number: 3 to 15 digits, or empty"));
    CHECK_EQ_I(apply(&c, "fax_number=1234567890123456", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "fax_id=123456789012345678901", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "fax_id=box", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "fax_speed=12000", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "fax_speed=fast", &out), SETTINGS_INVALID);
    /* where faxes are sent: the password is never shown, kept while the
     * address stays and is dropped with it */
    CHECK_EQ_I(apply(&c, "fax_post_url=+ftp%3A%2F%2Fnas.example%2Fin+&fax_post_user=box&fax_post_secret=hush%22", &out), SETTINGS_OK);
    CHECK(!strcmp(out.fax_post_url, "ftp://nas.example/in") && !strcmp(out.fax_post_user, "box") && !strcmp(out.fax_post_secret, "hush\""));
    c = out;
    CHECK(settings_render_page(&c, SETTINGS_FAX, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "value=\"ftp://nas.example/in\"") && has(html, "value=\"box\"") && !has(html, "hush"));
    CHECK(has(html, "not encrypted"));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    CHECK_EQ_I(apply(&c, "fax_post_url=ftp%3A%2F%2Felse.example%2Fin&fax_post_user=box&fax_post_secret=", &out), SETTINGS_OK);
    CHECK(!out.fax_post_secret[0]);
    CHECK_EQ_I(apply(&c, "fax_post_url=&fax_post_secret=new", &out), SETTINGS_OK);
    CHECK(!out.fax_post_url[0] && !out.fax_post_secret[0]);
    CHECK_EQ_I(apply(&c, "fax_post_url=nas", &out), SETTINGS_INVALID);
    /* the limits */
    CHECK_EQ_I(apply(&c, "fax_post_delete=on&fax_keep_hours=72&fax_max_pages=20", &out), SETTINGS_OK);
    CHECK(out.fax_post_delete == 1 && out.fax_keep == 72 && out.fax_pages == 20);
    c = out;
    CHECK(settings_render_page(&c, SETTINGS_FAX, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"fax_keep_hours\" size=\"6\" maxlength=\"5\" value=\"72\">") && has(html, "also those nobody has downloaded"));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    CHECK_EQ_I(apply(&c, "fax_max_pages=0", &out), SETTINGS_INVALID); CHECK(has(err, "[fax] max_pages: "));
    CHECK_EQ_I(apply(&c, "fax_keep_hours=9000", &out), SETTINGS_INVALID); CHECK(has(err, "[fax] keep_hours: "));
    CHECK_EQ_I(apply(&c, "fax_post_delete=1", &out), SETTINGS_INVALID); CHECK(has(err, "[fax] post_delete: "));
    c.admin_password[0] = 0;
    CHECK_EQ_I(apply(&c, "fax_number=329", &out), SETTINGS_INVALID);
    CHECK(has(err, "administrator password"));
}

/* the System page: a zone of the list, or a rule of one's own */
static void test_time_page(void)
{
    cfg_t c, out;
    const char *p;
    int n = 0;
    base(&c);
    CHECK(settings_render_page(&c, SETTINGS_SYSTEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<option value=\"\" selected>UTC</option>") && has(html, "<option value=\"other\">Other: the rule below</option>"));
    for (p = strstr(html, "name=\"time_zone\""); p && (p = strstr(p, "<option value=\"")) != NULL; n++) {
        char rule[80]; size_t k = 0;
        for (p += 15; *p != '"' && k < sizeof rule - 1; ) {
            if (!strncmp(p, "&lt;", 4)) { rule[k++] = '<'; p += 4; } else if (!strncmp(p, "&gt;", 4)) { rule[k++] = '>'; p += 4; } else rule[k++] = *p++;
        }
        rule[k] = 0;
        if (!strcmp(rule, "other")) break;
        CHECK(zone_ok(rule)); if (!zone_ok(rule)) printf("    %s\n", rule);
    }
    CHECK(n > 25);
    CHECK_EQ_I(apply(&c, "time_zone=%3C%2B03%3E-3&time_rule=nonsense", &out), SETTINGS_OK); CHECK(!strcmp(out.time_zone, "<+03>-3"));
    CHECK(settings_render_page(&out, SETTINGS_SYSTEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<option value=\"&lt;+03&gt;-3\" selected>"));
    CHECK_EQ_I(apply(&c, "time_zone=other&time_rule=+IST-2IDT%2CM3.4.4%2F2%2CM10.5.0+", &out), SETTINGS_OK);
    CHECK(!strcmp(out.time_zone, "IST-2IDT,M3.4.4/2,M10.5.0"));
    c = out;
    CHECK(settings_render_page(&c, SETTINGS_SYSTEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<option value=\"other\" selected>") && has(html, "value=\"IST-2IDT,M3.4.4/2,M10.5.0\""));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    CHECK_EQ_I(apply(&c, "time_zone=other&time_rule=Europe%2FBerlin", &out), SETTINGS_INVALID);
    CHECK(has(err, "[system] time_zone: not a rule such as CET-1CEST,M3.5.0,M10.5.0/3"));
    CHECK_EQ_I(apply(&c, "time_zone=other&time_rule=ABCDEF-01ABCDEF%2CM3.5.0%2F02%3A00%3A00%2CM10.5.0%2F03%3A00%3A00", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "time_zone=other", &out), SETTINGS_OK); CHECK(!strcmp(out.time_zone, c.time_zone));
    CHECK(has(html, "<option value=\"dhcp\" selected>From DHCP, else the servers below</option>") && has(html, "name=\"ntp_server1\""));
    CHECK(has(html, "no time server"));
    CHECK_EQ_I(apply(&c, "ntp=servers&ntp_server1=+ntp.example.net+&ntp_server2=192.0.2.7&ntp_serve=on", &out), SETTINGS_OK);
    CHECK(out.ntp == CFG_NTP_SERVERS && !strcmp(out.ntp_server[0], "ntp.example.net") && !strcmp(out.ntp_server[1], "192.0.2.7") && out.ntp_serve);
    c = out;
    CHECK(settings_render_page(&c, SETTINGS_SYSTEM, 0, NULL, html, sizeof html) > 0);
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    CHECK_EQ_I(apply(&c, "ntp_server1=", &out), SETTINGS_OK); CHECK(!out.ntp_server[0][0]);
    CHECK_EQ_I(apply(&c, "ntp_server1=a123456789012345678901234567890123456789012345678901234567890123", &out), SETTINGS_INVALID);
    CHECK(has(err, "[system] ntp_server1: longer than 63 characters"));
    CHECK_EQ_I(apply(&c, "ntp_server2=-w", &out), SETTINGS_INVALID); CHECK(has(err, "[system] ntp_server2: invalid server name"));
}

/* the Calling page */
static size_t calling_lines(char *buf, size_t cap) { static const char t[] = "<p>two lines</p>"; if (cap < sizeof t) return 0; memcpy(buf, t, sizeof t - 1); return sizeof t - 1; }
static void test_calling_page(void)
{
    cfg_t c, out;
    const char *list, *form;
    int i;
    base(&c);
    strcpy(c.admin_password, "own");
    CHECK_EQ_I(settings_page_of("/calling", 8), SETTINGS_CALLING);
    settings_set_calling(calling_lines);
    CHECK(settings_render_page(&c, SETTINGS_CALLING, 0, NULL, html, sizeof html) > 0);
    list = strstr(html, "two lines"); form = strstr(html, "<form method=\"post\" action=\"/calling\">");
    CHECK(list && form && list < form && has(html, "<h1>Calling</h1>"));
    CHECK(!c.call_on && has(html, "</html>"));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    CHECK_EQ_I(apply(&c, "calling=on&call_port1_number=5550101&call_rings=4&call_name=%3Cb%3E+DESK&call_number=%2B1+800+555+0199", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "calling=on&call_port1_number=5550101&call_rings=4&call_name=%3Cb%3E+DESK", &out), SETTINGS_OK);
    CHECK(out.call_on && !strcmp(out.call_number[0], "5550101") && out.call_rings == 4 && !strcmp(out.call_name, "<b> DESK"));
    c = out;
    CHECK(settings_render_page(&c, SETTINGS_CALLING, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "&lt;b&gt; DESK") && has(html, "<a href=/line>Line Settings</a>"));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* a line's own: every caller ID format is in the list once, and the one set is selected */
    for (i = 0; i <= CFG_CID_FORMATS; i++) {
        char want[60]; const char *at;
        c.cid_format = i;
        CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
        snprintf(want, sizeof want, "<option value=\"%s\" selected>", cfg_n_cid[i]);
        at = strstr(html, "name=\"caller_id\""); CHECK(at && strstr(at, want) && strstr(at, want) < strstr(at, "</select>"));
        snprintf(want, sizeof want, "<option value=\"%s\">", cfg_n_cid[i]); CHECK(i == 0 || i == CFG_CID_FORMATS || !has(html, want));
        CHECK(submit(html, body, sizeof body) > 0);
        CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    }
    for (list = html, i = 0; (list = strstr(list, "<optgroup")) != NULL; list++) i++;
    for (list = html; (list = strstr(list, "</optgroup>")) != NULL; list++) i--;
    CHECK_EQ_I(i, 0);
    CHECK_EQ_I(apply(&c, "send_date=off&cadence=eu&standby_voltage=30", &out), SETTINGS_OK);
    CHECK(!out.cid_date && out.ring_cadence == CFG_CADENCE_EU && out.standby_voltage == 30 && out.port2.standby_voltage == c.port2.standby_voltage);
    CHECK_EQ_I(apply(&c, "port=2&standby_voltage=38&caller_id=off", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.ring_25hz, 0);
    for (i = 0; i < 2; i++) {
        c.ring_25hz = i;
        CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, i ? "<option value=\"25\" selected>25 Hz" : "<option value=\"20\" selected>20 Hz"));
        CHECK(submit(html, body, sizeof body) > 0); CHECK(has(body, i ? "ring_frequency=25" : "ring_frequency=20"));
        CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    }
    c.ring_25hz = 0;
    CHECK_EQ_I(apply(&c, "port=2&ring_frequency=25", &out), SETTINGS_OK); CHECK(out.port2.ring_25hz && !out.ring_25hz);
    CHECK_EQ_I(apply(&c, "ring_frequency=50", &out), SETTINGS_INVALID); CHECK(has(err, "[line] ring_frequency: "));
    CHECK_EQ_I(apply(&c, "port=2&standby_voltage=38&caller_id=off", &out), SETTINGS_OK);
    CHECK(out.port2.standby_voltage == 38 && !out.port2.cid_format && out.standby_voltage == c.standby_voltage);
    CHECK_EQ_I(apply(&c, "standby_voltage=52", &out), SETTINGS_INVALID); CHECK(has(err, "[line] standby_voltage: "));
    CHECK_EQ_I(apply(&c, "call_rings=11", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "call_port1_number=5", &out), SETTINGS_INVALID);
    settings_set_calling(NULL);
}

static void test_diag_settings(void)
{
    static char ref[SETTINGS_HTML_MAX];
    cfg_t c, out;
    int n, i;

    base(&c);
    n = settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html);
    CHECK(n > 0);
    CHECK(!c.diag_auto && !has(html, "startup_recording"));
    CHECK(settings_render_page(&c, SETTINGS_SYSTEM, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "diag_upload_url") && !has(html, "GitHub") && !has(html, "daily_form"));
    CHECK_EQ_I(apply(&c, "daily_form=1&daily=1", &out), SETTINGS_OK);
    CHECK(out.update_check && !out.diag_auto);
    CHECK(settings_render_page(&c, SETTINGS_DIAG, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"startup_recording\"") && has(html, "name=\"startup_recording2\""));
    CHECK(has(html, "Automatic reporting is off.") && has(html, "System logs") && has(html, "Call log"));
    CHECK(has(html, "40 seconds") && has(html, "15 seconds") && has(html, "30 days"));
    CHECK(has(html, "Logs exclude dialed numbers, credentials and other calls."));
    CHECK_EQ_I(apply(&c, "diag_auto=1", &out), SETTINGS_OK);
    CHECK(!out.diag_auto);
    {
        cfg_t local = c;
        strcpy(local.admin_password, "test");
        CHECK_EQ_I(apply(&local, "diag_form=1&diag_full=1&diag_auto=1", &out), SETTINGS_INVALID);
        CHECK_EQ_I(apply(&local, "diag_form=1&diag_full=1", &out), SETTINGS_OK);
        CHECK(out.diag_full && !out.diag_auto);
        local = out;
        CHECK_EQ_I(apply(&local, "diag_form=1", &out), SETTINGS_OK);
        CHECK(!out.diag_full && !out.diag_auto);
    }
    CHECK_EQ_I(apply(&c, "diag_form=1&diag_auto=1&startup_recording2=off", &out), SETTINGS_OK);
    CHECK(out.diag_auto && !CFG_ON(&out.port2, CFG_OPT_STARTUP_REC));
    c = out;
    CHECK_EQ_I(apply(&c, "daily_form=1", &out), SETTINGS_OK);
    CHECK(out.diag_auto && !out.update_check);
    CHECK_EQ_I(apply(&c, "diag_form=1", &out), SETTINGS_OK);
    CHECK(!out.diag_auto);
    base(&c);

    /* exercise opt-in for previously disabled ports */
    c.opts &= ~CFG_OPT(CFG_OPT_STARTUP_REC);
    c.port2.opts &= ~CFG_OPT(CFG_OPT_STARTUP_REC);
    CHECK_EQ_I(apply(&c, "startup_recording=on", &out), SETTINGS_OK);
    CHECK(CFG_ON(&out, CFG_OPT_STARTUP_REC) && !CFG_ON(&out.port2, CFG_OPT_STARTUP_REC));
    CHECK_EQ_I(apply(&c, "port=2&startup_recording=on", &out), SETTINGS_OK);
    CHECK(!CFG_ON(&out, CFG_OPT_STARTUP_REC) && CFG_ON(&out.port2, CFG_OPT_STARTUP_REC));
    n = settings_render_page(&out, SETTINGS_DIAG, 0, NULL, html, sizeof html);
    CHECK(has(html, "<select name=\"startup_recording2\"><option value=\"off\">Off</option><option value=\"on\" selected>"));

    /* the System page: the address and the token */
    base(&c);
    n = settings_render_page(&c, SETTINGS_DIAG, 0, NULL, html, sizeof html);
    CHECK(n > 0);
    CHECK(has(html, "<section><h2>Manual uploads</h2>"));
    CHECK(has(html, "<input type=\"text\" name=\"diag_upload_url\" size=\"50\" maxlength=\"160\" placeholder=\"https://example.net/debug/capture\" value=\"\">"));
    CHECK(has(html, "<input type=\"text\" name=\"diag_token_header\" size=\"24\" maxlength=\"40\" value=\"X-Capture-Token\">"));
    CHECK(has(html, "<input type=\"password\" name=\"diag_upload_token\" size=\"24\" maxlength=\"64\" autocomplete=\"new-password\">"));
    CHECK(has(html, "The built-in token, if present, works only for Netstalgia."));
    CHECK(has(html, "Only failed calls can be sent automatically."));
    CHECK(has(html, "retrained at least twice and ended normally."));
    CHECK(has(html, "Custom destinations apply only to manual start-up reports."));

    CHECK(!has(html, "does not check the server's certificate"));
    /* the untouched page posts back to the same config */
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* set both */
    CHECK_EQ_I(apply(&c, "diag_upload_url=+https%3A%2F%2Fdiag.example.net%2Fup%3Fbox%3D7+&diag_upload_token=tok-9f8e7d6c&diag_token_header=+X-Box-Token+", &out),
               SETTINGS_OK);
    CHECK(strcmp(out.diag_url, "https://diag.example.net/up?box=7") == 0);
    CHECK(strcmp(out.diag_token, "tok-9f8e7d6c") == 0);
    CHECK(strcmp(out.diag_header, "X-Box-Token") == 0);
    c = out;
    /* the token never shown back; the address is, and the Modem page names it */
    n = settings_render_page(&c, SETTINGS_DIAG, 0, NULL, html, sizeof html);
    CHECK(n > 0 && !has(html, "tok-9f8e7d6c"));
    CHECK(has(html, "A token is set. Empty: keep it."));
    CHECK(has(html, "value=\"https://diag.example.net/up?box=7\">"));
    n = settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html);
    CHECK(n > 0 && !has(html, "diag.example.net") && !has(html, "tok-9f8e7d6c"));
    for (i = SETTINGS_ALL; i < SETTINGS_PAGES; i++) {
        CHECK(settings_render_page(&c, i, 0, NULL, html, sizeof html) > 0);
        CHECK(!has(html, "tok-9f8e7d6c"));
    }
    /* posted back untouched (an empty token field): kept */
    n = settings_render_page(&c, SETTINGS_DIAG, 0, NULL, html, sizeof html);
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* a new one replaces it; the box removes it */
    CHECK_EQ_I(apply(&c, "diag_upload_token=other", &out), SETTINGS_OK);
    CHECK(strcmp(out.diag_token, "other") == 0);
    CHECK_EQ_I(apply(&c, "diag_token_clear=1", &out), SETTINGS_OK);
    CHECK(out.diag_token[0] == 0 && strcmp(out.diag_url, c.diag_url) == 0);
    /* "on" too (a checked box with no value); anything else is refused */
    CHECK_EQ_I(apply(&c, "diag_token_clear=on", &out), SETTINGS_OK);
    CHECK(out.diag_token[0] == 0 && strcmp(out.diag_url, c.diag_url) == 0);
    CHECK_EQ_I(apply(&c, "diag_token_clear=0", &out), SETTINGS_OK);
    CHECK(strcmp(out.diag_token, c.diag_token) == 0);
    CHECK_EQ_I(apply(&c, "diag_token_clear=off", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] diag_token_clear: 'off' is not 0 or 1"));
    CHECK_EQ_I(apply(&c, "diag_token_clear=onn", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "diag_token_clear=on&diag_upload_token=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] upload_token: a new token and diag_token_clear together"));
    CHECK_EQ_I(apply(&c, "diag_token_clear=1&diag_upload_token=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] upload_token: a new token and diag_token_clear together"));
    /* the address emptied: nothing is sent */
    CHECK_EQ_I(apply(&c, "diag_upload_url=", &out), SETTINGS_OK);
    CHECK(out.diag_url[0] == 0 && strcmp(out.diag_token, "tok-9f8e7d6c") == 0);

    /* refused, named as the config file names it */
    CHECK_EQ_I(apply(&c, "diag_upload_url=ftp%3A%2F%2Fa.example%2F", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] upload_url: not https://HOST[:PORT][/PATH]"));
    CHECK_EQ_I(apply(&c, "diag_upload_url=http%3A%2F%2Fnetstalgia.online%2Fdebug%2Fcapture", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] upload_url: https only: the token and the recording are not sent in the clear"));
    CHECK_EQ_I(apply(&c, "diag_token_header=Content-Length", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] token_header: 1..40 characters of a header name, not one the request has of its own"));
    CHECK_EQ_I(apply(&c, "diag_token_header=X%0D%0AHost", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] token_header: 1..40 characters of a header name"));
    CHECK_EQ_I(apply(&c, "diag_token_header=", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "diag_upload_url=https%3A%2F%2Fa.example%2Fx%0D%0AHost%3A+b", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] upload_url: not https://HOST"));
    CHECK_EQ_I(apply(&c, "diag_upload_token=a%0D%0AX%3A+y", &out), SETTINGS_INVALID);
    CHECK(has(err, "[diag] upload_token: printable ASCII without blanks"));
    CHECK_EQ_I(apply(&c, "diag_upload_token=a+b", &out), SETTINGS_INVALID);
    {
        char b[600]; int k = snprintf(b, sizeof b, "diag_upload_url=https%%3A%%2F%%2F");
        for (i = 0; i < CFG_DIAG_URL_MAX; i++) b[k++] = 'h';
        b[k] = 0;
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_INVALID);
        CHECK(has(err, "[diag] upload_url: longer than 160 characters"));
        k = snprintf(b, sizeof b, "diag_token_header=");
        for (i = 0; i < CFG_DIAG_HEADER_MAX + 1; i++) b[k++] = 'X';
        b[k] = 0;
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_INVALID);
        CHECK(has(err, "[diag] token_header: longer than 40 characters"));
        k = snprintf(b, sizeof b, "diag_upload_url=");
        for (i = 0; i < 3 * CFG_DIAG_URL_MAX; i++) b[k++] = ' ' + 1 + (i % 2) * 0x40;
        b[k] = 0;
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_INVALID);     /* long and odd: refused, never read past */
        k = snprintf(b, sizeof b, "diag_upload_token=");
        for (i = 0; i < CFG_SECRET_MAX + 1; i++) b[k++] = 'z';
        b[k] = 0;
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_INVALID);
        CHECK(has(err, "[diag] upload_token: longer than 64 octets"));
    }
    /* the error page shows what was posted, the token never */
    CHECK_EQ_I(apply(&c, "diag_upload_url=nope&diag_upload_token=hushhush", &out), SETTINGS_INVALID);
    CHECK(settings_render_page(&out, SETTINGS_SYSTEM, 0, err, html, sizeof html) > 0);
    CHECK(!has(html, "hushhush"));
    /* not on the page of all settings, whose post leaves them alone */
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "name=\"diag_upload_url\"") && !has(html, "name=\"startup_recording\""));
    CHECK(submit(html, body, sizeof body) > 0);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(strcmp(out.diag_url, c.diag_url) == 0 && strcmp(out.diag_token, c.diag_token) == 0);

    /* the largest pages and post: in bounds */
    {
        cfg_t w; char msg[SETTINGS_MSG_MAX], b[SETTINGS_BODY_MAX + 1]; int k;
        worst(&w);
        memcpy(w.diag_url, "https://h/", 10); memset(w.diag_url + 10, '&', CFG_DIAG_URL_MAX - 10);
        memset(w.diag_header, 'H', CFG_DIAG_HEADER_MAX);
        memset(w.diag_token, 't', CFG_SECRET_MAX);
        w.opts |= CFG_OPT(CFG_OPT_STARTUP_REC);
        memset(msg, '"', sizeof msg - 1); msg[sizeof msg - 1] = '\0';
        n = settings_render_page(&w, SETTINGS_SYSTEM, 1, msg, ref, sizeof ref);
        CHECK(n > 0 && n < SETTINGS_HTML_MAX);
        printf("  worst-case System page %d of %d bytes\n", n, SETTINGS_HTML_MAX);
        n = settings_render_page(&w, SETTINGS_MODEM, 1, msg, ref, sizeof ref);
        CHECK(n > 0 && n < SETTINGS_HTML_MAX);
        printf("  worst-case Modem page %d of %d bytes\n", n, SETTINGS_HTML_MAX);
        k = snprintf(b, sizeof b, "update_check=on&admin_password=");
        for (i = 0; i < CFG_SECRET_MAX; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%%22");
        k += snprintf(b + k, sizeof b - (size_t)k, "&diag_upload_url=https%%3A%%2F%%2Fh%%2F");
        for (i = 0; i < CFG_DIAG_URL_MAX - 10; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%%26");
        k += snprintf(b + k, sizeof b - (size_t)k, "&diag_token_header=");
        for (i = 0; i < CFG_DIAG_HEADER_MAX; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%%7E");
        k += snprintf(b + k, sizeof b - (size_t)k, "&diag_upload_token=");
        for (i = 0; i < CFG_SECRET_MAX; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%%7E");
        k += snprintf(b + k, sizeof b - (size_t)k, "&diag_token_clear=0");
        CHECK(k <= SETTINGS_BODY_MAX);
        CHECK_EQ_I(apply(&c, b, &out), SETTINGS_OK);
        CHECK_EQ_I((int)strlen(out.diag_url), CFG_DIAG_URL_MAX);
        CHECK_EQ_I((int)strspn(out.diag_token, "~"), CFG_SECRET_MAX);
        CHECK_EQ_I((int)strspn(out.diag_header, "~"), CFG_DIAG_HEADER_MAX);
    }
}

static void test_port2(void)
{
    cfg_t c, out;
    int n;

    CHECK_EQ_I(settings_page_of("/line2", 6), SETTINGS_LINE2);
    CHECK_EQ_I(settings_page_of("/modem2", 7), SETTINGS_MODEM2);
    CHECK(strcmp(settings_page_path(SETTINGS_LINE2), "/line2") == 0);
    CHECK(strcmp(settings_page_path(SETTINGS_MODEM2), "/modem2") == 0);

    base(&c);
    strcpy(c.line_number, "5551111"); c.rings = 2;
    strcpy(c.port2.line_number, "5559999"); c.port2.rings = 3; c.port2.line_tones = CFG_TONES_EU;
    c.port2.modulations = CFG_MOD_V34 | CFG_MOD_V21; c.port2.max_down = 28800; c.port2.max_up = 9600;

    /* port 1's pages point at port 2's and the other way round */
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<div class=tabs><a class=sel aria-current=page>Line 1</a> <a href=\"/line2\">Line 2</a></div>"));
    CHECK(has(html, "value=\"5551111\"")); CHECK(!has(html, "5559999"));
    CHECK(!has(html, "name=\"port\""));
    CHECK(settings_render_page(&c, SETTINGS_LINE2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<div class=tabs><a href=\"/line\">Line 1</a> <a class=sel aria-current=page>Line 2</a></div>"));
    CHECK(has(html, "<form method=\"post\" action=\"/line2\">"));
    CHECK(has(html, "<input type=\"hidden\" name=\"port\" value=\"2\">"));
    CHECK(has(html, "value=\"5559999\"")); CHECK(!has(html, "5551111"));
    CHECK(has(html, "name=\"rings\" size=\"6\" maxlength=\"5\" value=\"3\""));
    CHECK(has(html, "<option value=\"eu\" selected>"));
    CHECK(has(html, "aria-current=page href=\"/line\">Line Settings</a>"));
    CHECK(!has(html, "name=\"mod_v90\"")); CHECK(!has(html, "name=\"user0\""));
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<div class=tabs><a class=sel aria-current=page>Line 1</a> <a href=\"/modem2\">Line 2</a></div>"));
    CHECK(has(html, "name=\"mod_v90\" value=\"1\" checked>"));
    CHECK(settings_render_page(&c, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<div class=tabs><a href=\"/modem\">Line 1</a> <a class=sel aria-current=page>Line 2</a></div>"));
    CHECK(has(html, "<input type=\"hidden\" name=\"port\" value=\"2\">"));
    CHECK(has(html, "name=\"mod_v90\" value=\"1\">"));
    CHECK(has(html, "name=\"mod_v34\" value=\"1\" checked>"));
    CHECK(has(html, "name=\"max_downstream\" size=\"6\" maxlength=\"5\" value=\"28800\""));
    CHECK(has(html, "name=\"mod_v92\" value=\"1\" checked>"));
    CHECK(has(html, "aria-current=page href=\"/modem\">Modem Settings</a>"));
    /* V.92 per port: the same field name, the hidden port=2 says whose it is */
    CHECK_EQ_I(apply(&c, "port=2&mod_v92=0", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.v92, 0); CHECK_EQ_I(out.v92, 1);
    CHECK(settings_render_page(&out, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"mod_v92\" value=\"1\"> V.92"));
    CHECK(settings_render_page(&out, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"mod_v92\" value=\"1\" checked>"));
    CHECK(settings_render_page(&out, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "name=\"mod_v92\""));
    CHECK_EQ_I(apply(&c, "mod_v92=0", &out), SETTINGS_OK);
    CHECK_EQ_I(out.v92, 0); CHECK_EQ_I(out.port2.v92, 1);
    CHECK_EQ_I(apply(&c, "port=2&mod_v92=on", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem2] mod_v92: 'on' is not 0 or 1") == 0);
    CHECK_EQ_I(apply(&c, "port=2&max_upstream=48000", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.max_up, 48000); CHECK_EQ_I(out.max_up, 33600);
    CHECK_EQ_I(apply(&c, "port=2&max_upstream=48001", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem2] max_upstream: 48001 is out of range 300..48000") == 0);
    /* the transmit level per port: -30 to -6 dBm0 */
    CHECK_EQ_I(apply(&c, "port=2&tx_level=-6", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.tx_level, -6); CHECK_EQ_I(out.tx_level, -12);
    CHECK(settings_render_page(&out, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"tx_level\" size=\"6\" maxlength=\"5\" value=\"-6\">"));
    CHECK_EQ_I(apply(&c, "tx_level=-30", &out), SETTINGS_OK);
    CHECK_EQ_I(out.tx_level, -30); CHECK_EQ_I(out.port2.tx_level, -12);
    CHECK_EQ_I(apply(&c, "port=2&tx_level=-5", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem2] tx_level: -5 is out of range -30..-6") == 0);
    CHECK_EQ_I(apply(&c, "tx_level=-31", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "tx_level=loud", &out), SETTINGS_INVALID);
    /* V.90's and V.92's highest downstream power per port: -16 to -6 dBm0 */
    CHECK_EQ_I(apply(&c, "port=2&v90_level=-9", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.v90_level, -9); CHECK_EQ_I(out.v90_level, -12); CHECK_EQ_I(out.port2.tx_level, -12);
    CHECK(settings_render_page(&out, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"v90_level\" size=\"6\" maxlength=\"5\" value=\"-9\">"));
    CHECK_EQ_I(apply(&c, "v90_level=-16", &out), SETTINGS_OK);
    CHECK_EQ_I(out.v90_level, -16); CHECK_EQ_I(out.port2.v90_level, -12);
    CHECK_EQ_I(apply(&c, "port=2&v90_level=-5", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem2] v90_level: -5 is out of range -16..-6") == 0);
    CHECK_EQ_I(apply(&c, "v90_level=-17", &out), SETTINGS_INVALID);

    /* a post with port=2 changes port 2 and nothing of port 1 */
    CHECK_EQ_I(apply(&c, "port=2&number=777&rings=4&tones=us", &out), SETTINGS_OK);
    CHECK(strcmp(out.port2.line_number, "777") == 0); CHECK_EQ_I(out.port2.rings, 4);
    CHECK_EQ_I(out.port2.line_tones, CFG_TONES_US);
    CHECK(strcmp(out.line_number, "5551111") == 0); CHECK_EQ_I(out.rings, 2);
    CHECK_EQ_I(out.port2.modulations, CFG_MOD_V34 | CFG_MOD_V21);
    CHECK_EQ_I(apply(&c, "mods=1&mod_v22bis=1&max_upstream=2400&port=2", &out), SETTINGS_OK);
    CHECK_EQ_I(out.port2.modulations, CFG_MOD_V22BIS); CHECK_EQ_I(out.port2.max_up, 2400);
    CHECK_EQ_I(out.modulations, CFG_MOD_ALL); CHECK_EQ_I(out.max_up, 33600);
    CHECK(out.port2.ppp_peer == c.port2.ppp_peer && out.ppp_peer == c.ppp_peer);
    /* port=1 is port 1 */
    CHECK_EQ_I(apply(&c, "port=1&number=5", &out), SETTINGS_OK);
    CHECK(strcmp(out.line_number, "5") == 0); CHECK(strcmp(out.port2.line_number, "5559999") == 0);
    /* shared settings in the same post stay shared */
    CHECK_EQ_I(apply(&c, "port=2&auth=login&number=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.auth, CFG_AUTH_LOGIN); CHECK(strcmp(out.port2.line_number, "1") == 0);
    /* what is wrong is named with the port's section */
    CHECK_EQ_I(apply(&c, "port=2&rings=99", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem2] rings: 99 is out of range 1..10") == 0);
    CHECK_EQ_I(apply(&c, "port=2&tones=xx", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line2] tones: 'xx' is not one of: us, eu") == 0);
    CHECK_EQ_I(apply(&c, "port=2&max_downstream=x", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem2] max_downstream: 'x' is not a number") == 0);
    CHECK_EQ_I(apply(&c, "port=2&auth=zz", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] auth: 'zz' is not one of: none, login") == 0);
    /* not a port */
    CHECK_EQ_I(apply(&c, "port=3&number=5", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&c, "port=&number=5", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&c, "port=2&port=2", &out), SETTINGS_BAD);

    /* untouched forms of port 2 post back to the config they came from */
    CHECK(settings_render_page(&c, SETTINGS_LINE2, 0, NULL, html, sizeof html) > 0);
    n = submit(html, body, sizeof body);
    CHECK_EQ_I(n, 17);                      /* the three switches of the Dreamcast tab are not among them */
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&out, &c, sizeof c) == 0);
    CHECK(settings_render_page(&c, SETTINGS_MODEM2, 0, NULL, html, sizeof html) > 0);
    n = submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&out, &c, sizeof c) == 0);
}

static void test_pages(void)
{
    static const struct { int page; const char *path, *tab, *has, *hasnt[4]; } pg[] = {
        { SETTINGS_LINE,    "/line",    "Line Settings", "name=\"number\"",
          { "name=\"mod_v90\"", "name=\"user0\"", "name=\"address\"", "name=\"admin_password\"" } },
        { SETTINGS_MODEM,   "/modem",   "Modem Settings", "name=\"mod_v90\"",
          { "name=\"number\"", "name=\"user0\"", "name=\"address\"", "name=\"admin_password\"" } },
        { SETTINGS_USERS,   "/users",   "Users",   "name=\"add\" value=\"Add User\"",
          { "name=\"number\"", "name=\"mod_v90\"", "name=\"address\"", "name=\"admin_password\"" } },
        { SETTINGS_NETWORK, "/network", "Network", "name=\"gateway\"",
          { "name=\"number\"", "name=\"mod_v90\"", "name=\"user0\"", "name=\"admin_password\"" } },
        { SETTINGS_SYSTEM,  "/system",  "System",  "name=\"admin_password\"",
          { "name=\"number\"", "name=\"mod_v90\"", "name=\"user0\"", "name=\"address\"" } },
    };
    cfg_t c, out;
    char want[80];
    size_t i, k;

    base(&c);
    for (i = 0; i < sizeof pg / sizeof pg[0]; i++) {
        int n = settings_render_page(&c, pg[i].page, 0, NULL, html, sizeof html);
        CHECK(n > 0 && n == (int)strlen(html));
        snprintf(want, sizeof want, "<form method=\"post\" action=\"%s\">", pg[i].path);
        CHECK(has(html, want));
        snprintf(want, sizeof want, "aria-current=page href=\"%s\">%s</a>", pg[i].path, pg[i].tab);
        CHECK(has(html, want));
        CHECK(has(html, pg[i].has));
        for (k = 0; k < 4; k++) CHECK(!has(html, pg[i].hasnt[k]));
        CHECK(has(html, "<a href=\"/\">Status</a>") && has(html, "href=\"/logout\">Logout</a>"));
        CHECK(!has(html, "href=\"/config\"") && !has(html, "href=\"/settings\""));
        CHECK(has(html, "<input type=\"submit\" class=action value=\"Save Settings\">"));
        /* the restart form is on the system page only */
        CHECK(has(html, "action=\"/restart\"") == (pg[i].page == SETTINGS_SYSTEM));
        /* an untouched page posts back to exactly the config it came from */
        CHECK(submit(html, body, sizeof body) > 0);
        CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
        CHECK(memcmp(&c, &out, sizeof c) == 0);
        /* saved and error lines */
        CHECK(settings_render_page(&c, pg[i].page, 1, NULL, html, sizeof html) > 0);
        CHECK(has(html, "<p><b>Settings saved.</b></p>"));
        CHECK(settings_render_page(&c, pg[i].page, 0, "x<y", html, sizeof html) > 0);
        CHECK(has(html, "<p><b>Not saved:</b> x&lt;y</p>"));
    }
    /* the path of a page and back */
    CHECK(strcmp(settings_page_path(SETTINGS_NETWORK), "/network") == 0);
    CHECK(strcmp(settings_page_path(SETTINGS_ALL), "/settings") == 0);
    CHECK_EQ_I(settings_page_of("/users", 6), SETTINGS_USERS);
    CHECK_EQ_I(settings_page_of("/settings", 9), SETTINGS_ALL);
    CHECK_EQ_I(settings_page_of("/user", 5), -1);
    CHECK_EQ_I(settings_page_of("/usersx", 7), -1);
}

static void test_apply(void)
{
    cfg_t cur, out, want;

    /* everything a browser sends */
    base(&cur);
    CHECK_EQ_I(apply(&cur,
        "number=%2A70%235550000&tones=eu&rings=3&busy_chance=25&drop_mean=90&session_limit=240"
        "&idle_timeout=15&mods=1&mod_v90=1&mod_v22=1&max_downstream=33600&max_upstream=9600&mod_v92=1"
        "&auth=login&login_pap=1&user0=alice&pass0=&user1=bob&pass1=new+pass%21&user2=&pass2=&user3=dave&pass3=d%26d"
        "&user4=&pass4=&user5=&pass5=&user6=&pass6=&user7=&pass7=&user8=&pass8=&user9=&pass9="
        "&user10=&pass10=&user11=&pass11=&user12=&pass12=&user13=&pass13=&user14=&pass14="
        "&user15=&pass15=&admin_password=hunter2", &out), SETTINGS_OK);
    CHECK(err[0] == '\0');
    want = cur;
    strcpy(want.line_number, "*70#5550000");
    want.line_tones = CFG_TONES_EU; want.rings = 3; want.busy_chance = 25;
    want.drop_mean_min = 90; want.session_limit_min = 240; want.idle_timeout_min = 15;
    want.modulations = CFG_MOD_V90 | CFG_MOD_V22;
    want.bell103 = 0; want.bell212a = 0;    /* the whole Modulations row posted: unchecked is off */
    want.max_down = 33600; want.max_up = 9600; want.v92 = 1;
    want.logins = CFG_LOGINS_DEFAULT | CFG_LOGIN_PAP;
    memset(want.users, 0, sizeof want.users);
    want.n_users = 3;
    strcpy(want.users[0].name, "alice"); strcpy(want.users[0].secret, "SECRET-A");  /* kept */
    strcpy(want.users[1].name, "bob");   strcpy(want.users[1].secret, "new pass!"); /* changed */
    strcpy(want.users[2].name, "dave");  strcpy(want.users[2].secret, "d&d");       /* carol gone */
    strcpy(want.admin_password, "hunter2");
    CHECK(memcmp(&out, &want, sizeof out) == 0);
    CHECK_EQ_I(out.mru, 576);
    CHECK_EQ_I(out.status_port, 8080);
    CHECK_EQ_I(cfg_validate(&out, err, sizeof err), CFG_OK);

    /* nothing posted, nothing changed; one field posted, one field changed */
    CHECK_EQ_I(apply(&cur, "", &out), SETTINGS_OK);
    CHECK(memcmp(&out, &cur, sizeof out) == 0);
    CHECK_EQ_I(apply(&cur, "busy_chance=50", &out), SETTINGS_OK);
    want = cur; want.busy_chance = 50;
    CHECK(memcmp(&out, &want, sizeof out) == 0);

    /* number: empty and `any` mean any */
    CHECK_EQ_I(apply(&cur, "number=", &out), SETTINGS_OK);
    CHECK(out.line_number[0] == '\0');
    CHECK_EQ_I(apply(&cur, "number=any", &out), SETTINGS_OK);
    CHECK(out.line_number[0] == '\0');
    CHECK_EQ_I(apply(&cur, "number=01234567890123456789", &out), SETTINGS_OK);
    CHECK(strcmp(out.line_number, "01234567890123456789") == 0);
    /* numbers may have blanks around them and leading zeros */
    CHECK_EQ_I(apply(&cur, "rings=+07+&idle_timeout=%2010", &out), SETTINGS_OK);
    CHECK_EQ_I(out.rings, 7);
    CHECK_EQ_I(out.idle_timeout_min, 10);
    /* percent escapes in either case, + is a blank, %2B is a plus */
    CHECK_EQ_I(apply(&cur, "user5=a%2bb+c%2Fd&pass5=%7e%7E+%2B", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_users, 4);
    CHECK(strcmp(out.users[3].name, "a+b c/d") == 0);
    CHECK(strcmp(out.users[3].secret, "~~ +") == 0);
    /* octets above 127 are taken as they come */
    CHECK_EQ_I(apply(&cur, "user0=jos%C3%A9&pass0=%ff%01", &out), SETTINGS_OK);
    CHECK(strcmp(out.users[0].name, "jos\xc3\xa9") == 0);
    CHECK(strcmp(out.users[0].secret, "\xff\x01") == 0);
    CHECK_EQ_I(apply(&cur, "user0=jos\xc3\xa9&pass0=x", &out), SETTINGS_OK);
    CHECK(strcmp(out.users[0].name, "jos\xc3\xa9") == 0);

    /* modulations: with `mods` the checkboxes are the whole set */
    CHECK_EQ_I(apply(&cur, "mods=1&mod_v34=1&mod_v32bis=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_V34 | CFG_MOD_V32BIS);
    CHECK_EQ_I(apply(&cur, "mods=1&mod_v21=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_V21);
    CHECK_EQ_I(apply(&cur, "mod_v21=1&mods=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_V21);
    CHECK_EQ_I(apply(&cur, "mods=1", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[modem] modulations: empty list") == 0);
    /* without it each field switches one modulation */
    CHECK_EQ_I(apply(&cur, "mod_v90=0", &out), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_ALL & ~CFG_MOD_V90);
    cur.modulations = CFG_MOD_V90;
    CHECK_EQ_I(apply(&cur, "mod_v22bis=1&mod_v90=0", &out), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_V22BIS);
    CHECK_EQ_I(apply(&cur, "mods=0&mod_v21=1", &out), SETTINGS_OK);
    CHECK_EQ_I(out.modulations, CFG_MOD_V90 | CFG_MOD_V21);
    cur.modulations = CFG_MOD_ALL;

    /* the admin password: kept, set, removed */
    strcpy(cur.admin_password, "old");
    CHECK_EQ_I(apply(&cur, "admin_password=", &out), SETTINGS_OK);
    CHECK(strcmp(out.admin_password, "old") == 0);
    CHECK_EQ_I(apply(&cur, "admin_password=n%65w", &out), SETTINGS_OK);
    CHECK(strcmp(out.admin_password, "new") == 0);
    CHECK_EQ_I(apply(&cur, "admin_password=&admin_clear=1", &out), SETTINGS_OK);
    CHECK(out.admin_password[0] == '\0');
    CHECK_EQ_I(apply(&cur, "admin_clear=0", &out), SETTINGS_OK);
    CHECK(strcmp(out.admin_password, "old") == 0);
    CHECK_EQ_I(apply(&cur, "admin_clear=1&admin_password=x", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[status] admin_password: a new password and admin_clear together") == 0);
    CHECK_EQ_I(apply(&cur, "admin_password="
        "0123456789012345678901234567890123456789012345678901234567890123", &out), SETTINGS_OK);
    CHECK_EQ_I(strlen(out.admin_password), 64);
    CHECK_EQ_I(apply(&cur, "admin_password="
        "01234567890123456789012345678901234567890123456789012345678901234", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[status] admin_password: password is longer than 64 octets") == 0);
    CHECK(strcmp(out.admin_password, "old") == 0);
}

static void test_callback(void)
{
    cfg_t cur, out;
    base(&cur);
    cur.users[1].back = CFG_BACK_REQUIRED;
    CHECK_EQ_I(apply(&cur, "callback=on&user0=alice&pass0=&back0=1&user1=bob&pass1=&back1=2", &out), SETTINGS_OK);
    CHECK(out.callback == 1 && out.users[0].back == CFG_BACK_OPTIONAL && out.users[1].back == CFG_BACK_REQUIRED);
    /* a form without the field keeps it, Off clears it */
    CHECK_EQ_I(apply(&cur, "user0=alice&pass0=&user1=bob&pass1=", &out), SETTINGS_OK); CHECK_EQ_I(out.users[1].back, CFG_BACK_REQUIRED);
    CHECK_EQ_I(apply(&cur, "user0=alice&pass0=&user1=bob&pass1=&back1=0", &out), SETTINGS_OK); CHECK_EQ_I(out.users[1].back, CFG_BACK_OFF);
    {
        static const char *const bad[] = { "3", "", "12", "-", "required" };
        char t[80]; size_t i;
        for (i = 0; i < sizeof bad / sizeof *bad; i++) {
            snprintf(t, sizeof t, "user0=alice&pass0=&back0=%s", bad[i]);
            CHECK_EQ_I(apply(&cur, t, &out), SETTINGS_INVALID); CHECK(strstr(err, "callback: 0 off, 1 optional or 2 required") != NULL);
        }
    }
    CHECK_EQ_I(apply(&cur, "back0=1&back0=2", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&cur, "back16=1", &out), SETTINGS_BAD);
    /* neither Calling nor a line's number stands in the way of saving; the page says what is missing */
    cur.callback = 1; cur.call_on = 1; strcpy(cur.call_number[0], "5550101"); cur.call_number[1][0] = 0;
    CHECK_EQ_I(apply(&cur, "calling=off", &out), SETTINGS_OK); CHECK_EQ_I(apply(&cur, "call_port1_number=5550103", &out), SETTINGS_OK);
    CHECK_EQ_I(apply(&cur, "callback_number=match", &out), SETTINGS_OK); CHECK_EQ_I(out.callback_number, CFG_BACKNUM_MATCH);
    CHECK_EQ_I(apply(&cur, "callback_number=1", &out), SETTINGS_INVALID);
    settings_set_two_ports(1);
    CHECK(settings_render_page(&cur, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<option value=\"show\" selected>Show only</option><option value=\"match\">Must match the line</option><option value=\"line\">Choose the line by number</option>") && !has(html, "has no number"));
    cur.callback_number = CFG_BACKNUM_MATCH;
    CHECK(settings_render_page(&cur, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0); CHECK(has(html, "Line 2 has no number, so none matches it"));
    strcpy(cur.call_also[1][0], "5550102");
    CHECK(settings_render_page(&cur, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0); CHECK(!has(html, "has no number") && has(html, "goes to the line of the first call."));
    CHECK_EQ_I(apply(&cur, "callback_number=line", &out), SETTINGS_OK); CHECK_EQ_I(out.callback_number, CFG_BACKNUM_LINE);
    CHECK(settings_render_page(&out, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0); CHECK(has(html, "<option value=\"line\" selected>") && has(html, "Without one the call goes to"));
    /* one line: there is nothing to choose */
    settings_set_two_ports(0);
    CHECK(settings_render_page(&cur, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0); CHECK(!has(html, "Choose the line"));
    settings_set_two_ports(1);
    /* the further numbers of a line */
    CHECK_EQ_I(apply(&cur, "call_port1_also=%2B1+555-0177%2C5550178", &out), SETTINGS_OK); CHECK(!strcmp(out.call_also[0][0], "15550177") && !strcmp(out.call_also[0][1], "5550178"));
    CHECK(settings_render_page(&out, SETTINGS_CALLING, 0, NULL, html, sizeof html) > 0); CHECK(has(html, "name=\"call_port1_also\"") && has(html, " value=\"15550177, 5550178\">") && has(html, " value=\"5550102\">"));
    CHECK_EQ_I(apply(&out, "call_port1_also=", &out), SETTINGS_OK); CHECK(!out.call_also[0][0][0]);
    CHECK_EQ_I(apply(&cur, "call_port1_also=5550102", &out), SETTINGS_INVALID); CHECK(strstr(err, "port2_also: 5550102 is in port1_also too") != NULL);
    CHECK_EQ_I(apply(&cur, "call_port1_also=1%2C2x", &out), SETTINGS_INVALID); CHECK(strstr(err, "[calling] port1_also: 2 to 15 digits each") != NULL);
    CHECK(settings_render_page(&cur, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<select name=\"back0\"><option value=\"0\" selected>Off</option><option value=\"1\">Optional</option><option value=\"2\">Required</option></select>"));
    CHECK(has(html, "<select name=\"back1\"><option value=\"0\">Off</option><option value=\"1\">Optional</option><option value=\"2\" selected>Required</option></select>"));
}

static void test_users(void)
{
    cfg_t cur, out;
    char b[512];

    base(&cur);
    /* empty password, known name: kept, also when the rows move */
    CHECK_EQ_I(apply(&cur, "user0=carol&pass0=&user1=alice&pass1=&user2=bob&pass2=", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_users, 3);
    CHECK(strcmp(out.users[0].name, "carol") == 0 && strcmp(out.users[0].secret, "") == 0);
    CHECK(strcmp(out.users[1].name, "alice") == 0 && strcmp(out.users[1].secret, "SECRET-A") == 0);
    CHECK(strcmp(out.users[2].name, "bob") == 0 && strcmp(out.users[2].secret, "SECRET-B") == 0);
    /* only a password posted: that row's password changes */
    CHECK_EQ_I(apply(&cur, "pass1=fresh", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_users, 3);
    CHECK(strcmp(out.users[1].name, "bob") == 0 && strcmp(out.users[1].secret, "fresh") == 0);
    CHECK(strcmp(out.users[0].secret, "SECRET-A") == 0);
    /* a row removed: the rest closes up, unused rows are all zero */
    CHECK_EQ_I(apply(&cur, "user0=", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_users, 2);
    CHECK(strcmp(out.users[0].name, "bob") == 0 && strcmp(out.users[0].secret, "SECRET-B") == 0);
    CHECK(strcmp(out.users[1].name, "carol") == 0);
    CHECK(out.users[2].name[0] == '\0' && out.users[2].secret[0] == '\0');
    {
        cfg_t z;
        memset(&z, 0, sizeof z);
        CHECK(memcmp(&out.users[2], &z.users[2], sizeof out.users[2]) == 0);
    }
    /* a new name in a far row */
    CHECK_EQ_I(apply(&cur, "user15=zed&pass15=zz", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_users, 4);
    CHECK(strcmp(out.users[3].name, "zed") == 0 && strcmp(out.users[3].secret, "zz") == 0);
    /* a new or renamed user needs a password: no silent empty secret */
    CHECK_EQ_I(apply(&cur, "user1=robert&pass1=", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user 'robert': a new user needs a password") == 0);
    CHECK_EQ_I(out.n_users, 3);                 /* the form shows the name again */
    CHECK(strcmp(out.users[1].name, "robert") == 0 && out.users[1].secret[0] == '\0');
    CHECK_EQ_I(apply(&cur, "user7=new", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user 'new': a new user needs a password") == 0);
    CHECK_EQ_I(apply(&cur, "user1=robert&pass1=r", &out), SETTINGS_OK);
    CHECK(strcmp(out.users[1].name, "robert") == 0 && strcmp(out.users[1].secret, "r") == 0);
    CHECK_EQ_I(apply(&cur, "user9=%3Cb%3E%01&pass9=", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user '<b>?': a new user needs a password") == 0);
    /* a password that belongs to no name */
    CHECK_EQ_I(apply(&cur, "user1=&pass1=oops", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user 2: password without a name") == 0);
    CHECK_EQ_I(apply(&cur, "pass9=oops", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user 10: password without a name") == 0);
    /* the same name twice */
    CHECK_EQ_I(apply(&cur, "user1=alice&pass1=", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user: name 'alice' already defined") == 0);
    /* all users removed while authentication is on */
    CHECK_EQ_I(apply(&cur, "user0=&user1=&user2=", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] auth: login needs at least one user") == 0);
    CHECK_EQ_I(out.n_users, 0);
    CHECK_EQ_I(apply(&cur, "user0=&user1=&user2=&auth=none", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_users, 0);
    CHECK_EQ_I(out.auth, CFG_AUTH_NONE);
    /* lengths: 63 and 64 octets fit, one more does not */
    snprintf(b, sizeof b, "user3=%063d&pass3=%064d", 0, 0);
    CHECK_EQ_I(apply(&cur, b, &out), SETTINGS_OK);
    CHECK_EQ_I(strlen(out.users[3].name), 63);
    CHECK_EQ_I(strlen(out.users[3].secret), 64);
    snprintf(b, sizeof b, "user3=%064d&pass3=x", 0);
    CHECK_EQ_I(apply(&cur, b, &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user 4: name is longer than 63 octets") == 0);
    snprintf(b, sizeof b, "user3=x&pass3=%065d", 0);
    CHECK_EQ_I(apply(&cur, b, &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[ppp] user 4: password is longer than 64 octets") == 0);
    snprintf(b, sizeof b, "user3=%0300d&pass3=x", 0);
    CHECK_EQ_I(apply(&cur, b, &out), SETTINGS_INVALID);
    /* a full table */
    {
        cfg_t full;
        int i, n = 0;
        cfg_default(&full);
        for (i = 0; i < CFG_MAX_USERS; i++)
            n += snprintf(body + n, sizeof body - (size_t)n, "%suser%d=u%d&pass%d=p%d", i ? "&" : "", i, i, i, i);
        CHECK_EQ_I(apply(&full, body, &out), SETTINGS_OK);
        CHECK_EQ_I(out.n_users, CFG_MAX_USERS);
        CHECK(strcmp(out.users[15].name, "u15") == 0 && strcmp(out.users[15].secret, "p15") == 0);
    }
    /* the page: the users there are and one new row; Add fills it */
    {
        cfg_t c2, o2; int k;
        base(&c2);
        CHECK(settings_render_page(&c2, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
        CHECK(!has(html, "name=\"user3\"") && has(html, "<p class=bottom><input class=secondary type=\"submit\" name=\"add\" value=\"Add User\" data-tpl="));
    CHECK(has(html, "<button type=button class=remove hidden>Remove</button>"));
        /* the template, outside the form, for the script */
        CHECK(has(html, "</form>\n<template id=\"utpl\"><tr class=\"new\"><td>New</td><td><input type=\"text\" name=\"userIDX\""));
        CHECK(has(html, "name=\"passIDX\"") && has(html, "data-tpl=\"utpl\" data-rows=\"urows\" data-max=\"16\""));
        CHECK(has(html, "<tbody id=\"urows\">"));
        /* Add: the form saved as it is, and the button said so */
        CHECK_EQ_I(apply(&c2, "user0=alice&pass0=&add=Add", &o2), SETTINGS_OK);
        CHECK_EQ_I(settings_added(), 1); CHECK_EQ_I(o2.n_users, 3);
        CHECK_EQ_I(apply(&c2, "user0=alice&pass0=", &o2), SETTINGS_OK); CHECK_EQ_I(settings_added(), 0);
        CHECK_EQ_I(apply(&c2, "add=Add&add=Add", &o2), SETTINGS_BAD);
        /* then the page with an empty row, which a second post fills in */
        CHECK(settings_render_page_add(&c2, SETTINGS_USERS, 1, 1, NULL, html, sizeof html) > 0);
        CHECK(has(html, "<tr class=\"new\"><td>New</td><td><input type=\"text\" name=\"user3\" size=\"24\" maxlength=\"63\" value=\"\">"));
        CHECK(!has(html, "name=\"user4\""));
        CHECK_EQ_I(apply(&c2, "user3=dave&pass3=d4ve", &o2), SETTINGS_OK);
        CHECK_EQ_I(o2.n_users, 4); CHECK(strcmp(o2.users[3].name, "dave") == 0 && strcmp(o2.users[3].secret, "d4ve") == 0);
        /* the next page: dave, and no empty row of its own */
        CHECK(settings_render_page(&o2, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, "value=\"dave\"") && !has(html, "name=\"user4\""));
        /* full: no new row, no Add */
        c2.n_users = CFG_MAX_USERS;
        for (k = 0; k < CFG_MAX_USERS; k++) { snprintf(c2.users[k].name, sizeof c2.users[k].name, "u%d", k); strcpy(c2.users[k].secret, "s"); }
        CHECK(settings_render_page(&c2, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, "name=\"user15\" size=\"24\" maxlength=\"63\" value=\"u15\">") && !has(html, "name=\"user16\""));
        CHECK(has(html, "value=\"Add User\" disabled") && has(html, "16 of 16"));
        CHECK(settings_render_page_add(&c2, SETTINGS_USERS, 0, 1, NULL, html, sizeof html) > 0);
        CHECK(!has(html, "name=\"user16\""));            /* Add cannot go past 16 */
    }
}

static void test_invalid(void)
{
    static const struct { const char *body; const char *what; } bad[] = {
        { "number=555-1234", "[line] number: only 0-9 * # are allowed" },
        { "number=555+1234", "[line] number: only 0-9 * # are allowed" },
        { "number=012345678901234567890", "[line] number: longer than 20 characters" },
        { "tones=uk", "[line] tones: 'uk' is not one of: us, eu" },
        { "tones=", "[line] tones: '' is not one of: us, eu" },
        { "tones=US", "[line] tones: 'US' is not one of: us, eu" },
        { "rings=0", "[modem] rings: 0 is out of range 1..10" },
        { "rings=11", "[modem] rings: 11 is out of range 1..10" },
        { "rings=", "[modem] rings: '' is not a number" },
        { "rings=two", "[modem] rings: 'two' is not a number" },
        { "rings=-1", "[modem] rings: '-1' is not a number" },
        { "rings=1.5", "[modem] rings: '1.5' is not a number" },
        { "rings=1+1", "[modem] rings: '1 1' is not a number" },
        { "rings=0x2", "[modem] rings: '0x2' is not a number" },
        { "rings=1234567890", "[modem] rings: '1234567890' is not a number" },
        { "rings=%3Cb%3E%ff", "[modem] rings: '<b>?' is not a number" },
        { "busy_chance=101", "[line] busy_chance: 101 is out of range 0..100" },
        { "busy_chance=50%25", "[line] busy_chance: '50%' is not a number" },
        { "drop_mean=10081", "[line] drop_mean: 10081 is out of range 0..10080" },
        { "session_limit=999999999", "[line] session_limit: 999999999 is out of range 0..10080" },
        { "idle_timeout=10081", "[line] idle_timeout: 10081 is out of range 0..10080" },
        { "auth=mschap", "[ppp] auth: 'mschap' is not one of: none, login" },
        { "ppp_form=1", "[ppp] logins: a login needs at least one method" },
        { "login_mschapv2=0&login_mschapv1=0&mppe=required", "[ppp] mppe: required needs MS-CHAP v2 or MS-CHAP v1 under logins" },
        { "auth=none&mppe=required", "[ppp] mppe: required needs auth = login" },
        { "mschap1_lm_ok=1&mppe=required", "[ppp] mppe: required cannot go with mschap1_lm_ok, which makes no keys" },
        { "mppe_128=0&mppe_56=0&mppe_40=0", "[ppp] mppe_bits: encryption needs at least one key length" },
        { "auth=none&callback=on", "[ppp] callback: a user is called back after a login, so auth = login is needed" },
        { "callback_wait=2", "[ppp] callback_wait: 2 is out of range 3..255" },
        { "mru=67", "[ppp] mru: 67 is out of range 68..1500" },
        { "echo_interval=3601", "[ppp] echo_interval: 3601 is out of range 0..3600" },
        { "mppe=on", "[ppp] mppe: 'on' is not one of: request, off, required" },
        { "vj=2", "[ppp] vj: '2' is not 0 or 1" },
        { "max_downstream=56001", "[modem] max_downstream: 56001 is out of range 300..56000" },
        { "max_upstream=299", "[modem] max_upstream: 299 is out of range 300..48000" },
        { "max_upstream=48001", "[modem] max_upstream: 48001 is out of range 300..48000" },
        { "mod_v92=2", "[modem] mod_v92: '2' is not 0 or 1" },
        { "mod_v92=", "[modem] mod_v92: '' is not 0 or 1" },
        { "mod_v90=on", "[modem] mod_v90: 'on' is not 0 or 1" },
        { "mod_v21=", "[modem] mod_v21: '' is not 0 or 1" },
        { "mods=yes", "[modem] mods: 'yes' is not 0 or 1" },
        { "admin_clear=2", "[status] admin_clear: '2' is not 0 or 1" },
        { "mod_vfc=on", "[modem] mod_vfc: 'on' is not 0 or 1" },
        { "mod_terbo=2", "[modem] mod_terbo: '2' is not 0 or 1" },
        { "echo_search=1", "[modem] echo_search: '1' is not one of: on, off" },
        { "hst_fwd_full=", "[modem] hst_fwd_full: '' is not one of: on, off" },
        /* the first problem is the one reported */
        { "rings=99&busy_chance=x", "[line] busy_chance: 'x' is not a number" },
        { "busy_chance=x&tones=uk", "[line] busy_chance: 'x' is not a number" },
    };
    cfg_t cur, out;
    size_t i;

    base(&cur);
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int r = apply(&cur, bad[i].body, &out);
        CHECK(r == SETTINGS_INVALID && strcmp(err, bad[i].what) == 0);
        if (r != SETTINGS_INVALID || strcmp(err, bad[i].what) != 0)
            printf("  case %d: r %d, want \"%s\"\n           got \"%s\"\n", (int)i, r, bad[i].what, err);
    }
    /* the candidate keeps what was understood, for the form */
    CHECK_EQ_I(apply(&cur, "rings=5&busy_chance=x&tones=eu", &out), SETTINGS_INVALID);
    CHECK_EQ_I(out.rings, 5);
    CHECK_EQ_I(out.busy_chance, 10);
    CHECK_EQ_I(out.line_tones, CFG_TONES_EU);
    CHECK_EQ_I(apply(&cur, "number=555-1234", &out), SETTINGS_INVALID);
    CHECK(strcmp(out.line_number, "555-1234") == 0);
    /* tiny and absent message buffers */
    {
        char small[8];
        memset(small, '#', sizeof small);
        CHECK_EQ_I(settings_apply(&cur, "rings=0", 7, &out, small, 4), SETTINGS_INVALID);
        CHECK(memcmp(small, "[mo\0####", 8) == 0);
        CHECK_EQ_I(settings_apply(&cur, "rings=0", 7, &out, NULL, 0), SETTINGS_INVALID);
        CHECK_EQ_I(settings_apply(&cur, "rings=2", 7, &out, NULL, 0), SETTINGS_OK);
    }
}

static void test_malformed(void)
{
    static const char *const bad[] = {
        "rings",                        /* no = */
        "=3",
        "&",
        "rings=3&",
        "&rings=3",
        "rings=3&&tones=eu",
        "rings=3&rings=3",              /* twice */
        "user3=a&pass3=b&user3=a",
        "mod_v90=1&mod_v90=1",
        "ring=3",                       /* unknown */
        "Rings=3",
        "rings%20=3",
        "r%69ngs=3",
        "user16=x&pass16=y",
        "user=x",
        "user00=x",
        "user1x=x",
        "user-1=x",
        "pass=x",
        "pass016=x",
        "wan=dhcp",
        "addr=10.0.0.1",
        "peer=1500",
        "port=81",
        "listen=off",
        "rings=3;tones=eu",
        "rings=%",                      /* percent escapes */
        "rings=%1",
        "rings=%zz",
        "rings=%1g",
        "rings=3%",
        "rings=%u0033",
        "user3=a%00b&pass3=x",          /* NUL */
        "pass3=%00",
        "rings=%00",
        "rings=3=4",
        "rings=3\r\n",
        "rings=3\n",
        "user3=a b&pass3=x",            /* raw blank and control octets */
        "user3=a\tb&pass3=x",
        "user3=a\x7f&pass3=x",
    };
    cfg_t cur, out;
    size_t i;

    base(&cur);
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        int r;
        memset(&out, 0x55, sizeof out);
        r = apply(&cur, bad[i], &out);
        CHECK(r == SETTINGS_BAD && memcmp(&out, &cur, sizeof out) == 0);
        if (r != SETTINGS_BAD) printf("  case %d: r %d \"%s\"\n", (int)i, r, err);
    }
    /* a raw NUL octet anywhere */
    CHECK_EQ_I(settings_apply(&cur, "rings=3\0", 8, &out, err, sizeof err), SETTINGS_BAD);
    CHECK_EQ_I(settings_apply(&cur, "rings=\0" "3", 8, &out, err, sizeof err), SETTINGS_BAD);
    CHECK_EQ_I(settings_apply(&cur, "ri\0gs=3", 7, &out, err, sizeof err), SETTINGS_BAD);
    CHECK_EQ_I(settings_apply(&cur, "\0", 1, &out, err, sizeof err), SETTINGS_BAD);
    /* malformed wins over invalid, wherever it comes */
    CHECK_EQ_I(apply(&cur, "rings=99&tones=%", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&cur, "rings=%&tones=uk", &out), SETTINGS_BAD);
    /* only len octets are read */
    CHECK_EQ_I(settings_apply(&cur, "rings=3&bogus=1", 7, &out, err, sizeof err), SETTINGS_OK);
    CHECK_EQ_I(out.rings, 3);
    CHECK_EQ_I(settings_apply(&cur, "rings=3&bogus=1", 0, &out, err, sizeof err), SETTINGS_OK);
}

/* a phone port as a serial port: each port's own field */
static void test_serial_port(void)
{
    cfg_t c, out;
    cfg_default(&c);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"serial_port\""));
    CHECK_EQ_I(apply(&c, "serial_port=2301", &out), SETTINGS_OK);
    CHECK_EQ_I(out.serial_port, 2301); CHECK_EQ_I(out.port2.serial_port, 0);
    CHECK_EQ_I(apply(&out, "port=2&serial_port=2302", &c), SETTINGS_OK);
    CHECK_EQ_I(c.serial_port, 2301); CHECK_EQ_I(c.port2.serial_port, 2302);
    CHECK_EQ_I(apply(&c, "port=2&serial_port=2301", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line2] serial_port: 2301 is [line] serial_port too") == 0);
    CHECK_EQ_I(apply(&c, "serial_port=65536", &out), SETTINGS_INVALID);
    /* the one computer allowed; empty: any */
    CHECK(has(html, "name=\"serial_allow\"") && has(html, "Not encrypted"));
    CHECK_EQ_I(apply(&c, "serial_allow=192.168.7.9", &out), SETTINGS_OK);
    CHECK_EQ_I(out.serial_allow[0].addr, 0xC0A80709); CHECK_EQ_I(out.port2.serial_allow[0].mask, 0);
    CHECK_EQ_I(apply(&out, "port=2&serial_allow=192.168.7.10%2C+192.168.8.5%2F24", &c), SETTINGS_OK);
    CHECK_EQ_I(c.serial_allow[0].addr, 0xC0A80709); CHECK_EQ_I(c.port2.serial_allow[0].addr, 0xC0A8070A);
    CHECK_EQ_I(c.port2.serial_allow[1].addr, 0xC0A80800); CHECK(c.port2.serial_allow[1].mask == 0xFFFFFF00u);
    CHECK(settings_render_page(&c, SETTINGS_LINE2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "Allowed IPs") && has(html, "value=\"192.168.7.10, 192.168.8.0/24\""));
    CHECK_EQ_I(apply(&c, "port=2&serial_allow=192.168.7.10+192.168.1.300", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line2] serial_allow: '192.168.1.300' is not an IP address or subnet") == 0);
    CHECK(memcmp(out.port2.serial_allow, c.port2.serial_allow, sizeof c.port2.serial_allow) == 0);
    {   /* one entry too many, and a text that has no room */
        char post[900] = "serial_allow=";
        int i;
        for (i = 0; i < 17; i++) sprintf(post + strlen(post), "192.168.%d.128%%2F25+", 100 + i);
        CHECK_EQ_I(apply(&c, post, &out), SETTINGS_INVALID);
        CHECK(strcmp(err, "[line] serial_allow: '192.168.116.128/25' is one too many: 16 entries at most") == 0);
        strcpy(post, "serial_allow="); memset(post + 13, '+', 700); strcpy(post + 713, "10.0.0.1");
        CHECK_EQ_I(apply(&c, post, &out), SETTINGS_INVALID);
        CHECK(strcmp(err, "[line] serial_allow: longer than 640 characters") == 0);
    }
    CHECK_EQ_I(apply(&c, "serial_allow=", &out), SETTINGS_OK);
    CHECK_EQ_I(out.serial_allow[0].mask, 0);
    CHECK_EQ_I(apply(&c, "serial_allow=192.168.7", &out), SETTINGS_INVALID);
    /* the numbers it answers */
    CHECK(has(html, "name=\"serial_numbers\""));
    CHECK_EQ_I(apply(&c, "serial_numbers=5551234%2C+_555%5B2-5%5DXXX", &out), SETTINGS_OK);
    CHECK(strcmp(out.serial_numbers[0], "5551234") == 0 && strcmp(out.serial_numbers[1], "_555[2-5]XXX") == 0);
    CHECK_EQ_I(out.serial_numbers[2][0], 0); CHECK_EQ_I(out.port2.serial_numbers[0][0], 0);
    CHECK_EQ_I(apply(&out, "port=2&serial_numbers=_77.", &c), SETTINGS_OK);
    CHECK(strcmp(c.port2.serial_numbers[0], "_77.") == 0 && strcmp(c.serial_numbers[0], "5551234") == 0);
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "value=\"5551234, _555[2-5]XXX\""));
    /* turned off, the list stays */
    CHECK_EQ_I(apply(&c, "serial_port=0", &out), SETTINGS_OK);
    CHECK(strcmp(out.serial_numbers[0], "5551234") == 0);
    CHECK_EQ_I(apply(&c, "serial_numbers=555-1234", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line] serial_numbers: '555-1234' is not 3 to 15 digits or a pattern") == 0);
    CHECK_EQ_I(apply(&c, "port=2&number=5551234", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line] serial_numbers: 5551234 is the number of port 2") == 0);
    CHECK_EQ_I(apply(&c, "snum0=5551234&smode0=ppp&sname0=x", &out), SETTINGS_INVALID);
    CHECK(strcmp(err, "[line] serial_numbers: 5551234 is listed under [services]") == 0);
    {   /* the longest list and one entry more */
        char post[900] = "serial_numbers=";
        int i;
        for (i = 0; i < 16; i++) sprintf(post + strlen(post), "%s2222222222222%02d", i ? "%2C+" : "", i);
        CHECK_EQ_I(apply(&c, post, &out), SETTINGS_OK);
        CHECK(strcmp(out.serial_numbers[15], "222222222222215") == 0);
        strcat(post, "%2C333");
        CHECK_EQ_I(apply(&c, post, &out), SETTINGS_INVALID);
        CHECK(strcmp(err, "[line] serial_numbers: '333' is one too many: 16 entries at most") == 0);
        strcpy(post, "serial_numbers="); memset(post + 15, '+', 700); strcpy(post + 715, "5551234");
        CHECK_EQ_I(apply(&c, post, &out), SETTINGS_INVALID);
        CHECK(strcmp(err, "[line] serial_numbers: longer than 640 characters") == 0);
    }
    CHECK_EQ_I(apply(&c, "serial_numbers=", &out), SETTINGS_OK);
    CHECK_EQ_I(out.serial_numbers[0][0], 0);
}

/* ---- page and decoder together --------------------------------------------- */

static void test_round_trip(void)
{
    cfg_t c, out;
    int n, i;

    /* an untouched form posts back to exactly the config it came from */
    cfg_default(&c);
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    n = submit(html, body, sizeof body);
    CHECK_EQ_I(n, 2 + 9 + 1 + 1 + 6 + 2 + 3 + 4 * 1 + 1 + 6 + 1 + 1 + 1 + 1 + 5 + 1 + 1 + 1 + 1 + 1 + 4 + 4 + 1 + 1 + 1 + 13 + 6);     /* + the System page's six of the time */    /* no user: the new row only; + the Modem page's v42, v42bis, bell103, bell212a, v23, mnp, hst, tx_level and v90_level */     /* service, v92, x2, k56, the Dreamcast server fields and switches, the Saturn one, dns_relay, ipv6, the Internet / PPP page's */
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);

    base(&c);
    strcpy(c.admin_password, "ADMIN-SECRET");
    c.modulations = CFG_MOD_V22;
    c.v92 = 1; c.max_up = 48000;
    c.line_tones = CFG_TONES_EU;
    strcpy(c.users[0].name, "\"><i>&' +%=;\\");
    strcpy(c.users[1].name, "jos\xc3\xa9 \xe2\x82\xac");
    CHECK(settings_render_html(&c, 1, NULL, html, sizeof html) > 0);
    submit(html, body, sizeof body);
    CHECK(!has(body, "SECRET"));
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);

    /* rows that cannot be edited stay as they are, in place */
    memset(c.users[1].name, 0, sizeof c.users[1].name);
    strcpy(c.users[1].name, "caf\xe9\x01");
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    n = submit(html, body, sizeof body);
    CHECK_EQ_I(n, 2 + 9 + 1 + 1 + 1 + 2 + 3 + 4 * 3 - 1 + 1 + 6 + 1 + 1 + 1 + 1 + 5 + 1 + 1 + 1 + 1 + 1 + 4 + 4 + 1 + 1 + 1 + 13 + 6);     /* the three users; + the Modem page's seven, tx_level and v90_level */     /* + x2, k56, dns_relay, ipv6, the Internet / PPP page's */
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);

    /* the largest post a browser can make from the form fits the limit:
     * every name and password at full length, every octet as %HH */
    worst(&c);
    c.rings = 10; c.busy_chance = 100; c.drop_mean_min = c.session_limit_min = 10080;
    c.idle_timeout_min = 10080; c.max_down = 56000; c.max_up = 48000; c.tx_level = -30;
    memset(c.line_number, '#', CFG_NUMBER_MAX);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    {
        char *p = body + strlen(body);
        /* now type a 64 octet password into every field */
        for (i = 0; i < CFG_MAX_USERS; i++) {
            char f[24], *q;
            int k;
            snprintf(f, sizeof f, "pass%d=", i);
            q = strstr(body, f);
            CHECK(q != NULL && (q[strlen(f)] == '&' || q[strlen(f)] == '\0'));
            if (!q) break;
            q += strlen(f);
            memmove(q + 3 * CFG_SECRET_MAX, q, strlen(q) + 1);
            for (k = 0; k < CFG_SECRET_MAX; k++) memcpy(q + 3 * k, "%22", 3);
        }
        p = strstr(body, "admin_password=");
        CHECK(p != NULL && (p[15] == '&' || p[15] == '\0'));
        if (p) {
            memmove(p + 15 + 3 * CFG_SECRET_MAX, p + 15, strlen(p + 15) + 1);
            for (i = 0; i < CFG_SECRET_MAX; i++) memcpy(p + 15 + 3 * i, "%22", 3);
        }
    }
    n = (int)strlen(body);
    printf("  largest form body %d of %d bytes\n", n, SETTINGS_BODY_MAX);
    CHECK(n > 6000 && n <= SETTINGS_BODY_MAX);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    for (i = 0; i < CFG_MAX_USERS; i++) {
        CHECK(memcmp(out.users[i].name, c.users[i].name, sizeof c.users[i].name) == 0);
        CHECK_EQ_I(strspn(out.users[i].secret, "\""), CFG_SECRET_MAX);
    }
    CHECK_EQ_I(strspn(out.admin_password, "\""), CFG_SECRET_MAX);
}

static uint32_t rnd_state = 0x9e3779b9u;
static uint32_t rnd(void)
{
    rnd_state ^= rnd_state << 13; rnd_state ^= rnd_state >> 17; rnd_state ^= rnd_state << 5;
    return rnd_state;
}

/* random and damaged bodies: the decoder returns one of its three answers,
 * an accepted config is valid, a refused body changes nothing, and what
 * comes out can always be rendered */
static void test_fuzz(void)
{
    static const char *const words[] = { "rings", "tones", "number", "user0", "pass0", "user15", "pass15",
        "mods", "mod_v90", "admin_password", "admin_clear", "auth", "busy_chance", "max_upstream", "mod_v92", "on",
        "=", "=", "=", "&", "&", "%", "%41", "%00", "+", "1", "0", "eu", "chap", "x", "5551234", "\xff" };
    static const char seed[] = "number=5550000&tones=eu&rings=3&mods=1&mod_v90=1&auth=login"
                               "&user0=alice&pass0=&user4=dave&pass4=dd&admin_password=";
    cfg_t cur, out;
    int iter, counts[3] = { 0, 0, 0 }, wrong = 0;

    base(&cur);
    for (iter = 0; iter < 5000; iter++) {
        size_t n = 0, i;
        int r, kind = (int)(rnd() % 3u);
        if (kind == 0) {
            n = rnd() % 200u;
            for (i = 0; i < n; i++) body[i] = (char)rnd();
        } else if (kind == 1) {
            unsigned k = 1u + rnd() % 3u;
            n = sizeof seed - 1;
            memcpy(body, seed, n);
            while (k--) body[rnd() % n] = rnd() % 4u ? "&=%+0123456789abcx"[rnd() % 18u] : (char)rnd();
        } else {
            unsigned k = 1u + rnd() % 14u;
            while (k--) {
                const char *w = words[rnd() % 30u];
                memcpy(body + n, w, strlen(w));
                n += strlen(w);
            }
        }
        memset(&out, 0xaa, sizeof out);
        r = settings_apply(&cur, body, n, &out, err, sizeof err);
        if (r == SETTINGS_OK) {
            counts[0]++;
            if (cfg_validate(&out, NULL, 0) != CFG_OK || err[0] != '\0') wrong++;
        } else if (r == SETTINGS_INVALID) {
            counts[1]++;
            if (err[0] == '\0' || strlen(err) >= sizeof err) wrong++;
        } else if (r == SETTINGS_BAD) {
            counts[2]++;
            if (memcmp(&out, &cur, sizeof out) != 0) wrong++;
        } else {
            wrong++;
        }
        if (settings_render_html(&out, 0, r == SETTINGS_INVALID ? err : NULL, html, sizeof html) <= 0) wrong++;
        if (has(html, "SECRET")) wrong++;
        if (wrong) { printf("  iter %d kind %d r %d\n", iter, kind, r); break; }
    }
    CHECK_EQ_I(wrong, 0);
    printf("  fuzz: ok=%d invalid=%d malformed=%d\n", counts[0], counts[1], counts[2]);
    CHECK(counts[0] > 0 && counts[1] > 0 && counts[2] > 0);
}

/* the Services page: the owner's numbers, the switch, Netstalgia's list */
static int rows_called, rows_shown; static size_t rows_fill;
static size_t fill_rows(const cfg_t *c, char *buf, size_t cap, int *shown, int *left)
{
    size_t n = 0; static const char row[] = "<tr><td>13855961775</td><td>&quot;&quot;&quot;&quot;&quot;&quot;&quot;&quot;</td><td>raw</td><td>h:1</td></tr>\n";
    (void)c; rows_called++; *shown = 0; *left = 0;
    while (n + sizeof row - 1 <= cap && (size_t)*shown < rows_fill) { memcpy(buf + n, row, sizeof row - 1); n += sizeof row - 1; (*shown)++; }
    *left = (int)(rows_fill - (size_t)*shown); rows_shown = *shown;
    return n;
}
static void test_routes(void)
{
    cfg_t c, out, back;
    char text[CFG_TEXT_MAX];
    const char *why;
    cfg_service_t e;
    int n, progress;
    base(&c);
    CHECK_EQ_I(apply(&c, "pname0=Slow&pmods0=4&prings0=2&lns=192.0.2.10&tunnel_secret=private-test", &out), SETTINGS_OK);
    c = out;
    CHECK_EQ_I(apply(&c, "snum0=_55.&smode0=ppp&sprofile0=1&sname0=Local"
                         "&snum1=_55N%5B1-4%5DX&smode1=l2tp&sname1=Tunnel"
                         "&snum2=55212&smode2=webtv&sname2=TV", &out), SETTINGS_OK);
    CHECK(cfg_route(&out, "55", &progress) == NULL && progress == 1);
    CHECK(cfg_route(&out, "551", &progress) == out.services && progress == 3);
    CHECK(cfg_route(&out, "55214", &progress) == out.services+1 && progress == 2);
    CHECK(cfg_route(&out, "55212", &progress) == out.services+2 && progress == 2);
    CHECK(cfg_route(&out, "555*", NULL) == NULL);
    CHECK(cfg_svc_parse("_55. - ppp X", 12, &e, &why) < 0);
    CHECK(settings_render_page(&out, SETTINGS_L2TP, 0, NULL, html, sizeof html) > 0 && !has(html, "private-test"));
    CHECK(cfg_write(&out, 0, text, sizeof text) > 0 && !strstr(text, "private-test"));
    n = cfg_write(&out, 1, text, sizeof text);
    CHECK(n > 0 && strstr(text, "ppp@1") && strstr(text, "private-test"));
    CHECK_EQ_I(cfg_parse(&back, "routes", text, strlen(text), err, sizeof err), 0);
    CHECK(back.lns == out.lns && !strcmp(back.tunnel_secret, out.tunnel_secret));
    CHECK(!memcmp(back.profiles, out.profiles, sizeof out.profiles));
    CHECK(!memcmp(back.services, out.services, sizeof out.services));
    CHECK_EQ_I(apply(&out, "tunnel_clear=1&tunnel_secret=sample", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "tunnel_clear=1", &c), SETTINGS_OK);
    CHECK(!c.tunnel_secret[0]);
    CHECK_EQ_I(apply(&out, "realm=example.net", &c), SETTINGS_OK);
    CHECK(!strcmp(c.realm, "example.net"));
    CHECK_EQ_I(apply(&out, "realm=a..b", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "smode0=radius", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "pname0=", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "lns=", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "snum0=_5%5B9-2%5D", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "snum0=_5.X", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "sprofile1=6", &c), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&out, "sname0=Edited", &c), SETTINGS_OK);
    CHECK_EQ_I(c.services[0].profile, 1);
    CHECK_EQ_I(c.services[1].mode, CFG_SVC_L2TP);
}

static int two_numbers(const cfg_t *c, int i, settings_number_t *n)
{
    static const settings_number_t fixed[] = {
        { "time", "3034944774", "Time service", "/network", 3, "off: the clock is not set" },
        { "bbs", "8002273425", "BBS directory", "/bbs", 2, NULL } };
    (void)c;
    if (i > 1) return 0;
    *n = fixed[i];
    return 1;
}
/* the Dialplan page: the built-in numbers, each at its own anchor and with a
 * link to the page where it is set */
static void test_built_in_numbers(void)
{
    cfg_t c;
    base(&c);
    strcpy(c.line_number, "5551234"); c.port2.line_number[0] = 0; c.fax_number[0] = 0;
    c.service = CFG_SERVICE_INTERNET; c.port2.service = CFG_SERVICE_WEBTV; c.svc_netstalgia = 0;
    settings_set_two_ports(1); settings_set_numbers(two_numbers);
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<tr id=line1><td><a href=/line>5551234</a></td><td><a href=/line>Line 1: Internet</a></td><td>1</td></tr>"));
    CHECK(has(html, "<tr id=line2><td><a href=/line2>any number</a></td><td><a href=/line2>Line 2: WebTV</a></td><td>2</td></tr>"));
    CHECK(has(html, "<tr class=muted id=fax><td><a href=/fax>none</a></td><td><a href=/fax>Fax</a></td><td>off: no fax number set</td></tr>"));
    CHECK(has(html, "<tr class=muted id=time><td><a href=/network>303 494 4774</a></td>"));
    CHECK(has(html, "<tr id=bbs><td><a href=/bbs>800 227 3425</a></td><td><a href=/bbs>BBS directory</a></td><td>2</td></tr>"));
    CHECK(has(html, "<tr class=muted id=netstalgia>"));
    CHECK(has(html, "<tr class=muted id=call1><td><a href=/calling>none</a></td><td><a href=/calling>Ring line 1</a></td><td>off under Calling</td></tr>"));
    c.call_on = 1; strcpy(c.call_number[0], "201"); strcpy(c.call_number[1], "202");
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<tr class=muted id=call1><td><a href=/calling>201</a></td><td><a href=/calling>Ring line 1</a></td><td>off: the other line's service cannot dial it</td></tr>"));
    CHECK(has(html, "<tr id=call2><td><a href=/calling>202</a></td><td><a href=/calling>Ring line 2</a></td><td>1</td></tr>"));
    c.port2.service = CFG_SERVICE_INTERNET;
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<tr id=call1><td><a href=/calling>201</a></td><td><a href=/calling>Ring line 1</a></td><td>2</td></tr>"));
    strcpy(c.call_also[0][0], "5550101"); strcpy(c.call_also[0][1], "5550103");
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<tr id=call1><td><a href=/calling>201</a><small class=mark>callback: 5550101, 5550103</small></td>") && has(html, "<tr id=call2><td><a href=/calling>202</a></td>"));
    c.call_also[0][0][0] = c.call_also[0][1][0] = 0;
    c.port2.service = CFG_SERVICE_SATURN;
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "Ring line 2</a></td><td>off: a Saturn line is not called</td></tr>"));
    c.port2.service = CFG_SERVICE_WEBTV;
    strcpy(c.fax_number, "5559999"); c.svc_netstalgia = 1;
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<tr id=fax><td><a href=/fax>5559999</a></td><td><a href=/fax>Fax</a></td><td>1</td></tr>"));
    CHECK(has(html, "<tr id=netstalgia>"));
    settings_set_numbers(NULL);
}

/* the words of a mark, its colour and its link, and which pages have marks */
static settings_mark_t the_mark;
static int asked;
static int give_mark(const cfg_t *c, int row, int i, settings_mark_t m[SETTINGS_MARKS])
{
    (void)c;
    asked++;
    if (row != SETTINGS_ROW_OWN || i) return 0;
    m[0] = the_mark;
    return 1;
}
static void test_marks(void)
{
    static const struct { settings_mark_t m; const char *want; } t[] = {
        { { SETTINGS_MARK_NEVER, 0, SETTINGS_BY_OWN, 4, 1, 0, 0, "555" }, "<small class=\"mark never\">Never reached: <a href=#n5>555</a> connects first</small>" },
        { { SETTINGS_MARK_NEVER, 1, SETTINGS_BY_LINE, 0, 1, 0, 0, "555" }, "<small class=\"mark never\">Line 1: never reached: <a href=#line1>555</a> (Line 1) connects first</small>" },
        { { SETTINGS_MARK_NEVER, 0, SETTINGS_BY_OWN, 1, 0, 2, 1, "_XXX" }, "<small class=\"mark never\">Never reached: <a href=#n2>_XXX</a> and 2 more take these numbers</small>" },
        { { SETTINGS_MARK_NEVER, 0, SETTINGS_BY_BOARD, 0, 0, 0, 1, "227" }, "<small class=\"mark never\">Never reached: <a href=#board>BBS boards</a> take these numbers</small>" },
        { { SETTINGS_MARK_NEVER, 0, SETTINGS_BY_LIST, 6, 0, 0, 0, "5550100" }, "<small class=\"mark never\">Never reached: <a href=#s7>5550100</a> (Netstalgia) takes this number</small>" },
        { { SETTINGS_MARK_NEVER, 0, SETTINGS_BY_SERIAL, 17, 0, 0, 1, "_555X" }, "<small class=\"mark never\">Never reached: <a href=/line2>_555X</a> (serial port, Line 2) takes these numbers</small>" },
        { { SETTINGS_MARK_WEBTV, 0, 0, 0, 0, 0, 0, NULL }, "<small class=\"mark never\">Never reached: every line is for WebTV</small>" },
        { { SETTINGS_MARK_WITH1, 0, SETTINGS_BY_FAX, 0, 1, 0, 0, "800" }, "<small class=mark>Only with 1 in front: <a href=#fax>800</a> (fax) connects first</small>" },
        { { SETTINGS_MARK_PREFIX, 0, SETTINGS_BY_OWN, 0, 1, 0, 0, "555" }, "<small class=mark>Only with *68 or *69: <a href=#n1>555</a> connects first</small>" },
        { { SETTINGS_MARK_CUT, 2, SETTINGS_BY_OWN, 0, 1, 1, 1, "555" }, "<small class=mark>Line 2: cut short at <a href=#n1>555</a> and 1 more</small>" },
        { { SETTINGS_MARK_CUT, 1, SETTINGS_BY_FAR, 1, 1, 0, 0, "611" }, "<small class=mark>Line 1: cut short at <a href=#call2>611</a> (Ring line 2)</small>" },
        { { SETTINGS_MARK_SATURN, 2, 0, 0, 0, 0, 1, NULL }, "<small class=mark>Line 2: not on a Saturn line</small>" },
        { { SETTINGS_MARK_UNKNOWN, 0, 0, 0, 0, 0, 1, NULL }, "<small class=mark>Not checked</small>" },
        { { SETTINGS_MARK_SUM, 0, 0, 3, 0, 2, 0, NULL }, "<small class=\"mark never\">2 of 3 never reached</small>" },
        { { SETTINGS_MARK_BEING, 0, 0, 0, 0, 0, 0, NULL }, "<small class=mark>Being checked</small>" },
    };
    char buf[200], small[30];
    cfg_t c;
    size_t i;
    base(&c);
    c.n_services = 1;
    strcpy(c.services[0].number, "5550100"); strcpy(c.services[0].name, "x"); strcpy(c.services[0].host, "h"); c.services[0].port = 23;
    settings_set_marks(give_mark, count_begin);
    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        the_mark = t[i].m;
        CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
        CHECK(settings_marks_on() && has(html, t[i].want));
        CHECK(settings_mark_html(buf, sizeof buf, &the_mark) == strlen(t[i].want) && !strcmp(buf, t[i].want));
        CHECK_EQ_I(settings_mark_html(small, sizeof small, &the_mark), 0);
    }
    /* none on a form that comes back, on one with a new row, on another page */
    asked = 0;
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, "wrong", html, sizeof html) > 0 && !settings_marks_on());
    CHECK(settings_render_page_add(&c, SETTINGS_SERVICES, 0, 1, NULL, html, sizeof html) > 0 && !settings_marks_on());
    CHECK(settings_render_page(&c, SETTINGS_LINE, 0, NULL, html, sizeof html) > 0 && !settings_marks_on());
    CHECK_EQ_I(asked, 0);
    settings_set_marks(NULL, NULL);
}

static void test_services_page(void)
{
    cfg_t c, out; int i, n;
    base(&c);
    CHECK_EQ_I(settings_page_of("/services", 9), SETTINGS_SERVICES);
    CHECK(strcmp(settings_page_path(SETTINGS_SERVICES), "/services") == 0);
    /* nothing of it on the page of all settings, the tab on every page */
    CHECK(settings_render_html(&c, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "snum0") && has(html, "<a href=\"/services\">Dialplan</a>"));
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "aria-current=page href=\"/services\">Dialplan</a></div>") && has(html, "<h1>Dialplan</h1>"));
    settings_set_svc_rows(NULL);
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    /* Add on this page too: the numbers there are and one more row */
    {
        cfg_t c3 = c; c3.n_services = 2;
        strcpy(c3.services[0].number, "5550001"); strcpy(c3.services[0].host, "a"); c3.services[0].port = 1; strcpy(c3.services[0].name, "A");
        strcpy(c3.services[1].number, "5550002"); strcpy(c3.services[1].host, "b"); c3.services[1].port = 2; strcpy(c3.services[1].name, "B");
        CHECK(settings_render_page(&c3, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, "name=\"snum1\"") && !has(html, "name=\"snum2\""));
        CHECK(settings_render_page_add(&c3, SETTINGS_SERVICES, 1, 1, NULL, html, sizeof html) > 0);
        CHECK(has(html, "name=\"snum2\" size=\"13\" maxlength=\"15\" value=\"\"") && !has(html, "name=\"snum3\""));
        CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    }
    /* Enter presses the first button of a form: a Save, before any Add */
    CHECK(settings_render_page(&c, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<form method=\"post\" action=\"/users\">\n<input type=\"submit\" value=\"Save\" class=\"def\""));
    CHECK(strstr(html, "class=\"def\"") < strstr(html, "name=\"add\""));
    /* an error: the rows stay where they were posted, a bad one as it was typed */
    {
        cfg_t c4 = c, o4; c4.n_services = 3;
        strcpy(c4.services[0].number, "5550001"); strcpy(c4.services[0].host, "a"); c4.services[0].port = 1; strcpy(c4.services[0].name, "A");
        strcpy(c4.services[1].number, "5550002"); strcpy(c4.services[1].host, "b"); c4.services[1].port = 2; strcpy(c4.services[1].name, "B");
        strcpy(c4.services[2].number, "5550003"); strcpy(c4.services[2].host, "c"); c4.services[2].port = 3; strcpy(c4.services[2].name, "C");
        CHECK_EQ_I(apply(&c4, "snum0=&shost0=&sport0=&sname0=&snum1=5550002&shost1=b&sport1=99999&sname1=B"
                              "&snum2=5550003&shost2=c&sport2=3&sname2=C", &o4), SETTINGS_INVALID);
        CHECK_EQ_I(o4.n_services, 3);
        CHECK(o4.services[0].number[0] == 0 && strcmp(o4.services[1].number, "5550002") == 0 && strcmp(o4.services[1].host, "b") == 0);
        CHECK(o4.services[1].port == 0 && strcmp(o4.services[2].number, "5550003") == 0);
        /* that page posted again, fixed: the row numbers still mean the same rows */
        CHECK_EQ_I(apply(&c4, "snum0=&shost0=&sport0=&sname0=&snum1=5550002&shost1=b&sport1=22&sname1=B"
                              "&snum2=5550004&shost2=c&sport2=3&sname2=C", &o4), SETTINGS_OK);
        CHECK_EQ_I(o4.n_services, 2);
        CHECK(strcmp(o4.services[0].number, "5550002") == 0 && o4.services[0].port == 22 && strcmp(o4.services[1].number, "5550004") == 0);
        /* the users the same way: a new one without a password keeps its place */
        CHECK_EQ_I(apply(&c4, "user0=alice&pass0=&user1=&pass1=&user2=carol&pass2=&user3=dave&pass3=", &o4), SETTINGS_INVALID);
        CHECK_EQ_I(o4.n_users, 4); CHECK(o4.users[1].name[0] == 0 && strcmp(o4.users[3].name, "dave") == 0);
    }
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    /* none yet: one empty row, and Add for more */
    CHECK(has(html, "<a class=\"sel\" href=\"/services\">Dialplan</a>") && has(html, "name=\"snum0\"") && !has(html, "snum1"));
    CHECK(has(html, "name=\"add\" value=\"Add Number\" data-tpl="));
    CHECK(has(html, "class=routes") && has(html, "class=directory") && has(html, "Dialing options"));
    CHECK(!has(html, "WebTV settings") && !has(html, "WebTV server:"));
    CHECK(has(html, "<select name=\"netstalgia\"><option value=\"off\">Off") && has(html, "<option value=\"on\" selected>On"));
    CHECK(has(html, "No list."));
    CHECK(has(html, "<select name=\"menu\"><option value=\"off\" selected>Off - PPP only"));
    CHECK(!has(html, "webtv_server"));
    CHECK(settings_render_page(&c, SETTINGS_WEBTV, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "Service by Line") && has(html, "Edit line 2"));
    CHECK(has(html, "<select name=\"webtv_server\"><option value=\"redialed\" selected>WebTV Redialed"));
    CHECK(has(html, "<option value=\"hacktv\">HackTV Public Minisrv</option>"));
    CHECK(has(html, "name=\"webtv_addr\""));
    {   /* the WebTV server: one of the three, or an address typed in */
        cfg_t w;
        CHECK_EQ_I(apply(&c, "webtv_server=hacktv&webtv_addr=", &w), SETTINGS_OK);
        CHECK_EQ_I(w.webtv_server, CFG_WTV_HACKTV);
        CHECK_EQ_I(apply(&c, "webtv_server=other&webtv_addr=+192.168.1.50+", &w), SETTINGS_OK);
        CHECK_EQ_I(w.webtv_server, CFG_WTV_OTHER); CHECK(w.webtv_addr == 0xC0A80132u);
        CHECK_EQ_I(apply(&c, "webtv_server=other&webtv_addr=", &w), SETTINGS_INVALID);
        CHECK_EQ_I(apply(&c, "webtv_server=other&webtv_addr=127.0.0.1", &w), SETTINGS_INVALID);
        CHECK(has(err, "[services] webtv_server: the address '127.0.0.1' cannot be a WebTV server"));
        CHECK_EQ_I(apply(&c, "webtv_server=other&webtv_addr=nonsense", &w), SETTINGS_INVALID);
        CHECK(has(err, "[services] webtv_server: the address 'nonsense' cannot be a WebTV server"));
        CHECK_EQ_I(apply(&c, "webtv_server=redialed&webtv_addr=junk", &w), SETTINGS_OK);   /* not asked for */
        CHECK_EQ_I(w.webtv_server, CFG_WTV_REDIALED);
        w.webtv_server = CFG_WTV_OTHER; w.webtv_addr = 0x47F479EAu;
        CHECK(settings_render_page(&w, SETTINGS_WEBTV, 0, NULL, html, sizeof html) > 0);
        CHECK(has(html, "<option value=\"other\" selected>") && has(html, "value=\"71.244.121.234\""));
    }

    /* a post from the page */
    CHECK_EQ_I(apply(&c, "snum0=13855961775&shost0=nwnrevival.com&sport0=5000&smode0=raw&sname0=AOL+Neverwinter+Nights"
                         "&snum1=+5559876+&shost1=192.168.1.20&sport1=23&smode1=telnet&sname1=My+%22board%22&netstalgia=off&menu=on", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_services, 2); CHECK_EQ_I(out.svc_netstalgia, 0); CHECK_EQ_I(out.svc_menu, 1);
    CHECK(strcmp(out.services[0].name, "AOL Neverwinter Nights") == 0 && out.services[0].port == 5000);
    CHECK(strcmp(out.services[1].number, "5559876") == 0 && out.services[1].mode == CFG_SVC_TELNET);
    CHECK(strcmp(out.services[1].name, "My \"board\"") == 0);
    CHECK(out.mru == 576 && out.n_users == 3);          /* the rest as it was */
    c = out;
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"sname1\" size=\"18\" maxlength=\"47\" value=\"My &quot;board&quot;\">"));
    CHECK(has(html, "<option value=\"telnet\" selected>Telnet</option>"));
    CHECK(has(html, "Off: the box does not answer these."));
    /* what a browser sends back is the same config */
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* one field alone: the others of the row stay */
    CHECK_EQ_I(apply(&c, "sname0=NWN", &out), SETTINGS_OK);
    CHECK(strcmp(out.services[0].name, "NWN") == 0 && strcmp(out.services[0].host, "nwnrevival.com") == 0);
    CHECK_EQ_I(out.n_services, 2);
    /* an empty number drops the row, the rest closes up */
    CHECK_EQ_I(apply(&c, "snum0=&shost0=&sport0=&smode0=raw&sname0=", &out), SETTINGS_OK);
    CHECK_EQ_I(out.n_services, 1); CHECK(strcmp(out.services[0].number, "5559876") == 0);
    /* not acceptable */
    CHECK_EQ_I(apply(&c, "snum5=&shost5=h&sport5=1&sname5=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "[services] service 6: a number is needed"));
    CHECK_EQ_I(apply(&c, "snum5=777&shost5=h&sport5=99999&sname5=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "service 6: the port is not a number from 1 to 65535"));
    CHECK_EQ_I(apply(&c, "snum5=777&shost5=a+b&sport5=1&sname5=x", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "snum5=777&shost5=h&sport5=1&smode5=ssh&sname5=x", &out), SETTINGS_INVALID);
    CHECK_EQ_I(apply(&c, "snum5=8002273425&shost5=h&sport5=1&sname5=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "the box answers itself"));
    CHECK_EQ_I(apply(&c, "snum5=5559876&shost5=h&sport5=1&sname5=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "listed twice"));
    CHECK_EQ_I(apply(&c, "snum5=5551234&shost5=h&sport5=1&sname5=x", &out), SETTINGS_INVALID);
    CHECK(has(err, "the number of port 1"));
    CHECK_EQ_I(apply(&c, "snum5=777&shost5=h&sport5=1&sname5=caf%C3%A9", &out), SETTINGS_INVALID);
    /* not a form of ours */
    CHECK_EQ_I(apply(&c, "snum16=777", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&c, "snum05=777", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&c, "snum=777", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&c, "snum1=777&snum1=778", &out), SETTINGS_BAD);

    /* the largest page: every row at full length, the list as long as it goes */
    cfg_default(&c); c.n_services = CFG_MAX_SERVICES;
    for (i = 0; i < CFG_PROFILES; i++) memset(c.profiles[i].name, 'a'+i, 20);
    for (i = 0; i < CFG_MAX_SERVICES; i++) {
        cfg_service_t *e = &c.services[i];
        snprintf(e->number, sizeof e->number, "1%02u555555555555", (unsigned)i % 100u);
        memset(e->host, 'h', CFG_SVC_HOST_MAX); memset(e->name, '"', CFG_SVC_NAME_MAX);
        e->port = 65535; e->mode = CFG_SVC_TELNET;
    }
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
    settings_set_svc_rows(fill_rows); rows_fill = 100000; rows_called = 0;
    n = settings_render_page(&c, SETTINGS_SERVICES, 0, "a long error message, as long as they come, and some more of it here", html, sizeof html);
    CHECK(n > 0 && rows_called == 1);
    CHECK(has(html, " more.</p>") && has(html, "</html>\n"));
    printf("  worst-case services page %d of %d bytes\n", n, SETTINGS_HTML_MAX);
    /* with the most further numbers of both lines the list is shorter, and all of the rest is there */
    {
        cfg_t d = c;
        const int all = rows_shown;
        d.call_on = 1; strcpy(d.call_number[0], "444444444444444"); strcpy(d.call_number[1], "333333333333333");
        for (i = 0; i < 2 * CFG_ALSO_MAX; i++) snprintf(d.call_also[i / CFG_ALSO_MAX][i % CFG_ALSO_MAX], CFG_SVC_NUMBER_MAX + 1, "22222222222222%d", i);
        CHECK_EQ_I(cfg_validate(&d, err, sizeof err), CFG_OK);
        settings_set_two_ports(1);
        n = settings_render_page(&d, SETTINGS_SERVICES, 0, "a long error message, as long as they come, and some more of it here", html, sizeof html);
        printf("  with the most further numbers %d of %d bytes, %d of %d rows of the list\n", n, SETTINGS_HTML_MAX, rows_shown, all);
        CHECK(n > 0 && rows_shown > 0 && rows_shown < all);
        CHECK(has(html, "callback: 222222222222223, 222222222222224, 222222222222225</small>") && has(html, "name=\"sname15\"") && has(html, " more.</p>") && has(html, "</html>\n"));
        settings_set_two_ports(1);
    }
    rows_fill = 0;
    CHECK(settings_render_page(&c, SETTINGS_SERVICES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "None yet.") && !has(html, " more.</p>"));
    /* and the largest post of it fits too: every octet of every name as %HH */
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK);
    CHECK(memcmp(&c, &out, sizeof c) == 0);
    {
        size_t extra = (size_t)CFG_MAX_SERVICES * CFG_SVC_NAME_MAX * 2;   /* '"' is %22 already; anything is at most 3 */
        n = (int)strlen(body);
        printf("  largest services post %d of %d bytes\n", n, SETTINGS_BODY_MAX);
        CHECK((size_t)n + extra <= SETTINGS_BODY_MAX || (size_t)n <= SETTINGS_BODY_MAX);
        CHECK((size_t)n <= SETTINGS_BODY_MAX);
    }
    settings_set_svc_rows(NULL);
}

/* Services > Consoles > Dreamcast: with Dreamcast Now on, an Edit profile
 * button for the box's own profile at dreamcast.online (a pop-up of
 * /dreamcast/now, that page without the script), the box named as the
 * reports name it: sha256("00:0B:82:B0:AC:DB") for that address
 * (srv/dcnow.c, dcnow_box; test_srv checks the hash) */
static void test_dcnow_profile(void)
{
    static const char box[] = "9941796663f052add3a4db47214b091ff28d4a5eff04494417f9ee32a1cacc3c";
    static const char link[] = "<tr><th>Dreamcast Now profile</th><td><a class=secondary href=/dreamcast/now data-form>"
        "Edit profile</a> <small>Your name and Gravatar picture at dreamcast.online/now.</small></td></tr>\n";
    cfg_t c;
    char bad[65];

    base(&c);
    c.service = CFG_SERVICE_DREAMCAST;
    settings_set_dcnow(box);
    CHECK(strcmp(settings_dcnow(), box) == 0);
    /* off: nothing */
    c.dc_now = 0;
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<select name=\"dreamcast_now\">") && !has(html, "Dreamcast Now profile") && !has(html, "dreamcast.online")
          && !has(html, "/dreamcast/now"));
    /* on: the button, right below the switch */
    c.dc_now = 1;
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, link));
    CHECK(has(html, "</select></td></tr>\n<tr><th>Dreamcast Now profile</th>"));
    /* port 2's page: its own switch, the same box */
    c.dc_now = 0; c.port2.service = CFG_SERVICE_DREAMCAST; c.port2.dc_now = 1;
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES2, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, link));
    c.port2.dc_now = 0;
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES2, 0, NULL, html, sizeof html) > 0);
    CHECK(!has(html, "dreamcast.online"));
    /* no name known (no address read), or not one: no link */
    c.dc_now = 1;
    memcpy(bad, box, sizeof bad); bad[10] = 'G';
    settings_set_dcnow(bad);
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0 && !has(html, "dreamcast.online"));
    settings_set_dcnow("<script>");
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0 && !has(html, "dreamcast.online"));
    settings_set_dcnow(NULL);
    CHECK(settings_render_page(&c, SETTINGS_CONSOLES, 0, NULL, html, sizeof html) > 0 && !has(html, "dreamcast.online"));
    CHECK(settings_dcnow()[0] == 0);
}

/* /dreamcast/now: the form the pop-up takes (form id=dcp), escaped, and
 * what it says after a read that failed, a save, a save that did not go
 * through. Laid out as a settings page: the section (heading, rows, note),
 * then Save and Cancel under it */
static void test_dcnow_page(void)
{
    int n;
    const char *sec, *note, *act;

    n = settings_render_dcnow("A&B <x> \"q\" \xc3\xa9", NULL, NULL, 0, html, sizeof html);
    CHECK(n > 0 && (size_t)n < sizeof html);
    CHECK(has(html, "<form id=dcp method=post action=/dreamcast/now><section><h2>Dreamcast Now profile</h2>\n"));
    sec = strstr(html, "</section>"); note = strstr(html, "<p>dreamcast.online/now"); act = strstr(html, "<div class=actions>");
    CHECK(sec && note && act && note < sec && sec < act && strstr(act, "</form>") != NULL);
    CHECK(has(html, "<input type=text id=dcpu name=user size=28 maxlength=500 required value=\"A&amp;B &lt;x&gt; &quot;q&quot; \xc3\xa9\">"));
    CHECK(has(html, "<input type=email id=dcpe name=email size=28 maxlength=254>"));
    CHECK(has(html, "Blank keeps the current picture."));
    CHECK(has(html, "<input type=submit class=action value=Save>"));
    CHECK(has(html, "<a class=\"secondary cancel\" href=/dreamcast>Cancel</a>"));
    CHECK(has(html, "dreamcast.online/now can take up to a minute to show the change."));
    CHECK(has(html, "<a href=http://dreamcast.online/now target=_blank rel=noopener>dreamcast.online/now</a>"));
    CHECK(!has(html, "Saved.") && !has(html, "Not saved") && !has(html, "could not be read"));
    CHECK(has(html, "</section>") && has(html, "</html>"));

    /* the name could not be read: the field empty, the reason under it */
    n = settings_render_dcnow("", settings_dcnow_reason(DCPROF_TIMEOUT), NULL, 0, html, sizeof html);
    CHECK(n > 0 && has(html, "required value=\"\">"));
    CHECK(has(html, "<small>The current name could not be read: dreamcast.online did not answer within 10 seconds.</small>"));
    /* after a save */
    n = settings_render_dcnow("Amy", NULL, NULL, 1, html, sizeof html);
    CHECK(n > 0 && has(html, "<p role=status><b>Saved.</b></p>"));
    /* a save that did not go through: the reason, escaped */
    n = settings_render_dcnow("Amy", NULL, "<b>", 0, html, sizeof html);
    CHECK(n > 0 && has(html, "<p role=alert><b>Not saved:</b> &lt;b&gt;</p>"));
    /* every outcome has words, none of them empty */
    for (n = DCPROF_UNREACHABLE; n <= DCPROF_BUSY; n++) CHECK(settings_dcnow_reason(n)[0] != 0);
    /* the longest name fits */
    {
        static char big[DCPROF_USER_MAX + 1];
        memset(big, '&', DCPROF_USER_MAX);
        CHECK(settings_render_dcnow(big, settings_dcnow_reason(DCPROF_BUSY), "x", 1, html, sizeof html) > 0);
    }
}

/* the form posted back: name trimmed, the email hashed (Gravatar's rule)
 * and gone; what is wrong said; malformed bodies refused */
static void test_dcnow_form(void)
{
    char user[DCPROF_USER_MAX + 1], hash[33], b[4096];
    const char *e;

#define FORM(s) settings_dcnow_form((s), strlen(s), user, hash, &e)
    CHECK_EQ_I(FORM("user=Sonic+%26+Tails&email=+MyEmailAddress%40example.com+"), 0);
    CHECK(e == NULL && strcmp(user, "Sonic & Tails") == 0 && strcmp(hash, "0bc83cb571cd1c50ba6f3e8a78ef1346") == 0);
    /* either order; a blank email keeps the picture; white space taken off the name */
    CHECK_EQ_I(FORM("email=&user=%20Amy%09"), 0);
    CHECK(e == NULL && strcmp(user, "Amy") == 0 && hash[0] == 0);
    CHECK_EQ_I(FORM("user=Amy&email=+++"), 0);
    CHECK(e == NULL && hash[0] == 0);
    CHECK_EQ_I(FORM("user=%C3%A9&email=x"), 0);
    CHECK(e == NULL && strcmp(user, "\xc3\xa9") == 0 && strcmp(hash, "9dd4e461268c8034f5c8564e155c67a6") == 0);  /* md5("x") */
    /* not acceptable: said, nothing hashed */
    CHECK_EQ_I(FORM("user=++&email=a%40b"), 0);
    CHECK(e && has(e, "name") && hash[0] == 0);
    CHECK_EQ_I(FORM("user=a%0Ab&email="), 0);
    CHECK(e && has(e, "control"));
    memset(b, 0, sizeof b);
    strcpy(b, "email=&user=");
    memset(b + 12, 'n', DCPROF_USER_MAX);
    CHECK_EQ_I(FORM(b), 0);
    CHECK(e == NULL && strlen(user) == DCPROF_USER_MAX);
    b[12 + DCPROF_USER_MAX] = 'n';
    CHECK_EQ_I(FORM(b), 0);
    CHECK(e && has(e, "500") && strlen(user) == DCPROF_USER_MAX);
    memset(b, 0, sizeof b);
    strcpy(b, "user=Amy&email=");
    memset(b + 15, 'm', DCPROF_EMAIL_MAX + 1);
    CHECK_EQ_I(FORM(b), 0);
    CHECK(e && has(e, "254") && hash[0] == 0);
    b[15 + DCPROF_EMAIL_MAX] = 0;
    CHECK_EQ_I(FORM(b), 0);
    CHECK(e == NULL && hash[0] != 0);
    /* the largest acceptable form fits the body the server takes */
    CHECK(3 * (DCPROF_USER_MAX + DCPROF_EMAIL_MAX) + 11 <= SETTINGS_DCNOW_BODY_MAX);
    /* malformed */
    CHECK_EQ_I(FORM("user=Amy"), -1);
    CHECK_EQ_I(FORM("email="), -1);
    CHECK_EQ_I(FORM("user=Amy&email=&x=1"), -1);
    CHECK_EQ_I(FORM("user=Amy&user=Bob&email="), -1);
    CHECK_EQ_I(FORM("user=A%2&email="), -1);
    CHECK_EQ_I(FORM("user=A%00&email="), -1);
    CHECK_EQ_I(FORM("user=Amy&email=&"), -1);
    CHECK_EQ_I(FORM("userAmy&email="), -1);
    CHECK_EQ_I(FORM(""), -1);
#undef FORM
}

static void test_links(void)
{
    cfg_t cur, out;
    base(&cur);
    cur.users[1].two_links = 1;
    CHECK_EQ_I(apply(&cur, "multilink=on&user0=alice&pass0=&link0=2&user1=bob&pass1=&link1=1", &out), SETTINGS_OK);
    CHECK(out.multilink == 1 && out.users[0].two_links && !out.users[1].two_links);
    /* a form without the field keeps it, also when the row moves */
    CHECK_EQ_I(apply(&cur, "user0=alice&pass0=&user1=bob&pass1=", &out), SETTINGS_OK); CHECK(!out.users[0].two_links && out.users[1].two_links);
    CHECK_EQ_I(apply(&cur, "user0=&pass0=&user1=bob&pass1=", &out), SETTINGS_OK); CHECK(out.users[0].two_links);
    CHECK_EQ_I(apply(&cur, "user0=alice&pass0=&link0=3", &out), SETTINGS_INVALID); CHECK(strstr(err, "links: 1 or 2") != NULL);
    CHECK_EQ_I(apply(&cur, "link0=1&link0=2", &out), SETTINGS_BAD);
    CHECK_EQ_I(apply(&cur, "auth=none&multilink=on", &out), SETTINGS_INVALID); CHECK(strstr(err, "[ppp] multilink: ") != NULL);
    cur.multilink = 1;
    CHECK(settings_render_page(&cur, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<th>Links</th><th>Action</th>") && has(html, "name=\"link1\"><option value=\"1\">1</option><option value=\"2\" selected>2</option>"));
    CHECK(has(html, "name=\"link0\"><option value=\"1\" selected>1</option>") && has(html, "name=\"linkIDX\""));
    CHECK(has(html, "multilink on &middot; <a href=/ppp>"));
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&cur, body, &out), SETTINGS_OK); CHECK(memcmp(&cur, &out, sizeof out) == 0);
    CHECK(settings_render_page(&cur, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "id=multilink") && has(html, "name=\"multilink\"") && has(html, "One user on both lines at once"));
}

/* the Internet / PPP page: what it shows and what its boxes set */
static void test_ppp_page(void)
{
    cfg_t c, out, want;
    base(&c);
    CHECK(settings_render_page(&c, SETTINGS_PPP, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "name=\"login_mschapv2\" value=\"1\" checked> MS-CHAP v2") && has(html, "name=\"login_pap\" value=\"1\"> PAP"));
    CHECK(has(html, "<option value=\"request\" selected>On request</option><option value=\"off\">Off</option><option value=\"required\">Required"));
    CHECK(has(html, "name=\"deflate\" value=\"1\" checked>") && has(html, "name=\"mschap1_lm_ok\" value=\"1\"> Accept"));
    CHECK(has(html, "id=callback") && has(html, "id=login") && has(html, "id=encryption") && has(html, "id=advanced"));
    CHECK(has(html, "until the client takes one") && has(html, "id=advanced><summary>"));
    CHECK(settings_render_page(&c, SETTINGS_PPP, 0, "[ppp] mru: x", html, sizeof html) > 0);
    CHECK(has(html, "id=advanced open><summary>"));
    CHECK(has(html, "40 bit</label></div><small>Windows 98 as shipped has 40 bit only."));
    /* on this page the two sides are the server and the client */
    {
        const char *m = strstr(html, "<h1>Internet / PPP");
        CHECK(m != NULL); if (!m) return;
        CHECK(!strstr(m, "the box") && !strstr(m, "The box") && !strstr(m, "aller") && !strstr(m, "PPP server") && !strstr(m, "PPP client"));
    }
    submit(html, body, sizeof body);
    CHECK_EQ_I(apply(&c, body, &out), SETTINGS_OK); CHECK(memcmp(&c, &out, sizeof c) == 0);
    /* the page posted: a box that is not in the post is off */
    CHECK_EQ_I(apply(&c, "ppp_form=1&auth=login&login_mschapv1=1&login_pap=1&mppe=required&mppe_56=1&mppc=1&echo_interval=0&mru=1400"
                         "&callback=off&callback_wait=20", &out), SETTINGS_OK);
    want = c; want.logins = CFG_LOGIN_MSCHAPV1 | CFG_LOGIN_PAP; want.mppe = CFG_MPPE_REQUIRED; want.mppe_bits = CFG_MPPE_56;
    want.deflate = want.give_dns = want.vj = want.field_compression = 0; want.echo_interval = 0; want.mru = 1400; want.callback_wait = 20;
    CHECK(memcmp(&out, &want, sizeof out) == 0);
    /* one box of its own */
    CHECK_EQ_I(apply(&c, "vj=0", &out), SETTINGS_OK); want = c; want.vj = 0; CHECK(memcmp(&out, &want, sizeof out) == 0);
    /* an older file's callback without a login does not keep other pages from being saved */
    c.auth = CFG_AUTH_NONE; c.callback = 1;
    CHECK_EQ_I(apply(&c, "rings=3", &out), SETTINGS_OK);
    /* the two pages they were on lead here */
    CHECK(settings_render_page(&c, SETTINGS_USERS, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "Login not needed, callback on, multilink off &middot; <a href=/ppp>") && !has(html, "name=\"auth\""));
    CHECK(settings_render_page(&c, SETTINGS_MODEM, 0, NULL, html, sizeof html) > 0);
    CHECK(has(html, "<a href=/ppp#encryption>") && !has(html, "name=\"compression\""));
}

int main(void)
{
    test_ppp_page();
    test_page();
    test_escaping();
    test_bounds();
    test_ethernet();
    test_pages();
    test_port2();
    test_one_port();
    test_dialout_page();
    test_numbers_page_fits();
    test_radius_page();
    test_fax_page();
    test_calling_page();
    test_no_ringing();
    test_time_page();
    test_diag_settings();
    test_consoles_page();
    test_dcnow_profile();
    test_dcnow_page();
    test_dcnow_form();
    test_routes();
    test_built_in_numbers();
    test_marks();
    test_services_page();
    test_apply();
    test_users(); test_callback(); test_links();
    test_invalid();
    test_malformed();
    test_round_trip();
    test_serial_port();
    test_modem_switches();
    test_fuzz();
    T_REPORT("test_settings");
}
