/* Tests for the configuration loader: defaults, the full grammar, every
 * validation rule with its file:line message, canonical write-back and
 * redaction, and bounded output. */
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include "test.h"
#include "config.h"
#include "cfg_util.h"

#define IP(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

static char err[CFG_ERR_MAX];

#define CHECK_EQ_S(got, want) do { if (strcmp((got), (want)) != 0) printf("    got:  %s\n    want: %s\n", (got), (want)); CHECK(strcmp((got), (want)) == 0); } while (0)

static int parse(cfg_t *c, const char *text)
{
    err[0] = '\0';
    return cfg_parse(c, "t.conf", text, strlen(text), err, sizeof err);
}

static void test_exact_modes(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    cfg_default(&c);
    CHECK(!c.exact_mode && !c.port2.exact_mode);
    for (int i = 0; i < CFG_EXACT_COUNT; i++) {
        c.exact_mode = i; c.port2.exact_mode = CFG_EXACT_COUNT - 1 - i;
        CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
        CHECK_EQ_I(parse(&d, text), CFG_OK);
        CHECK_EQ_I(d.exact_mode, i);
        CHECK_EQ_I(d.port2.exact_mode, c.port2.exact_mode);
    }
    CHECK_EQ_I(parse(&c, "[modem]\nexact_mode=unknown\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[modem2]\nexact_mode=hst\nv42=off\nv42bis=off\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[modem]\nexact_mode=x2\nlaw=alaw\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[modem2]\nexact_mode=k56\nmax_upstream=1200\n"), CFG_ERR);
}

static void test_v34_precoding(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    cfg_default(&c);
    CHECK_EQ_I(c.v34_precoding, CFG_V34PRE_ON);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "v34_precoding") == NULL);      /* the default is not written */
    for (int i = 0; i < CFG_V34PRE_COUNT; i++) {
        c.v34_precoding = i; c.port2.v34_precoding = CFG_V34PRE_COUNT - 1 - i;
        CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
        CHECK_EQ_I(parse(&d, text), CFG_OK);
        CHECK_EQ_I(d.v34_precoding, i);
        CHECK_EQ_I(d.port2.v34_precoding, c.port2.v34_precoding);
    }
    CHECK_EQ_I(parse(&c, "[modem]\nv34_precoding=31200\n"), CFG_ERR);
}

static void test_dc_servers(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    cfg_default(&c);
    CHECK_EQ_I(c.dc.server, CFG_DC_LIVE);
    CHECK_EQ_I(c.port2.dc.port, CFG_DC_PORT);
    CHECK_EQ_I(c.dc.prefixes, 0);
    CHECK_EQ_I(parse(&c, "[line]\nservice=dreamcast\ndreamcast_server=dcnet\n"
                         "[line2]\nservice=dreamcast\ndreamcast_server=other\ndreamcast_host=games.example\n"
                         "dreamcast_port=7788\ndreamcast_prefixes=on\n"), CFG_OK);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK_EQ_I(d.dc.server, CFG_DC_NET);
    CHECK(!cfg_dc_live(&d));
    CHECK_EQ_I(d.port2.dc.server, CFG_DC_OTHER);
    CHECK_EQ_S(d.port2.dc.host, "games.example");
    CHECK_EQ_I(d.port2.dc.port, 7788);
    CHECK_EQ_I(d.port2.dc.prefixes, 1);
    CHECK(parse(&c, "[line]\ndreamcast_server=other\n") != CFG_OK);
    CHECK(parse(&c, "[line2]\ndreamcast_host=-bad\n") != CFG_OK);
    CHECK(parse(&c, "[line]\ndreamcast_port=65536\n") != CFG_OK);
    CHECK(parse(&c, "[line]\ndreamcast_prefixes=on\nnumber=123456789012345678\n") != CFG_OK);
}

/* the default route of static mode */
static void test_gateway(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    char err[CFG_ERR_MAX];
    const char *src = "[network]\nlan = static\naddress = 192.168.7.9\nnetmask = 255.255.255.0\ngateway = 192.168.7.1\n";

    CHECK_EQ_I(cfg_parse(&c, "t", src, strlen(src), err, sizeof err), CFG_OK);
    CHECK(c.lan_gateway == IP(192, 168, 7, 1));
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\ngateway = 192.168.7.1\n") != NULL);
    CHECK_EQ_I(cfg_parse(&d, "t", text, strlen(text), err, sizeof err), CFG_OK);
    CHECK(d.lan_gateway == IP(192, 168, 7, 1));
    /* none, and with DHCP a leftover one is not looked at */
    src = "[network]\ngateway = none\n";
    CHECK_EQ_I(cfg_parse(&c, "t", src, strlen(src), err, sizeof err), CFG_OK);
    CHECK(c.lan_gateway == 0);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\ngateway = none\n") != NULL);
    src = "[network]\nlan = dhcp\ngateway = 10.9.9.9\n";
    CHECK_EQ_I(cfg_parse(&c, "t", src, strlen(src), err, sizeof err), CFG_OK);
    /* the parser of one address, for the settings form */
    {
        uint32_t a = 0;
        CHECK_EQ_I(cfg_parse_ip("192.168.1.50", &a), 0);
        CHECK(a == IP(192, 168, 1, 50));
        CHECK(cfg_parse_ip("192.168.1", &a) != 0 && cfg_parse_ip("", &a) != 0 && cfg_parse_ip("1.2.3.4x", &a) != 0);
    }
}

/* V.34 and V.32bis in the list */
static void test_more_mods(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c;
    CHECK_EQ_I(CFG_MOD_ALL, CFG_MOD_V90 | CFG_MOD_V34 | CFG_MOD_V32BIS | CFG_MOD_V22BIS | CFG_MOD_V22 | CFG_MOD_V21);
    CHECK_EQ_I(parse(&c, "[modem]\nmodulations = v32bis, v34\n"), CFG_OK);
    CHECK_EQ_I(c.modulations, CFG_MOD_V34 | CFG_MOD_V32BIS);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nmodulations = v34, v32bis\n") != NULL);
    CHECK_EQ_I(parse(&c, "[modem]\nmodulations = v21\n"), CFG_OK);
    CHECK_EQ_I(c.modulations, CFG_MOD_V21);
}

/* port 2: its own [modem2], [line2] and address */
static void test_port2(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d, v;
    const char *src =
        "[network]\nppp_peer2 = 10.64.64.9\n"
        "[modem]\nrings = 2\n"
        "[modem2]\nrings = 3\nmodulations = v22bis\nlaw = alaw\nmax_downstream = 2400\nmax_upstream = 1200\n"
        "tx_level = -15\nv42bis = off\nv92 = off\n"
        "[line]\nnumber = 5551111\n"
        "[line2]\nnumber = 5559999\ntones = eu\nbusy_chance = 10\ndrop_mean = 5\nsession_limit = 60\nidle_timeout = 7\n"
        "[ppp]\nuser = bob secret\nencryption = off\nencryption2 = on\n";   /* encryption is per port */

    cfg_default(&c);
    CHECK(c.port2.ppp_peer == IP(10, 64, 64, 3));
    CHECK_EQ_I(c.port2.modulations, CFG_MOD_ALL);
    CHECK_EQ_I(c.port2.max_down, 56000); CHECK_EQ_I(c.port2.max_up, 33600);
    CHECK_EQ_I(c.port2.tx_level, -12); CHECK_EQ_I(c.port2.v42, 1); CHECK_EQ_I(c.port2.v42bis, 1);
    CHECK_EQ_I(c.port2.v92, 1);
    CHECK_EQ_I(c.port2.rings, 1); CHECK_EQ_I(c.port2.law, CFG_LAW_ULAW);
    CHECK_EQ_I(c.port2.line_number[0], 0); CHECK_EQ_I(c.port2.line_tones, CFG_TONES_US);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);

    CHECK_EQ_I(parse(&c, src), CFG_OK);
    CHECK_EQ_S(err, "");
    /* port 1 keeps its own */
    CHECK_EQ_I(c.rings, 2); CHECK_EQ_S(c.line_number, "5551111"); CHECK_EQ_I(c.modulations, CFG_MOD_ALL);
    CHECK(c.ppp_peer == IP(10, 64, 64, 2)); CHECK_EQ_I(c.law, CFG_LAW_ULAW);
    CHECK(c.port2.ppp_peer == IP(10, 64, 64, 9));
    CHECK_EQ_I(c.port2.rings, 3); CHECK_EQ_I(c.port2.modulations, CFG_MOD_V22BIS);
    CHECK_EQ_I(c.port2.law, CFG_LAW_ALAW); CHECK_EQ_I(c.port2.max_down, 2400); CHECK_EQ_I(c.port2.max_up, 1200);
    CHECK_EQ_I(c.port2.tx_level, -15); CHECK_EQ_I(c.port2.v42, 1); CHECK_EQ_I(c.port2.v42bis, 0);
    CHECK_EQ_I(c.port2.v92, 0); CHECK_EQ_I(c.v92, 1);       /* each port has its own */
    CHECK_EQ_S(c.port2.line_number, "5559999"); CHECK_EQ_I(c.port2.line_tones, CFG_TONES_EU);
    CHECK_EQ_I(c.port2.busy_chance, 10); CHECK_EQ_I(c.port2.drop_mean_min, 5);
    CHECK_EQ_I(c.port2.session_limit_min, 60); CHECK_EQ_I(c.port2.idle_timeout_min, 7);
    /* encryption and encryption2 (gone in 0.14: encryption on request) are
     * read and set aside: the file still loads, and a save leaves them out.
     * One that asked for encryption to be required is noted, for the daemon
     * to say that it no longer is (old_encryption) */
    CHECK_EQ_I(c.old_encryption, 1);                /* encryption2 = on above */
    {
        cfg_t o;
        CHECK_EQ_I(parse(&o, "[ppp]\nencryption = off\nencryption2 = off\n"), CFG_OK);
        CHECK_EQ_I(o.old_encryption, 0);
        CHECK_EQ_I(parse(&o, "[ppp]\nencryption = on\n"), CFG_OK);
        CHECK_EQ_I(o.old_encryption, 1);
        CHECK_EQ_I(parse(&o, "[ppp]\n"), CFG_OK);
        CHECK_EQ_I(o.old_encryption, 0);
    }
    {
        static char saved[16384];
        CHECK(cfg_write(&c, 1, saved, sizeof saved) > 0);
        CHECK(strstr(saved, "encryption") == NULL);
    }

    /* what one line's server is given */
    cfg_for_port(&c, 0, &v);
    CHECK_EQ_I(v.rings, 2); CHECK_EQ_S(v.line_number, "5551111"); CHECK(v.ppp_peer == IP(10, 64, 64, 2));
    CHECK_EQ_I(v.v92, 1);
    cfg_for_port(&c, 1, &v);
    CHECK_EQ_I(v.v92, 0); CHECK_EQ_I(v.port2.v92, 1);
    CHECK_EQ_I(v.rings, 3); CHECK_EQ_S(v.line_number, "5559999"); CHECK(v.ppp_peer == IP(10, 64, 64, 9));
    CHECK_EQ_I(v.modulations, CFG_MOD_V22BIS); CHECK_EQ_I(v.law, CFG_LAW_ALAW);
    CHECK_EQ_I(v.max_down, 2400); CHECK_EQ_I(v.max_up, 1200); CHECK_EQ_I(v.tx_level, -15);
    CHECK_EQ_I(v.v42bis, 0); CHECK_EQ_I(v.line_tones, CFG_TONES_EU); CHECK_EQ_I(v.busy_chance, 10);
    CHECK_EQ_I(v.drop_mean_min, 5); CHECK_EQ_I(v.session_limit_min, 60); CHECK_EQ_I(v.idle_timeout_min, 7);
    CHECK(v.ppp_local == c.ppp_local && v.auth == c.auth && v.mru == c.mru && v.dns[0] == c.dns[0]);
    CHECK_EQ_I(cfg_validate(&v, err, sizeof err), CFG_OK);

    /* written and read back */
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nppp_peer = 10.64.64.2\nppp_peer2 = 10.64.64.9\n") != NULL);
    CHECK(strstr(text, "\n[modem2]\nmodulations = v22bis\nmax_downstream = 2400\nmax_upstream = 1200\n"
                       "tx_level = -15\nv90_level = -12\nv42 = on\nv42bis = off\nv92 = off\nx2 = off\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 3\nlaw = alaw\n") != NULL);
    CHECK(strstr(text, "\nv42bis = on\nv92 = on\nx2 = off\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 2\n") != NULL);          /* port 1 */
    CHECK(strstr(text, "\nfield_compression = on\nmschap1_lm_ok = off\nuser = ") != NULL);
    CHECK(strstr(text, "\n[line2]\nnumber = 5559999\ntones = eu\nbusy_chance = 10\ndrop_mean = 5\n"
                       "session_limit = 60\nidle_timeout = 7\n") != NULL);
    CHECK(strstr(text, "\n[line]\nnumber = 5551111\n") != NULL);
    CHECK_EQ_I(cfg_parse(&d, "t", text, strlen(text), err, sizeof err), CFG_OK);
    CHECK_EQ_I(d.old_encryption, 0);                /* the old line is not written back */
    c.old_encryption = 0;
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    /* a file from before there were two ports */
    CHECK_EQ_I(parse(&c, "[line]\nnumber = 42\n"), CFG_OK);
    CHECK_EQ_I(c.port2.line_number[0], 0); CHECK(c.port2.ppp_peer == IP(10, 64, 64, 3));

    /* errors name the section of the port */
    CHECK_EQ_I(parse(&c, "[line2]\nnumber = 12a\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [line2] number: '12a' is not 1..20 characters from 0-9 * # or the word any");
    CHECK_EQ_I(parse(&c, "[modem2]\nrings = 11\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] rings: 11 is out of range 1..10");
    CHECK_EQ_I(parse(&c, "[modem2]\nmodulations = v90, v9\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] modulations: 'v9' is not one of: v90, v34, v32bis, v22bis, v22, v21");
    CHECK_EQ_I(parse(&c, "[modem2]\nv42 = off\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] v42bis = on needs v42 = on (set v42bis = off)");
    CHECK_EQ_I(parse(&c, "[modem2]\nv92 = yes\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] v92: 'yes' is not one of: on, off");
    CHECK_EQ_I(parse(&c, "[modem2]\nmax_upstream = 48000\n"), CFG_OK);
    CHECK_EQ_I(c.port2.max_up, 48000); CHECK_EQ_I(c.max_up, 33600);
    CHECK_EQ_I(parse(&c, "[modem2]\nmax_upstream = 48001\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] max_upstream: 48001 is out of range 300..48000");
    CHECK_EQ_I(parse(&c, "[line2]\ntones = us\n[line]\ntones = us\n[line2]\ntones = eu\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:6: duplicate key 'tones' (first set on line 2)");
    CHECK_EQ_I(parse(&c, "[line2]\nrings = 2\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: unknown key 'rings' in [line2]");
    CHECK_EQ_I(parse(&c, "[network]\nppp_peer2 = 10.64.64.2\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [network] ppp_peer2: 10.64.64.2 is the same as ppp_peer");
    CHECK_EQ_I(parse(&c, "[network]\nppp_peer2 = 10.64.64.1\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [network] ppp_peer2: 10.64.64.1 is the same as ppp_local");
    CHECK_EQ_I(parse(&c, "[network]\nlan = static\naddress = 10.64.64.3\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:3: [network] address: 10.64.64.3 is the same as ppp_peer2");
    CHECK_EQ_I(parse(&c, "[network]\nppp_peer2 = 0.0.0.0\n"), CFG_ERR);
    /* and so does the struct check */
    cfg_default(&c); c.port2.v92 = 2;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_S(err, "[modem2] v92: invalid value 2");
    cfg_default(&c); c.port2.rings = 0;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_S(err, "[modem2] rings: 0 is out of range 1..10");
    cfg_default(&c); memset(c.port2.line_number, '1', sizeof c.port2.line_number);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_S(err, "[line2] number: longer than 20 characters");
}

static void test_defaults(void)
{
    cfg_t c, d;
    memset(&c, 0xa5, sizeof c);
    cfg_default(&c);
    CHECK_EQ_I(c.lan_dhcp, 1);
    CHECK(c.lan_addr == IP(192, 168, 1, 2));
    CHECK(c.lan_netmask == IP(255, 255, 255, 0));
    CHECK(c.lan_gateway == 0);          /* none */
    CHECK(c.ppp_local == IP(10, 64, 64, 1));
    CHECK(c.ppp_peer == IP(10, 64, 64, 2));
    CHECK(c.dns[0] == IP(9, 9, 9, 9));
    CHECK(c.dns[1] == IP(1, 1, 1, 1));
    CHECK_EQ_I(c.nat, 1);
    CHECK_EQ_I(c.dns_relay, 1);
    CHECK_EQ_I(c.ipv6, 1);
    CHECK_EQ_I(c.service, CFG_SERVICE_INTERNET);   /* archive mode is asked for, never the default */
    CHECK_EQ_I(c.auth, CFG_AUTH_NONE);
    CHECK_EQ_I(c.mru, 1500);
    CHECK_EQ_I(c.echo_interval, 30);
    CHECK_EQ_I(c.deflate, 1); CHECK_EQ_I(c.mppc, 1);    /* PPP compression is offered unless switched off */
    CHECK_EQ_I(c.n_users, 0);
    CHECK_EQ_I(c.modulations, CFG_MOD_ALL);
    CHECK_EQ_I(c.max_down, 56000);
    CHECK_EQ_I(c.max_up, 33600);
    CHECK_EQ_I(c.tx_level, -12);
    CHECK_EQ_I(c.v42, 1);
    CHECK_EQ_I(c.v42bis, 1);
    CHECK_EQ_I(c.v92, 1);            /* V.92 is offered unless switched off */
    CHECK_EQ_I(c.x2, 0);             /* x2 is off unless switched on */
    CHECK_EQ_I(c.k56, 0);            /* K56flex is off unless switched on */
    CHECK_EQ_I(c.rings, 1);
    CHECK_EQ_I(c.law, CFG_LAW_ULAW);
    CHECK_EQ_I(c.status_listen, CFG_LISTEN_LAN);
    CHECK_EQ_I(c.status_port, 80);
    CHECK_EQ_I(c.log_level, CFG_LOG_INFO);
    CHECK(c.line_number[0] == '\0');             /* any number connects */
    CHECK_EQ_I(c.line_tones, CFG_TONES_US);
    CHECK_EQ_I(c.busy_chance, 0);
    CHECK_EQ_I(c.drop_mean_min, 0);
    CHECK_EQ_I(c.session_limit_min, 0);
    CHECK_EQ_I(c.idle_timeout_min, 0);
    CHECK(c.admin_password[0] == '\0');
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);

    /* defaults are deterministic down to the padding */
    memset(&d, 0x5a, sizeof d);
    cfg_default(&d);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* empty text and comment-only text give the defaults */
    memset(&d, 0x5a, sizeof d);
    CHECK_EQ_I(parse(&d, ""), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    CHECK_EQ_I(parse(&d, "# nothing\n\n  ; here\n[modem]\n"), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* x2 on for one line: accepted, written as on, survives a round trip */
    {
        static char t2[CFG_TEXT_MAX];
        CHECK_EQ_I(parse(&c, "[modem]\nx2 = on\n"), CFG_OK);   /* default modulations carry v34 */
        CHECK_EQ_I(c.x2, 1); CHECK_EQ_I(c.port2.x2, 0);
        CHECK(cfg_write(&c, 1, t2, sizeof t2) > 0);
        CHECK(strstr(t2, "\nv92 = on\nx2 = on\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 1\n") != NULL);
        CHECK_EQ_I(cfg_parse(&d, "t", t2, strlen(t2), err, sizeof err), CFG_OK);
        CHECK(memcmp(&c, &d, sizeof c) == 0);
        /* x2 may be on for both ports: the daemon serves one heavy call at a time */
        CHECK_EQ_I(parse(&c, "[modem]\nx2 = on\n[modem2]\nx2 = on\n"), CFG_OK);
        CHECK_EQ_I(c.x2, 1); CHECK_EQ_I(c.port2.x2, 1);
    }

    /* K56flex on for one line: accepted, written as on, survives a round trip */
    {
        static char t2[CFG_TEXT_MAX];
        CHECK_EQ_I(parse(&c, "[modem]\nk56 = on\n"), CFG_OK);   /* default modulations carry v34 */
        CHECK_EQ_I(c.k56, 1); CHECK_EQ_I(c.port2.k56, 0);
        CHECK(cfg_write(&c, 1, t2, sizeof t2) > 0);
        CHECK(strstr(t2, "\nv92 = on\nx2 = off\nk56 = on\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 1\n") != NULL);
        CHECK_EQ_I(cfg_parse(&d, "t", t2, strlen(t2), err, sizeof err), CFG_OK);
        CHECK(memcmp(&c, &d, sizeof c) == 0);
        /* x2 and K56flex may both be on, on both ports: the daemon serves one
         * heavy call at a time */
        CHECK_EQ_I(parse(&c, "[modem]\nx2 = on\nk56 = on\n[modem2]\nx2 = on\nk56 = on\n"), CFG_OK);
        CHECK_EQ_I(c.k56, 1); CHECK_EQ_I(c.port2.k56, 1);
        CHECK_EQ_I(c.x2, 1); CHECK_EQ_I(c.port2.x2, 1);
    }
}

static const char full[] =
    "# full file\r\n"
    "[network]\r\n"
    "lan = static\n"
    "address = 172.16.4.9\n"
    "netmask = 255.255.0.0\n"
    "ppp_local = 192.168.99.1\n"
    "  ppp_peer=192.168.99.77  \n"
    "dns1 = 8.8.8.8\n"
    "dns2 = none\n"
    "nat = off\n"
    "dns_relay = off\n"
    "ipv6 = off\n"
    "archive = on\n"
    "\n"
    "[ ppp ]\n"
    "auth = chap\n"
    "mru = 576\n"
    "echo_interval = 0\n"
    "compression = off\n"
    "user = alice wonderland\n"
    "user = \"bob smith\" \"a \\\"q\\\" \\\\ \\x01\\xff end\"\n"
    "user\t=\tcarol\t\"\"\n"
    "[modem]\n"
    "modulations = v22bis ,v21\n"
    "max_downstream = 2400\n"
    "max_upstream = 300\n"
    "tx_level = -30\n"
    "v42 = off\n"
    "v42bis = off\n"
    "v92 = on\n"
    "rings = 10\n"
    "law = alaw\n"
    "[line]\n"
    "number = *70#5551234\n"
    "tones = eu\n"
    "busy_chance = 100\n"
    "drop_mean = 10080\n"
    "session_limit = 120\n"
    "idle_timeout = 15\n"
    "[status]\n"
    "listen = off\n"
    "port = 8080\n"
    "admin_password = \"open \\\"sesame\\\" \\xfe\"\n"
    "[log]\n"
    "level = debug";            /* no final newline */

static void test_full(void)
{
    cfg_t c;
    CHECK_EQ_I(parse(&c, full), CFG_OK);
    if (err[0]) printf("  unexpected: %s\n", err);
    CHECK_EQ_I(c.lan_dhcp, 0);
    CHECK(c.lan_addr == IP(172, 16, 4, 9));
    CHECK(c.lan_netmask == IP(255, 255, 0, 0));
    CHECK(c.ppp_local == IP(192, 168, 99, 1));
    CHECK(c.ppp_peer == IP(192, 168, 99, 77));
    CHECK(c.dns[0] == IP(8, 8, 8, 8));
    CHECK(c.dns[1] == 0);
    CHECK_EQ_I(c.nat, 0);
    CHECK_EQ_I(c.dns_relay, 0);
    CHECK_EQ_I(c.ipv6, 0);
    CHECK_EQ_I(c.service, CFG_SERVICE_ARCHIVE);
    CHECK_EQ_I(c.auth, CFG_AUTH_LOGIN);
    CHECK_EQ_I(c.mru, 576);
    CHECK_EQ_I(c.echo_interval, 0);
    CHECK_EQ_I(c.deflate, 0); CHECK_EQ_I(c.mppc, 0);
    CHECK_EQ_I(c.n_users, 3);
    CHECK(strcmp(c.users[0].name, "alice") == 0);
    CHECK(strcmp(c.users[0].secret, "wonderland") == 0);
    CHECK(strcmp(c.users[1].name, "bob smith") == 0);
    CHECK(strcmp(c.users[1].secret, "a \"q\" \\ \x01\xff end") == 0);
    CHECK(strcmp(c.users[2].name, "carol") == 0);
    CHECK(strcmp(c.users[2].secret, "") == 0);
    CHECK_EQ_I(c.modulations, CFG_MOD_V22BIS | CFG_MOD_V21);
    CHECK_EQ_I(c.max_down, 2400);
    CHECK_EQ_I(c.max_up, 300);
    CHECK_EQ_I(c.tx_level, -30);
    CHECK_EQ_I(c.v42, 0);
    CHECK_EQ_I(c.v42bis, 0);
    CHECK_EQ_I(c.v92, 1);
    CHECK_EQ_I(c.rings, 10);
    CHECK_EQ_I(c.law, CFG_LAW_ALAW);
    CHECK_EQ_I(c.status_listen, CFG_LISTEN_OFF);
    CHECK_EQ_I(c.status_port, 8080);
    CHECK_EQ_I(c.log_level, CFG_LOG_DEBUG);
    CHECK(strcmp(c.line_number, "*70#5551234") == 0);
    CHECK_EQ_I(c.line_tones, CFG_TONES_EU);
    CHECK_EQ_I(c.busy_chance, 100);
    CHECK_EQ_I(c.drop_mean_min, 10080);
    CHECK_EQ_I(c.session_limit_min, 120);
    CHECK_EQ_I(c.idle_timeout_min, 15);
    CHECK(strcmp(c.admin_password, "open \"sesame\" \xfe") == 0);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
}

/* Each case must fail with "t.conf:<line>: ..." (line 0: "t.conf: ...")
 * and the message must contain `what`. */
static const struct { const char *text; int line; const char *what; } bad[] = {
    /* structure */
    { "mru = 1500\n", 1, "outside any [section]" },
    { "[nope]\n", 1, "unknown section [nope]" },
    { "\n[ppp\n", 2, "missing ]" },
    { "[ppp] x\n", 1, "missing ]" },
    { "[]\n", 1, "unknown section []" },
    { "[ppp]\nmru\n", 2, "expected key = value" },
    { "[ppp]\n= 5\n", 2, "missing key" },
    { "[ppp]\nmru =\n", 2, "missing value" },
    { "[ppp]\nmtu = 1500\n", 2, "unknown key 'mtu' in [ppp]" },
    { "[modem]\nmru = 1500\n", 2, "unknown key 'mru' in [modem]" },
    { "[ppp]\nmru = 1400\n\nmru = 1500\n", 4, "duplicate key 'mru' (first set on line 2)" },
    { "[ppp]\nmru = 1400\n[modem]\n[ppp]\nmru = 1400\n", 5, "duplicate key 'mru'" },
    { "[ppp]\nMRU = 1500\n", 2, "unknown key 'MRU'" },
    /* bytes */
    { "[ppp]\nmru = 15\x01" "00\n", 2, "invalid byte 0x01 at column 9" },
    { "[ppp]\nuser = caf\xc3\xa9 x\n", 2, "invalid byte 0xc3 at column 11" },
    /* numbers */
    { "[ppp]\nmru = 1500 # default\n", 2, "mru: '1500 # default' is not a number" },
    { "[ppp]\nmru = 0x200\n", 2, "is not a number" },
    { "[ppp]\nmru = 01500\n", 2, "is not a number" },
    { "[ppp]\nmru = +1500\n", 2, "is not a number" },
    { "[ppp]\nmru = 99999999999999999999\n", 2, "is not a number" },
    { "[ppp]\nmru = 67\n", 2, "mru: 67 is out of range 68..1500" },
    { "[ppp]\nmru = 1501\n", 2, "mru: 1501 is out of range 68..1500" },
    { "[ppp]\nmru = -1\n", 2, "out of range" },
    { "[ppp]\necho_interval = 3601\n", 2, "echo_interval: 3601 is out of range 0..3600" },
    { "[modem]\nmax_downstream = 56001\n", 2, "max_downstream: 56001 is out of range 300..56000" },
    { "[modem]\nmax_downstream = 299\n", 2, "out of range 300..56000" },
    { "[modem]\nmax_upstream = 48001\n", 2, "max_upstream: 48001 is out of range 300..48000" },
    { "[modem]\nmax_upstream = 299\n", 2, "max_upstream: 299 is out of range 300..48000" },
    { "[modem]\ntx_level = -31\n", 2, "tx_level: -31 is out of range -30..-6" },
    { "[modem]\ntx_level = -5\n", 2, "tx_level: -5 is out of range -30..-6" },
    { "[modem]\ntx_level = 12\n", 2, "out of range -30..-6" },
    { "[modem]\nv90_level = -17\n", 2, "v90_level: -17 is out of range -16..-6" },
    { "[modem]\nv90_level = -5\n", 2, "v90_level: -5 is out of range -16..-6" },
    { "[modem]\nrings = 0\n", 2, "rings: 0 is out of range 1..10" },
    { "[modem]\nrings = 11\n", 2, "out of range 1..10" },
    { "[status]\nport = 0\n", 2, "port: 0 is out of range 1..65535" },
    { "[status]\nport = 65536\n", 2, "out of range 1..65535" },
    /* enums and switches */
    { "[network]\nlan = auto\n", 2, "lan: 'auto' is not one of: dhcp, static" },
    { "[network]\nnat = yes\n", 2, "nat: 'yes' is not one of: on, off" },
    { "[network]\narchive = protoweb\n", 2, "archive: 'protoweb' is not one of: on, off" },
    { "[ppp]\nauth = mschap\n", 2, "auth: 'mschap' is not one of: none, login" },
    { "[ppp]\ncompression = deflate\n", 2, "compression: 'deflate' is not one of: on, off" },
    { "[modem]\ncompression = on\n", 2, "compression" },
    { "[modem]\nv42 = 1\n", 2, "v42: '1' is not one of: on, off" },
    { "[modem]\nv92 = yes\n", 2, "v92: 'yes' is not one of: on, off" },
    { "[modem]\nv92 = v92\n", 2, "[modem] v92: 'v92' is not one of: on, off" },
    { "[modem]\nlaw = mulaw\n", 2, "law: 'mulaw' is not one of: ulaw, alaw" },
    { "[status]\nlisten = wan\n", 2, "listen: 'wan' is not one of: lan, off" },
    { "[log]\nlevel = trace\n", 2, "level: 'trace' is not one of: error, warn, info, debug" },
    { "[log]\nlevel = Info\n", 2, "is not one of" },
    /* modulation list */
    { "[modem]\nmodulations = v90, v32\n", 2, "modulations: 'v32' is not one of: v90, v34, v32bis, v22bis, v22, v21" },
    { "[modem]\nmodulations = v34, v21, v34\n", 2, "modulations: 'v34' is listed twice" },
    { "[modem]\nmodulations = v90, v21, v90\n", 2, "modulations: 'v90' is listed twice" },
    { "[modem]\nmodulations = v90,,v21\n", 2, "modulations: empty list item" },
    { "[modem]\nmodulations = v90,\n", 2, "modulations: empty list item" },
    { "[modem]\nmodulations = v90 v21\n", 2, "is not one of" },
    /* addresses */
    { "[network]\naddress = 192.168.1\n", 2, "address: '192.168.1' is not an IPv4 address" },
    { "[network]\naddress = 192.168.1.256\n", 2, "is not an IPv4 address" },
    { "[network]\naddress = 192.168.01.2\n", 2, "is not an IPv4 address" },
    { "[network]\naddress = 192.168.1.2.3\n", 2, "is not an IPv4 address" },
    { "[network]\naddress = 192.168.1.2/24\n", 2, "is not an IPv4 address" },
    { "[network]\naddress = none\n", 2, "is not an IPv4 address" },
    { "[network]\naddress = 0.0.0.0\n", 2, "address: 0.0.0.0 is not a usable host address" },
    { "[network]\naddress = 224.0.0.1\n", 2, "address: 224.0.0.1 is not a usable host address" },
    { "[network]\naddress = 127.0.0.1\n", 2, "not a usable host address" },
    { "[network]\nppp_peer = 255.255.255.255\n", 2, "ppp_peer: 255.255.255.255 is not a usable host address" },
    { "[network]\nppp_local = 0.1.2.3\n", 2, "ppp_local: 0.1.2.3 is not a usable host address" },
    { "[network]\ndns1 = 240.0.0.1\n", 2, "dns1: 240.0.0.1 is not a usable host address" },
    { "[network]\ngateway = 240.0.0.1\n", 2, "gateway: 240.0.0.1 is not a usable host address" },
    { "[network]\ngateway = router\n", 2, "gateway: 'router' is not an IPv4 address" },
    { "[network]\nlan = static\naddress = 192.168.1.2\ngateway = 10.0.0.1\n", 4, "gateway: 10.0.0.1 is not in the network of address 192.168.1.2" },
    { "[network]\nlan = static\ngateway = 192.168.1.2\naddress = 192.168.1.2\n", 3, "gateway: 192.168.1.2 is the same as address" },
    { "[network]\nwins1 = 224.0.0.1\n", 2, "wins1: 224.0.0.1 is not a usable host address" },
    { "[network]\ndns2 = 0.0.0.0\n", 2, "dns2: 0.0.0.0 is not a usable host address" },
    { "[network]\nnetmask = 255.0.255.0\n", 2, "netmask: 255.0.255.0 is not a contiguous netmask" },
    { "[network]\nnetmask = 0.0.0.0\n", 2, "netmask: 0.0.0.0 is not a contiguous netmask of /1 to /30" },
    { "[network]\nnetmask = 255.255.255.255\n", 2, "/1 to /30" },
    { "[network]\nlan = static\naddress = 192.168.1.0\n", 3, "address: 192.168.1.0 is the network address of 255.255.255.0" },
    { "[network]\nlan = static\naddress = 192.168.1.255\n", 3, "address: 192.168.1.255 is the broadcast address of 255.255.255.0" },
    { "[network]\nlan = static\nnetmask = 255.255.255.252\naddress = 10.0.0.4\n", 4, "is the network address" },
    { "[network]\nppp_local = 10.0.0.1\nppp_peer = 10.0.0.1\n", 3, "ppp_peer: 10.0.0.1 is the same as ppp_local" },
    { "[network]\nppp_local = 10.64.64.2\n", 2, "is the same as" },
    { "[network]\nlan = static\naddress = 10.64.64.2\nnetmask = 255.0.0.0\n", 3, "address: 10.64.64.2 is the same as ppp_peer" },
    { "[network]\nlan = static\naddress = 10.64.64.1\nnetmask = 255.0.0.0\n", 3, "address: 10.64.64.1 is the same as ppp_local" },
    /* cross-field rules */
    { "[ppp]\nauth = pap\n", 2, "auth: login needs at least one user" },
    { "[ppp]\n\n\nauth = login\n", 4, "auth: login needs at least one user" },
    { "[ppp]\nencryption = maybe\n", 2, "'maybe' is not one of: on, off" },   /* an old key, still read */
    { "[modem]\nv42 = off\n", 2, "v42bis = on needs v42 = on" },
    { "[modem]\nv42 = off\nv42bis = on\n", 3, "v42bis = on needs v42 = on" },
    { "[modem]\nx2 = yes\n", 2, "x2: 'yes' is not one of: on, off" },
    { "[modem]\nmodulations = v90\nx2 = on\n", 3, "[modem] x2 = on needs v34 in modulations" },
    { "[modem2]\nmodulations = v90\nx2 = on\n", 3, "[modem2] x2 = on needs v34 in modulations" },
    { "[modem]\nk56 = yes\n", 2, "k56: 'yes' is not one of: on, off" },
    { "[modem]\nmodulations = v90\nk56 = on\n", 3, "[modem] k56 = on needs v34 in modulations" },
    { "[modem2]\nmodulations = v90\nk56 = on\n", 3, "[modem2] k56 = on needs v34 in modulations" },
    { "[modem]\nv42 = off\nv42bis = off\nmnp = on\n", 4, "[modem] mnp = on needs v42 = on" },
    { "[modem2]\nv42 = off\nv42bis = off\nhst = on\n", 4, "[modem2] hst = on needs v42 = on" },
    { "[modem]\nmodulations = v90, v34\nbell103 = off\nv8 = off\n", 4, "[modem] v8 = off needs a modulation that answers without it (v32bis, v22bis, v22, v21, bell103, v23 or hst)" },
    { "[modem]\nv23 = maybe\n", 2, "v23: 'maybe' is not one of: on, off" },
    { "[modem]\nbell212a = 1\n", 2, "bell212a: '1' is not one of: on, off" },
    /* users */
    { "[ppp]\nuser = alice\n", 2, "user: missing secret" },
    { "[ppp]\nuser = alice s3cret extra\n", 2, "user: unexpected text after the secret" },
    { "[ppp]\nuser = \"\" s3cret\n", 2, "user: empty name" },
    { "[ppp]\nuser = \"alice s3cret\n", 2, "user: unterminated quoted string" },
    { "[ppp]\nuser = \"al\\ice\" s\n", 2, "user: unknown escape \\i" },
    { "[ppp]\nuser = \"al\\x0\" s\n", 2, "user: bad \\x escape" },
    { "[ppp]\nuser = \"al\\x00ice\" s\n", 2, "user: bad \\x escape" },
    { "[ppp]\nuser = \"al\\xgg\" s\n", 2, "user: bad \\x escape" },
    { "[ppp]\nuser = \"alice\"s3cret\n", 2, "user: missing blank after closing quote" },
    { "[ppp]\nuser = al\"ice s\n", 2, "user: quote or backslash in a bare word" },
    { "[ppp]\nuser = alice s\\n\n", 2, "user: quote or backslash in a bare word" },
    { "[ppp]\nuser = alice <redacted>\n", 2, "user: secret is <redacted>" },
    { "[ppp]\nuser = alice a\nuser = bob b\nuser = alice c\n", 4, "user: name 'alice' already defined on line 2" },
    { "[ppp]\nuser = 0123456789012345678901234567890123456789012345678901234567890123 s\n", 2,
      "user: name is longer than 63 octets" },
    { "[ppp]\nuser = n 01234567890123456789012345678901234567890123456789012345678901234\n", 2,
      "user: secret is longer than 64 octets" },
    { "[ppp]\nuser=a a\nuser=b b\nuser=c c\nuser=d d\nuser=e e\nuser=f f\nuser=g g\nuser=h h\n"
      "user=i i\nuser=j j\nuser=k k\nuser=l l\nuser=m m\nuser=n n\nuser=o o\nuser=p p\nuser=q q\n", 18,
      "user: more than 16 users" },
    /* the telephone line */
    { "[line]\nnumber = 555-1234\n", 2, "number: '555-1234' is not 1..20 characters from 0-9 * # or the word any" },
    { "[line]\nnumber = 555 1234\n", 2, "number: '555 1234' is not" },
    { "[line]\nnumber = Any\n", 2, "number: 'Any' is not" },
    { "[line]\nnumber = 012345678901234567890\n", 2, "number: '012345678901234567890' is not" },
    { "[line]\nnumber =\n", 2, "number: missing value" },
    { "[line]\nnumber = 1\nnumber = 2\n", 3, "duplicate key 'number' (first set on line 2)" },
    { "[line]\ntones = uk\n", 2, "tones: 'uk' is not one of: us, eu" },
    { "[line]\nbusy_chance = 101\n", 2, "busy_chance: 101 is out of range 0..100" },
    { "[line]\nbusy_chance = -1\n", 2, "busy_chance: -1 is out of range 0..100" },
    { "[line]\nbusy_chance = 50%\n", 2, "busy_chance: '50%' is not a number" },
    { "[line]\ndrop_mean = 10081\n", 2, "drop_mean: 10081 is out of range 0..10080" },
    { "[line]\nsession_limit = 10081\n", 2, "session_limit: 10081 is out of range 0..10080" },
    { "[line]\nidle_timeout = -5\n", 2, "idle_timeout: -5 is out of range 0..10080" },
    { "[line]\nrings = 2\n", 2, "unknown key 'rings' in [line]" },
    { "[modem]\nnumber = 5\n", 2, "unknown key 'number' in [modem]" },
    { "[lines]\n", 1, "unknown section [lines] (sections: network ppp modem modem2 line line2 status log system services dialout radius)" },
    /* the dial-out modem */
    { "[dialout]\nraw_port = 65536\n", 2, "raw_port: 65536 is out of range 0..65535" },
    { "[dialout]\nrfc2217_port = -1\n", 2, "rfc2217_port: -1 is out of range 0..65535" },
    { "[dialout]\nmodulations = v34\n", 2, "unknown key 'modulations' in [dialout]" },
    { "[dialout]\nraw_port = 2217\nrfc2217_port = 2217\n", 2, "raw_port: 2217 is rfc2217_port too" },
    { "[dialout]\nrfc2217_port = 80\n", 2, "rfc2217_port: 80 is the status port" },
    { "[status]\nport = 8080\n[dialout]\nraw_port = 8080\n", 4, "raw_port: 8080 is the status port" },
    /* the admin password */
    { "[status]\nadmin_password = <redacted>\n", 2, "admin_password: password is <redacted>" },
    { "[status]\nadmin_password = two words\n", 2, "admin_password: unexpected text after the password" },
    { "[status]\nadmin_password = \"open\n", 2, "admin_password: unterminated quoted string" },
    { "[status]\nadmin_password = \"a\\qb\"\n", 2, "admin_password: unknown escape \\q" },
    { "[status]\nadmin_password = \"a\\x00b\"\n", 2, "admin_password: bad \\x escape" },
    { "[status]\nadmin_password = a\"b\n", 2, "admin_password: quote or backslash in a bare word" },
    { "[status]\nadmin_password = 01234567890123456789012345678901234567890123456789012345678901234\n", 2,
      "admin_password: password is longer than 64 octets" },
    { "[status]\nadmin_password = a\nadmin_password = b\n", 3, "duplicate key 'admin_password'" },
    { "[ppp]\nadmin_password = a\n", 2, "unknown key 'admin_password' in [ppp]" },
};

static void test_errors(void)
{
    size_t i;
    cfg_t c, d;
    cfg_default(&d);
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        char prefix[32];
        int ok = 1;
        memset(&c, 0x77, sizeof c);
        if (parse(&c, bad[i].text) != CFG_ERR) ok = 0;
        if (bad[i].line) snprintf(prefix, sizeof prefix, "t.conf:%d: ", bad[i].line);
        else snprintf(prefix, sizeof prefix, "t.conf: ");
        if (strncmp(err, prefix, strlen(prefix)) != 0) ok = 0;
        if (!strstr(err, bad[i].what)) ok = 0;
        /* a failed parse leaves the defaults, never half a file */
        if (memcmp(&c, &d, sizeof c) != 0) ok = 0;
        CHECK(ok);
        if (!ok) printf("  case %d: want line %d \"%s\"\n           got \"%s\"\n",
                        (int)i, bad[i].line, bad[i].what, err);
    }
}

static void test_limits(void)
{
    cfg_t c;
    char text[2 * CFG_LINE_MAX + 64];
    char small[24];
    size_t n;

    /* 63 octet name and 64 octet secret are accepted */
    CHECK_EQ_I(parse(&c, "[ppp]\nuser = "
        "012345678901234567890123456789012345678901234567890123456789012 "
        "0123456789012345678901234567890123456789012345678901234567890123\n"), CFG_OK);
    CHECK_EQ_I(strlen(c.users[0].name), 63);
    CHECK_EQ_I(strlen(c.users[0].secret), 64);

    /* the number: 1 and 20 characters, every allowed character, and any */
    CHECK_EQ_I(parse(&c, "[line]\nnumber = 0\n"), CFG_OK);
    CHECK(strcmp(c.line_number, "0") == 0);
    CHECK_EQ_I(parse(&c, "[line]\nnumber = 0123456789*#01234567\n"), CFG_OK);
    CHECK(strcmp(c.line_number, "0123456789*#01234567") == 0);
    CHECK_EQ_I(parse(&c, "[line]\nnumber = #\n"), CFG_OK);
    CHECK(strcmp(c.line_number, "#") == 0);
    CHECK_EQ_I(parse(&c, "[line]\nnumber = 5\n[line]\ntones = eu\n"), CFG_OK);
    CHECK_EQ_I(parse(&c, "[line]\nnumber = any\n"), CFG_OK);
    CHECK(c.line_number[0] == '\0');

    /* the admin password: empty in three spellings, bare, and 64 octets */
    CHECK_EQ_I(parse(&c, "[status]\nadmin_password =\n"), CFG_OK);
    CHECK(c.admin_password[0] == '\0');
    CHECK_EQ_I(parse(&c, "[status]\nadmin_password =   \n"), CFG_OK);
    CHECK(c.admin_password[0] == '\0');
    CHECK_EQ_I(parse(&c, "[status]\nadmin_password = \"\"\n"), CFG_OK);
    CHECK(c.admin_password[0] == '\0');
    CHECK_EQ_I(parse(&c, "[status]\nadmin_password = hunter2\n"), CFG_OK);
    CHECK(strcmp(c.admin_password, "hunter2") == 0);
    CHECK_EQ_I(parse(&c, "[status]\nadmin_password = \"<redacted>\"\n"), CFG_OK);
    CHECK(strcmp(c.admin_password, "<redacted>") == 0);
    CHECK_EQ_I(parse(&c, "[status]\nadmin_password = "
        "0123456789012345678901234567890123456789012345678901234567890123\n"), CFG_OK);
    CHECK_EQ_I(strlen(c.admin_password), 64);

    /* a line of exactly CFG_LINE_MAX is read, one more is refused */
    strcpy(text, "[ppp]\n#");
    n = strlen(text);
    memset(text + n, 'x', CFG_LINE_MAX - 1);
    strcpy(text + n + CFG_LINE_MAX - 1, "\nmru = 1400\n");
    CHECK_EQ_I(parse(&c, text), CFG_OK);
    CHECK_EQ_I(c.mru, 1400);
    memset(text + n, 'x', CFG_LINE_MAX);
    strcpy(text + n + CFG_LINE_MAX, "\nmru = 1400\n");
    CHECK_EQ_I(parse(&c, text), CFG_ERR);
    CHECK(strstr(err, "t.conf:2: line is longer than 640 characters") != NULL);

    /* NUL in the text is a byte like any other bad byte */
    err[0] = 0;
    CHECK_EQ_I(cfg_parse(&c, "t.conf", "[ppp]\nmru\0= 9\n", 14, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "t.conf:2: invalid byte 0x00 at column 4") != NULL);

    /* tiny and absent error buffers are safe */
    memset(small, '#', sizeof small);
    CHECK_EQ_I(cfg_parse(&c, "t.conf", "[nope]\n", 7, small, 8), CFG_ERR);
    CHECK(memcmp(small, "t.conf:", 8) == 0);     /* 7 chars + NUL */
    CHECK(small[8] == '#');
    CHECK_EQ_I(cfg_parse(&c, "t.conf", "[nope]\n", 7, NULL, 0), CFG_ERR);
    CHECK_EQ_I(cfg_validate(&c, NULL, 0), CFG_OK);

    /* a very long file name cannot push the message out of the buffer */
    memset(text, 'p', 300); text[300] = 0;
    CHECK_EQ_I(cfg_parse(&c, text, "[nope]\n", 7, err, sizeof err), CFG_ERR);
    CHECK(strlen(err) < sizeof err);
    CHECK(strstr(err, ":1: unknown section [nope]") != NULL);
}

static void test_validate_struct(void)
{
    cfg_t c;
    cfg_default(&c);
    c.n_users = 17;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "users") != NULL);
    cfg_default(&c);
    c.n_users = -1;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    c.n_users = 1;                              /* empty name */
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "empty name") != NULL);
    cfg_default(&c);
    c.n_users = 1;                              /* unterminated name */
    memset(c.users[0].name, 'a', sizeof c.users[0].name);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    c.n_users = 2;
    strcpy(c.users[0].name, "x"); strcpy(c.users[1].name, "x");
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "already defined") != NULL);
    cfg_default(&c);
    c.modulations = 0;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "modulations") != NULL);
    cfg_default(&c);
    c.modulations = 64;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    c.auth = 3;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    c.log_level = 4;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    c.law = -1;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    c.mru = 20000;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "[ppp] mru: 20000 is out of range 68..1500") == 0);

    cfg_default(&c);
    strcpy(c.line_number, "555-1234");
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "[line] number: only 0-9 * # are allowed") == 0);
    cfg_default(&c);
    strcpy(c.line_number, "any");               /* in the struct "any" is "" */
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    memset(c.line_number, '5', sizeof c.line_number);   /* unterminated */
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "[line] number: longer than 20 characters") == 0);
    cfg_default(&c);
    c.line_tones = 2;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "[line] tones") != NULL);
    cfg_default(&c);
    c.busy_chance = 101;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "[line] busy_chance: 101 is out of range 0..100") == 0);
    cfg_default(&c);
    c.drop_mean_min = 10081;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "[line] drop_mean") != NULL);
    cfg_default(&c);
    c.session_limit_min = -1;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "[line] session_limit") != NULL);
    cfg_default(&c);
    c.idle_timeout_min = 10081;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "[line] idle_timeout") != NULL);
    cfg_default(&c);
    memset(c.admin_password, 'p', sizeof c.admin_password);     /* unterminated */
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "[status] admin_password: password is longer than 64 octets") == 0);
}

/* worst case for the writer: 16 users whose every octet needs an escape */
static void worst(cfg_t *c)
{
    int i;
    cfg_default(c);
    c->lan_dhcp = 0;
    c->lan_addr = IP(223, 255, 255, 100);
    c->lan_netmask = IP(255, 255, 255, 128);
    c->ppp_local = IP(192, 168, 100, 101);
    c->ppp_peer = IP(192, 168, 100, 102);
    c->dns[0] = IP(208, 167, 222, 222);
    c->dns[1] = IP(208, 167, 220, 220);
    c->auth = CFG_AUTH_LOGIN; c->logins = CFG_LOGINS_DEFAULT | CFG_LOGIN_PAP; c->callback = 1; c->multilink = 1; c->callback_wait = 255; c->callback_number = CFG_BACKNUM_MATCH;
    c->status_port = 65535;
    c->log_level = CFG_LOG_DEBUG;
    c->n_users = CFG_MAX_USERS;
    for (i = 0; i < CFG_MAX_USERS; i++) {
        memset(c->users[i].name, 0x80 + i, CFG_NAME_MAX);
        memset(c->users[i].secret, 0x01 + i, CFG_SECRET_MAX);
        c->users[i].back = CFG_BACK_OPTIONAL;
        c->users[i].two_links = 1;
    }
    memset(c->line_number, '8', CFG_NUMBER_MAX);
    c->line_tones = CFG_TONES_EU;
    c->busy_chance = 100;
    c->drop_mean_min = c->session_limit_min = c->idle_timeout_min = 10080;
    memset(c->admin_password, 0xff, CFG_SECRET_MAX);
    c->radius_on = 1; c->radius_addr = IP(223, 255, 255, 254); c->radius_port = 65535;
    { int k; for (k = 0; k < CFG_NETS_MAX; k++) { c->serial_allow[k].addr = 0xC0A86480u + ((uint32_t)k << 8); c->serial_allow[k].mask = 0xFFFFFF80u; } }
    memcpy(c->port2.serial_allow, c->serial_allow, sizeof c->serial_allow);
    c->serial_port = 65533; c->port2.serial_port = 65534;
    c->standby_voltage = c->port2.standby_voltage = 47;
    c->ring_cadence = c->port2.ring_cadence = CFG_CADENCE_EU; c->ring_25hz = c->port2.ring_25hz = 1; c->cid_format = c->port2.cid_format = CFG_CID_ETSI;
    c->cid_date = c->port2.cid_date = 0;
    { int k; for (k = 0; k < CFG_NUMS_MAX; k++) snprintf(c->serial_numbers[k], sizeof c->serial_numbers[k], "_444444%c%c[0-9].", '0' + k / 10, '0' + k % 10); }
    memcpy(c->port2.serial_numbers, c->serial_numbers, sizeof c->serial_numbers);
    memset(c->radius_secret, 0xfe, CFG_SECRET_MAX);
    c->radius_timeout = 10; c->radius_tries = 5; c->radius_require_ma = 0;
    c->radius_acct = 1; c->radius_acct_port = 65535; c->radius_acct_every = 1440;
    memset(c->tunnel_secret, 0xfd, CFG_SECRET_MAX);
    c->lns = IP(223, 255, 255, 254);
    memset(c->realm, 'a', CFG_NAME_MAX);
    memset(c->fax_number, '6', CFG_SVC_NUMBER_MAX);
    memset(c->fax_id, '7', CFG_FAX_ID_MAX);
    memset(c->fax_post_url, 'u', CFG_DIAG_URL_MAX); memcpy(c->fax_post_url, "ftp://", 6); c->fax_post_url[30] = '/';
    memset(c->fax_post_user, '"', CFG_SECRET_MAX); memset(c->fax_post_secret, '"', CFG_SECRET_MAX);
    c->fax_post_delete = 1; c->fax_keep = 8760; c->fax_pages = 99;
    c->call_on = 1; memset(c->call_number[0], '4', CFG_SVC_NUMBER_MAX); memset(c->call_number[1], '3', CFG_SVC_NUMBER_MAX);
    c->call_rings = 10; c->call_identity = 2;
    for (i = 0; i < 2 * CFG_ALSO_MAX; i++) memset(c->call_also[i / CFG_ALSO_MAX][i % CFG_ALSO_MAX], i < 2 ? '1' + i : '3' + i, CFG_SVC_NUMBER_MAX);
    memset(c->call_from, '9', CFG_CALL_FROM_MAX); memset(c->call_name, '"', CFG_CALL_NAME_MAX);
    strcpy(c->time_zone, "<+0530>-05:30:00<+0630>-06:30:00,M10.5.0,M3.5.0");
    c->ntp = CFG_NTP_SERVERS; c->ntp_serve = 1; memset(c->ntp_server[0], 'n', CFG_SVC_HOST_MAX); memset(c->ntp_server[1], 'm', CFG_SVC_HOST_MAX);
    for (i = 0; i < CFG_PROFILES; i++) {
        memset(c->profiles[i].name, 'a'+i, 20);
        c->profiles[i].mods = 60; c->profiles[i].rings = 10;
    }
    c->n_services = CFG_MAX_SERVICES;
    for (i = 0; i < CFG_MAX_SERVICES; i++) {
        cfg_service_t *e = &c->services[i];
        memset(e->number, '5', CFG_SVC_NUMBER_MAX); e->number[0] = (char)('a' - 'a' + '1'); e->number[1] = (char)('0' + i / 10); e->number[2] = (char)('0' + i % 10);
        e->profile = 1;
        memset(e->host, 'h', CFG_SVC_HOST_MAX);
        memset(e->name, '~', CFG_SVC_NAME_MAX);
        e->port = 65535; e->mode = CFG_SVC_TELNET;
    }
}

static void test_write(void)
{
    static char a[CFG_TEXT_MAX], b[CFG_TEXT_MAX], g[CFG_TEXT_MAX + 16];
    cfg_t c, d;
    int n, m, cap;

    /* defaults: canonical text loads back to the same struct */
    cfg_default(&c);
    n = cfg_write(&c, 1, a, sizeof a);
    CHECK(n > 0);
    CHECK_EQ_I((int)strlen(a), n);
    CHECK(strstr(a, "[network]\nlan = dhcp\naddress = 192.168.1.2\n") != NULL);
    CHECK(strstr(a, "modulations = v90, v34, v32bis, v22bis, v22, v21\n") != NULL);
    CHECK(strstr(a, "tx_level = -12\n") != NULL);
    CHECK(strstr(a, "\n[modem]\nmodulations = v90, v34, v32bis, v22bis, v22, v21\nmax_downstream = 56000\n"
                    "max_upstream = 33600\ntx_level = -12\nv90_level = -12\nv42 = on\nv42bis = on\nv92 = on\nx2 = off\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 1\n") != NULL);
    CHECK(strstr(a, "\n[modem2]\nmodulations = v90, v34, v32bis, v22bis, v22, v21\nmax_downstream = 56000\n"
                    "max_upstream = 33600\ntx_level = -12\nv90_level = -12\nv42 = on\nv42bis = on\nv92 = on\nx2 = off\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 1\n") != NULL);
    CHECK(strstr(a, "\n[log]\nlevel = info\n") != NULL);
    CHECK(strstr(a, "\n[line]\nnumber = any\ntones = us\nbusy_chance = 0\ndrop_mean = 0\n"
                    "session_limit = 0\nidle_timeout = 0\nservice = internet\ndreamcast_now = off\ndreamcast_lan = off\ndreamcast_upnp = off\ndreamcast_iwango = off\nsaturn_matchmaking = off\n\n[modem2]\n") != NULL);
    CHECK(strstr(a, "port = 80\nadmin_password = \"\"\n") != NULL);
    CHECK_EQ_I(parse(&d, a), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    /* with no secret anywhere the redacted text is the same but for its
     * first line: an empty admin password is shown as empty, so the dump
     * tells whether one is set */
    n = cfg_write(&c, 0, b, sizeof b);
    CHECK(n > 0);
    CHECK(strstr(b, "admin_password = \"\"\n") != NULL);
    CHECK(strstr(b, "redacted>") == NULL);

    /* full file: parse, write, parse, write is a fixed point */
    CHECK_EQ_I(parse(&c, full), CFG_OK);
    n = cfg_write(&c, 1, a, sizeof a);
    CHECK(n > 0);
    CHECK(strstr(a, "dns2 = none\n") != NULL);
    /* the WINS servers are written when they are set */
    CHECK(strstr(a, "wins") == NULL);
    c.wins[1] = IP(192, 168, 1, 8);
    cfg_write(&c, 1, a, sizeof a);
    CHECK(strstr(a, "wins2 = 192.168.1.8\n") != NULL && strstr(a, "wins1") == NULL);
    CHECK_EQ_I(parse(&d, a), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    c.wins[1] = 0;
    CHECK(strstr(a, "\nv42bis = off\nv92 = on\nx2 = off\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 10\n") != NULL);
    /* PPP compression is written with the rest of [ppp] */
    CHECK(strstr(a, "\necho_interval = 0\nmppe = request\nmppe_bits = 128, 56, 40\ndeflate = off\nmppc = off\n") != NULL);
    /* V.92 upstream rates: up to 48000 goes through a write and a parse */
    c.max_up = 48000; c.v92 = 0;
    CHECK(cfg_write(&c, 1, a, sizeof a) > 0);
    CHECK(strstr(a, "\nmax_upstream = 48000\n") != NULL && strstr(a, "\nv92 = off\nx2 = off\nk56 = off\nbell103 = on\nbell212a = on\nv23 = off\nmnp = off\nhst = off\nv8 = on\nrings = 10\n") != NULL);
    CHECK_EQ_I(parse(&d, a), CFG_OK);
    CHECK_EQ_I(d.max_up, 48000); CHECK_EQ_I(d.v92, 0);
    CHECK_EQ_I(parse(&c, full), CFG_OK);
    n = cfg_write(&c, 1, a, sizeof a);
    CHECK(strstr(a, "user = \"alice\" \"wonderland\"\n") != NULL);
    CHECK(strstr(a, "user = \"bob smith\" \"a \\\"q\\\" \\\\ \\x01\\xff end\"\n") != NULL);
    CHECK(strstr(a, "user = \"carol\" \"\"\n") != NULL);
    CHECK(strstr(a, "number = *70#5551234\ntones = eu\nbusy_chance = 100\ndrop_mean = 10080\n"
                    "session_limit = 120\nidle_timeout = 15\n") != NULL);
    CHECK(strstr(a, "admin_password = \"open \\\"sesame\\\" \\xfe\"\n") != NULL);
    CHECK_EQ_I(parse(&d, a), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    m = cfg_write(&d, 1, b, sizeof b);
    CHECK_EQ_I(m, n);
    CHECK(strcmp(a, b) == 0);

    /* redacted: no secret appears, names do, and it does not load */
    n = cfg_write(&c, 0, a, sizeof a);
    CHECK(n > 0);
    CHECK(strstr(a, "wonderland") == NULL);
    CHECK(strstr(a, "end") == NULL);
    CHECK(strstr(a, "user = \"alice\" <redacted>\n") != NULL);
    CHECK(strstr(a, "user = \"bob smith\" <redacted>\n") != NULL);
    CHECK(strstr(a, "user = \"carol\" <redacted>\n") != NULL);
    CHECK(strstr(a, "sesame") == NULL);
    CHECK(strstr(a, "admin_password = <redacted>\n") != NULL);
    CHECK(strstr(a, "number = *70#5551234\n") != NULL);
    CHECK_EQ_I(parse(&d, a), CFG_ERR);
    CHECK(strstr(err, "secret is <redacted>") != NULL);
    /* the admin password alone is enough to make the dump unloadable */
    c.n_users = 0; c.auth = CFG_AUTH_NONE;
    CHECK(cfg_write(&c, 0, a, sizeof a) > 0);
    CHECK_EQ_I(parse(&d, a), CFG_ERR);
    CHECK(strstr(err, "admin_password: password is <redacted>") != NULL);
    CHECK_EQ_I(parse(&c, full), CFG_OK);

    /* worst case fits the documented sizes, is ASCII, and round-trips */
    worst(&c);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
    n = cfg_write(&c, 1, a, sizeof a);
    CHECK(n > 0 && n < CFG_TEXT_MAX);
    for (m = 0; m < n; m++)
        if (!(a[m] == '\n' || (a[m] >= 0x20 && a[m] < 0x7f))) break;
    CHECK_EQ_I(m, n);
    CHECK_EQ_I(parse(&d, a), CFG_OK);
    if (err[0]) printf("  unexpected: %s\n", err);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    m = cfg_write(&c, 0, b, CFG_TEXT_REDACTED_MAX);
    CHECK(m > 0 && m < CFG_TEXT_REDACTED_MAX);
    printf("  worst-case config text: %d bytes with secrets, %d redacted\n", n, m);

    /* every capacity: never a byte past cap, NUL inside, -1 until it fits */
    for (cap = 0; cap <= n + 1; cap++) {
        int r, ok = 1;
        memset(g, '#', sizeof g);
        r = cfg_write(&c, 1, g, (size_t)cap);
        if (cap <= n && r != -1) ok = 0;
        if (cap == n + 1 && r != n) ok = 0;
        if (g[cap] != '#' || g[cap + 1] != '#') ok = 0;
        if (cap > 0 && memchr(g, '\0', (size_t)cap) == NULL) ok = 0;
        if (cap > 0 && strncmp(g, a, strlen(g)) != 0) ok = 0;   /* clean prefix */
        if (!ok) { CHECK(ok); printf("  cap %d r %d\n", cap, r); break; }
    }
    CHECK(cap == n + 2);
}

static int put_file(const char *path, const char *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    while (len) {
        ssize_t w = write(fd, data, len);
        if (w <= 0) { close(fd); return -1; }
        data += w; len -= (size_t)w;
    }
    return close(fd);
}

static void test_load(void)
{
    static char big[CFG_FILE_MAX + 2];
    const char *tmp = "build/test_config.tmp";
    cfg_t c, d;
    int r;

    /* missing file: defaults, and told apart from success */
    cfg_default(&d);
    memset(&c, 0x33, sizeof c);
    strcpy(err, "x");
    CHECK_EQ_I(cfg_load(&c, "build/no/such/v90d.conf", err, sizeof err), CFG_DEFAULTS);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    CHECK(err[0] == '\0');

    /* a real file, and the message carries its path */
    CHECK_EQ_I(put_file(tmp, full, strlen(full)), 0);
    CHECK_EQ_I(cfg_load(&c, tmp, err, sizeof err), CFG_OK);
    CHECK_EQ_I(c.n_users, 3);
    CHECK_EQ_I(c.status_port, 8080);
    CHECK_EQ_I(put_file(tmp, "[system]\nupdate_check = on\n", 27), 0);
    memset(&c, 0, sizeof c);
    CHECK_EQ_I(cfg_load(&c, tmp, err, sizeof err), CFG_OK);
    CHECK_EQ_I(c.update_check, 1);
    CHECK_EQ_I(put_file(tmp, "[ppp]\nmru = 9\n", 14), 0);
    memset(&c, 0x33, sizeof c);
    CHECK_EQ_I(cfg_load(&c, tmp, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "build/test_config.tmp:2: [ppp] mru: 9 is out of range 68..1500") == 0);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* exactly CFG_FILE_MAX is read, one byte more is refused */
    memset(big, '\n', sizeof big);
    memcpy(big, "[ppp]\nmru = 1400", 16);
    CHECK_EQ_I(put_file(tmp, big, CFG_FILE_MAX), 0);
    CHECK_EQ_I(cfg_load(&c, tmp, err, sizeof err), CFG_OK);
    CHECK_EQ_I(c.mru, 1400);
    CHECK_EQ_I(put_file(tmp, big, CFG_FILE_MAX + 1), 0);
    CHECK_EQ_I(cfg_load(&c, tmp, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "build/test_config.tmp: file is larger than 18432 bytes") != NULL);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* something that exists but cannot be read as a file */
    r = cfg_load(&c, "build", err, sizeof err);
    CHECK_EQ_I(r, CFG_ERR);
    CHECK(strncmp(err, "build: cannot read: ", 20) == 0);
    unlink(tmp);

    /* the shipped example loads and means what its comments say */
    r = cfg_load(&c, "v90d.conf.example", err, sizeof err);
    CHECK_EQ_I(r, CFG_OK);
    if (r != CFG_OK) printf("  example: %s\n", err);
    CHECK_EQ_I(c.lan_dhcp, 0);
    CHECK_EQ_I(c.auth, CFG_AUTH_LOGIN);
    CHECK_EQ_I(c.n_users, 2);
    CHECK(strcmp(c.users[1].name, "bob smith") == 0);
    CHECK(strcmp(c.users[1].secret, "correct horse \"battery\" staple") == 0);
    CHECK(strcmp(c.line_number, "6387825442") == 0);
    /* apart from lan, auth, the users and the number it spells out the
     * defaults */
    c.lan_dhcp = 1; c.auth = CFG_AUTH_NONE; c.n_users = 0;
    memset(c.users, 0, sizeof c.users);
    memset(c.line_number, 0, sizeof c.line_number);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
}

static int exists(const char *path) { return access(path, F_OK) == 0; }

static void test_save(void)
{
    static char text[CFG_TEXT_MAX], want[CFG_TEXT_MAX], longp[CFG_PATH_MAX + 8];
    const char *dir = "build/test_save.d";
    const char *path = "build/test_save.d/v90d.conf";
    const char *tmp = "build/test_save.d/v90d.conf.tmp";
    struct stat sb;
    cfg_t c, d;
    int n, fd;
    ssize_t r;

    unlink(tmp); unlink(path); rmdir(dir);
    CHECK_EQ_I(mkdir(dir, 0700), 0);

    /* a new file: complete, loadable, private, and no temporary left */
    CHECK_EQ_I(parse(&c, full), CFG_OK);
    strcpy(err, "x");
    CHECK_EQ_I(cfg_save(&c, path, err, sizeof err), CFG_OK);
    CHECK(err[0] == '\0');
    CHECK(!exists(tmp));
    CHECK_EQ_I(stat(path, &sb), 0);
    CHECK_EQ_I(sb.st_mode & 0777, 0600);
    n = cfg_write(&c, 1, want, sizeof want);
    CHECK_EQ_I(sb.st_size, n);
    fd = open(path, O_RDONLY);
    CHECK(fd >= 0);
    r = read(fd, text, sizeof text);
    close(fd);
    CHECK_EQ_I(r, n);
    CHECK(r == n && memcmp(text, want, (size_t)n) == 0);
    CHECK(strstr(want, "wonderland") != NULL && strstr(want, "sesame") != NULL);
    CHECK_EQ_I(cfg_load(&d, path, err, sizeof err), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* replacing it, with a stale temporary of another mode in the way */
    CHECK_EQ_I(put_file(tmp, "stale stale stale", 17), 0);
    CHECK_EQ_I(chmod(tmp, 0644), 0);
    worst(&c);
    CHECK_EQ_I(cfg_save(&c, path, err, sizeof err), CFG_OK);
    CHECK(!exists(tmp));
    CHECK_EQ_I(stat(path, &sb), 0);
    CHECK_EQ_I(sb.st_mode & 0777, 0600);
    CHECK_EQ_I(cfg_load(&d, path, err, sizeof err), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* an invalid config is not written: the file keeps its content */
    c.busy_chance = 101;
    CHECK_EQ_I(cfg_save(&c, path, err, sizeof err), CFG_ERR);
    CHECK(strcmp(err, "build/test_save.d/v90d.conf: [line] busy_chance: 101 is out of range 0..100") == 0);
    CHECK(!exists(tmp));
    c.busy_chance = 100;
    CHECK_EQ_I(cfg_load(&d, path, err, sizeof err), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);

    /* a directory that is not there */
    CHECK_EQ_I(cfg_save(&c, "build/no/such/dir/v90d.conf", err, sizeof err), CFG_ERR);
    CHECK(strncmp(err, "build/no/such/dir/v90d.conf: cannot write: ", 43) == 0);
    /* the target is a directory: the rename fails, the temporary is removed */
    CHECK_EQ_I(cfg_save(&c, dir, err, sizeof err), CFG_ERR);
    CHECK(strncmp(err, "build/test_save.d: cannot replace: ", 35) == 0);
    CHECK(!exists("build/test_save.d.tmp"));
    /* path limits */
    CHECK_EQ_I(cfg_save(&c, "", err, sizeof err), CFG_ERR);
    memset(longp, 'p', CFG_PATH_MAX + 1); longp[CFG_PATH_MAX + 1] = '\0';
    CHECK_EQ_I(cfg_save(&c, longp, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "path is longer than 255 characters") != NULL);
    CHECK_EQ_I(cfg_save(&c, "build/no/such/dir/v90d.conf", NULL, 0), CFG_ERR);

    CHECK_EQ_I(unlink(path), 0);
    CHECK_EQ_I(rmdir(dir), 0);                  /* nothing else was left in it */
}

/* [line] service: what kind of caller the port expects */
/* What a game console's port can be asked for besides the service itself:
 * three switches per port, all off unless asked. */
static void test_console_switches(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d, v;

    cfg_default(&c);
    CHECK_EQ_I(c.dc_now, 0); CHECK_EQ_I(c.dc_lan, 0); CHECK_EQ_I(c.dc_upnp, 0);
    CHECK_EQ_I(c.port2.dc_now, 0); CHECK_EQ_I(c.port2.dc_lan, 0); CHECK_EQ_I(c.port2.dc_upnp, 0);
    CHECK_EQ_I(parse(&c, "[line]\nservice = dreamcast\ndreamcast_now = on\n[line2]\ndreamcast_lan = on\ndreamcast_upnp = on\n"), CFG_OK);
    CHECK_EQ_I(c.dc_now, 1); CHECK_EQ_I(c.dc_lan, 0); CHECK_EQ_I(c.dc_upnp, 0);
    CHECK_EQ_I(c.port2.dc_now, 0); CHECK_EQ_I(c.port2.dc_lan, 1); CHECK_EQ_I(c.port2.dc_upnp, 1);
    cfg_for_port(&c, 1, &v);
    CHECK_EQ_I(v.dc_now, 0); CHECK_EQ_I(v.dc_lan, 1); CHECK_EQ_I(v.dc_upnp, 1);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nservice = dreamcast\ndreamcast_now = on\ndreamcast_lan = off\ndreamcast_upnp = off\n") != NULL);
    CHECK(strstr(text, "\nservice = internet\ndreamcast_now = off\ndreamcast_lan = on\ndreamcast_upnp = on\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK_EQ_I(d.dc_now, 1); CHECK_EQ_I(d.port2.dc_lan, 1); CHECK_EQ_I(d.port2.dc_upnp, 1); CHECK_EQ_I(d.port2.dc_now, 0);
    /* a fourth: the VPN for the IWANGO games */
    cfg_default(&c);
    CHECK_EQ_I(c.dc_iwango, 0); CHECK_EQ_I(c.port2.dc_iwango, 0);
    CHECK_EQ_I(parse(&c, "[line2]\ndreamcast_iwango = on\n"), CFG_OK);
    CHECK_EQ_I(c.dc_iwango, 0); CHECK_EQ_I(c.port2.dc_iwango, 1);
    cfg_for_port(&c, 1, &v); CHECK_EQ_I(v.dc_iwango, 1);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "dreamcast_upnp = off\ndreamcast_iwango = off\n") != NULL);
    CHECK(strstr(text, "dreamcast_upnp = off\ndreamcast_iwango = on\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK_EQ_I(d.port2.dc_iwango, 1); CHECK_EQ_I(d.dc_iwango, 0);
    CHECK_EQ_I(parse(&c, "[line]\ndreamcast_iwango = 1\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[line]\ndreamcast_now = maybe\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [line] dreamcast_now: 'maybe' is not one of: on, off");
    cfg_default(&c); c.port2.dc_upnp = 2;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
}

/* the further switches of [modem] and [modem2]: defaults, each key on and
 * off, per port, the write-back, and the rules between them */
static void test_options(void)
{
    static char text[CFG_TEXT_MAX], src[256];
    cfg_t c, d, v;
    int i;

    cfg_default(&c);
    CHECK_EQ_I(c.opts, CFG_OPT_DEFAULTS);
    CHECK_EQ_I(c.port2.opts, CFG_OPT_DEFAULTS);
    CHECK(CFG_ON(&c, CFG_OPT_ECHO_SEARCH) && CFG_ON(&c, CFG_OPT_QC) && CFG_ON(&c, CFG_OPT_V34_3429));
    CHECK(!CFG_ON(&c, CFG_OPT_VFC) && !CFG_ON(&c, CFG_OPT_TERBO));
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nlaw = ulaw\nvfc = off\nterbo = off\necho_search = on\nv32_slip = off\nup_slip = off\nv90_slip = off\n"
                       "retrain_clean = off\nv92_rate_up = off\nclick_reneg = off\nquick_connect = on\nv34_3429 = on\n"
                       "x2_retrain = off\nx2_alaw = off\nx2_up31200 = off\nk56_v1 = off\nk56_v2_only = off\nk56_real = off\n"
                       "k56_alaw = off\nv23_half = off\nv23_caller_fwd = off\nhst_adapt = off\nhst_full_level = off\n"
                       "hst_fwd_full = off\nvfc_webtv = on\nv92_up_lc = off\nv23_early = off\nwide_band = on\n") != NULL);
    CHECK_EQ_S(cfg_opt_key(0), "vfc");
    CHECK_EQ_S(cfg_opt_key(CFG_OPT_COUNT - 1), "startup_recording");
    CHECK(CFG_ON(&c, CFG_OPT_STARTUP_REC) && CFG_ON(&c.port2, CFG_OPT_STARTUP_REC));   /* on by default */
    CHECK(CFG_OPT_DEFAULTS & CFG_OPT(CFG_OPT_STARTUP_REC));
    CHECK_EQ_S(cfg_opt_key(CFG_OPT_V23_EARLY), "v23_early");
    CHECK(!CFG_ON(&c, CFG_OPT_V23_EARLY) && !CFG_ON(&c.port2, CFG_OPT_V23_EARLY));
    CHECK(!CFG_ON(&c, CFG_OPT_V92_UP_LC) && !CFG_ON(&c.port2, CFG_OPT_V92_UP_LC));
    CHECK(CFG_ON(&c, CFG_OPT_VFC_WEBTV) && CFG_ON(&c.port2, CFG_OPT_VFC_WEBTV));
    CHECK(cfg_opt_key(-1) == NULL && cfg_opt_key(CFG_OPT_COUNT) == NULL);

    /* each key turns its own bit, and only it, from the default either way */
    for (i = 0; i < CFG_OPT_COUNT; i++) {
        int on = !((CFG_OPT_DEFAULTS >> i) & 1u);
        const char *k = cfg_opt_key(i);
        /* terbo needs v32bis, which the defaults have */
        snprintf(src, sizeof src, "[modem2]\n%s = %s\n", k, on ? "on" : "off");
        if (parse(&c, src) != CFG_OK) { printf("    %s: %s\n", k, err); CHECK(0); continue; }
        CHECK_EQ_I(c.opts, CFG_OPT_DEFAULTS);
        CHECK_EQ_I(c.port2.opts, CFG_OPT_DEFAULTS ^ CFG_OPT(i));
        cfg_for_port(&c, 1, &v);
        CHECK_EQ_I(CFG_ON(&v, i), on);
        CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
        CHECK_EQ_I(parse(&d, text), CFG_OK);
        CHECK(memcmp(&c, &d, sizeof c) == 0);
        snprintf(src, sizeof src, "[modem]\n%s = %s\n", k, on ? "on" : "off");
        CHECK_EQ_I(parse(&c, src), CFG_OK);
        CHECK_EQ_I(c.opts, CFG_OPT_DEFAULTS ^ CFG_OPT(i));
        CHECK_EQ_I(c.port2.opts, CFG_OPT_DEFAULTS);
    }
    CHECK_EQ_I(parse(&c, "[modem]\nvfc = maybe\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem] vfc: 'maybe' is not one of: on, off");
    CHECK_EQ_I(parse(&c, "[modem2]\nhst_fwd_full = 1\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] hst_fwd_full: '1' is not one of: on, off");

    /* the rules: V.32terbo rides on V.32bis */
    CHECK_EQ_I(parse(&c, "[modem]\nmodulations = v90, v34, v22bis\nterbo = on\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:3: [modem] terbo = on needs v32bis in modulations");
    CHECK_EQ_I(parse(&c, "[modem2]\nterbo = on\nmodulations = v34\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem2] terbo = on needs v32bis in modulations");
    CHECK_EQ_I(parse(&c, "[modem]\nmodulations = v32bis\nterbo = on\nvfc = on\n"), CFG_OK);
    CHECK_EQ_I(c.opts, CFG_OPT_DEFAULTS | CFG_OPT(CFG_OPT_TERBO) | CFG_OPT(CFG_OPT_VFC));
    /* K56flex version 1 is never taken with version 2 alone offered */
    CHECK_EQ_I(parse(&c, "[modem]\nk56_v1 = on\nk56_v2_only = on\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem] k56_v1 = on does nothing with k56_v2_only = on (set one of them off)");
    /* x2's and K56flex's upstream starts at 2400 */
    CHECK_EQ_I(parse(&c, "[modem]\nmax_upstream = 1200\nx2 = on\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [modem] max_upstream under 2400 with x2 = on (its upstream starts at 2400)");
    CHECK_EQ_I(parse(&c, "[modem2]\nk56 = on\nmax_upstream = 300\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:3: [modem2] max_upstream under 2400 with k56 = on (its upstream starts at 2400)");
    CHECK_EQ_I(parse(&c, "[modem]\nmax_upstream = 2400\nx2 = on\nk56 = on\n"), CFG_OK);

    /* the struct: unknown bits refused, and the rules there too */
    cfg_default(&c); c.opts |= CFG_OPT(CFG_OPT_COUNT);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "unknown switch bits") != NULL);
    cfg_default(&c); c.port2.opts = 0x80000000u;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c); c.port2.opts |= CFG_OPT(CFG_OPT_TERBO); c.port2.modulations = CFG_MOD_V34;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "[modem2] terbo = on needs v32bis") != NULL);
    cfg_default(&c); c.opts = CFG_OPT_ALL & ~CFG_OPT(CFG_OPT_K56_V1);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
}

static void test_service(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d, v;

    cfg_default(&c);
    CHECK_EQ_I(c.service, CFG_SERVICE_INTERNET); CHECK_EQ_I(c.port2.service, CFG_SERVICE_INTERNET);
    CHECK_EQ_I(parse(&c, "[line]\nservice = dreamcast\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_DREAMCAST); CHECK_EQ_I(c.port2.service, CFG_SERVICE_INTERNET);
    CHECK_EQ_I(parse(&c, "[line2]\nservice = dreamcast\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_INTERNET); CHECK_EQ_I(c.port2.service, CFG_SERVICE_DREAMCAST);
    cfg_for_port(&c, 1, &v);
    CHECK_EQ_I(v.service, CFG_SERVICE_DREAMCAST);
    cfg_for_port(&c, 0, &v);
    CHECK_EQ_I(v.service, CFG_SERVICE_INTERNET);
    /* written back and read again */
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nidle_timeout = 0\nservice = internet\n") != NULL);
    CHECK(strstr(text, "\nidle_timeout = 0\nservice = dreamcast\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK_EQ_I(d.service, CFG_SERVICE_INTERNET); CHECK_EQ_I(d.port2.service, CFG_SERVICE_DREAMCAST);
    /* archive, per port */
    CHECK_EQ_I(parse(&c, "[line]\nservice = archive\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_ARCHIVE); CHECK_EQ_I(c.port2.service, CFG_SERVICE_INTERNET);
    /* the switch for the whole box of older settings still reads, and means
     * both ports unless a port says what it wants; it is not written again */
    CHECK_EQ_I(parse(&c, "[network]\narchive = on\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_ARCHIVE); CHECK_EQ_I(c.port2.service, CFG_SERVICE_ARCHIVE);
    CHECK_EQ_I(parse(&c, "[network]\narchive = on\n[line2]\nservice = dreamcast\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_ARCHIVE); CHECK_EQ_I(c.port2.service, CFG_SERVICE_DREAMCAST);
    CHECK_EQ_I(parse(&c, "[line]\nservice = internet\n[network]\narchive = on\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_INTERNET); CHECK_EQ_I(c.port2.service, CFG_SERVICE_ARCHIVE);
    CHECK_EQ_I(parse(&c, "[network]\narchive = off\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_INTERNET);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "archive =") == NULL);
    /* anything else is refused, by name */
    CHECK_EQ_I(parse(&c, "[line]\nservice = netlink\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [line] service: 'netlink' is not one of: internet, archive, dreamcast, saturn, webtv");
    /* a port for a WebTV / MSN TV box (srv.h, srv_webtv) */
    CHECK_EQ_I(parse(&c, "[line]\nservice = webtv\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_WEBTV);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nservice = webtv\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK_EQ_I(d.service, CFG_SERVICE_WEBTV);
    CHECK_EQ_I(parse(&c, "[line2]\nservice = saturn\n"), CFG_OK);
    CHECK_EQ_I(c.service, CFG_SERVICE_INTERNET); CHECK_EQ_I(c.port2.service, CFG_SERVICE_SATURN);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "service = saturn") != NULL);
    cfg_default(&c); c.port2.service = CFG_SERVICE_COUNT;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK(strstr(err, "[line2] service") != NULL);
}

static void test_services(void)
{
    cfg_t c; cfg_service_t e; const char *why = "";
    static char a[CFG_TEXT_MAX];
    /* the value of a service line */
#define SP(v) cfg_svc_parse(v, strlen(v), &e, &why)
    CHECK_EQ_I(SP("13855961775 nwnrevival.com:5000 raw AOL Neverwinter Nights"), 0);
    CHECK_EQ_S(e.number, "13855961775"); CHECK_EQ_S(e.host, "nwnrevival.com");
    CHECK_EQ_I(e.port, 5000); CHECK_EQ_I(e.mode, CFG_SVC_RAW);
    CHECK_EQ_S(e.name, "AOL Neverwinter Nights");
    CHECK_EQ_I(SP("  555   bbs.example.org:23\ttelnet   A  B  "), 0);
    CHECK_EQ_S(e.name, "A  B"); CHECK_EQ_I(e.mode, CFG_SVC_TELNET); CHECK_EQ_I(e.port, 23);
    CHECK_EQ_I(SP("192.168.1.5"), -1);
    CHECK_EQ_I(SP("55 h:1 raw x"), -1);                          /* number too short */
    CHECK_EQ_I(SP("1234567890123456 h:1 raw x"), -1);            /* too long */
    CHECK_EQ_I(SP("12a h:1 raw x"), -1);
    CHECK_EQ_I(SP("123 h raw x"), -1);                           /* no port */
    CHECK_EQ_I(SP("123 :23 raw x"), -1);                         /* no host */
    CHECK_EQ_I(SP("123 -h:23 raw x"), -1);
    CHECK_EQ_I(SP("123 h_x:23 raw x"), -1);
    CHECK_EQ_I(SP("123 h:0 raw x"), -1);
    CHECK_EQ_I(SP("123 h:023 raw x"), -1);
    CHECK_EQ_I(SP("123 h:65536 raw x"), -1);
    CHECK_EQ_I(SP("123 h:65535 raw x"), 0);
    CHECK_EQ_I(SP("123 h:23 ssh x"), -1);
    CHECK_EQ_I(SP("123 h:23 raw"), -1);                          /* no name */
    CHECK_EQ_I(SP("123 h:23 raw 123456789012345678901234567890123456789012345678"), -1);
    CHECK_EQ_I(SP("123 h:23 raw 12345678901234567890123456789012345678901234567"), 0);
    CHECK_EQ_I(SP("123 h:23 raw caf\xc3\xa9"), -1);
    CHECK_EQ_I(SP("123 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa:23 raw x"), -1);
#undef SP
    /* numbers */
    CHECK(cfg_svc_number_match("13855961775", "13855961775"));
    CHECK(cfg_svc_number_match("13855961775", "3855961775"));
    CHECK(cfg_svc_number_match("3855961775", "13855961775"));
    CHECK(!cfg_svc_number_match("23855961775", "3855961775"));
    CHECK(!cfg_svc_number_match("13855961775", "855961775"));
    CHECK(!cfg_svc_number_match("555", "5555"));
    CHECK(cfg_svc_number_taken("8002273425") && cfg_svc_number_taken("18002273425"));
    CHECK(cfg_svc_number_taken("2278353422") && cfg_svc_number_taken("12278353422"));
    CHECK(!cfg_svc_number_taken("13855961775") && !cfg_svc_number_taken("227"));

    /* in a file */
    CHECK_EQ_I(parse(&c, "[services]\nnetstalgia = off\nservice = 13855961775 nwnrevival.com:5000 raw AOL NWN\n"
                         "service = 5551234 192.168.1.20:23 telnet My board\n"), CFG_OK);
    CHECK_EQ_I(c.svc_netstalgia, 0); CHECK_EQ_I(c.n_services, 2);
    CHECK_EQ_S(c.services[1].host, "192.168.1.20"); CHECK_EQ_S(c.services[1].name, "My board");
    CHECK(cfg_write(&c, 1, a, sizeof a) > 0);
    CHECK(strstr(a, "\n[services]\nnetstalgia = off\nmenu = off\nwebtv_server = redialed\nservice = 13855961775 nwnrevival.com:5000 raw AOL NWN\n"
                    "service = 5551234 192.168.1.20:23 telnet My board\n") != NULL);
    { cfg_t d; CHECK_EQ_I(parse(&d, a), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0); }
    cfg_default(&c); CHECK_EQ_I(c.svc_netstalgia, 1); CHECK_EQ_I(c.n_services, 0);
    CHECK_EQ_I(c.svc_menu, 0);                                  /* the terminal menu: off unless asked for */
    CHECK_EQ_I(parse(&c, "[services]\nmenu = on\n"), CFG_OK);
    CHECK_EQ_I(c.svc_menu, 1);
    CHECK(cfg_write(&c, 1, a, sizeof a) > 0);
    CHECK(strstr(a, "\n[services]\nnetstalgia = on\nmenu = on\n") != NULL);
    /* the WebTV server (srv/webtv.h): WebTV Redialed unless another is named */
    cfg_default(&c); CHECK_EQ_I(c.webtv_server, CFG_WTV_REDIALED); CHECK(cfg_webtv_fixed(&c) == 0);
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = hacktv\n"), CFG_OK);
    CHECK_EQ_I(c.webtv_server, CFG_WTV_HACKTV); CHECK(cfg_webtv_fixed(&c) == 0x47F479EAu);       /* 71.244.121.234 */
    CHECK(cfg_write(&c, 1, a, sizeof a) > 0);
    CHECK(strstr(a, "\nmenu = off\nwebtv_server = hacktv\n") != NULL);
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = zefie\n"), CFG_OK);
    CHECK_EQ_I(c.webtv_server, CFG_WTV_ZEFIE); CHECK(cfg_webtv_fixed(&c) == 0xD87EE8ABu);        /* 216.126.232.171 */
    /* an address of the owner's own, on the home network too */
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 192.168.1.50\n"), CFG_OK);
    CHECK_EQ_I(c.webtv_server, CFG_WTV_OTHER); CHECK(cfg_webtv_fixed(&c) == 0xC0A80132u);
    CHECK(cfg_write(&c, 1, a, sizeof a) > 0);
    CHECK(strstr(a, "\nwebtv_server = 192.168.1.50\n") != NULL);
    { cfg_t d; CHECK_EQ_I(parse(&d, a), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0); }
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = redialed\n"), CFG_OK);
    CHECK_EQ_I(c.webtv_server, CFG_WTV_REDIALED);
    CHECK(cfg_write(&c, 1, a, sizeof a) > 0);
    CHECK(strstr(a, "\nwebtv_server = redialed\n") != NULL);
    /* not a server: loopback, nothing, multicast and above, a name */
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 127.0.0.1\n"), CFG_ERR);
    CHECK(strstr(err, "webtv_server: 127.0.0.1 cannot be a server") != NULL);
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 0.0.0.0\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 224.0.0.1\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 0.1.2.3\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 10.0.0.1\n"), CFG_ERR);       /* the box's own old address */
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = 10.0.1.129\n"), CFG_ERR);
    CHECK_EQ_S(cfg_webtv_name(CFG_WTV_HACKTV), "HackTV Public Minisrv");
    CHECK_EQ_I(parse(&c, "[services]\nwebtv_server = webtv.example\n"), CFG_ERR);
    CHECK(strstr(err, "webtv_server: 'webtv.example' is not one of: redialed, hacktv, zefie, or an IPv4 address") != NULL);
    cfg_default(&c); c.webtv_server = CFG_WTV_OTHER; c.webtv_addr = 0;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c); c.webtv_server = CFG_WTV_COUNT;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[services]\nmenu = maybe\n"), CFG_ERR);
    CHECK_EQ_I(parse(&c, "[services]\nservice = 555 h:1 raw\n"), CFG_ERR);
    CHECK(strstr(err, "t.conf:2: [services] service: missing name") != NULL);
    CHECK_EQ_I(parse(&c, "[services]\nservice = 2278353422 h:1 raw x\n"), CFG_ERR);
    CHECK(strstr(err, "the box answers itself") != NULL);
    CHECK_EQ_I(parse(&c, "[services]\nservice = 13855961775 h:1 raw x\nservice = 3855961775 h:2 raw y\n"), CFG_ERR);
    CHECK(strstr(err, "listed twice") != NULL);
    CHECK_EQ_I(parse(&c, "[line]\nnumber = 5551234\n[services]\nservice = 5551234 h:1 raw x\n"), CFG_ERR);
    CHECK(strstr(err, "the number of port 1") != NULL);
    CHECK_EQ_I(parse(&c, "[line2]\nnumber = 5551234\n[services]\nservice = 5551234 h:1 raw x\n"), CFG_ERR);
    CHECK(strstr(err, "the number of port 2") != NULL);
    {
        char f[4096]; size_t n = 0; int i;
        n += (size_t)snprintf(f + n, sizeof f - n, "[services]\n");
        for (i = 0; i <= CFG_MAX_SERVICES; i++) n += (size_t)snprintf(f + n, sizeof f - n, "service = %d h:1 raw x\n", 100 + i);
        CHECK_EQ_I(parse(&c, f), CFG_ERR);
        CHECK(strstr(err, "more than 16 services") != NULL);
    }
    /* a struct the form made: same rules */
    cfg_default(&c); c.n_services = 1;
    strcpy(c.services[0].number, "555"); strcpy(c.services[0].host, "h"); strcpy(c.services[0].name, " x");
    c.services[0].port = 1;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    strcpy(c.services[0].name, "x"); c.services[0].port = 0;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    c.services[0].port = 7; c.services[0].mode = 2;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    c.services[0].mode = CFG_SVC_TELNET;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
}

/* [dialout]: both ports off by default, through the writer and back */
static void test_dialout(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    char err[CFG_ERR_MAX];
    const char *src = "[dialout]\nraw_port = 2218\nrfc2217_port = 2217\n";

    cfg_default(&c);
    CHECK_EQ_I(c.do_raw_port, 0);
    CHECK_EQ_I(c.do_rfc2217_port, 0);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[dialout]\nraw_port = 0\nrfc2217_port = 0\n") != NULL);

    CHECK_EQ_I(cfg_parse(&c, "t", src, strlen(src), err, sizeof err), CFG_OK);
    CHECK_EQ_I(c.do_raw_port, 2218);
    CHECK_EQ_I(c.do_rfc2217_port, 2217);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK_EQ_I(cfg_parse(&d, "t", text, strlen(text), err, sizeof err), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
}

/* a list of addresses and subnets */
static void test_nets(void)
{
    static const struct { const char *text, *back; } good[] = {
        { "", "" }, { "none", "" }, { "  none ", "" }, { " , ,", "" }, { "192.168.1.20", "192.168.1.20" }, { "192.168.1.20/32", "192.168.1.20" },
        { "192.168.1.20, 192.168.2.0/24", "192.168.1.20, 192.168.2.0/24" }, { "10.0.0.1 10.0.0.2\t10.0.0.3,10.0.0.4", "10.0.0.1, 10.0.0.2, 10.0.0.3, 10.0.0.4" },
        { "192.168.1.77/24", "192.168.1.0/24" }, { "128.0.0.0/1", "128.0.0.0/1" }, { "10.1.2.3/8,", "10.0.0.0/8" },
    };
    static const struct { const char *text, *why; } bad[] = {
        { "192.168.1.300", "'192.168.1.300' is not an IP address or subnet" }, { "10.0.0.1, 10.0.0", "'10.0.0' is not" }, { "10.0.0.1.2", "'10.0.0.1.2' is not" },
        { "10.0.0.0/33", "'10.0.0.0/33' is not a subnet" }, { "10.0.0.0/0", "the prefix" }, { "10.0.0.0/", "'10.0.0.0/' is not a subnet" },
        { "10.0.0.0/8x", "the prefix" }, { "10.0.0.0/08", "the prefix" }, { "10.0.0.0/8/8", "the prefix" }, { "10.0.0.0/255.0.0.0", "the prefix" },
        { "0.0.0.0", "'0.0.0.0' is not" }, { "127.0.0.1", "is not" }, { "224.0.0.0/4", "is not" }, { "10.0.0.1;10.0.0.2", "is not" },
        { "none, 10.0.0.1", "'none' is not" }, { "fe80::1", "'fe80::1' is not" },
        { "pc.example.invalid.with.a.name.that.is.very.long.indeed", "'pc.example.invalid.with.a.name.that.is.v' is not" },
    };
    cfg_net_t n[CFG_NETS_MAX], was[CFG_NETS_MAX];
    char why[CFG_NETS_WHY], t[CFG_NETS_TEXT], many[400] = "";
    sbuf_t b;
    size_t i;
    memset(was, 0x5A, sizeof was);
    for (i = 0; i < sizeof good / sizeof *good; i++) {
        memcpy(n, was, sizeof n);
        CHECK_EQ_I(cfg_parse_nets(good[i].text, n, why), 0);
        sb_init(&b, t, sizeof t); cfg_put_nets(&b, n); CHECK(sb_end(&b) >= 0);
        CHECK(strcmp(t, good[i].back) == 0);
    }
    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        memcpy(n, was, sizeof n);
        CHECK_EQ_I(cfg_parse_nets(bad[i].text, n, why), -1);
        CHECK(strstr(why, bad[i].why) != NULL);
        if (!strstr(why, bad[i].why)) printf("    %s: %s\n", bad[i].text, why);
        CHECK(memcmp(n, was, sizeof n) == 0);
    }
    /* the longest list has room everywhere; one entry more is named */
    for (i = 0; i < CFG_NETS_MAX; i++) sprintf(many + strlen(many), "%s192.168.%d.128/25", i ? ", " : "", 100 + (int)i);
    CHECK_EQ_I(cfg_parse_nets(many, n, why), 0);
    sb_init(&b, t, sizeof t); cfg_put_nets(&b, n); CHECK(sb_end(&b) > 0); CHECK(strcmp(t, many) == 0);
    strcat(many, " 10.9.9.9");
    CHECK_EQ_I(cfg_parse_nets(many, n, why), -1);
    CHECK(strcmp(why, "'10.9.9.9' is one too many: 16 entries at most") == 0);
    /* who is let in */
    CHECK_EQ_I(cfg_parse_nets("192.168.1.20 10.4.0.0/14", n, why), 0);
    CHECK_EQ_I(cfg_nets_have(n, 0xC0A80114), 1); CHECK_EQ_I(cfg_nets_have(n, 0xC0A80115), 0);
    CHECK_EQ_I(cfg_nets_have(n, 0x0A07FFFF), 1); CHECK_EQ_I(cfg_nets_have(n, 0x0A080000), 0); CHECK_EQ_I(cfg_nets_have(n, 0x0A03FFFF), 0);
    CHECK_EQ_I(cfg_parse_nets("", n, why), 0);
    CHECK_EQ_I(cfg_nets_have(n, 0x08080808), 0);
}

/* a phone port's serial_port: off by default and then not written, each
 * port's own, no other service's TCP port */
static void test_serial_port(void)
{
    static char text[CFG_TEXT_MAX];
    static const struct { const char *text; const char *what; } wrong[] = {
        { "[line]\nserial_port = 65536\n", "[line] serial_port: 65536 is out of range 0..65535" },
        { "[line]\nserial_allow = 10.0.0\n", "[line] serial_allow: '10.0.0' is not an IP address or subnet" },
        { "[line2]\nserial_allow = 10.0.0.1, 10.0.0.0/33\n", "[line2] serial_allow: '10.0.0.0/33' is not a subnet: the prefix is /1 to /32" },
        { "[line]\nserial_port = 80\n", "[line] serial_port: 80 is [status] port too" },
        { "[line2]\nserial_port = 80\n", "[line2] serial_port: 80 is [status] port too" },
        { "[line]\nserial_port = 7\n[dialout]\nraw_port = 7\n", "[line] serial_port: 7 is [dialout] raw_port too" },
        { "[dialout]\nrfc2217_port = 7\n[line2]\nserial_port = 7\n", "[line2] serial_port: 7 is [dialout] rfc2217_port too" },
        { "[line]\nserial_port = 7\n[line2]\nserial_port = 7\n", "[line2] serial_port: 7 is [line] serial_port too" },
    };
    const char *older = "[line]\nnumber = 5551234\ntones = eu\n[line2]\nnumber = 5551235\n";
    const char *src = "[line]\nserial_port = 2301\n[line2]\nserial_port = 2302\nserial_allow = 192.168.7.9\n";
    cfg_t c, d;
    char err[CFG_ERR_MAX];
    size_t i;
    cfg_default(&c);
    CHECK_EQ_I(c.serial_port, 0); CHECK_EQ_I(c.port2.serial_port, 0);
    CHECK_EQ_I(c.serial_allow[0].mask, 0); CHECK_EQ_I(c.port2.serial_allow[0].mask, 0);
    /* a file from before the keys: off */
    c.serial_port = c.port2.serial_port = 7;
    CHECK_EQ_I(cfg_parse(&c, "t", older, strlen(older), err, sizeof err), CFG_OK);
    CHECK_EQ_I(c.serial_port, 0); CHECK_EQ_I(c.port2.serial_port, 0); CHECK_EQ_I(c.serial_allow[0].mask, 0);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "serial_") == NULL);
    CHECK_EQ_I(cfg_parse(&c, "t", src, strlen(src), err, sizeof err), CFG_OK);
    CHECK_EQ_I(c.serial_port, 2301); CHECK_EQ_I(c.port2.serial_port, 2302);
    cfg_for_port(&c, 1, &d);
    CHECK_EQ_I(d.serial_port, 2302); CHECK_EQ_I(d.serial_allow[0].addr, 0xC0A80709); CHECK(d.serial_allow[0].mask == 0xFFFFFFFFu); CHECK_EQ_I(c.serial_allow[0].mask, 0);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK_EQ_I(cfg_parse(&d, "t", text, strlen(text), err, sizeof err), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK_EQ_I(cfg_parse(&d, "t", wrong[i].text, strlen(wrong[i].text), err, sizeof err), CFG_ERR);
        CHECK(strstr(err, wrong[i].what) != NULL);
        if (!strstr(err, wrong[i].what)) printf("    %s\n", err);
    }
}

/* a phone port's serial_numbers: read, written, refused, and matched */
static void test_serial_numbers(void)
{
    static char text[CFG_TEXT_MAX];
#define ON1 "[line]\nserial_port = 7\nserial_numbers = "
#define ADMIN "[status]\nadmin_password = \"x\"\n"
    static const struct { const char *text; const char *what; } wrong[] = {
        { "[line]\nserial_numbers = 12\n", "[line] serial_numbers: '12' is not 3 to 15 digits or a pattern" },
        { "[line2]\nserial_numbers = 5551234, 555-1235\n", "[line2] serial_numbers: '555-1235' is not 3 to 15 digits or a pattern" },
        { "[line]\nserial_numbers = 555 1234\n", "[line] serial_numbers: '555 1234' is not 3 to 15 digits or a pattern" },
        { "[line]\nserial_numbers = _\n", "[line] serial_numbers: '_' is not 3 to 15 digits or a pattern" },
        { "[line]\nserial_numbers = _55.5\n", "[line] serial_numbers: '_55.5' is not" },
        { "[line]\nserial_numbers = _555[5-2]\n", "[line] serial_numbers: '_555[5-2]' is not" },
        { "[line]\nserial_numbers = 5551234, 5551235, 5551234\n", "[line] serial_numbers: 5551234 is listed twice" },
        { "[line]\nserial_numbers = _555X, _555X\n", "[line] serial_numbers: _555X is listed twice" },
        { "[line]\nserial_numbers = 5550123456, 15550123456\n", "[line] serial_numbers: 15550123456 is listed twice" },
        { "[line]\nserial_numbers = 201,202,203,204,205,206,207,208,209,210,211,212,213,214,215,216,217\n",
          "[line] serial_numbers: '217' is one too many: 16 entries at most" },
        /* a number that is somebody else's: refused with the place it is in */
        { ON1 "5550001\n[services]\nservice = 5550001 - ppp Mine\n", "[line] serial_numbers: 5550001 is listed under [services]" },
        { ON1 "5550003\n[line2]\nnumber = 5550003\n", "[line] serial_numbers: 5550003 is the number of port 2" },
        { "[line]\nnumber = 5550004\n[line2]\nserial_port = 7\nserial_numbers = 5550004\n", "[line2] serial_numbers: 5550004 is the number of port 1" },
        { ON1 "5550005\n" ADMIN "[fax]\nnumber = 5550005\n", "[line] serial_numbers: 5550005 is the number of [fax]" },
        { ON1 "18002273425\n", "[line] serial_numbers: 18002273425 is a number the box answers itself" },
    };
    static const char *const fine[] = {
        /* off: the list only has to be well formed */
        "[line]\nserial_numbers = 5550001, 8002273425\n[line2]\nnumber = 5550001\n",
        ON1 "none\n",
        /* a pattern may cover anything, and the port's own number may be listed */
        ON1 "_555XXXX, 5551234\nnumber = 5551234\n[line2]\nnumber = 5550001\n[services]\nservice = 5550002 - ppp Mine\nservice = _555XXXX - ppp Mine\n",
        /* each port is a line of its own: both may have the same number listed */
        ON1 "5550001\n[line2]\nserial_port = 8\nserial_numbers = 5550001\n",
        /* and both ports may have the same number of their own */
        ON1 "5550001\nnumber = 5550001\n[line2]\nnumber = 5550001\n",
    };
    static const struct { const char *dialed; int is, progress; } match[] = {
        { "", CFG_SERNUM_NONE, 1 }, { "5", CFG_SERNUM_NONE, 1 }, { "5551", CFG_SERNUM_NONE, 1 },
        { "5551234", CFG_SERNUM_EXACT, 2 }, { "55512345", CFG_SERNUM_NONE, 0 },
        { "5552345", CFG_SERNUM_PATTERN, 2 }, { "5556345", CFG_SERNUM_NONE, 0 },
        { "77", CFG_SERNUM_NONE, 1 }, { "771", CFG_SERNUM_PATTERN, 3 }, { "7712", CFG_SERNUM_PATTERN, 3 },
        { "881", CFG_SERNUM_PATTERN, 3 }, { "8812", CFG_SERNUM_PATTERN, 2 }, { "88123", CFG_SERNUM_NONE, 0 },
        { "15550123456", CFG_SERNUM_EXACT, 2 }, { "5550123456", CFG_SERNUM_EXACT, 2 },
        { "8002273425", CFG_SERNUM_NONE, 0 }, { "9", CFG_SERNUM_NONE, 0 }, { "*5551234", CFG_SERNUM_NONE, 0 },
    };
    const char *src = "[line]\nserial_port = 7\nserial_numbers =  5551234 ,_555[2-5]XXX, _77.,, _88X,_88XX, 5550123456, _800XXXXXXX\n"
                      "[line2]\nserial_numbers = _20.\n";
    const char *back = "\nserial_numbers = 5551234, _555[2-5]XXX, _77., _88X, _88XX, 5550123456, _800XXXXXXX\n";
    cfg_t c, d;
    char err[CFG_ERR_MAX];
    size_t i;
    int m;
    CHECK_EQ_I(cfg_parse(&c, "t", src, strlen(src), err, sizeof err), CFG_OK);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, back) != NULL);
    CHECK_EQ_I(cfg_parse(&d, "t", text, strlen(text), err, sizeof err), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    for (i = 0; i < sizeof match / sizeof *match; i++) {
        m = -1;
        CHECK_EQ_I(cfg_serial_number(&c, match[i].dialed, &m), match[i].is);
        CHECK_EQ_I(m, match[i].progress);
    }
    /* port 2 has its list too, stored while its serial port is off, and without effect */
    cfg_for_port(&c, 1, &d);
    CHECK(strcmp(d.serial_numbers[0], "_20.") == 0 && !d.serial_numbers[1][0]);
    CHECK_EQ_I(cfg_serial_listed(&c), 1); CHECK_EQ_I(cfg_serial_listed(&d), 0);
    m = -1;
    CHECK_EQ_I(cfg_serial_number(&d, "2012", &m), CFG_SERNUM_NONE); CHECK_EQ_I(m, 0);
    d.serial_port = 8;
    CHECK_EQ_I(cfg_serial_number(&d, "2012", &m), CFG_SERNUM_PATTERN); CHECK_EQ_I(m, 3);
    /* an entry of the struct that no file could hold */
    d = c; strcpy(d.serial_numbers[1], "12a"); CHECK_EQ_I(cfg_validate(&d, err, sizeof err), CFG_ERR);
    d = c; d.serial_numbers[1][0] = 0; CHECK_EQ_I(cfg_validate(&d, err, sizeof err), CFG_ERR);
    d = c; memset(d.serial_numbers[1], '5', sizeof d.serial_numbers[1]); CHECK_EQ_I(cfg_validate(&d, err, sizeof err), CFG_ERR);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK_EQ_I(cfg_parse(&d, "t", wrong[i].text, strlen(wrong[i].text), err, sizeof err), CFG_ERR);
        CHECK(strstr(err, wrong[i].what) != NULL);
        if (!strstr(err, wrong[i].what)) printf("    %s\n", err);
    }
    for (i = 0; i < sizeof fine / sizeof *fine; i++) {
        CHECK_EQ_I(cfg_parse(&d, "t", fine[i], strlen(fine[i]), err, sizeof err), CFG_OK);
        if (err[0]) printf("    %s\n", err);
    }
#undef ON1
#undef ADMIN
}

/* [radius]: the defaults, a whole section and its round trip, the secret
 * redacted, and each rule with its line */
static void test_radius(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    const char *src =
        "[ppp]\nauth = pap\n"
        "[radius]\nenabled = on\nserver = 192.168.1.10\nport = 1645\n"
        "secret = \"s3cr\\\"t\\x01\"\ntimeout = 10\ntries = 5\n";
    static const struct { const char *text; int line; const char *what; } wrong[] = {
        { "[radius]\nenabled = yes\n", 2, "[radius] enabled: 'yes' is not one of: on, off" },
        { "[radius]\nserver = 300.1.1.1\n", 2, "[radius] server: '300.1.1.1' is not an IPv4 address" },
        { "[radius]\nserver = 127.0.0.1\n", 2, "[radius] server: 127.0.0.1 is not a usable host address" },
        { "[radius]\nport = 0\n", 2, "[radius] port: 0 is out of range 1..65535" },
        { "[radius]\nport = 65536\n", 2, "[radius] port: 65536 is out of range 1..65535" },
        { "[radius]\ntimeout = 0\n", 2, "[radius] timeout: 0 is out of range 1..10" },
        { "[radius]\ntimeout = 11\n", 2, "[radius] timeout: 11 is out of range 1..10" },
        { "[radius]\ntries = 6\n", 2, "[radius] tries: 6 is out of range 1..5" },
        { "[radius]\nrequire_message_authenticator = 1\n", 2, "[radius] require_message_authenticator: '1' is not one of: on, off" },
        { "[radius]\nsecret = <redacted>\n", 2, "[radius] secret: secret is <redacted>" },
        { "[radius]\nsecret = a b\n", 2, "[radius] secret: unexpected text after the secret" },
        { "[radius]\nsecret = \"0123456789012345678901234567890123456789012345678901234567890123x\"\n", 2,
          "[radius] secret: secret is longer than 64 octets" },
        { "[radius]\nenabled = on\nsecret = x\n", 2, "[radius] server: needed with enabled = on" },
        { "[radius]\nserver = 10.0.0.9\nenabled = on\n", 3, "[radius] secret: needed with enabled = on" },
        { "[radius]\nenabled = on\n", 2, "[radius] server: needed with enabled = on" },
        { "[radius]\ntries = 2\ntries = 3\n", 3, "duplicate key 'tries'" },
        { "[radius]\naccounting = yes\n", 2, "[radius] accounting: 'yes' is not one of: on, off" },
        { "[radius]\naccounting_port = 0\n", 2, "[radius] accounting_port: 0 is out of range 1..65535" },
        { "[radius]\naccounting_interval = 1441\n", 2, "[radius] accounting_interval: 1441 is out of range 0..1440" },
        { "[radius]\nretries = 2\n", 2, "unknown key 'retries' in [radius]" },
        { "[ppp]\nauth = chap\n", 2, "[ppp] auth: login needs at least one user" },
    };
    size_t i;

    cfg_default(&c);
    CHECK_EQ_I(c.radius_on, 0); CHECK(c.radius_addr == 0); CHECK_EQ_I(c.radius_port, 1812);
    CHECK(c.radius_secret[0] == 0); CHECK_EQ_I(c.radius_timeout, 3); CHECK_EQ_I(c.radius_tries, 2);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[radius]\nenabled = off\nserver = none\nport = 1812\nsecret = \"\"\ntimeout = 3\ntries = 2\n"
                       "require_message_authenticator = on\naccounting = off\naccounting_port = 1813\n"
                       "accounting_interval = 0\n") != NULL);
    CHECK_EQ_I(c.radius_require_ma, 1);
    CHECK_EQ_I(parse(&c, "[radius]\naccounting = on\naccounting_port = 1646\naccounting_interval = 10\n"), CFG_OK);
    CHECK(c.radius_acct == 1 && c.radius_acct_port == 1646 && c.radius_acct_every == 10);
    CHECK_EQ_I(parse(&c, "[radius]\nrequire_message_authenticator = off\n"), CFG_OK);
    CHECK_EQ_I(c.radius_require_ma, 0);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0 && strstr(text, "\nrequire_message_authenticator = off\n") != NULL);
    cfg_default(&c);
    /* an empty secret is no secret to hide */
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0);
    CHECK(strstr(text, "\nsecret = \"\"\n") != NULL);
    CHECK_EQ_I(parse(&c, "[radius]\nsecret =\n"), CFG_OK);

    CHECK_EQ_I(parse(&c, src), CFG_OK);
    if (err[0]) printf("  unexpected: %s\n", err);
    CHECK_EQ_I(c.radius_on, 1); CHECK(c.radius_addr == IP(192, 168, 1, 10)); CHECK_EQ_I(c.radius_port, 1645);
    CHECK(strcmp(c.radius_secret, "s3cr\"t\x01") == 0);
    CHECK_EQ_I(c.radius_timeout, 10); CHECK_EQ_I(c.radius_tries, 5);
    /* PAP with no user of ours: the server's users only */
    CHECK_EQ_I(c.n_users, 0); CHECK_EQ_I(c.auth, CFG_AUTH_LOGIN); CHECK(c.logins & CFG_LOGIN_PAP);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nsecret = \"s3cr\\\"t\\x01\"\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    /* redacted: the secret is not in the dump, and the dump does not load */
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[radius]\nenabled = on\nserver = 192.168.1.10\nport = 1645\nsecret = <redacted>\n") != NULL);
    CHECK(strstr(text, "s3cr") == NULL);
    CHECK_EQ_I(parse(&d, text), CFG_ERR);
    /* off, a server and secret may stay for later */
    CHECK_EQ_I(parse(&c, "[radius]\nserver = 10.1.2.3\nsecret = k\n"), CFG_OK);
    CHECK_EQ_I(c.radius_on, 0);

    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        char want[160];
        if (wrong[i].line) snprintf(want, sizeof want, "t.conf:%d: %s", wrong[i].line, wrong[i].what);
        else snprintf(want, sizeof want, "t.conf: %s", wrong[i].what);
        CHECK_EQ_I(parse(&c, wrong[i].text), CFG_ERR);
        if (strncmp(err, want, strlen(want)) != 0) printf("    case %u: got \"%s\"\n", (unsigned)i, err);
        CHECK(strncmp(err, want, strlen(want)) == 0);
    }
    /* the same rules on a struct built otherwise */
    cfg_default(&c);
    c.radius_on = 1; c.radius_addr = IP(10, 0, 0, 9);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_S(err, "[radius] secret: needed with enabled = on");
    strcpy(c.radius_secret, "k");
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_OK);
    c.radius_on = 2;
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    c.radius_on = 0;
    memset(c.radius_secret, 'x', sizeof c.radius_secret);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_S(err, "[radius] secret: longer than 64 octets");
}

/* [diag]: where start-up recordings go, and the box's token for it (a
 * secret: never in a redacted dump) */
static void test_diag(void)
{
    static char text[CFG_TEXT_MAX];
    static char u[CFG_DIAG_URL_MAX + 2];
    cfg_t c, d;
    static const char *const nf = "[diag] upload_url: not https://HOST[:PORT][/PATH]";
    static const struct { const char *text; int line; const char *what; } wrong[] = {
        { "[diag]\nupload_url = http://x.example/\n", 2, "[diag] upload_url: https only: the token and the recording are not sent in the clear" },
        { "[diag]\nupload_url = ftp://x.example/\n", 2, NULL },
        { "[diag]\nupload_url = https://\n", 2, NULL },
        { "[diag]\nupload_url = https:///path\n", 2, NULL },
        { "[diag]\nupload_url = https://user@a.example/\n", 2, NULL },
        { "[diag]\nupload_url = https://-a.example/\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example./\n", 2, NULL },
        { "[diag]\nupload_url = https://a_b.example/\n", 2, NULL },
        { "[diag]\nupload_url = https://[::1]/\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example:/x\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example:0/x\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example:65536/x\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example:443x/\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example?x=1\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example/x#frag\n", 2, NULL },
        { "[diag]\nupload_url = \"https://a.example/x y\"\n", 2, NULL },
        { "[diag]\nupload_url = \"https://a.example/\\\"\"\n", 2, NULL },
        { "[diag]\nupload_url = \"https://a.example/\\x0d\"\n", 2, NULL },
        { "[diag]\nupload_url = https://a.example/ x\n", 2, "[diag] upload_url: unexpected text after the URL" },
        { "[diag]\ntoken_header = \"X Token\"\n", 2, "[diag] token_header: 1..40 characters of a header name" },
        { "[diag]\ntoken_header = X-Token:\n", 2, "[diag] token_header: 1..40 characters of a header name" },
        { "[diag]\ntoken_header = \"\"\n", 2, "[diag] token_header: 1..40 characters of a header name" },
        { "[diag]\ntoken_header = Host\n", 2, "[diag] token_header: 1..40 characters of a header name, not one the request has of its own" },
        { "[diag]\ntoken_header = content-LENGTH\n", 2, "[diag] token_header: 1..40 characters of a header name" },
        { "[diag]\ntoken_header = X-0123456789012345678901234567890123456789\n", 2,
          "[diag] token_header: header name is longer than 40 octets" },
        { "[diag]\nupload_token = <redacted>\n", 2, "[diag] upload_token: token is <redacted>" },
        { "[diag]\nupload_token = \"a b\"\n", 2, "[diag] upload_token: printable ASCII without blanks" },
        { "[diag]\nupload_token = \"a\\x0ab\"\n", 2, "[diag] upload_token: printable ASCII without blanks" },
        { "[diag]\nupload_token = \"a\\\\b\"\n", 2, "[diag] upload_token: printable ASCII without blanks" },
        { "[diag]\nurl = https://a.example/\n", 2, "unknown key 'url' in [diag]" },
    };
    size_t i;
    char host[CFG_DIAG_URL_MAX + 1];
    unsigned port = 0;
    const char *path = NULL;

    cfg_default(&c);
    CHECK(c.diag_url[0] == 0 && c.diag_token[0] == 0);
    CHECK_EQ_S(c.diag_header, "X-Capture-Token");
    CHECK(CFG_ON(&c, CFG_OPT_STARTUP_REC) && CFG_ON(&c.port2, CFG_OPT_STARTUP_REC));
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[diag]\nautomatic = off\nupload_url = \"\"\ntoken_header = \"X-Capture-Token\"\nupload_token = \"\"\n") != NULL);
    CHECK(strstr(text, "\nstartup_recording = on\n") != NULL);
    CHECK(!c.diag_auto && !c.diag_full);
    CHECK_EQ_I(parse(&d, "[diag]\nfull_call = on\n"), CFG_ERR);
    CHECK_EQ_I(parse(&d, "[status]\nadmin_password = admin\n[diag]\nfull_call = on\n"), CFG_ERR);
    CHECK_EQ_I(parse(&d, "[status]\nadmin_password = test\n[diag]\nfull_call = on\nautomatic = on\n"), CFG_ERR);
    CHECK_EQ_I(parse(&d, "[status]\nadmin_password = test\n[diag]\nfull_call = on\n"), CFG_OK);
    CHECK(d.diag_full && cfg_write(&d, 1, text, sizeof text) > 0);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK(d.diag_full && !d.diag_auto);
    CHECK_EQ_I(parse(&d, "[diag]\nautomatic = on\n"), CFG_OK);
    CHECK(d.diag_auto && cfg_write(&d, 1, text, sizeof text) > 0);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK(d.diag_auto);
    CHECK_EQ_I(parse(&d, "[diag]\nautomatic = yesplease\n"), CFG_ERR);

    CHECK_EQ_I(parse(&c, "[modem]\nstartup_recording = off\n[modem2]\nstartup_recording = on\n[diag]\nupload_url = https://netstalgia.online/debug/capture\n"
                         "upload_token = tok-9f8e7d6c.A_b~\n"), CFG_OK);
    if (err[0]) printf("  unexpected: %s\n", err);
    CHECK(!CFG_ON(&c, CFG_OPT_STARTUP_REC) && CFG_ON(&c.port2, CFG_OPT_STARTUP_REC));     /* per port */
    CHECK_EQ_S(c.diag_url, "https://netstalgia.online/debug/capture");
    CHECK_EQ_S(c.diag_header, "X-Capture-Token");
    CHECK_EQ_S(c.diag_token, "tok-9f8e7d6c.A_b~");
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[diag]\nautomatic = off\nupload_url = \"https://netstalgia.online/debug/capture\"\ntoken_header = \"X-Capture-Token\"\n"
                       "upload_token = \"tok-9f8e7d6c.A_b~\"\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    /* redacted: the token is not in the dump, the address is */
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[diag]\nautomatic = off\nupload_url = \"https://netstalgia.online/debug/capture\"\ntoken_header = \"X-Capture-Token\"\n"
                       "upload_token = <redacted>\n") != NULL);
    CHECK(strstr(text, "tok-9f8e7d6c") == NULL);
    CHECK_EQ_I(parse(&d, text), CFG_ERR);
    /* another header; a port; a query; the longest URL */
    CHECK_EQ_I(parse(&c, "[diag]\ntoken_header = X-Box_Token.v2\nupload_url = https://Diag-1.example.net:8443/v90d/up?box=7&k=a%2Fb\n"), CFG_OK);
    CHECK_EQ_S(c.diag_header, "X-Box_Token.v2");
    CHECK_EQ_I(cfg_diag_url_parts(c.diag_url, host, sizeof host, &port, &path), 0);
    CHECK_EQ_S(host, "Diag-1.example.net"); CHECK_EQ_I(port, 8443); CHECK_EQ_S(path, "/v90d/up?box=7&k=a%2Fb");
    CHECK_EQ_I(cfg_diag_url_parts("https://netstalgia.online", host, sizeof host, &port, &path), 0);
    CHECK_EQ_S(host, "netstalgia.online"); CHECK_EQ_I(port, 443); CHECK_EQ_S(path, "/");
    CHECK_EQ_I(cfg_diag_url_parts("https://a.example:65535", host, sizeof host, &port, &path), 0);
    CHECK_EQ_I(port, 65535);
    CHECK_EQ_I(cfg_diag_url_parts("https://a.example/x", host, 9, &port, &path), -1);     /* no room for the host */
    CHECK_EQ_I(cfg_diag_url_parts("", host, sizeof host, &port, &path), -1);
    strcpy(u, "https://a.example/");
    memset(u + strlen(u), 'p', CFG_DIAG_URL_MAX - strlen(u));
    u[CFG_DIAG_URL_MAX] = '\0';
    snprintf(text, sizeof text, "[diag]\nupload_url = %s\n", u);
    CHECK_EQ_I(parse(&c, text), CFG_OK);
    CHECK_EQ_I((int)strlen(c.diag_url), CFG_DIAG_URL_MAX);
    CHECK(CFG_DIAG_URL_MAX >= 128);
    u[CFG_DIAG_URL_MAX] = 'p'; u[CFG_DIAG_URL_MAX + 1] = '\0';
    snprintf(text, sizeof text, "[diag]\nupload_url = %s\n", u);
    CHECK_EQ_I(parse(&c, text), CFG_ERR);
    CHECK(strstr(err, "URL is longer than 160 octets") != NULL);

    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        char want[200];
        snprintf(want, sizeof want, "t.conf:%d: %s", wrong[i].line, wrong[i].what ? wrong[i].what : nf);
        CHECK_EQ_I(parse(&c, wrong[i].text), CFG_ERR);
        if (strncmp(err, want, strlen(want)) != 0) printf("    case %u: got \"%s\"\n", (unsigned)i, err);
        CHECK(strncmp(err, want, strlen(want)) == 0);
    }
    /* the same rules on a struct built otherwise */
    cfg_default(&c);
    strcpy(c.diag_url, "https://a.example/\r\nX: y");
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    strcpy(c.diag_header, "X-T\r\nHost");
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    strcpy(c.diag_token, "a\r\nHost: evil");
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    cfg_default(&c);
    memset(c.diag_url, 'x', sizeof c.diag_url);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    CHECK_EQ_S(err, "[diag] upload_url: longer than 160 octets");
    cfg_default(&c);
    memset(c.diag_header, 'x', sizeof c.diag_header);
    CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
}

/* [fax]: off without a number, written only when something is set, and the
 * number is no other's */
static void test_fax(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    size_t i;
#define FAX_PW "[status]\nadmin_password = test\n"
    static const struct { const char *text; const char *what; } wrong[] = {
        { "[fax]\nnumber = 5550100\n", "t.conf:2: [fax] number: set a non-default administrator password" },
        { "[status]\nadmin_password = admin\n[fax]\nnumber = 5550100\n", "t.conf:4: [fax] number: set a non-default administrator password" },
        { FAX_PW "[fax]\nnumber = 55\n", "t.conf:4: [fax] number: 3 to 15 digits, or empty" },
        { FAX_PW "[fax]\nnumber = 1234567890123456\n", "t.conf:4: [fax] number: number is longer than 15 octets" },
        { FAX_PW "[fax]\nnumber = *550100\n", "t.conf:4: [fax] number: 3 to 15 digits, or empty" },
        { FAX_PW "[fax]\nnumber = 8002273425\n", "t.conf:4: [fax] number: 8002273425 is a number the box answers itself" },
        { FAX_PW "[line]\nnumber = 5550100\n[fax]\nnumber = 5550100\n", "t.conf:6: [fax] number: 5550100 is the number of port 1, or begins it" },
        { FAX_PW "[line2]\nnumber = 5550100\n[fax]\nnumber = 5550\n", "t.conf:6: [fax] number: 5550 is the number of port 2, or begins it" },
        { FAX_PW "[services]\nservice = 5550100 a.example:23 raw A\n[fax]\nnumber = 5550100\n", "t.conf:6: [fax] number: 5550100 is listed under [services]" },
        { "[fax]\nid = \"555-0100\"\n", "t.conf:2: [fax] id: digits, + and blanks only" },
        { "[fax]\nid = \"123456789012345678901\"\n", "t.conf:2: [fax] id: identification is longer than 20 octets" },
        { "[fax]\nmax_speed = 28800\n", "t.conf:2: [fax] max_speed: 28800 is not one of: 2400, 4800, 9600, 14400" },
        { "[fax]\nmax_speed = 7200\n", "t.conf:2: [fax] max_speed: 7200 is not one of" },
        { "[fax]\npost_url = gopher://a.example/\n", "t.conf:2: [fax] post_url: not https://, http:// or ftp:// with HOST[:PORT][/PATH]" },
        { "[fax]\npost_url = ftp://-u/\n", "t.conf:2: [fax] post_url: not https://" },
        { "[fax]\npost_url = ftp://a.example:0/\n", "t.conf:2: [fax] post_url: not https://" },
        { "[fax]\npost_url = \"ftp://a.example/a\\x0d\\x0aDELE\"\n", "t.conf:2: [fax] post_url: not https://" },
        { "[fax]\npost_user = \"a\\x0a\"\n", "t.conf:2: [fax] post_user: printable ASCII without a colon only" },
        { "[fax]\npost_user = a:b\n", "t.conf:2: [fax] post_user: printable ASCII without a colon only" },
        { "[fax]\npost_secret = \"a\\x0d\\x0ab\"\n", "t.conf:2: [fax] post_secret: printable ASCII only" },
        { "[fax]\npost_delete = yes\n", "t.conf:2: [fax] post_delete: 'yes' is not one of: on, off" },
        { "[fax]\nkeep_hours = 8761\n", "t.conf:2: [fax] keep_hours: 8761 is out of range 0..8760" },
        { "[fax]\nmax_pages = 0\n", "t.conf:2: [fax] max_pages: 0 is out of range 1..100" },
        { "[fax]\nmax_pages = 101\n", "t.conf:2: [fax] max_pages: 101 is out of range 1..100" },
        { "[fax]\necm = on\n", "t.conf:2: unknown key 'ecm' in [fax]" },
    };
    cfg_default(&c);
    CHECK(c.fax_number[0] == 0); CHECK_EQ_S(c.fax_id, "+1 800 555 0199"); CHECK_EQ_I(c.fax_max, 14400);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0); CHECK(strstr(text, "[fax]") == NULL);
    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK_EQ_I(parse(&c, wrong[i].text), CFG_ERR);
        if (strncmp(err, wrong[i].what, strlen(wrong[i].what))) printf("    case %u: got \"%s\"\n", (unsigned)i, err);
        CHECK(strncmp(err, wrong[i].what, strlen(wrong[i].what)) == 0);
    }
    CHECK_EQ_I(parse(&c, FAX_PW "[fax]\nnumber = 5550100\nid = \"+1 555 0100\"\nmax_speed = 4800\n"), CFG_OK);
    if (err[0]) printf("  unexpected: %s\n", err);
    CHECK_EQ_S(c.fax_number, "5550100"); CHECK_EQ_S(c.fax_id, "+1 555 0100"); CHECK_EQ_I(c.fax_max, 4800);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\n[fax]\nnumber = \"5550100\"\nid = \"+1 555 0100\"\nmax_speed = 4800\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
    /* turned off again with its other settings kept */
    CHECK(strstr(text, "post_") == NULL);
    { cfg_t d; char host[CFG_DIAG_URL_MAX + 1]; const char *path; unsigned port;
      CHECK_EQ_I(parse(&d, "[fax]\npost_url = ftp://nas.example/in/fax\npost_user = \"box one\"\npost_secret = \"p \\\"w\"\n"), CFG_OK);
      CHECK_EQ_S(d.fax_post_url, "ftp://nas.example/in/fax"); CHECK_EQ_S(d.fax_post_user, "box one"); CHECK_EQ_S(d.fax_post_secret, "p \"w");
      CHECK(cfg_write(&d, 1, text, sizeof text) > 0);
      CHECK(strstr(text, "post_url = \"ftp://nas.example/in/fax\"\npost_user = \"box one\"\npost_secret = \"p \\\"w\"\n") != NULL);
      CHECK(cfg_write(&d, 0, text, sizeof text) > 0); CHECK(strstr(text, "post_secret = <redacted>\n") != NULL && !strstr(text, "p \\\"w"));
      CHECK_EQ_I(cfg_url_parts(d.fax_post_url, host, sizeof host, &port, &path), CFG_URL_FTP);
      CHECK_EQ_S(host, "nas.example"); CHECK_EQ_I(port, 21); CHECK_EQ_S(path, "/in/fax");
      CHECK_EQ_I(cfg_url_parts("http://10.0.0.2:8080", host, sizeof host, &port, &path), CFG_URL_HTTP); CHECK_EQ_I(port, 8080); CHECK_EQ_S(path, "/");
      CHECK_EQ_I(cfg_url_parts("https://a.b/c", host, sizeof host, &port, &path), CFG_URL_HTTPS); CHECK_EQ_I(port, 443);
      CHECK_EQ_I(cfg_diag_url_parts("http://a.b/c", host, sizeof host, &port, &path), -1); }
    /* the limits: not written while they are the default, each by itself when not */
    CHECK(!strstr(text, "post_delete") && !strstr(text, "keep_hours") && !strstr(text, "max_pages"));
    CHECK(!c.fax_post_delete && !c.fax_keep && c.fax_pages == 100);
    CHECK_EQ_I(parse(&d, "[fax]\npost_delete = on\nkeep_hours = 8760\nmax_pages = 1\n"), CFG_OK);
    CHECK(d.fax_post_delete == 1 && d.fax_keep == 8760 && d.fax_pages == 1);
    CHECK(cfg_write(&d, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "max_speed = 14400\npost_delete = on\nkeep_hours = 8760\nmax_pages = 1\n") != NULL);
    { cfg_t e; CHECK_EQ_I(parse(&e, text), CFG_OK); CHECK(memcmp(&d, &e, sizeof d) == 0); }
    CHECK_EQ_I(parse(&d, "[fax]\nid = \"\"\n"), CFG_OK); CHECK(d.fax_id[0] == 0);
    CHECK(cfg_write(&d, 1, text, sizeof text) > 0); CHECK(strstr(text, "\n[fax]\nnumber = \"\"\nid = \"\"\n") != NULL);
    CHECK_EQ_I(parse(&d, "[fax]\nkeep_hours = 48\n"), CFG_OK);
    CHECK(cfg_write(&d, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\nkeep_hours = 48\n") && !strstr(text, "max_pages") && !strstr(text, "post_delete"));
    c.fax_number[0] = 0; memset(c.fax_number, 0, sizeof c.fax_number);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK_EQ_I(parse(&d, text), CFG_OK);
    CHECK(memcmp(&c, &d, sizeof c) == 0);
#undef FAX_PW
}

/* [ppp] multilink, and how many lines a user may join */
static void test_links(void)
{
    static const char *const bad[] = { "links=", "links=0", "links=3", "links=12", "links=2x", "links=2 x", "links=1 links=2" };
    static char t[CFG_TEXT_MAX]; cfg_t c, d; char err[200], line[200]; size_t i; int n;
    static const char ok[] = "[ppp]\nauth = login\nmultilink = on\nuser = alice wonderland links=2\nuser = bob \"\" links=2\n"
                             "user = carol sample links=1\nuser = dave sample\n";
    CHECK_EQ_I(cfg_parse(&c, "t", ok, strlen(ok), err, sizeof err), CFG_OK);
    CHECK(c.multilink == 1 && c.users[0].two_links && c.users[1].two_links && !c.users[2].two_links && !c.users[3].two_links);
    n = cfg_write(&c, 1, t, sizeof t); CHECK(n > 0);
    CHECK(strstr(t, "multilink = on\n") && strstr(t, " links=2\n") && !strstr(t, "links=1"));
    CHECK_EQ_I(cfg_parse(&d, "t", t, (size_t)n, err, sizeof err), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        snprintf(line, sizeof line, "[ppp]\nuser = alice wonderland %s\n", bad[i]);
        CHECK(cfg_parse(&c, "t", line, strlen(line), err, sizeof err) != CFG_OK);
    }
    /* off unless set, and then not in the file */
    cfg_default(&c); CHECK_EQ_I(c.multilink, 0);
    n = cfg_write(&c, 1, t, sizeof t); CHECK(n > 0 && !strstr(t, "multilink"));
}

/* [ppp]: the switches of the Internet / PPP page, and files with the keys
 * that they took the place of */
static void test_ppp_keys(void)
{
    static char t[CFG_TEXT_MAX]; cfg_t c, d; size_t i; int n;
    static const char all[] = "\n[ppp]\nauth = login\nlogins = mschapv1, pap\nmru = 1400\necho_interval = 7\nmppe = off\n"
        "mppe_bits = 56, 40\ndeflate = off\nmppc = off\ngive_dns = off\nvj = off\nfield_compression = off\n"
        "mschap1_lm_ok = on\nuser = ";
    static const struct { const char *text; int auth, logins, comp; } old[] = {
        { "[ppp]\nauth = none\n", CFG_AUTH_NONE, CFG_LOGINS_DEFAULT, 3 },
        { "[ppp]\nauth = none\nuser = a b\n", CFG_AUTH_NONE, CFG_LOGINS_DEFAULT, 3 },
        { "[ppp]\nauth = chap\nuser = a b\n", CFG_AUTH_LOGIN, CFG_LOGINS_DEFAULT, 3 },
        { "[ppp]\nuser = a b\nauth = pap\n", CFG_AUTH_LOGIN, CFG_LOGINS_DEFAULT | CFG_LOGIN_PAP, 3 },
        { "[ppp]\nlogins = chap\nauth = pap\nuser = a b\n", CFG_AUTH_LOGIN, CFG_LOGIN_CHAP, 3 },
        { "[ppp]\nauth = pap\nlogins = chap\nuser = a b\n", CFG_AUTH_LOGIN, CFG_LOGIN_CHAP, 3 },
        { "[ppp]\nauth = chap\ncompression = off\nencryption = on\nencryption2 = off\nuser = a b\n", CFG_AUTH_LOGIN, CFG_LOGINS_DEFAULT, 0 },
        { "[ppp]\nmppc = on\ncompression = off\n", CFG_AUTH_NONE, CFG_LOGINS_DEFAULT, 2 },
        { "[ppp]\ncompression = on\ndeflate = off\n", CFG_AUTH_NONE, CFG_LOGINS_DEFAULT, 2 },
    };
    static const struct { const char *text; int line; const char *what; } bad[] = {
        { "[ppp]\nauth = login\nlogins = chap, eap\nuser = a b\n", 3, "[ppp] logins: 'eap' is not one of: mschapv2, mschapv1, chap, pap" },
        { "[ppp]\nlogins = chap,\n", 2, "[ppp] logins: empty list item" },
        { "[ppp]\nlogins = chap chap\n", 2, "[ppp] logins: 'chap chap' is not one of" },
        { "[ppp]\nlogins = chap, chap\n", 2, "[ppp] logins: 'chap' is listed twice" },
        { "[ppp]\nauth = login\nlogins = none\nuser = a b\n", 3, "[ppp] logins: a login needs at least one method" },
        { "[ppp]\nmppe = on\n", 2, "[ppp] mppe: 'on' is not one of: request, off, required" },
        { "[ppp]\nmppe_bits = 64\n", 2, "[ppp] mppe_bits: '64' is not one of: 128, 56, 40" },
        { "[ppp]\nmppe_bits = none\n", 2, "[ppp] mppe_bits: encryption needs at least one key length" },
        { "[ppp]\nmppe = required\n", 2, "[ppp] mppe: required needs auth = login" },
        { "[ppp]\nauth = login\nuser = a b\nlogins = chap, pap\nmppe = required\n", 5, "[ppp] mppe: required needs MS-CHAP v2 or MS-CHAP v1 under logins" },
        { "[ppp]\nauth = login\nuser = a b\nmschap1_lm_ok = on\nmppe = required\n", 5, "[ppp] mppe: required cannot go with mschap1_lm_ok, which makes no keys" },
        { "[ppp]\ncompression = deflate\n", 2, "compression: 'deflate' is not one of: on, off" },
    };

    cfg_default(&c);
    CHECK_EQ_I(c.logins, CFG_LOGIN_MSCHAPV2 | CFG_LOGIN_MSCHAPV1 | CFG_LOGIN_CHAP); CHECK_EQ_I(c.mppe, CFG_MPPE_REQUEST);
    CHECK_EQ_I(c.mppe_bits, CFG_MPPE_128 | CFG_MPPE_56 | CFG_MPPE_40); CHECK_EQ_I(c.deflate, 1); CHECK_EQ_I(c.mppc, 1);
    CHECK_EQ_I(c.give_dns, 1); CHECK_EQ_I(c.vj, 1); CHECK_EQ_I(c.field_compression, 1);
    CHECK(cfg_write(&c, 1, t, sizeof t) > 0);
    CHECK(strstr(t, "\n[ppp]\nauth = none\nlogins = mschapv2, mschapv1, chap\nmru = 1500\necho_interval = 30\nmppe = request\n"
                    "mppe_bits = 128, 56, 40\ndeflate = on\nmppc = on\ngive_dns = on\nvj = on\nfield_compression = on\n"
                    "mschap1_lm_ok = off\n\n[modem]") != NULL);

    snprintf(t, sizeof t, "%salice wonderland\n", all);
    CHECK_EQ_I(parse(&c, t), CFG_OK); if (err[0]) printf("  unexpected: %s\n", err);
    CHECK_EQ_I(c.logins, CFG_LOGIN_MSCHAPV1 | CFG_LOGIN_PAP); CHECK_EQ_I(c.mppe, CFG_MPPE_OFF); CHECK_EQ_I(c.mppe_bits, CFG_MPPE_56 | CFG_MPPE_40);
    CHECK(!c.deflate && !c.mppc && !c.give_dns && !c.vj && !c.field_compression);
    n = cfg_write(&c, 1, t, sizeof t); CHECK(n > 0); CHECK(strstr(t, all) != NULL);
    CHECK_EQ_I(parse(&d, t), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);

    for (i = 0; i < sizeof old / sizeof *old; i++) {
        CHECK_EQ_I(parse(&c, old[i].text), CFG_OK); if (err[0]) printf("  unexpected: %s\n", err);
        CHECK_EQ_I(c.auth, old[i].auth); CHECK_EQ_I(c.logins, old[i].logins); CHECK_EQ_I(c.mppe, CFG_MPPE_REQUEST);
        CHECK_EQ_I(c.deflate | c.mppc << 1, old[i].comp);
        /* saved again, only the new keys are in the file */
        n = cfg_write(&c, 1, t, sizeof t); CHECK(n > 0);
        CHECK(!strstr(t, "auth = pap") && !strstr(t, "auth = chap") && !strstr(t, "\ncompression") && !strstr(t, "\nencryption"));
        CHECK_EQ_I(parse(&d, t), CFG_OK); CHECK(d.auth == c.auth && d.logins == c.logins && d.deflate == c.deflate && d.mppc == c.mppc);
    }
    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        char at[32];
        CHECK_EQ_I(parse(&c, bad[i].text), CFG_ERR); snprintf(at, sizeof at, ":%d: ", bad[i].line);
        CHECK(strstr(err, at) != NULL); CHECK(strstr(err, bad[i].what) != NULL);
        if (!strstr(err, bad[i].what) || !strstr(err, at)) printf("    %s\n", err);
    }
}

/* [calling]: off, written only when something is set, and a port's number
 * is no other's */
static void test_calling(void)
{
    static char text[CFG_TEXT_MAX];
    static const char whole[] = "\n[calling]\nenabled = on\nport1_number = \"5550101\"\nport2_number = \"5550102\"\nrings = 4\n"
        "identity = private\nnumber = \"5550100\"\nname = \"FRONT \\\"DESK\\\"\"\n";
    static const struct { const char *text; const char *what; } wrong[] = {
        { "[calling]\nport1_number = 1\n", "t.conf:2: [calling] port1_number: 2 to 15 digits, or empty" },
        { "[calling]\nport2_number = 12a\n", "t.conf:2: [calling] port2_number: 2 to 15 digits, or empty" },
        { "[calling]\nport1_number = 1234567890123456\n", "t.conf:2: [calling] port1_number: number is longer than 15 octets" },
        { "[calling]\nport1_number = 8002273425\n", "t.conf:2: [calling] port1_number: 8002273425 is a number the box answers itself" },
        { "[line2]\nnumber = 5550100\n[calling]\nport1_number = 555\n", "t.conf:4: [calling] port1_number: 555 is the number port 2 answers, or begins it" },
        { "[services]\nservice = 5550100 a.example:23 raw A\n[calling]\nport2_number = 5550100\n", "t.conf:4: [calling] port2_number: 5550100 is listed under [services]" },
        { "[status]\nadmin_password = test\n[fax]\nnumber = 5550100\n[calling]\nport1_number = 5550\n", "t.conf:6: [calling] port1_number: 5550 is the fax number, or begins it" },
        { "[calling]\nport1_number = 11\nport2_number = 11\n", "t.conf:3: [calling] port2_number: 11 is port1_number too" },
        { "[calling]\nport1_also = 5550101, 1\n", "t.conf:2: [calling] port1_also: 2 to 15 digits each" },
        { "[calling]\nport1_also = 55x\n", "t.conf:2: [calling] port1_also: 2 to 15 digits each" },
        { "[calling]\nport1_also = 5+5\n", "t.conf:2: [calling] port1_also: 2 to 15 digits each" },
        { "[calling]\nport1_also = 1234567890123456\n", "t.conf:2: [calling] port1_also: 2 to 15 digits each" },
        { "[calling]\nport1_also = 11, 12, 13, 14\n", "t.conf:2: [calling] port1_also: 3 numbers at most" },
        { "[calling]\nport1_also = 11, 12, 11\n", "t.conf:2: [calling] port1_also: 11 is listed twice" },
        { "[calling]\nport1_also = 11\nport2_also = 12, 1-1\n", "t.conf:3: [calling] port2_also: 11 is in port1_also too" },
        { "[calling]\nport2_number = 12\nport1_also = 12\n", "t.conf:3: [calling] port1_also: 12 is port2_number" },
        { "[calling]\nport1_number = 12\nport1_also = 12\n", "t.conf:3: [calling] port1_also: 12 is port1_number" },
        { "[calling]\nrings = 11\n", "t.conf:2: [calling] rings: 11 is out of range 1..10" },
        { "[calling]\ncaller_id = mdmf\n", "t.conf:2: unknown key 'caller_id' in [calling]" },
        { "[calling]\nidentity = hidden\n", "t.conf:2: [calling] identity: 'hidden' is not one of: shown, private, unavailable" },
        { "[calling]\nnumber = +15550100\n", "t.conf:2: [calling] number: digits only" },
        { "[calling]\nname = \"a\\x07\"\n", "t.conf:2: [calling] name: printable ASCII only" },
    };
    cfg_t c, d; size_t i;
    cfg_default(&c);
    CHECK(!c.call_on && !c.call_number[0][0] && c.call_rings == 6);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0); CHECK(strstr(text, "[calling]") == NULL);
    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK_EQ_I(parse(&c, wrong[i].text), CFG_ERR);
        if (strncmp(err, wrong[i].what, strlen(wrong[i].what))) printf("    case %u: got \"%s\"\n", (unsigned)i, err);
        CHECK(strncmp(err, wrong[i].what, strlen(wrong[i].what)) == 0);
    }
    CHECK_EQ_I(parse(&c, whole + 1), CFG_OK);
    CHECK_EQ_S(c.call_name, "FRONT \"DESK\"");
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0); CHECK(strstr(text, whole) != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
    /* the further numbers: written as digits, only when there are any */
    CHECK(strstr(text, "_also") == NULL);
    CHECK_EQ_I(parse(&c, "[calling]\nport2_also = +1 (800) 555-0199 , 555.0102,\n"), CFG_OK);
    CHECK_EQ_S(c.call_also[1][0], "18005550199"); CHECK_EQ_S(c.call_also[1][1], "5550102"); CHECK(!c.call_also[1][2][0] && !c.call_also[0][0][0]);
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0); CHECK(strstr(text, "\nport2_also = 18005550199, 5550102\n") != NULL && strstr(text, "port1_also") == NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
    cfg_default(&c);
    memset(c.call_also[0][0], '1', sizeof c.call_also[0][0]); CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
    memset(c.call_also[0][0], 0, sizeof c.call_also[0][0]); strcpy(c.call_also[0][1], "555"); CHECK_EQ_I(cfg_validate(&c, err, sizeof err), CFG_ERR);
}

/* [line], [line2]: what a line rings with; written only when it is not the
 * default, and the region decides what is left open */
static void test_ringing(void)
{
    static char text[CFG_TEXT_MAX];
    static const char keys[] = "standby_voltage = 30\ncadence = us\nring_frequency = 25\ncaller_id = sdmf\nsend_date = off\n";
    static const struct { const char *text, *what; } wrong[] = {
        { "[line]\nstandby_voltage = 29\n", "t.conf:2: [line] standby_voltage: 29 is out of range 30..48" },
        { "[line2]\nstandby_voltage = 49\n", "t.conf:2: [line2] standby_voltage: 49 is out of range 30..48" },
        { "[line]\ncadence = uk\n", "t.conf:2: [line] cadence: 'uk' is not one of: region, us, eu" },
        { "[line2]\nring_frequency = 50\n", "t.conf:2: [line2] ring_frequency: '50' is not one of: 20, 25" },
        { "[line]\ncaller_id = fsk\n", "t.conf:2: [line] caller_id: 'fsk' is not one of: region, off, sdmf, mdmf, etsi" },
        { "[line2]\nsend_date = yes\n", "t.conf:2: [line2] send_date: 'yes' is not one of: on, off" },
    };
    cfg_t c, d, v; size_t i; int p;
    char t[600];
    cfg_default(&c);
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0);
    CHECK(!strstr(text, "voltage") && !strstr(text, "cadence") && !strstr(text, "ring_frequency") && !strstr(text, "caller_id") && !strstr(text, "send_"));
    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK_EQ_I(parse(&c, wrong[i].text), CFG_ERR);
        if (strncmp(err, wrong[i].what, strlen(wrong[i].what))) printf("    case %u: got \"%s\"\n", (unsigned)i, err);
        CHECK(strncmp(err, wrong[i].what, strlen(wrong[i].what)) == 0);
    }
    /* the region of each line */
    CHECK_EQ_I(parse(&c, "[line2]\ntones = eu\n"), CFG_OK);
    for (p = 0; p < 2; p++) {
        cfg_for_port(&c, p, &v);
        CHECK_EQ_I(cfg_ring_eu(&v), p); CHECK_EQ_I(cfg_cid(&v), p ? CFG_CID_ETSI : CFG_CID_MDMF);
        CHECK_EQ_I(v.standby_voltage, 48);
    }
    /* the second line's own values beside the first one's defaults */
    snprintf(t, sizeof t, "[line2]\ntones = eu\n%s", keys);
    CHECK_EQ_I(parse(&c, t), CFG_OK);
    cfg_for_port(&c, 1, &v);
    CHECK(v.standby_voltage == 30 && !cfg_ring_eu(&v) && cfg_cid(&v) == 1 && !v.cid_date && v.ring_25hz);
    cfg_for_port(&c, 0, &v);
    CHECK(v.standby_voltage == 48 && v.cid_format == CFG_CID_REGION && v.cid_date && !v.ring_25hz);
    CHECK(cfg_write(&c, 0, text, sizeof text) > 0); CHECK(strstr(text, keys) != NULL && strstr(text, keys) > strstr(text, "[line2]"));
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
}

/* [system] time_zone */
static void test_time_zone(void)
{
    static char text[CFG_TEXT_MAX];
    cfg_t c, d;
    cfg_default(&c); CHECK_EQ_S(c.time_zone, "");
    CHECK_EQ_I(parse(&c, "[system]\ntime_zone = \"CET-1CEST,M3.5.0,M10.5.0/3\"\n"), CFG_OK);
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK(strstr(text, "\ntime_zone = \"CET-1CEST,M3.5.0,M10.5.0/3\"\n") != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
    CHECK_EQ_I(parse(&c, "[system]\ntime_zone = Europe/Berlin\n"), CFG_ERR);
    CHECK_EQ_S(err, "t.conf:2: [system] time_zone: not a rule such as CET-1CEST,M3.5.0,M10.5.0/3");
}

/* [system] ntp and its servers */
static void test_ntp(void)
{
    static const char all[] = "\nntp = servers\nntp_server1 = \"ntp.example.net\"\nntp_server2 = \"192.0.2.7\"\nntp_serve = on\n";
    static char text[CFG_TEXT_MAX];
    static const struct { const char *text, *what; } wrong[] = {
        { "[system]\nntp = yes\n", "t.conf:2: [system] ntp: 'yes' is not one of: dhcp, servers, off" },
        { "[system]\nntp_server1 = -p\n", "t.conf:2: [system] ntp_server1: invalid server name" },
        { "[system]\nntp_server2 = \"a b\"\n", "t.conf:2: [system] ntp_server2: invalid server name" },
        { "[system]\nntp_server2 = 192.0.2.300\n", "t.conf:2: [system] ntp_server2: invalid IPv4 address" },
        { "[system]\nntp_server1 = a123456789012345678901234567890123456789012345678901234567890123\n", "t.conf:2: [system] ntp_server1: " },
        { "[system]\nntp_serve = 2\n", "t.conf:2: [system] ntp_serve: " },
    };
    cfg_t c, d; size_t i;
    cfg_default(&c); CHECK_EQ_I(c.ntp, CFG_NTP_DHCP); CHECK_EQ_S(c.ntp_server[0], "pool.ntp.org"); CHECK(!c.ntp_server[1][0] && !c.ntp_serve);
    /* a file without the key has the preset server; one that the user emptied stays empty */
    CHECK_EQ_I(parse(&c, "[system]\nupdate_check = off\n"), CFG_OK); CHECK_EQ_S(c.ntp_server[0], "pool.ntp.org");
    c.ntp_server[0][0] = 0; CHECK(cfg_write(&c, 1, text, sizeof text) > 0);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK(!d.ntp_server[0][0] && !d.ntp_server[1][0]);
    for (i = 0; i < sizeof wrong / sizeof wrong[0]; i++) {
        CHECK_EQ_I(parse(&c, wrong[i].text), CFG_ERR);
        if (strncmp(err, wrong[i].what, strlen(wrong[i].what))) printf("    ntp %u: got \"%s\"\n", (unsigned)i, err);
        CHECK(strncmp(err, wrong[i].what, strlen(wrong[i].what)) == 0);
    }
    snprintf(text, sizeof text, "[system]%s", all);
    CHECK_EQ_I(parse(&c, text), CFG_OK); CHECK_EQ_I(c.ntp, CFG_NTP_SERVERS); CHECK_EQ_S(c.ntp_server[1], "192.0.2.7");
    CHECK(cfg_write(&c, 1, text, sizeof text) > 0); CHECK(strstr(text, all) != NULL);
    CHECK_EQ_I(parse(&d, text), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
}

static void test_callback(void)
{
    static const char *const bad[] = { "callback=", "callback=5550101", "callback=caller", "callback=option", "callback=requiredx", "callback=required x", "back=required", "callback=none" };
    static char t[CFG_TEXT_MAX]; cfg_t c, d; char err[200], line[200]; size_t i; int n;
    static const char ok[] = "[ppp]\nauth = chap\ncallback = on\nuser = alice wonderland callback=required\nuser = bob \"\" callback=optional\nuser = carol sample\nuser = dave sample callback=off\n";
    CHECK_EQ_I(cfg_parse(&c, "t", ok, strlen(ok), err, sizeof err), CFG_OK);
    CHECK(c.callback == 1 && c.users[0].back == CFG_BACK_REQUIRED && c.users[1].back == CFG_BACK_OPTIONAL && !c.users[2].back && !c.users[3].back); CHECK_EQ_I(c.callback_number, CFG_BACKNUM_SHOW);
    n = cfg_write(&c, 1, t, sizeof t); CHECK(n > 0);
    CHECK_EQ_I(cfg_parse(&d, "t", t, (size_t)n, err, sizeof err), CFG_OK); CHECK(memcmp(&c, &d, sizeof c) == 0);
    CHECK(strstr(t, " callback=required\n") && strstr(t, " callback=optional\n") && !strstr(t, "callback=off") && !strstr(t, "callback_number"));
    CHECK_EQ_I(cfg_parse(&c, "t", "[ppp]\ncallback_number = match\n", 30, err, sizeof err), CFG_OK); CHECK_EQ_I(c.callback_number, CFG_BACKNUM_MATCH);
    CHECK(cfg_write(&c, 1, t, sizeof t) > 0 && strstr(t, "\ncallback_number = match\n"));
    CHECK_EQ_I(cfg_parse(&c, "t", "[ppp]\ncallback_number = line\n", 29, err, sizeof err), CFG_OK); CHECK_EQ_I(c.callback_number, CFG_BACKNUM_LINE);
    CHECK(cfg_write(&c, 1, t, sizeof t) > 0 && strstr(t, "\ncallback_number = line\n"));
    CHECK(cfg_parse(&c, "t", "[ppp]\ncallback_number = first\n", 30, err, sizeof err) != CFG_OK);
    for (i = 0; i < sizeof bad / sizeof *bad; i++) {
        snprintf(line, sizeof line, "[ppp]\nuser = alice wonderland %s\n", bad[i]);
        CHECK(cfg_parse(&c, "t", line, strlen(line), err, sizeof err) != CFG_OK);
    }
    /* the wait: 3 unless set, and then not in the file */
    CHECK_EQ_I(cfg_parse(&c, "t", "[ppp]\ncallback_wait = 255\n", 26, err, sizeof err), CFG_OK); CHECK_EQ_I(c.callback_wait, 255);
    CHECK(cfg_write(&c, 1, t, sizeof t) > 0 && strstr(t, "\ncallback_wait = 255\n"));
    CHECK(cfg_parse(&c, "t", "[ppp]\ncallback_wait = 2\n", 24, err, sizeof err) != CFG_OK && strstr(err, "callback_wait: 2 is out of range 3..255"));
    CHECK(cfg_parse(&c, "t", "[ppp]\ncallback_wait = 256\n", 26, err, sizeof err) != CFG_OK);
    cfg_default(&c); CHECK(c.callback == 0 && c.callback_wait == 3); CHECK(cfg_write(&c, 1, t, sizeof t) > 0 && !strstr(t, "callback"));
}

int main(void)
{
    test_ppp_keys();
    test_callback(); test_links();
    test_defaults();
    test_diag();
    test_fax();
    test_calling(); test_ringing();
    test_time_zone();
    test_ntp();
    test_radius();
    test_dialout();
    test_nets();
    test_serial_port();
    test_serial_numbers();
    test_exact_modes();
    test_v34_precoding();
    test_dc_servers();
    test_gateway();
    test_more_mods();
    test_port2();
    test_service();
    test_services();
    test_console_switches();
    test_options();
    test_full();
    test_errors();
    test_limits();
    test_validate_struct();
    test_write();
    test_load();
    test_save();
    T_REPORT("test_config");
}
