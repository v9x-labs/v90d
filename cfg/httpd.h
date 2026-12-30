/* v90d/cfg - minimal HTTP/1.0 status and settings server (RFC 1945 subset).
 *
 *   GET /             HTML status page
 *   GET /status.json  the same as JSON
 *   GET /port2, /status2.json   the same for the second port, when there is one
 *   GET /config       effective configuration as text, secrets redacted
 *   GET /line /modem /users /network /system /services /dreamcast, and
 *       /line2 /modem2 /dreamcast2 for the second port
 *                     the settings a user changes, one page per subject
 *                     (settings.h); POST on the same path: the form coming
 *                     back, answered 303 to that path with ?saved=1 (and
 *                     &add=1 after an Add button without the script)
 *   GET /bbs          the bulletin boards, with p= and q= (status.h)
 *   GET /calls, /log  the call history; the logs (by address only while no
 *                     password is set)
 *   GET /calls/spec?port=N&call=M  that call's start-up picture, the file
 *                     the daemon keeps (srv/callspec.h), as
 *                     application/octet-stream: 400 without a port 1..3
 *                     and a call number, 404 when there is none
 *   GET /live.json?port=N[&tx=1]  the values of line N's page as they are
 *                     now, for its script once a second (status_render_live);
 *                     /live.txt?port=N the values at connect of its call
 *   GET /ui.js        the pages' one script (page.h), the same for anyone;
 *                     /ui.css their style sheet; both gzipped (page_gz.h)
 *   GET, POST /settings   all of them on one page (no tab leads here)
 *
 *   GET /firmware     which firmware runs, the upload form (firmware.h)
 *   GET /firmware/stock    the question before going back to the stock firmware
 *   POST /firmware/upload, POST /firmware/stock
 *                     checked here (login, origin, length), then the
 *                     connection itself is handed to the owner of the
 *                     server, who gives it to a helper process: see
 *                     httpd_on_firmware()
 *   GET /login        the login page;  POST /login  user name and password
 *   GET /logout       ends the session, when it comes from a page of this
 *                     host (an Origin or Referer of the Host); otherwise a
 *                     button that posts to the same path
 *   POST /logout      ends the session (the checks of every post)
 *   POST /restart     sets restart_asked (the Restart button)
 *   POST /calling/dial  body number=DIGITS&from=N, the Calling page's Dial form:
 *                     asks the owner (httpd_on_dial); the same checks
 *   POST /hangup      body port=N&call=M, a line's Hang up button: sets
 *                     hangup_call (the checks of /restart and of a form;
 *                     409 when that call is not the line's or cannot be ended)
 *   GET /fax.json, /fax/data, /fax/live, /fax/tiff, /fax/log, POST /fax/done, /fax/delete,
 *   /fax/post         the received faxes: see httpd_on_fax()
 *   GET, POST /dreamcast/now   the box's Dreamcast Now profile: see
 *                     httpd_on_dcnow()
 *
 * With an admin password in the config every view above needs a login: the
 * session cookie that POST /login hands out (a few sessions, each 15 minutes
 * after its last use, HttpOnly, SameSite=Lax), or HTTP Basic credentials
 * with the user name admin (for scripts). A browser without either is sent
 * to /login (303). A wrong login, or the third wrong Basic password in a
 * row, holds further tries from that client address (429 with Retry-After,
 * or 401 for Basic): for a second, then twice as long after each further
 * wrong one, up to a minute. A right login, or a minute without a wrong one
 * after the hold, starts it over. HTTPD_HOLD_HOSTS addresses are kept; one
 * more takes the place of the one whose last wrong login is the oldest. An
 * address with no wrong login is never held. Without an admin password
 * there is no login and the pages are open to the LAN.
 *
 * /cgi-bin/login, where the
 * stock firmware of the box sent browsers for good, is a 302 to /.
 * HEAD is answered like GET without the body. Any other path is 404, any
 * other method 405 (POST too, except on the settings pages, /login,
 * /logout, /restart and the firmware paths), anything malformed 400, a request head
 * that does not fit HTTPD_REQ_MAX is 431, a request that does not arrive in
 * time is 408. A query string is ignored, except ?saved=1 (and &add=1) on a
 * settings page and the BBS page's p= and q=. Every response
 * closes the connection; bytes after the first request are discarded.
 *
 * POST /settings takes an application/x-www-form-urlencoded body of at
 * most HTTPD_POST_MAX octets with a Content-Length. In this order:
 *
 *   401  an admin password is set and the request does not carry it
 *   403  no save callback is registered (httpd_on_save)
 *   403  there is an Origin header and it names another host than Host;
 *        or there is none and the Referer names another host, or there is
 *        no Referer either (a script sends an Origin of the box itself)
 *   400  Transfer-Encoding, or one of the headers used here twice
 *   415  Content-Type is not the form type
 *   411  no Content-Length; 400 if it is not a plain number
 *   413  Content-Length above HTTPD_POST_MAX (answered without reading
 *        the body)
 *   400  the body is malformed: bad percent escape, NUL octet, a field
 *        twice, an unknown field (plain text answer)
 *   400  a value is not acceptable or the resulting config does not pass
 *        cfg_validate: the form again, with the message and with what was
 *        posted (HTML answer)
 *   500  the save callback returned nonzero (plain text answer)
 *   303  saved; Location: /settings?saved=1
 *
 * When the config has a non-empty admin_password, GET, HEAD and POST on
 * /settings need HTTP Basic credentials (RFC 7617) with the user name
 * `admin` and that password; without them the answer is 401 with a
 * WWW-Authenticate challenge. The comparison is constant-time. With a
 * password, every view but /ui.js and /login needs it. Basic credentials
 * cross the LAN in clear text, like everything else here.
 *
 * Nothing here allocates: the state is in the caller's httpd_t (about
 * 125 KB: four connections with a 28 KiB answer each), but the page
 * renderers keep a little state of their own (settings.c, status.c), so
 * the daemon runs one instance. The
 * daemon calls httpd_poll() from its loop; one call costs one poll() system
 * call with a zero timeout when no socket is ready, and at most one recv
 * and one send per ready connection otherwise. Calling it every 10 to 20 ms
 * is plenty; do not call it per audio sample. What can take time inside
 * httpd_poll() is the owner's callbacks: the save (httpd_on_save), the VPN
 * profile (httpd_on_vpn), the firmware texts and the install
 * (httpd_on_firmware), the log page (httpd_on_diag) and the BBS rows
 * (httpd_on_bbs); each is the owner's to keep short.
 *
 * At most HTTPD_MAX_CONN connections are held. A further one is sent a
 * short 503 (best effort) and closed at once. A connection has
 * rx_timeout_ms from adoption to deliver its whole request, head and body
 * (a deadline for the whole request, not an idle timer, so a
 * byte-at-a-time sender cannot hold a slot), tx_timeout_ms to take the
 * response, and linger_ms after that to close its side before we do.
 *
 * now_ms is any millisecond clock; it may wrap. Timeouts must be below
 * 2^31 ms.
 *
 * The cfg and status structs are read when a request is answered, so the
 * daemon just keeps them up to date. */
#ifndef V90D_CFG_HTTPD_H
#define V90D_CFG_HTTPD_H

#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "status.h"
#include "settings.h"
#include "firmware.h"
#include "wake.h"

#define HTTPD_MAX_CONN     4
#define HTTPD_SESSIONS     4      /* logins at a time; one more replaces the one unused the longest */
#define HTTPD_HOLD_HOSTS   8      /* client addresses with recent wrong logins, each held on its own;
                                     one more replaces the one whose last wrong login is the oldest */
#define HTTPD_REQ_MAX      2048   /* largest request head accepted */
#define HTTPD_POST_MAX     SETTINGS_BODY_MAX  /* largest body of a posted
                                     settings form (9216) */
#define HTTPD_HDR_RESERVE  512    /* room for our response head */
#define HTTPD_BODY_MAX     39936  /* largest response body (>= STATUS_HTML_MAX,
                                     STATUS_JSON_MAX, CFG_TEXT_REDACTED_MAX,
                                     SETTINGS_HTML_MAX) */
#define HTTPD_TX_MAX       (HTTPD_HDR_RESERVE + HTTPD_BODY_MAX)
#ifndef HTTPD_FW_UPLOAD_MAX   /* a box whose firmware files are larger sets its own (the OBi200 build: 16 MiB) */
#define HTTPD_FW_UPLOAD_MAX (7u * 1024u * 1024u + 4096u)  /* largest body of POST
                                     /firmware/upload: it is never read here */
#endif
#define HTTPD_FW_STOCK_MAX  64    /* largest body of POST /firmware/stock */
#define HTTPD_CTYPE_MAX     200   /* a longer Content-Type on those two is refused */

#define HTTPD_RX_TIMEOUT_MS  5000u
#define HTTPD_TX_TIMEOUT_MS  10000u
#define HTTPD_LINGER_MS      1000u
#define HTTPD_REST_TIMES     4u        /* httpd_in_call(): the rest after an answer, in times of what it took, */
#define HTTPD_REST_MAX_US    100000u   /* and the longest rest (microseconds) */

typedef struct {
    int      fd;                 /* -1 when the slot is free */
    uint32_t peer;               /* the client's IPv4 address, host order; 0 if not known */
    int      state;
    uint32_t deadline;           /* now_ms value at which the state expires */
    size_t   rx_len;
    size_t   tx_off, tx_end;     /* unsent response is tx[tx_off..tx_end) */
    size_t   body_len, body_want;  /* posted body so far and in all; it is
                                    collected in tx[] */
    int audio_port;
    uint32_t audio_call;
    size_t audio_len, audio_off;
    uint32_t fax_id;             /* a fax's file is being sent after the head in pieces of tx[]; 0: none */
    size_t   fax_off, fax_len;
    int      file_fd;            /* a file sent after the head in pieces of tx[], or -1 */
    size_t   file_left;          /* its octets not yet read */
    int      post_firmware;      /* return to Firmware after saving the daily check */
    int      post_page;          /* ... or the settings page (settings.h) it came from */
    int      post_login;         /* the body being collected is a login form (1), a VPN profile (2), a Hang up (3)
                                    or the Dreamcast Now profile (4), a fax downloaded (5), deleted (6) or sent on again (7), or the Dial form (20) */
    int      dcnow;              /* held for the Dreamcast Now profile: its page (1), that after a save (2), a save (3) */
    int      turn_what;          /* waiting for its turn (httpd_in_call): what is to be answered, */
    size_t   turn_head;          /* the length of the request's head, */
    uint32_t turn_no;            /* its place in the order of arrival, */
    uint32_t turn_since;         /* now_ms when the wait began, */
    int      turn_first;         /* 1: a Hang up, before all others */
    int      dcnow_theme;        /* the look that request asked for (page_theme) */
    char     rx[HTTPD_REQ_MAX];
    char     tx[HTTPD_TX_MAX];
} httpd_conn_t;

typedef struct {
    uint32_t adopted;            /* connections taken into the table */
    uint32_t rejected;           /* refused: table full or bad fd */
    uint32_t requests;           /* complete request heads parsed */
    uint32_t ok;                 /* 200 responses */
    uint32_t bad;                /* 4xx and 5xx responses */
    uint32_t saves;              /* settings saved (303 responses) */
    uint32_t timeouts;           /* receive, send or linger deadline hit */
    uint32_t tx_stalls;          /* sends that were short or would block */
    uint32_t handed;             /* connections handed over (httpd_on_firmware) */
} httpd_stats_t;

/* The Firmware page's two sides, both optional (see httpd_on_firmware). */
enum { HTTPD_FW_UPLOAD = 1, HTTPD_FW_STOCK = 2 };
enum { HTTPD_FW_WHERE = 0, HTTPD_FW_STATE = 1 };
typedef struct {
    const char *version;         /* what this build calls itself; NULL: V90D_VERSION */
    /* One of the page's two texts (firmware.h) into buf, at most cap - 1
     * octets and a NUL; returns the length, 0 if there is none. Called
     * while a GET is answered, so it must be quick. */
    int       (*text)(void *ctx, int which, char *buf, size_t cap);
    /* A post that passed every check here. fd is the browser's connection,
     * non-blocking; early[0..early_len) is what of the body (content_length
     * octets in all) has been read from it already; ctype is the
     * Content-Type, "" if none came. Return NULL to take it: the answer is
     * then the taker's to write, and the server closes its own descriptor
     * on return, so the taker must hold one of its own by then (a forked
     * child does; otherwise dup). Or return the reason it cannot be done
     * now, which is sent to the browser (409) with the connection kept. */
    const char *(*take)(void *ctx, int what, int fd, const char *early, size_t early_len,
                        size_t content_length, const char *ctype);
    /* POST /firmware/update: install the release the daily check found (its
     * version is in the Firmware page's WHERE text as update_avail). No body.
     * Return NULL once it is under way (the box then downloads, writes and
     * restarts on its own), or the reason it cannot be done now (sent 409,
     * connection kept). NULL here: /firmware/update is refused (501). */
    const char *(*install)(void *ctx);
    void       *ctx;
} httpd_fw_t;

/* The received faxes (httpd_on_fax; the daemon's is srv/faxsvc.h). id is a
 * fax's own number, never used twice. */
enum { HTTPD_FAX_DONE = 1, HTTPD_FAX_DELETE = 2, HTTPD_FAX_POST = 3 };
typedef struct {
    /* the calls in progress and the store, as JSON: the length, or -1 */
    int    (*json)(void *ctx, char *buf, size_t cap);
    /* A page's coded octets from `from` on, at most cap: how many, 0 when no
     * more are there yet, -1 when there is no such page. *end: these were
     * the last of a page that is complete. */
    int    (*data)(void *ctx, uint32_t id, int page, uint32_t from, uint8_t *buf, size_t cap, int *end);
    /* The page coming in on a port (from 1), octets from `from` on, at most
     * cap: how many; -1 when there is none or its view (/fax.json) is
     * another one by now */
    int    (*live)(void *ctx, int port, uint32_t view, uint32_t from, uint8_t *buf, size_t cap);
    /* The fax as a TIFF file: its octets from `from` on, how many; with buf
     * NULL the file's length. 0: there is none. */
    size_t (*tiff)(void *ctx, uint32_t id, size_t from, uint8_t *buf, size_t cap);
    /* HTTPD_FAX_DONE: it was downloaded; HTTPD_FAX_DELETE; HTTPD_FAX_POST:
     * sent to [fax] post_url again. -1: not there, or
     * still coming */
    int    (*act)(void *ctx, uint32_t id, int what);
    /* the log of a fax, plain ASCII, or with id 0 of the last call that left
     * none: the length, or -1 when there is none */
    int    (*log)(void *ctx, uint32_t id, char *buf, size_t cap);
    void   *ctx;
} httpd_fax_t;

/* The pages about a line's PPP (httpd_on_ppp; the daemon's is
 * srv/ppppage.h): writes the page into buf and returns its length, -1 if it
 * did not fit, or STATUS_NO_CALL when there is no such line or log. port 1
 * or 2; call and group, a group of protocols, for the log only. */
enum { HTTPD_PPP_STATUS, HTTPD_PPP_LOG, HTTPD_PPP_TEXT };
typedef int (*httpd_ppp_t)(void *ctx, int what, int port, uint32_t call, int group, char *buf, size_t cap);

/* The owner's side of the Dreamcast Now profile (httpd_on_dcnow; the
 * daemon's is srv/dcnowsvc.h): start a read (user NULL) or a save of user
 * and hash ("" keeps the site's) for box, 0 or -1 while another runs; poll
 * without waiting, DCPROF_RUNNING or the outcome with the name in user. */
typedef struct {
    int  (*start)(void *ctx, const char *box, const char *user, const char *hash, uint32_t now_ms);
    int  (*poll)(void *ctx, char *user, size_t cap, uint32_t now_ms);
    void  *ctx;
} httpd_dcnow_t;
#define HTTPD_DCNOW_WAIT_MS (DCPROF_TIME_MS + 2000u)  /* the most a request is held */

/* Treat as private except the three timeouts, which may be changed after
 * httpd_init(), and stats, which may be read. */
typedef struct httpd {
    cfg_t          *cfg;
    const status_t *status;
    const status_t *status2;        /* port 2, or NULL */
    const status_t *status_fxo;     /* the dial-out modem's calls, or NULL */
    /* GET reports availability. POST supplies the destination shown to the operator. */
    /* Revalidate each chunk. Never keep a pointer into recorder memory. */
    const uint8_t *(*full_audio)(int port, uint32_t number, size_t *len, int *truncated);
    const char *(*recording)(int port, uint32_t number, const char *dest, size_t len, uint32_t now);
    const char     *spec_dir;       /* the calls' start-up pictures, or NULL (httpd_spec_dir) */
    int           (*save)(void *ctx, const cfg_t *newcfg);
    int           (*vpn)(void *ctx, const char *profile, size_t len); void *vpn_ctx;
    int           (*diag)(void *ctx, char *buf, size_t cap); void *diag_ctx;    /* GET /log */
    httpd_ppp_t     ppp; void *ppp_ctx;         /* httpd_on_ppp */
    int           (*ntp)(void *ctx, char *buf, size_t cap);     /* GET /ntp.txt */
    status_bbs_rows bbs; void *bbs_ctx;
    const char *bbs_query; size_t bbs_qlen;     /* of the request being answered */
    const char *query; size_t query_len;        /* the same, for the log of a call */
    void           *save_ctx;
    int             listen_fd;   /* -1 when there is none */
    uint32_t        rx_timeout_ms, tx_timeout_ms, linger_ms;
    httpd_stats_t   stats;
    int             in_call;     /* httpd_in_call() */
    uint64_t      (*clock_us)(void);    /* what the making of an answer is measured with, in microseconds;
                                    a test may set its own after httpd_init() */
    uint64_t        rest_until;  /* clock_us at which the next answer may be made */
    uint32_t        next_turn;   /* the same in now_ms, for httpd_wait() */
    uint32_t        turn_no;     /* of the next to wait */
    struct {                     /* the login sessions */
        char        sid[33];     /* the cookie value */
        int         on;
        uint32_t    seen;        /* now_ms of its last use */
    } sess[HTTPD_SESSIONS];
    char            sid[33];     /* scratch: the cookie value of the login being answered */
    int             restart_asked;  /* POST /restart was accepted: the owner
                                    restarts the box when the answer is out
                                    (httpd_active() == 0) */
    const char   *(*dial)(void *ctx, const char *number, int from); void *dial_ctx;     /* httpd_on_dial */
    uint32_t        hangup_call[2]; /* POST /hangup was accepted: the number of the
                                    call to end on port 1 or 2 (calls_total + 1
                                    of its status), 0 for none; the owner ends
                                    it if it is still that call, and clears it */
    httpd_fw_t      fw;
    httpd_dcnow_t   dcnow;
    httpd_fax_t     fax;
    struct {                     /* client addresses with recent wrong logins */
        uint32_t    addr;        /* IPv4, host order (0: a client of no known address) */
        int         on;
        int         bad;         /* wrong Basic credentials in a row before its first hold */
        uint32_t    hold_ms;     /* the next hold: a second, doubling with each to a minute */
        uint32_t    until;       /* now_ms at which its hold ends */
        uint32_t    last;        /* now_ms of its last wrong login */
    } hold[HTTPD_HOLD_HOSTS];
    httpd_conn_t    conn[HTTPD_MAX_CONN];
} httpd_t;

/* Set up an idle server. cfg and status must outlive it. *cfg is read
 * for every request and is written in one case only: after a save callback
 * (below) has returned 0, the saved config is copied into it. */
void httpd_init(httpd_t *h, cfg_t *cfg, const status_t *status);
/* A second telephone port: its status is at /port2 and /status2.json, and
 * the page at / shows both ports. Must outlive the server. */
void httpd_status2(httpd_t *h, const status_t *status2);
/* The dial-out modem's line (the HT813's FXO): its calls on the page of
 * calls, as "FXO", with their logs at /calls/log?port=3 (STATUS_PORT_FXO). */
void httpd_status_fxo(httpd_t *h, const status_t *fxo);
/* Where the daemon keeps the calls' start-up pictures (srv/callspec.h):
 * GET /calls/spec?port=N&call=M serves dir/N-M.bin, at most HTTPD_SPEC_MAX
 * octets, behind the same login as the logs. Without it every picture is
 * 404. Kept as a pointer. */
#define HTTPD_SPEC_MAX (2u * (14u + 1000u * 64u))
void httpd_spec_dir(httpd_t *h, const char *dir);

/* Register what happens when the settings form is posted with acceptable
 * values. save() gets the complete new config (it has passed
 * cfg_validate) and stores and applies it, typically with cfg_save(). At
 * that moment *cfg of httpd_init() still holds the old config, so the two
 * can be compared. Return 0 for success: the server then copies *newcfg
 * into *cfg, so every view shows the new values, and redirects the browser
 * to the form. Return nonzero if it could not be stored: *cfg stays as it
 * is and the browser is told (500). newcfg points into the server's stack
 * and is gone when save() returns.
 *
 * save() runs inside httpd_poll(). If it blocks (cfg_save does: write,
 * fsync, rename), so does that call; a daemon that cannot afford this
 * during a call can copy *newcfg, return 0 and store it later.
 *
 * Without a callback (the state after httpd_init, or save = NULL) the form
 * is shown but a post is answered 403. */
void httpd_on_save(httpd_t *h, int (*save)(void *ctx, const cfg_t *newcfg), void *ctx);
/* POST /dreamcast/vpn (text/plain, from the form of the Dreamcast page, at
 * most VPN_PROFILE_MAX octets of profile): a profile that passes
 * vpn_profile_check() is handed to keep(), len 0 = the stored one is to be
 * removed; 0 from it is answered with 303 to the page, anything else with
 * 500. A profile that does not pass is 400 with the page and the reason.
 * Login, Host and Origin rules as for the settings; 403 without a keep. */
/* The BBS page's boards (status.h, status_render_bbs); NULL = no list. */
void httpd_on_bbs(httpd_t *h, status_bbs_rows rows, void *ctx);
void httpd_on_vpn(httpd_t *h, int (*keep)(void *ctx, const char *profile, size_t len), void *ctx);
/* The Dreamcast Now profile (dcprof.h), copied; NULL takes it away. GET
 * /dreamcast/now is the page of its form (settings_render_dcnow), the name
 * read from the site; POST there the form, user and email
 * (settings_dcnow_form: only the email's hash goes on; the body is wiped
 * once read). Both have the login, Host and Origin rules of the settings,
 * and are 403 unless Dreamcast Now is on for a port, the box's name is known
 * (settings_dcnow) and the owner's side is registered. The owner is asked
 * to read or save, and the request is held (taking no other state of the
 * server's loop, which goes on) until it has an outcome or
 * HTTPD_DCNOW_WAIT_MS have passed. The page is then 200, with the name, or
 * empty and why; a save that went through is 303 to /dreamcast/now?saved=1,
 * one that did not the page with the reason and the name sent (502, 504 when
 * too slow); 503 while another read or save runs; a form that is not
 * acceptable 400 with the page, and a malformed one 400. HEAD shows the form
 * without asking the site. */
void httpd_on_dcnow(httpd_t *h, const httpd_dcnow_t *d);
/* The received faxes, copied; NULL takes them away (404). All behind the
 * login (401), by address only while no password is set:
 *   GET /fax.json                     the calls in progress and the store
 *   GET /fax/data?id=N&page=P&from=F  a page's coded octets from F on, as many
 *       as an answer holds; X-Fax-End: 1 when the page is complete with them
 *   GET /fax/live?port=P&view=V&from=F  the same of the page coming in, with
 *       what is not sure to be kept yet; 404 when the page began anew
 *   GET /fax/tiff?id=N                the fax as a file; once all of it has
 *       gone out, it counts as downloaded (HTTPD_FAX_DONE)
 *   GET /fax/log?id=N                 how that call went, as text; N 0: the
 *       last call that left no fax
 *   POST /fax/done, /fax/delete, /fax/post  body id=N, the checks of every form:
 *       303 to /fax, or 409
 * The page itself, /fax, is one of the settings pages. */
void httpd_on_fax(httpd_t *h, const httpd_fax_t *f);
/* GET /log: a plain-text diagnostics dump (the daemon's recent log and the
 * kernel's) the owner can read or save and attach to a bug report, so a board
 * that misbehaves need not be opened for a serial console. Behind the same
 * login as the other pages. diag() writes at most cap-1 octets and a NUL into
 * buf and returns the length; without this callback /log says so. */
void httpd_on_diag(httpd_t *h, int (*diag)(void *ctx, char *buf, size_t cap), void *ctx);
/* GET /ppp/status and /ppp/status2, the PPP of line 1 and 2;
 * /ppp/log?port=P&call=N with or without &group=G, the PPP log of a call, and
 * /ppp/log.txt?port=P&call=N, the same as a file. They name users and
 * numbers, so they have /log's guards. Without fn they are not there. */
void httpd_on_ppp(httpd_t *h, httpd_ppp_t fn, void *ctx);
/* GET /ntp.txt: the network time's details as plain text, for the window on
 * the Status page; text() as diag() above, its ctx NULL. With /log's
 * guards. Without it the page is not there. */
void httpd_on_ntp(httpd_t *h, int (*text)(void *ctx, char *buf, size_t cap));

/* Register the Firmware page's helpers (copied; NULL takes them away).
 * Without `text` the page shows the version only; without `take` it offers
 * no forms and the two posts are answered 403. The posts are checked like
 * the settings form (login or Basic credentials, same origin, by address
 * when there is no password, a Content-Length within HTTPD_FW_UPLOAD_MAX
 * or HTTPD_FW_STOCK_MAX, no Transfer-Encoding), then `take` decides. The
 * body is never read into this server: a firmware is megabytes, and the
 * daemon's loop has 10 ms. */
void httpd_on_firmware(httpd_t *h, const httpd_fw_t *fw);

/* Open a non-blocking listening TCP socket on bind_addr:port (address in
 * host byte order) and keep it in h; httpd_poll() then accepts from it.
 * bind_addr 0 (every address) is taken only together with an ifname, so
 * that it means every address of that interface, and refused (EINVAL)
 * otherwise: this server is for the LAN side only.
 * If ifname is not NULL and the platform has SO_BINDTODEVICE, the socket
 * is also tied to that interface, which is what really keeps the dial-in
 * peer out (binding to the LAN address alone does not: Linux accepts a
 * packet for that address from any interface). Returns 0, or -1 with
 * errno set. */
int httpd_listen(httpd_t *h, uint32_t bind_addr, uint16_t port, const char *ifname);

/* Take over an accepted, connected stream socket. The fd is made
 * non-blocking and is owned by the server from here on, also on failure.
 * Returns the slot index, or -1 if the table is full or the fd is unusable
 * (the fd is closed). */
int httpd_adopt(httpd_t *h, int fd, uint32_t now_ms);
/* The same, with the client's IPv4 address (host order) given rather than
 * asked of the socket; wrong logins are held per address. */
int httpd_adopt_from(httpd_t *h, int fd, uint32_t peer, uint32_t now_ms);

/* One step: accept what is waiting, move every connection along as far as
 * it goes without blocking, enforce the deadlines. */
void httpd_poll(httpd_t *h, uint32_t now_ms);
/* When httpd_poll() has something to do: a connection, or a time limit. */
void httpd_wait(const httpd_t *h, wake_t *w);

/* on: a line is off hook, and its audio must not wait for the pages. One
 * answer is then made at a time, and after it comes a rest of
 * HTTPD_REST_TIMES what it took; accepting, receiving and sending go on
 * meanwhile. The answers are made in the order the requests came in, but a
 * Hang up is next at once. The wait does not count in rx_timeout_ms, and a
 * connection for which there is no room waits to be accepted. Off, as after
 * httpd_init(): whatever has come in is answered in the same httpd_poll(). */
void httpd_in_call(httpd_t *h, int on);

/* Number of connections in the table. */
int httpd_active(const httpd_t *h);

/* Close the listening socket and every connection. */
void httpd_close(httpd_t *h);
/* Stop streaming call audio and faxes and release open picture files before flashing. */
void httpd_close_recordings(httpd_t *h);

/* The Dial form of the Calling page: fn calls number, showing the number of
 * line from (1, 2) or the server's own (0), and returns NULL, or why it did
 * not. NULL (the default): POST /calling/dial is 409. */
void httpd_on_dial(httpd_t *h, const char *(*fn)(void *ctx, const char *number, int from), void *ctx);

#endif
