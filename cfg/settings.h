/* v90d/cfg - the settings form: an HTML page that shows the part of the
 * configuration a user changes from a browser, and the decoder for what the
 * browser posts back. Nothing here touches a socket or a file; httpd.c
 * serves the page at /settings and hands the posted body to
 * settings_apply().
 *
 * THE FORM
 *
 * Plain HTML: a few tables of text inputs, selects and checkboxes, a Save
 * button below the settings (and one out of sight first, for Enter), the Add
 * buttons of the Users and Dialplan tables (/ui.js adds a row at once; without
 * it Add posts), nothing from elsewhere. It posts application/x-www-form-urlencoded with these
 * fields:
 *
 *   diag_form         1: apply diag_auto (1 when checked, absent for off)
 *   startup_recording, startup_recording2   on | off, per line
 *   daily_form        1: apply daily (1 when checked, absent for off)
 *   number            phone number; empty or `any` = every number connects
 *   tones             us | eu
 *   rings             1..10
 *   busy_chance       0..100
 *   drop_mean         0..10080
 *   session_limit     0..10080
 *   idle_timeout      0..10080
 *   auth              none | pap | chap
 *   user0 .. user15   user names, empty = row not used
 *   pass0 .. pass15   their passwords, see below
 *   mods              1: the six mod_ fields below are a complete set of
 *                     checkboxes, one that is missing means off
 *   mod_v90, mod_v34, mod_v32bis, mod_v22bis, mod_v22, mod_v21
 *                     1 = on, 0 = off
 *   max_downstream    300..56000
 *   max_upstream      300..48000 (above 33600: V.92 only)
 *   v92               on | off
 *   compression       on | off (PPP compression, [ppp])
 *   admin_password    new password of this page, empty = keep
 *   admin_clear       1 = remove the password of this page
 *   add               the Add button of the Users and Dialplan pages (any
 *                     value): saved as ever, then the page with an empty row
 *   netstalgia        on | off: answer the numbers of Netstalgia's list of
 *                     services too ([services])
 *   snum0 .. snum15   the owner's service numbers, empty = row not used
 *   shost0 .. shost15, sport0 .. sport15, smode0 .. smode15 (cfg_modes),
 *   sname0 .. sname15 the rest of each: see [services] in config.h
 *   sprofile0 .. sprofile15    modem slot (0 = line default)
 *   pname0 .. pname6, pmods0 .. pmods6, prings0 .. prings6: slots 1..7
 *   lns, realm, tunnel_secret, tunnel_clear: L2TP page
 *   radius            on | off ([radius] enabled)
 *   radius_server     the server's IPv4 address, empty = none
 *   radius_port       1..65535
 *   radius_secret     the shared secret, empty = keep the one there is
 *   radius_timeout    1..10 seconds
 *   radius_tries      1..5
 *   fax_number        3..15 digits, empty = no faxes
 *   fax_id            up to 20 digits, + and blanks, empty = the fax number
 *   fax_speed         one of cfg_fax_speeds
 *   fax_post_url, fax_post_user   as [fax] post_url and post_user; without a
 *                     URL the password goes too
 *   fax_post_secret   never shown; empty: kept while the URL stays the same
 *
 * The service rows: when any s field is posted, the table is made anew
 * from the rows, a row that is not posted keeping what it had and a row
 * with an empty number dropped (the others closed up); a row with a host
 * or a name but no number is an error.
 *
 * A field that is absent keeps the current value, so a client may post
 * just `busy_chance=50`. (The browser always sends them all, except
 * unchecked checkboxes, which is what `mods` is for.) Everything that is
 * not in the form (addresses, MRU, the status port ...) is taken over from
 * the current configuration unchanged.
 *
 * Passwords are never written into the page (nor is the RADIUS secret: its
 * field empty keeps it). For the users this means:
 *
 *   - a row whose name is one of the current users and whose password
 *     field is empty keeps that user's password;
 *   - a non-empty password field sets the password;
 *   - a name that is not a current user needs a password (an empty one can
 *     only be given in the config file);
 *   - an empty name removes the row; the rows that remain are closed up.
 *
 * User names are octet strings. A name that is valid UTF-8 without control
 * characters is shown in a text input as it is (the page is UTF-8, so the
 * browser sends the same octets back). Any other name cannot make the trip
 * through a browser unharmed: its row shows the name as text with \xHH
 * escapes and has no name input, so that row can get a new password here
 * but can only be renamed or removed in the config file.
 *
 * All values are HTML-escaped. The page is at most SETTINGS_HTML_MAX
 * bytes. */
#ifndef V90D_CFG_SETTINGS_H
#define V90D_CFG_SETTINGS_H

#include <stddef.h>
#include "config.h"
#include "dcprof.h"

#define SETTINGS_HTML_MAX  39936  /* settings_render_html never needs more */
#define SETTINGS_BODY_MAX  9216   /* a browser's post of the whole form with
                                     every field at its longest fits */
#define SETTINGS_MSG_MAX   160    /* messages of settings_apply fit */

#define SETTINGS_OK        0
#define SETTINGS_INVALID   1      /* understood, but a value is not acceptable */
#define SETTINGS_BAD      (-1)    /* not a form of ours */

/* Write the page for config *c into buf. With saved nonzero it says that
 * the settings were saved; with error not NULL it shows that text as the
 * reason why they were not (escaped: it may quote user input). Never
 * writes more than cap bytes, always NUL terminates when cap > 0. Returns
 * the length without the NUL, or -1 if cap is too small. */
int settings_render_html(const cfg_t *c, int saved, const char *error, char *buf, size_t cap);

/* The settings are spread over pages, each with its own form, path and
 * place in the menu; SETTINGS_ALL is all of them on one page at /settings (kept for
 * scripts, no tab leads there). settings_render_page() is the renderer of
 * one of them; settings_apply() takes the post of any. */
enum { SETTINGS_ALL, SETTINGS_LINE, SETTINGS_MODEM, SETTINGS_USERS, SETTINGS_NETWORK,
       SETTINGS_SYSTEM,
       /* the Line and Modem pages of port 2 (/line2, /modem2): the same
        * fields with a hidden port=2, which makes settings_apply() put them
        * into cfg_t.port2. They sit under the Line and Modem tabs. */
       SETTINGS_LINE2, SETTINGS_MODEM2,
       /* the Consoles page (/dreamcast, /dreamcast2): the dreamcast switches
        * and the saturn matchmaking switch, per port */
       SETTINGS_CONSOLES, SETTINGS_CONSOLES2,
       /* the Dialplan page (/services): the owner's numbers that connect
        * straight to a service, the switch for Netstalgia's, and
        * Netstalgia's list as it is (settings_set_svc_rows). Not on the
        * page of all settings. */
       SETTINGS_SERVICES,
       /* the dial-out modem's page (/dialout, Modem (FXO) under Phone): only
        * on a box with an FXO line (settings_set_fxo). Not on the page of all
        * settings, which has no room left for it. */
       SETTINGS_DIALOUT,
       /* the RADIUS page (/radius, under Services): the server the PPP logins
        * go to first. Not on the page of all settings either. */
       SETTINGS_RADIUS, SETTINGS_DIAG, SETTINGS_WEBTV, SETTINGS_PROFILES, SETTINGS_PPP, SETTINGS_L2TP,
       /* the Fax page (/fax, under Status): the received faxes
        * (settings_set_fax) and the settings of [fax] */
       SETTINGS_FAX,
       /* the Calling page (/calling, under Phone Lines): ringing the ports
        * (settings_set_calling) and the settings of [calling] */
       SETTINGS_CALLING, SETTINGS_PAGES };
int settings_render_page(const cfg_t *c, int page, int saved, const char *error, char *buf, size_t cap);
/* The same with add: one more empty row on the Users and Dialplan pages (the
 * Add button: the page saved, then shown again with a row to fill in). Those
 * pages show their entries, and one empty row while there is none. */
int settings_render_page_add(const cfg_t *c, int page, int saved, int add, const char *error, char *buf, size_t cap);
/* What the Dreamcast page says about the VPN profile (vpn.h) that the
 * owner keeps: "host port" of its server, or NULL when none is stored. The
 * profile itself is never shown. */
void settings_set_vpn(const char *remote);
/* This box's name at Dreamcast Now (srv/dcnow.h, dcnow_box: 64 hex digits;
 * the daemon tells the web layer once at start). With Dreamcast Now on, the
 * Dreamcast page has an Edit profile button for its profile there (dcprof.h):
 * a pop-up (/ui.js) of /dreamcast/now, that page without the script. NULL or
 * "": no button. settings_dcnow gives it back, "" for none. */
void settings_set_dcnow(const char *box);
const char *settings_dcnow(void);
/* /dreamcast/now: the profile's form (section id=dcp, which the pop-up
 * takes), posting user (the name) and email (the Gravatar email, blank: the
 * picture stays). user fills the name ("" none); note says why it could not
 * be read, under it; error why a save did not go through; saved says one did.
 * NULL: none of them. */
int settings_render_dcnow(const char *user, const char *note, const char *error, int saved, char *buf, size_t cap);
/* what to say for an outcome of dcprof.h that is not DCPROF_OK */
const char *settings_dcnow_reason(int outcome);
/* The form posted back, body[0..len): 0 with the name (ASCII white space at
 * either end taken off, as the site does) in user and the email's Gravatar
 * hash in hash ("" for a blank email), or with *error saying what is wrong
 * with them (user then holds what came, cut to fit); -1 when the body is
 * malformed (a bad escape, another field, one twice or missing). The email
 * is wiped from the decoder's memory before it returns. */
#define SETTINGS_DCNOW_BODY_MAX (16 + 3 * (DCPROF_USER_MAX + DCPROF_EMAIL_MAX))
int settings_dcnow_form(const char *body, size_t len, char user[DCPROF_USER_MAX + 1], char hash[33], const char **error);
/* How many FXS ports the box has (the daemon tells the web layer once at
 * start: an HT801 has one, an HT802 two). With one, the settings pages show
 * no Port 2 switch, the port-2 paths (/line2, /modem2, /dreamcast2) do not
 * resolve, and a port=2 post is refused. The default is two. */
void settings_set_two_ports(int two);
/* What the line driver can do: ring, ring a line; standby, set the voltage
 * on hook. Without the first there is no Calling page (/calling does not
 * resolve), and no settings for ringing, caller ID and the numbers that ring
 * a line; without the second none for the standby voltage. hz: the lines ring
 * at 25 Hz too, and there is a choice of the frequency. All by default. */
void settings_set_ringing(int ring, int standby, int hz);
/* Whether the box has an FXO line (the HT813; the daemon tells the web layer
 * once at start). With one, the Modem (FXO) page is there and the phone
 * ports' Modem page is called Modem (FXS); without, /dialout does not
 * resolve and no page shows the dial-out settings. The default is none. */
void settings_set_fxo(int fxo);
/* Netstalgia's numbers for the Dialplan page of the settings c: fn writes them as <tr> rows
 * of four cells (number, name, mode, host:port) into buf[0..cap) and
 * returns how many octets, *left the number of entries that did not fit
 * or were not shown. NULL (the default): no list. */
typedef size_t (*settings_svc_rows_fn)(const cfg_t *c, char *buf, size_t cap, int *shown, int *left);
void settings_set_svc_rows(settings_svc_rows_fn fn);
/* The numbers the daemon answers by itself, for the table "Built-in numbers"
 * of the Dialplan page, after the lines' and the fax number: fn fills *n with
 * entry i for the settings c, or returns 0 when there are no more. The row is
 * at /services#id. NULL (the default): none. */
typedef struct {
    const char *id, *number, *name;
    const char *href;           /* the page where it is set or shown */
    int lines;                  /* bit 0: line 1 takes it, bit 1: line 2 */
    const char *off;            /* why it does not answer now, NULL when it does */
} settings_number_t;
typedef int (*settings_numbers_fn)(const cfg_t *c, int i, settings_number_t *n);
void settings_set_numbers(settings_numbers_fn fn);
/* What keeps the number of a row on the Dialplan page from being reached,
 * asked from the daemon, which works it out with the rules of a call. */
enum { SETTINGS_ROW_OWN,        /* c->services[i] */
       SETTINGS_ROW_LINE,       /* the number of line i + 1 */
       SETTINGS_ROW_FAX,
       SETTINGS_ROW_FIXED,      /* entry i of settings_numbers_fn */
       SETTINGS_ROW_LIST,       /* entry i of Netstalgia's list */
       SETTINGS_ROW_LISTS,      /* that list as a whole */
       SETTINGS_ROW_FAR };      /* the number that rings line i + 1 */
enum { SETTINGS_BY_OWN, SETTINGS_BY_LINE, SETTINGS_BY_FAX, SETTINGS_BY_BBS, SETTINGS_BY_BOARD, SETTINGS_BY_PROTOWEB,
       SETTINGS_BY_TIME, SETTINGS_BY_FAR, SETTINGS_BY_LIST,
       SETTINGS_BY_SERIAL };    /* entry index % CFG_NUMS_MAX of serial_numbers of line index / CFG_NUMS_MAX + 1 */
enum { SETTINGS_MARK_NEVER,     /* no dialling reaches it */
       SETTINGS_MARK_WEBTV,     /* no line but WebTV ones, which take every call */
       SETTINGS_MARK_WITH1,     /* reached only with the long distance 1 in front */
       SETTINGS_MARK_WITHOUT1,  /* reached only without it */
       SETTINGS_MARK_PREFIX,    /* reached only with *68 or *69 in front */
       SETTINGS_MARK_CUT,       /* a pattern: some of its numbers end early */
       SETTINGS_MARK_SATURN,    /* a pattern that a Saturn line does not use */
       SETTINGS_MARK_UNKNOWN,   /* too many cases to go through */
       SETTINGS_MARK_SUM,       /* of a list: more of its index numbers are never reached */
       SETTINGS_MARK_BEING };   /* not worked out yet */
typedef struct {
    int kind;                   /* SETTINGS_MARK_*, the first one is the strongest */
    int line;                   /* 0 = on every line, 1 or 2 = on that line only */
    int by, index;              /* SETTINGS_BY_* and which one: what connects instead */
    int cuts;                   /* 1 = it connects before the number is complete, 0 = it takes the whole number */
    int more;                   /* how many others do so too */
    int many;                   /* 1 = the row stands for many numbers */
    const char *number;         /* the number of what connects instead */
} settings_mark_t;
#define SETTINGS_MARKS 2
/* fn puts the marks of a row into m, the strongest first, and returns how
 * many. NULL (the default): none are shown.
 * begin is called when a page begins. */
typedef int (*settings_marks_fn)(const cfg_t *c, int row, int i, settings_mark_t m[SETTINGS_MARKS]);
void settings_set_marks(settings_marks_fn fn, void (*begin)(const cfg_t *c));
/* 1 while the page being written shows settings in use, whose rows get marks */
int settings_marks_on(void);
/* a mark as HTML, for the rows of settings_svc_rows_fn: how many octets, 0 if
 * it does not fit */
size_t settings_mark_html(char *buf, size_t cap, const settings_mark_t *m);
/* The received faxes for the Fax page: fn writes them as HTML into
 * buf[0..cap) and returns how many octets. NULL (the default): none. */
typedef size_t (*settings_fax_fn)(char *buf, size_t cap);
void settings_set_fax(settings_fax_fn fn);
/* The state of the ports for the Calling page, with the form that dials,
 * the same way. */
void settings_set_calling(settings_fax_fn fn);
const char *settings_page_path(int page);
/* the page whose path is path[0..len), -1 if it is none */
int settings_page_of(const char *path, size_t len);
/* 1 for the pages of port 2 (/line2, /modem2, /dreamcast2): their post
 * carries port=2, and no other page's may */
int settings_page_port2(int page);

/* Decode a posted form body and build the candidate config *out from the
 * current one *cur (which must be valid). Returns
 *
 *   SETTINGS_OK       *out is the new config and passes cfg_validate
 *   SETTINGS_INVALID  a value is wrong; err says which and why, and *out
 *                     holds the candidate as far as it was understood, for
 *                     showing the form again. It must not be used.
 *   SETTINGS_BAD      the body is malformed: a bad percent escape, a NUL
 *                     octet, a field twice, an unknown field, a pair
 *                     without `=`. *out is a copy of *cur.
 *
 * err may be NULL if errsz is 0. */
int settings_apply(const cfg_t *cur, const char *body, size_t len, cfg_t *out,
                   char *err, size_t errsz);
/* 1 if the form that settings_apply() took last was posted with its Add
 * button (field add, any value): show the page with an empty row next */
int settings_added(void);

/* The login page: user name and password, posted to /login. failed adds
 * the line that the last try was wrong. At most LOGIN_HTML_MAX octets;
 * returns the length or -1. */
#define LOGIN_HTML_MAX  8192
#define LOGIN_BODY_MAX  512    /* a posted login form */
int login_render_html(int failed, char *buf, size_t cap);

/* The posted login form body[0..len): 1 if it carries the user name admin
 * and the password pw (compared in constant time), 0 if not, -1 if the
 * body is malformed (bad escape, unknown or repeated field). */
int login_check(const char *body, size_t len, const char *pw);

#endif
