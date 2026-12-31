/* The dial-up server proper, without its operating system: one telephone
 * line, one call at a time.
 *
 *     hook + G.711 from the SLIC  ->  telephony layer (tel/): dial tone,
 *         digits, ringing, busy, drops
 *     once answered               ->  the call (dce/): modem, V.42, PPP
 *     IP packets                  <-> the owner (a TUN device on the box)
 *     configuration (cfg/)        ->  both, taking effect at the next call
 *     status (cfg/status)         <-  both, with a history of calls
 *
 * srv_tick() once per 8 kHz sample is the only clock. Portable C99, integer
 * only, no allocation, no globals. A srv_t is large (the call object is
 * about 370 kB and its start-up picture 128 kB): make it static.
 *
 * A call that has ended is left as it was (s->dce, the picture) until the
 * line next goes off hook, for its log: the daemon reads it in the block
 * the call ended in, and the line is on hook at least 50 ms (tel.c,
 * OFFHOOK_MS) before the next call begins. From then on, until the answer,
 * both are cleared for the next call a little at a time (prep_step in
 * srv.c), so that the answer does not do it all in one sample. */
#ifndef V90D_SRV_H
#define V90D_SRV_H
#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "status.h"
#include "tel.h"
#include "dce.h"
#include "console.h"
#include "saturn.h"
#include "bbs.h"
#include "callspec.h"
#include "diagcap.h"
#include "linerep.h"
#include "faxcall.h"

typedef void (*srv_ip_fn)(void *ctx, const uint8_t *pkt, size_t len);
typedef void (*srv_raw_fn)(void *ctx, const uint8_t *oct, size_t n);
/* a PPP caller is hung up when its network is not up this long after the
 * answer (the modem's training, LCP, the login and IPCP all fit well) */
#define SRV_LOGIN_MAX_S 90
/* srv_link(): a call to the bulletin board number (bbs.h), beside the SATURN_* kinds */
#define SRV_LINK_BBS 16
/* srv_link(): a call to a number of a service ([services], srv/svc.h) */
#define SRV_LINK_SVC 17
/* srv_link(): a call on the Internet number with [services] menu on, still
 * in its terminal menu (term/tmenu.h, srv/termsvc.c); once it goes over to
 * PPP (srv_start_ppp, or Dial-Up Networking found by its first frame) it
 * is an ordinary call (SATURN_NONE) */
#define SRV_LINK_MENU 18
/* PROTOWEB on the keypad with zeros behind (the rule of the board numbers):
 * the old web of Protoweb, as Netstalgia also has it */
#define SRV_PROTOWEB "7768693200"
/* a WebTV / MSN TV box's own numbers (a WebTV port, srv_webtv): 1-800-WEBTV-00;
 * the toll-free number a box with no TellyScript dials (V.34 at most: such
 * a box hangs up above 33.6K); and the TellyScript's number. All three as
 * Netstalgia has them, the WebTV service going to the WebTV server */
#define SRV_WEBTV    "8009328800"
#define SRV_WEBTV_TF "8006138199"
#define SRV_WEBTV_56 "4848201337"
/* srv_link(): a call to the time service (srv/acts.h, srv/actsvc.c) */
#define SRV_LINK_ACTS 19
#define SRV_LINK_L2TP 20
/* srv_link(): a call that a computer on the port answered (srv_set_host) */
#define SRV_LINK_HOST 21
/* the time service's number: NIST's ACTS number, which period time-setting
 * programs and the NTP ACTS driver come set to. Fixed; on every port, with
 * or without a 1 in front, while the box's clock is set (srv_set_clock). */
#define SRV_ACTS "3034944774"
/* dialed against Netstalgia's list of services (the daemon's): 2 = it is
 * one of its numbers, 1 = it begins one, 0 = neither (cfg_svc_number_begins) */
typedef int (*srv_svc_fn)(const char *dialed);

/* samples a joined port holds of the other's before it sends the first: two
 * blocks, so that the two lines' blocks may come in either order */
#define SRV_VOICE 160

typedef struct srv {
    cfg_t      cfg;             /* in force for the current / next call */
    cfg_t      next; int have_next;
    uint8_t    sil;             /* G.711 silence of cfg.law: set by adopt(), sent every idle sample */
    tel_t      tel;
    dce_t      dce;
    status_t   status;
    srv_ip_fn  ip_out; void *ctx;
    ppp_user_t users[CFG_MAX_USERS];
    uint32_t   seed;
    int        echo_delay;
    int        rx_linear, max_tx_code;  /* bench settings: srv_set_rx_linear, srv_set_max_tx_code */
    int        originate;               /* this call's modem is the calling one: srv_ring, srv_set_originate */
    int        bench_orig;              /* bench setting: srv_set_originate */
    /* multilink (srv_set_pair) */
    struct srv *mate;           /* the other port */
    int        line_bit;        /* the port in status_t.ml_lines: 1 or 2 */
    void     (*swap)(void);
    uint8_t    disc[7], disc_n; /* the endpoint discriminator, as in ppp_config_t */
    uint32_t   with_call;       /* the other port's call whose line is or was joined with this one's, 0 = none */
    int        rad_links;       /* how many links the last RADIUS accept in this call allows, 0 = none came */
    /* calls to and between the ports (srv_ring, srv_far_number) */
    char       far_number[TEL_NUMBER_MAX + 1];  /* the other port's number, "" = none */
    int        joined;          /* the call is or will be one with the other port: no modem of ours */
    struct srv *peer;           /* and this is its other end, once both are answered */
    int16_t    voice[4 * SRV_VOICE];    /* what the other end said and we have not sent yet */
    unsigned   voice_n, voice_at;
    /* callback (srv_set_callback) */
    int      (*back_fn)(void *ctx, struct srv *s, const char *user, ppp_callback_t *cb);
    int      (*back_to)(void *ctx, struct srv *s, const char *number);
    void      *back_ctx;
    /* bandwidth allocation (srv_set_bap) */
    void     (*bap_fn)(void *ctx, struct srv *s, const ppp_bap_request_t *q, ppp_bap_answer_t *a);
    void      *bap_ctx;
    int        rad_service;     /* what a RADIUS accept in this call said: Service-Type, */
    char       rad_back[PPP_CB_NUMBER_MAX + 1];     /* Callback-Number, */
    char       rad_back_id[PPP_CB_NUMBER_MAX + 1];  /* and Callback-Id */
    int        link_port; uint32_t link_call;       /* st_call_t's, for this call */
    uint8_t    back_state, back_why, back_line; int back_try; char back_user[STATUS_DIALED_MAX + 1];    /* so are these */
    char       called[TEL_NUMBER_MAX + 1], from[TEL_NUMBER_MAX + 1];    /* the call we placed, for the log */
    int        source, source_line;     /* and who called: st_call_t's */
    void     (*ppp_trace)(void *ctx, int out, uint32_t ms, uint16_t proto,
                          const uint8_t *pkt, size_t pn, size_t len);   /* srv_set_ppp_trace */
    int       *heavy_slot;      /* shared across ports: calls now offering a heavy modulation, x2 or K56flex (NULL = no guard) */
    int        heavy_held;      /* 1 = this call reserved the heavy slot */
    int        profile_v22;  /* exact 1200 bit/s profile on this number */
    int        radius_route, tunnel_call, forward_login;
    int        lent;            /* 1 + the port's own service while this call's number has another (srv_port_service) */
    int        in_call;         /* the call object is running */
    int        episode;         /* the line is off hook and not yet in the history */
    int        hangup_sent;
    st_end_t   ended_here;      /* what ended this call at the telephone: ST_END_OPERATOR, ST_END_LINE_FAULT, or ST_END_NONE */
    st_end_t   last_ended_here; /* the same for the last call that was over, kept until the next one is */
    tel_state  last_tel;
    int        sub;             /* samples into the current second */
    int64_t    rx_pow, rx_pow_last;    /* received power: sum of squares this second, mean of the last */
    uint32_t   clock;           /* UTC seconds, 0 = not set */
    uint32_t   call_start;      /* clock when the line was answered */
    uint32_t   call_s;          /* seconds since the answer */
    int        ppp_up_once;     /* this call's PPP has had its network up (the login deadline is over) */
    uint32_t   ppp_from_s;      /* call_s when its PPP began (after the terminal menu: later than 0) */
    dce_status_t ds;            /* scratch */
    linerep_t  linerep;         /* the line report being taken, and the report */
    st_report_t report;
#ifdef V90M_HAS_V32_START
    struct { uint32_t sample; v90m_v32_start state; } v32_log[16];
    unsigned v32_count, v32_dropped;
#endif
    uint32_t   neg_offered;     /* what the call's modem offered (st_neg_t); 0 = no modem ran */
    callspec_t spec;            /* the call's start-up picture (callspec.h, 128 kB) */
    int        spec_last;       /* the newest call in the history has it (srv_spec) */
    faxcall_t *fax;             /* the port's fax machine (srv_set_fax), NULL = none */
    int        fax_call;        /* the call in progress, or the last one, is its: s->dce has no part in it */
    diagcap_t *rec;             /* the start-up recorder (srv_set_recorder), NULL = none */
    int        rec_now;         /* this call's start-up is being recorded */
    int        rec_call;        /* the recorder's recording is this port's current or last call */
    srv_raw_fn raw_out;         /* service = saturn: octets from the caller's modem */
    int        dc_remote;                 /* CFG_DC_NET or CFG_DC_OTHER for a raw Dreamcast call */
    int        link; uint32_t link_addr;   /* the call in progress there: SATURN_*, whom to call */
    char       link_game[3];                /* matchmaking: the two-character game id */
    console_t  console;         /* service = dreamcast: the packets on their way out */
    srv_svc_fn svc_known;       /* Netstalgia's numbers of services, NULL = none */
    int        protoweb_ok;     /* the box has the archive gateway: SRV_PROTOWEB answers */
    uint8_t    entropy[32]; size_t entropy_n;   /* srv_set_entropy: for the next call's PPP */
    int        host_there;      /* srv_set_host */
    int        host;            /* the call in progress is the computer's: SRV_HOST_* */
    int        host_only;       /* it is to a number of [line] serial_numbers: the box never answers it */
    void     (*host_narrow)(void *ctx, dce_cfg_t *c); void *host_ctx;      /* srv_host_answer's */
    int        protoweb;        /* the call in progress came in on SRV_PROTOWEB */
    int        webtv;           /* the call in progress is a WebTV box's (srv_webtv) */
    /* srv_set_login_check: a login handed to the owner first (RADIUS) */
    int      (*login_fn)(void *ctx, struct srv *s, const ppp_login_t *l);
    void      *login_ctx;
    void     (*mtu_fn)(void *ctx);          /* srv_set_mtu_fn */
    void      *mtu_ctx;
    uint8_t    pkt[PPP_MAX_MRRU];
    /* octets cleared or initialised in the last srv_tick: the call object,
     * the start-up picture (the tests' measure of a sample's work) */
    size_t     work;
    /* the next call made ready while the line waits (prep_step): the
     * octets of s->dce from its start known to be 0, whether the work is
     * under way, and the octets of work saved up at its pace */
    size_t     dce_clean;
    int        prep;
    uint32_t   prep_credit;
} srv_t;

/* ip_out receives the IP packets that arrive from the caller. */
void    srv_init(srv_t *s, const cfg_t *cfg, uint32_t seed, srv_ip_fn ip_out, void *ctx);
/* One sample: the loop state (1 = off hook) and the G.711 codeword from the
 * line in, the codeword for the line out (law as in cfg.law). */
/* the G.711 codeword for silence in the law in force */
uint8_t srv_silence(const srv_t *s);
uint8_t srv_tick(srv_t *s, int offhook, uint8_t rx);
/* The same for a line whose codec receives in 16-bit linear (line.h): rx is
 * the sample on the 16-bit scale of the G.711 tables (mu-law +/-32124, A-law
 * +/-32256 at full scale), the result is still the codeword to send. Tell
 * the server with srv_set_rx_linear() before the call begins. */
uint8_t srv_tick_lin(srv_t *s, int offhook, int16_t rx);
/* n samples, with the same result as srv_tick_lin for each. In data mode,
 * when nothing is due between them, the modem takes up to 8 at once. */
void srv_run_lin(srv_t *s, int offhook, const int16_t *rx, uint8_t *tx, int n);
/* The two ports, for a client that joins both lines with multilink (RFC 1990).
 * mac is the device's hardware address, by which such a client tells that
 * both lines end here; NULL: not known. When the line that the connection
 * began on goes and the other keeps it, swap is called: the owner lets the
 * ports exchange their TUN devices and calls srv_swap_address. */
void    srv_set_pair(srv_t *a, srv_t *b, const uint8_t mac[6], void (*swap)(void));
void    srv_swap_address(srv_t *a, srv_t *b);
/* Ring the port (tel_ring), called and from being the numbers for the log.
 * The modem that answers is called by ours, or its line goes to
 * srv_join. source, source_line: st_call_t's; another line (ST_SRC_LINE) is
 * joined. 1, or 0 when the port is in use. */
int     srv_ring(srv_t *s, const ringout_cfg *r, const char *called, const char *from, int source, int source_line);
/* After each login of a caller, with [ppp] callback, and of a modem we rang:
 * fn as ppp_config_t.callback_cb, to as its callback_to. */
void    srv_set_callback(srv_t *s, int (*fn)(void *ctx, srv_t *s, const char *user, ppp_callback_t *cb),
                         int (*to)(void *ctx, srv_t *s, const char *number), void *ctx);
/* Each request of a multilink client (RFC 2125): fn as ppp_config_t.bap_cb, s
 * the port that the connection began on. */
void    srv_set_bap(srv_t *s, void (*fn)(void *ctx, srv_t *s, const ppp_bap_request_t *q, ppp_bap_answer_t *a), void *ctx);
/* RINGOUT_*: what the line has to do just now, 0 when the port is not rung */
int     srv_line(const srv_t *s);
/* The number that reaches the other port, "" for none. A caller who dials it
 * waits with tel.far TEL_FAR_RINGING; the owner rings the other port and
 * sets tel.far, or joins the two. */
void    srv_far_number(srv_t *s, const char *number);
int     srv_wants_far(const srv_t *s);
/* The caller and the port that has answered hear each other until one of
 * them hangs up. */
void    srv_join(srv_t *caller, srv_t *called);
/* An IP packet for the caller. 0 = queued; PPP_ERR_DOWN (nobody there),
 * PPP_ERR_SIZE, PPP_ERR_FULL (try again later). */
int     srv_send_ip(srv_t *s, const uint8_t *pkt, size_t len);
/* New settings: used from the next call on (at once if the line is idle). */
void    srv_reconfigure(srv_t *s, const cfg_t *cfg);
/* Wall clock for the call history; it then runs on the sample clock. */
void    srv_set_clock(srv_t *s, uint32_t utc_seconds);
/* 1 while the port only waits to be picked up: until then nothing changes
 * with the samples it is given, silence is all it sends, and the owner may
 * leave them out. srv_skipped tells the time that went without samples. */
int     srv_idle(const srv_t *s);
void    srv_skipped(srv_t *s, uint32_t ms);
/* What the line driver knows about itself: samples from handing over a
 * codeword until its echo starts to come back. The default is -1: not
 * known, the V.90 modem measures it in every call (up to 160 ms). */
void    srv_set_echo_delay(srv_t *s, int samples);
/* Bench settings, not in the configuration; both apply from the next call.
 * rx_linear: the line hands over linear samples (srv_tick_lin), so the V.92
 * upstream design need not allow for a G.711 quantiser. max_tx_code: the
 * maximum downstream power INFO0d announces, -0.5 dBm0 less 0.5 dB per step,
 * 1..31; 0 = the configuration's v90_level. */
void    srv_set_rx_linear(srv_t *s, int on);
void    srv_set_max_tx_code(srv_t *s, int code);
/* The start-up recorder (diagcap.h) the port's calls use while its
 * startup_recording switch is on; one may serve every port. NULL (the
 * default): none. Taking it away stops a recording of this port's under
 * way and drops it. */
void    srv_set_recorder(srv_t *s, diagcap_t *r);
/* The fax number ([fax] number) answers, on a port of any service but
 * saturn and webtv, while f (faxcall_init) is set; NULL, the default: no
 * faxes. With less than FAX_ROOM in the store the caller hears busy tone.
 * Change it only while no fax is being received (f->running). Such a call
 * is not in_call: no modem, no srv_link(), no recording and no log. */
void    srv_set_fax(srv_t *s, faxcall_t *f);
/* 1 when the recorder holds a whole recording of this port's last call, the
 * call over (from its end until another call begins one) */
int     srv_recording_done(const srv_t *s);
/* Bench: the box calls. A modem on the port that goes off hook (it was told
 * ATA) is called at once by the library's calling modem (V.34, V.32bis,
 * V.22bis, V.22, V.21 so far), with V.42 as the originator. Takes effect with the next
 * call; the port takes no calls in this mode. */
void    srv_set_originate(srv_t *s, int on);
/* Share a heavy-call arbiter across the ports: *slot counts the calls that
 * currently offer a heavy modulation (x2 or K56flex). A line offers x2 or
 * K56flex only while the count is 0, so at most one heavy call runs at a time
 * (each is about two thirds of the CPU in data mode, so two do not fit). NULL
 * (the default) means no guard: a single-port build or a test offers them
 * whenever the configuration allows. Set once, before the first call. */
void    srv_set_heavy_slot(srv_t *s, int *slot);
/* service = saturn (config.h, saturn.h). raw_out receives, with the ctx of
 * srv_init, what the caller's modem sends. srv_link() tells about the call
 * in progress: SATURN_WAIT, SATURN_CALL with the address dialled in *addr,
 * or SATURN_NONE when there is none (SATURN_MATCH_WAIT / SATURN_MATCH_CALL use srv_link_game); *online is 1 once the modem carries
 * octets, and from then on srv_send_raw() takes octets for it (returns how
 * many it took). srv_hangup() ends the call from our side: the other
 * player never came, or has gone. */
void    srv_set_raw(srv_t *s, srv_raw_fn raw_out);
int     srv_link(const srv_t *s, uint32_t *addr, int *online);
/* matchmaking kinds: the two-character game id (NUL-terminated), or "". */
const char *srv_link_game(const srv_t *s);
size_t  srv_send_raw(srv_t *s, const uint8_t *oct, size_t n);
/* A call in its terminal menu (SRV_LINK_MENU) goes over to PPP on the same
 * connection (dce_start_ppp): from now on it is a PPP call, and its login
 * deadline counts from here. -1 when it is not in the menu. */
int     srv_start_ppp(srv_t *s);
/* 1 while a call that began in octet mode (the menu) has gone over to PPP */
int     srv_in_ppp(const srv_t *s);
/* A call in its terminal menu: whether a PPP frame from the caller still
 * takes it to PPP (dce_ppp_watch). Off while the caller is on a board. */
void    srv_ppp_watch(srv_t *s, int on);
void    srv_hangup(srv_t *s);
/* The owner's Hang up on the web page (status_t.can_hang_up shows the
 * button). srv_can_hangup: 1 while there is a call to end, one not yet
 * answered (dial tone, dialling, ringing tone) or answered with its modem
 * running and not already ending. srv_operator_hangup ends it: an answered
 * call through srv_hangup, whatever its service (training, the terminal
 * menu, PPP, a board, a game, L2TP), an unanswered one at the telephone
 * (tel_end_unanswered). Busy tone follows until on hook, as after any call,
 * and the history line says ST_END_OPERATOR. 1 if it ended one, 0 if there
 * was nothing to end. This port only. */
int     srv_can_hangup(const srv_t *s);
int     srv_operator_hangup(srv_t *s);
/* The line's driver reports a fault: a call on the port ends the same way,
 * with ST_END_LINE_FAULT. A port that is being rung is left to its caller. */
int     srv_line_fault(srv_t *s);
/* The bulletin board number (bbs.h) answers on a port of any service. That
 * call carries octets like a saturn call (srv_set_raw, srv_send_raw,
 * srv_hangup), with error control as [modem] says, and srv_link() reports
 * SRV_LINK_BBS for it; srv_dialed() is what was dialled in the call in
 * progress (which of the numbers). */
const char *srv_dialed(const srv_t *s);
/* A computer on the network has the port as its modem (sersvc.h). While it
 * is there (on = 1), a call to the port's own number is not answered by the
 * box but rings until srv_host_answer(), and then carries octets, with error
 * control as [modem] says (srv_set_raw, srv_send_raw, SRV_LINK_HOST). Calls
 * to the numbers of boards and services, the numbers with a service of
 * their own and all of a saturn port's stay as they are. When it goes while
 * a call rings, the box answers that call itself.
 * With [line] serial_numbers those numbers are the computer's instead, on a
 * port of any service: a call to one rings until srv_host_answer() or the
 * caller's end, whether a computer is there or not, and every other call is
 * the box's.
 * srv_host: SRV_HOST_NONE, _CALLING (srv_host_ringing: 1 during each burst
 * of ringing), or _UP from the answer to the end of the call.
 * srv_host_answer: 0, or -1 when nobody is calling; narrow (may be NULL) is
 * called with ctx and the call's modem settings before it starts, to take from
 * them; one that leaves no modulation ends the call. */
enum { SRV_HOST_NONE = 0, SRV_HOST_CALLING, SRV_HOST_UP };
void    srv_set_host(srv_t *s, int on);
int     srv_host(const srv_t *s);
int     srv_host_ringing(const srv_t *s);
int     srv_host_answer(srv_t *s, void (*narrow)(void *ctx, dce_cfg_t *c), void *ctx);
void    srv_host_hangup(srv_t *s);
/* The port is being rung (srv_ring) for a computer: the call that is answered
 * is its, with the calling modem, as after srv_host_answer. */
void    srv_host_called(srv_t *s, void (*narrow)(void *ctx, dce_cfg_t *c), void *ctx);
/* The numbers of services ([services] in config.h) answer like the bulletin
 * board numbers, on a port of any service, unless the number is the port's
 * own: the call carries octets (srv_set_raw, srv_send_raw, srv_hangup) and
 * srv_link() reports SRV_LINK_SVC. The owner's numbers are in the
 * configuration; Netstalgia's come from the daemon through known (NULL:
 * none), asked only while [services] netstalgia = on. srv_svc_number()
 * says whose a number is: SRV_SVC_OWN, SRV_SVC_LIST, or 0 for none. */
enum { SRV_SVC_OWN = 1, SRV_SVC_LIST = 2 };
void    srv_set_svc_lookup(srv_t *s, srv_svc_fn known);
int     srv_svc_number(const srv_t *s, const char *dialed);
/* What decides where a dialled number goes on a port. srv_dial_of() fills it
 * for port (0 or 1) of c from what the daemon knows now (s: the clock, the
 * proxy, the lists, the fax). srv_dial_tel() gives the telephony layer's
 * question with it (tel_dialed); d and t are used together. srv_dial_where()
 * says where a complete number goes; *own is the owner's entry of
 * SRV_TO_OWN, NULL otherwise. */
typedef struct {
    const cfg_t *cfg;           /* the owner's numbers and the fax number */
    const char  *number;        /* the port's own number, "" = any */
    const char  *other;         /* the other port's */
    const char  *far;           /* the number that rings the other port, "" = none */
    int          serial;        /* the entries of serial_num: the numbers of the port's serial port */
    const char (*serial_num)[CFG_SVC_NUMBER_MAX + 1];
    int          service;       /* CFG_SERVICE_* of the port */
    int          prefixes;      /* *68 and *69 (Dreamcast) */
    int          fax, protoweb, acts;   /* 1 = that number answers on the port */
    srv_svc_fn   listed;        /* Netstalgia's numbers, NULL = none */
} srv_dial_t;
enum { SRV_TO_LINE, SRV_TO_WEBTV, SRV_TO_FAX, SRV_TO_BBS, SRV_TO_OWN, SRV_TO_LIST, SRV_TO_PROTOWEB, SRV_TO_ACTS, SRV_TO_SERIAL,
       SRV_TO_FAR };            /* the other port, which is rung */
void    srv_dial_of(const srv_t *s, const cfg_t *c, int port, srv_dial_t *d);
void    srv_dial_tel(srv_dial_t *d, tel_cfg *t);
int     srv_dial_where(const srv_dial_t *d, const char *dialed, const cfg_service_t **own);
/* 1: a call to the whole number dialed on the port ends in a PPP login that
 * may join the other port's connection (multilink) */
int     srv_takes_login(const srv_t *s, const char *dialed);
/* the port's own number, "" = any */
const char *srv_line_number(const srv_t *s);
/* the entry of serial_num that has the number of SRV_TO_SERIAL */
const char *srv_dial_serial(const srv_dial_t *d, const char *dialed);
/* SRV_PROTOWEB, with or without a 1 in front, on a port whose service is
 * internet or archive, unless it is the port's own number: the dial-up
 * connection as on the port's own number (its PPP login), with the web,
 * FTP and names of the archive (the daemon's archive mode, for that call
 * alone). Only when the daemon says it has the archive gateway (on = 1).
 * srv_protoweb() is 1 while such a call is in progress. */
void    srv_set_protoweb(srv_t *s, int on);/* A WebTV port ([line] service = webtv): every call, whatever number it
 * dialled (the SRV_WEBTV* numbers, with or without a 1, end the dialling at
 * once; any other after the pause), is the box's: the dial-up connection
 * with PAP asked for and any name and password taken (its own built-in
 * login), no encryption and no terminal menu, whatever [ppp] and
 * [services] menu say; on SRV_WEBTV and SRV_WEBTV_TF (the 800 numbers) no
 * V.90, V.92, x2 or K56flex (on SRV_WEBTV_56 the port's own). 1
 * while such a call is in progress (the daemon then sends its WebTV
 * service to the WebTV server, [services] webtv_server). */
int     srv_webtv(const srv_t *s);
/* The port's own service (CFG_SERVICE_*), also while a call to a number
 * with a service of its own ([services], a PPP route) has cfg.service
 * changed for as long as it lasts. */
int     srv_port_service(const srv_t *s);
/* ... and whether that is the Dreamcast's (cfg_dc_live): what the port keeps
 * up between calls (its lease, VPN and game ports) goes by this */
int     srv_port_dc(const srv_t *s);
/* the K56flex line of a call's log, from libv90modem's v90m_k56: what our
 * V.8bis CL offered and what the client chose (a declined client is one
 * that would have run K56flex version 1). "" and 0 when no CL went out (or
 * k is NULL); otherwise the length, the text cut to fit n. */
size_t  srv_k56_text(const v90m_k56 *k, char *buf, size_t n);
/* The V.92 Quick Connect line of a call's log, from libv90modem's v90m_qc:
 * whether the caller asked (its Ucode, LAPM), whether we took it, the
 * ANSpcm level, its TONEq and short Phase 2, or the fall back to V.8.
 * "" and 0 when it did not ask (or q is NULL); otherwise the length, cut
 * to fit n. */
size_t  srv_qc_text(const v90m_qc *q, char *buf, size_t n);
/* The line of a call's log that says how a call that reached data mode
 * ended, from libv90modem's v90m_data_end (0.7.5): which of the modem's
 * checks fired and where (data mode, a part of a rate renegotiation with
 * who began it, how far in, which way data had come back and the rates
 * asked and offered, or a retrain's phase), with the receiver's SNR, level
 * and how long it had been quiet. "" and 0 with no report (the call goes
 * on, its start-up failed, or the modulation does not report; or e is
 * NULL); otherwise the length, cut to fit n. */
size_t  srv_data_end_text(const v90m_data_end *e, char *buf, size_t n);
/* who began a retrain or renegotiation (a V90M_CAUSE_*), as the log says
 * it after "a retrain": " begun by ..." or "" for a cause it does not know */
const char *srv_retrain_whose(int cause);
/* What a decision's log line adds to its figures: the rate it asks for,
 * ours to send under a rule that caps our transmitter (", tx to 28800"),
 * else the one to receive (", rx to 19200"), and how much of an unreadable
 * B1 was wrong (libv90modem 0.10.1: ", B1 48% wrong"). "" and 0 with
 * neither; otherwise the length, cut to fit n. */
size_t      srv_decision_text(const v90m_decision *r, char *buf, size_t n);
/* A stop's modulation on either side of it, where its name says more than
 * the call's (ST_MOD_NONE otherwise): V.32terbo at 16800 or 19200 on a
 * V.32bis call, and a V.32 modem's (dce's conn V90M_CONN_V32) V.32, the
 * other side then V.32bis or V.32. modulation and conn are the call's
 * (dce_status_t). Other stops say nothing on either side. */
void        srv_stop_mods(int modulation, int conn, const dce_stop_t *k, st_mod_t *before, st_mod_t *after);
/* The MTU of a port's tunnel to the kernel: its MRU, less MPPE's 4 octets
 * when the port may encrypt (any login: MS-CHAPv2 lets the caller ask), so
 * an encrypted frame always fits. Every call's TCP MSS is held to it less
 * 40, so no server sends a segment the tunnel would turn away. */
int     srv_tun_mtu(const cfg_t *c);
/* The MTU for the call there is: srv_tun_mtu's, or less when the client's
 * MRU is smaller, less MPPE's 4 octets in the same way. With multilink these
 * 4 fit on top of the port's MRU when the client's MRRU has room for them.
 * The TCP MSS of the call is held to it less 40. srv_tun_mtu's while
 * no call is that far. fn is called when it may have changed: LCP has agreed
 * the MRU or is negotiated again, or the call has ended. */
int     srv_call_mtu(const srv_t *s);
void    srv_set_mtu_fn(srv_t *s, void (*fn)(void *ctx), void *ctx);
/* the packet sizes of a call for its log: each side's MRU, the TCP SYNs
 * clamped to fit (ppp_mss_clamp) and the packets too big for the caller;
 * "" (0) when both took 1500 and nothing was clamped or dropped */
size_t  srv_mtu_note(const ppp_status_t *ps, char *buf, size_t n);
/* The Van Jacobson header compression line of a call's log: each way, the
 * TCP packets sent compressed of all sent with a slot, and the slots; the
 * packets dropped. "" and 0 when it was agreed neither way. */
size_t  srv_vj_text(const ppp_counters_t *k, char *buf, size_t n);
/* For the log of a call: a caller that asked for MPPE encryption on CCP
 * option 18 (its last request) while none was agreed -- Windows ends such a
 * call with error 742. "" and 0 when it asked for none, or MPPE is in use. */
size_t  srv_mppe_note(const ppp_counters_t *k, char *buf, size_t n);
/* For the log of a call: " (weak: MS-CHAPv1 keys)" when its MPPE was keyed
 * from MS-CHAP v1, which gives the same key both ways (RFC 3079), so both
 * directions run the same RC4 keystream; "" otherwise. */
const char *srv_mppe_weak(const ppp_counters_t *k);
/* PPP_COMP_* of one direction (rx: from the caller) as ST_COMP_*, which has
 * MPPC inside MPPE as a value of its own */
int srv_ppp_comp(const ppp_counters_t *k, unsigned alg, int rx);
/* One line of a call's PPP trace (ppp_config_t.trace): the time since PPP
 * started, the direction, the protocol and code by name, the identifier,
 * the length and the octets after the header that were given (cut, with
 * "...", where more were sent). Cut to fit n. */
void    srv_ppp_trace_text(int out, uint32_t ms, uint16_t proto, const uint8_t *pkt,
                           size_t pn, size_t len, char *buf, size_t n);
/* where each call's PPP trace goes (NULL: nowhere); ctx is the srv_t */
typedef void (*srv_ppp_trace_fn)(void *ctx, int out, uint32_t ms, uint16_t proto,
                                 const uint8_t *pkt, size_t pn, size_t len);
void    srv_set_ppp_trace(srv_t *s, srv_ppp_trace_fn fn);
/* Unpredictable octets (the daemon reads them from /dev/urandom) for the
 * next call's PPP: its magic numbers and challenges. Give fresh ones after
 * each call; the server keeps at most 32. */
void    srv_set_entropy(srv_t *s, const uint8_t *b, size_t n);
int     srv_protoweb(const srv_t *s);
/* 1 while a caller has IP up (packets can be sent to it) */
int     srv_ip_up(const srv_t *s);

/* Each PPP login of a call, before the user list (ppp.h, check_cb): fn is
 * shown it (with the ctx given here) and answers PPP_CHECK_PENDING, the
 * verdict to come through srv_login_done with l->serial, or
 * PPP_CHECK_LOCAL, the user list at once. The daemon's RADIUS client
 * (srv/radsvc.h) is fn. Never asked about a WebTV box's login. NULL (the
 * default): the user list alone. Taken at the start of each call. */
typedef int (*srv_login_fn)(void *ctx, srv_t *s, const ppp_login_t *l);
void    srv_set_login_check(srv_t *s, srv_login_fn fn, void *ctx);
/* the verdict on login serial (ppp_auth_done; ignored once that login is
 * no longer waiting: the call ended, or another took its place) */
void    srv_login_done(srv_t *s, uint32_t serial, int verdict, const ppp_login_keys_t *k);
/* the serial of the call's login waiting for srv_login_done, 0 = none */
uint32_t srv_login_pending(const srv_t *s);
/* how the call in progress (or the last one) logged in, ST_LOGIN_*
 * (status.h), from its PPP's counters */
int     srv_login_how(const srv_t *s);


/* The start-up picture (callspec.h) of the newest call in s->status's
 * history: 1 and it in *p, or 0 when that call has none (it was not
 * answered, or no modem ran). Valid until the line next goes off hook. */
int     srv_spec(const srv_t *s, const callspec_t **p);

/* transmit level: dBm0 to the RMS the modem wants (16-bit sample units) */
int     srv_level_rms(int dbm0);
/* a port's further modem switches (cfg_t.opts) as libv90modem's options
 * (V90M_OPT_*, for v90m_cfg.options) */
uint32_t srv_lib_options(const cfg_t *c);

/* For a call's line of history (also the dial-out modem's, dialout.h):
 * the library's modulation bits (V90M_MOD_*) as st_neg_t.offered; a
 * connection (V90M_CONN_*, V.32 and V.32terbo of v90m_get_conn too) as
 * the status page's; how the modem's side of
 * the call ended (DCE_END_*, as the call ended); and the negotiation log
 * of the call d, offered being what its modem offered. */
uint32_t srv_offered_of(unsigned modulations);
st_mod_t srv_mod_of(int conn);
st_end_t srv_end_of(const dce_status_t *d);
void     srv_neg_record(const dce_t *d, uint32_t offered, st_neg_t *h);
/* V.FC's start-up as call d's answering receiver saw it
 * (v90m_get_vfc_start), at the end of the call: valid 0 for any other
 * call. srv_neg_record does it too. */
void     srv_vfc_record(const dce_t *d, st_vfc_start_t *o);
/* (libv90modem 0.8.14) h's decision v92_no_rate (when on the timeline,
 * and the first record's own time, modulation, rates and SNR) and the
 * answerer's last start-up step for a caller without V.8
 * (v90m_get_step), each from call d; srv_neg_record does both too. */
void     srv_no_rate_record(const dce_t *d, st_neg_t *h);
void     srv_step_record(const dce_t *d, st_neg_t *h);
/* (libv90modem 0.8.15) h's retrains (v90m_stats.retrains) and the call's
 * stops of the data (dce_stop_log: the newest STATUS_STOPS, an open one
 * the call ended in last), each from call d; srv_neg_record does it too. */
void     srv_stops_record(const dce_t *d, st_neg_t *h);

#endif
