/* v90d/cfg - what the daemon knows about itself, and two renderers for it.
 *
 * status_t is a plain struct the daemon fills in; nothing here reads the
 * modem. The renderers write an HTML page (nothing from elsewhere, the
 * box's one script only, refreshes itself every 5 s with a meta tag, the
 * menu of page.h) and a JSON object
 * into a caller buffer. They never write past the buffer, always NUL
 * terminate (when cap > 0) and return the length without the NUL, or -1 if
 * the buffer is too small. STATUS_HTML_MAX and STATUS_JSON_MAX are large
 * enough for any struct content.
 *
 * Output is pure ASCII whatever the struct holds. Strings that come from
 * outside (the peer name, the dialed digits) are escaped for the format: in HTML the five
 * special characters become entities and octets outside printable ASCII are
 * shown as \xHH; in JSON they become \" \\ or \u00HH. Enum fields with
 * values outside their range are shown as "unknown". */
#ifndef V90D_CFG_STATUS_H
#define V90D_CFG_STATUS_H

#include <stddef.h>
#include <stdint.h>
#include "config.h"
#include "sbuf.h"

#define STATUS_NAME_MAX   63
#define STATUS_MAX_CALLS  20
#define STATUS_HISTORY    20     /* calls on the page of both ports together */
#define STATUS_DIALED_MAX 20
#define STATUS_HTML_MAX   20480
#define STATUS_JSON_MAX   24576

typedef enum {
    ST_LINE_IDLE = 0,
    ST_LINE_RINGING,    /* the number is complete: the caller hears the ringing tone, or is about to */
    ST_LINE_TRAINING, ST_LINE_CONNECTED,
    ST_LINE_HANGUP,
    ST_LINE_RUNG,       /* appended: the box rings the port */
    ST_LINE_JOINED,     /* appended: joined to the other port, no modem of ours */
    ST_LINE_DIALTONE,   /* appended: off hook, before the first digit */
    ST_LINE_DIALLING,
    ST_LINE_BUSY,       /* busy tone */
    ST_LINE_WRONG,      /* the number leads nowhere */
    ST_LINE_NO_NUMBER   /* off hook too long without a whole number */
} st_line_t;

typedef enum {
    ST_MOD_NONE = 0, ST_MOD_V90, ST_MOD_V34, ST_MOD_V32BIS, ST_MOD_V22BIS,
    ST_MOD_V22, ST_MOD_V21,
    ST_MOD_V92,         /* appended: the values above stay as they were */
    ST_MOD_BELL103, ST_MOD_BELL212A,
    ST_MOD_X2,          /* appended: x2 (U.S. Robotics' 56k of 1997) */
    ST_MOD_K56FLEX,     /* appended: K56flex (the 1996 56k, experimental) */
    ST_MOD_V23,         /* appended: V.23 (1200 / 75) */
    ST_MOD_HST,         /* appended: U.S. Robotics HST */
    ST_MOD_VFC,         /* appended: V.FC (Rockwell's V.Fast Class, experimental) */
    ST_MOD_V32TERBO,    /* appended: V.32terbo, V.32bis with 16800 and 19200 (offered as
                         * a modulation of its own; libv90modem 0.8.14 names a call on it) */
    ST_MOD_V32,         /* appended (libv90modem 0.8.14): V.32, a caller whose rate signal
                         * is V.32's (4800, 9600). Never offered: V.32bis answers it */
    ST_MOD_FAX          /* appended: a fax call (srv/faxcall.h), V.27ter, V.29 or V.17 */
} st_mod_t;
#define ST_MOD_COUNT (ST_MOD_FAX + 1)

typedef enum {
    ST_V42_OFF = 0,     /* no error control */
    ST_V42_DETECT,      /* detection phase running */
    ST_V42_LAPM,        /* LAPM established */
    ST_V42_ASYNC,       /* start-stop fallback */
    ST_V42_MNP
} st_v42_t;

typedef struct {
    st_v42_t protocol;
    enum { ST_MODEM_NONE, ST_MODEM_V42BIS, ST_MODEM_V44, ST_MODEM_MNP5 } algorithm;
    unsigned dict_tx, dict_rx, max_string;
    uint32_t retransmits, rate_changes;
} st_link_t;

/* PPP compression/encryption (CCP) in one direction; the values of PPP_COMP_* */
typedef enum { ST_COMP_NONE = 0, ST_COMP_DEFLATE, ST_COMP_MPPC, ST_COMP_MPPE = 4,
               ST_COMP_MPPC_MPPE /* compressed, then encrypted */ } st_comp_t;

typedef enum {
    ST_PPP_DEAD = 0, ST_PPP_ESTABLISH, ST_PPP_AUTHENTICATE, ST_PPP_NETWORK,
    ST_PPP_RUNNING, ST_PPP_TERMINATE
} st_ppp_t;

typedef enum {
    ST_END_NONE = 0,        /* unknown or still up */
    ST_END_CALLER_HANGUP,   /* on-hook seen */
    ST_END_CARRIER_LOST,
    ST_END_TRAIN_FAILED,    /* never reached data mode */
    ST_END_AUTH_FAILED,
    ST_END_PPP_CLOSED,      /* peer sent Terminate-Request */
    ST_END_ECHO_TIMEOUT,
    ST_END_LOCAL,           /* daemon shut down or cleared the call */
    ST_END_ERROR,
    ST_END_RETRAIN_FAILED,  /* a retrain or rate renegotiation could not complete */
    ST_END_OPERATOR,        /* appended: hung up from the web page (POST /hangup) */
    ST_END_ENCRYPTION,      /* appended: encryption was required and not agreed */
    ST_END_LINE_FAULT       /* appended: the line's driver reported a fault */
} st_end_t;

/* How a call ended at the telephone level, before or apart from what the
 * modem and PPP made of it (that is st_end_t). */
typedef enum {
    ST_TEL_ANSWERED = 0,    /* we answered; st_end_t tells the rest */
    ST_TEL_BUSY,            /* played the busy signal (busy_chance) */
    ST_TEL_WRONG_NUMBER,    /* dialed something else than the number */
    ST_TEL_ABANDONED,       /* caller hung up before we answered */
    ST_TEL_DROPPED,         /* simulated line drop (drop_mean) */
    ST_TEL_SESSION_LIMIT,   /* session_limit reached */
    ST_TEL_IDLE,            /* idle_timeout reached */
    ST_TEL_DIALED,          /* the dial-out modem dialed and its modem ran (outgoing) */
    ST_TEL_OPERATOR,        /* appended: hung up from the web page before we answered
                               (dial tone, dialling, ringing tone); its end is ST_END_OPERATOR */
    ST_TEL_NO_ANSWER,       /* appended: the box rang the port and nobody answered */
    ST_TEL_JOINED           /* appended: joined to the other port */
} st_tel_t;

/* How the modem's start-up of an answered call went: the negotiation log.
 * The names are libv90modem's own (static strings, NULL = not known). */
#define STATUS_NEG_EVENTS 16
/* why the start-up is on a modulation (libv90modem's v90m_basis) */
enum { ST_BASIS_NONE = 0, ST_BASIS_TRYING, ST_BASIS_HEARD, ST_BASIS_V8, ST_BASIS_QC };
/* V.8's modulation modes, bit n for item n of Table 4/V.8, and its PCM
 * modem availability (libv90modem's V90M_V8_*) */
#define ST_V8_V34     0x0002u
#define ST_V8_V34HD   0x0004u
#define ST_V8_V32     0x0008u
#define ST_V8_V22     0x0010u
#define ST_V8_V17     0x0020u
#define ST_V8_V29     0x0040u
#define ST_V8_V27TER  0x0080u
#define ST_V8_V26TER  0x0100u
#define ST_V8_V26BIS  0x0200u
#define ST_V8_V23     0x0400u
#define ST_V8_V23HD   0x0800u
#define ST_V8_V21     0x1000u
#define ST_V8_PCM_ANALOG  1u
#define ST_V8_PCM_DIGITAL 2u
#define ST_V8_PCM_V91     4u
typedef struct {
    uint32_t    at_ms;          /* since the answer */
    const char *stage;          /* the furthest stage reached */
    const char *modulation;     /* chosen */
    int         used_v8;
    const char *trying;         /* the modulation the start-up is on */
    int         basis;          /* why: ST_BASIS_* */
} st_neg_event_t;
/* V.FC's start-up as our answering receiver saw it (libv90modem's
 * v90m_vfc_start, 0.8.11 to 0.8.20): kept with a V.FC call's log. Symbols are our
 * receiver's, 0 the caller's first 2-point symbol (a Courier switches at
 * 8191, a WebTV at 7936). */
typedef struct {
    int         valid;          /* 1: the caller's 800 Hz was heard (a V.FC start-up) */
    const char *error;          /* the start-up's failure by name ("VFCA_ERR_NO_E"), NULL none;
                                   (0.8.12) none once data mode was reached: how a connected
                                   call ended is its end reason's */
    int         rx_sw;          /* the caller's ones -> zeros switch heard; -1 none */
    int         r_far, r_ours;  /* the caller's R as heard, ours as sent (16 bits); 0 none */
    int         line_db10;      /* the start-up's estimate of the line, 0.1 dB; -1 none */
    int         known_bad;      /* the caller's known symbols decided wrong (a lock check) */
    int         t1_sw;          /* our training 1's switch at the caller's symbol; 0 none yet */
    int         webtv;          /* 1: the caller's frames carried a WebTV's mark (cx) */
    int         c0_webtv;       /* 1: its C0 is the WebTV's */
    uint32_t    c0, cx;         /* its C0 and the mark, bits 15-39; 0 none */
    uint64_t    win;            /* the last 64 bits decoded, the newest in bit 63 */
    int         win_bits;       /* how many of them are valid (the newest), 0..64 */
    /* (0.8.12) the caller's S over our echo, and its E: for a WebTV that
     * trains after us and sends its E late. Read only from a library that
     * fills them (by its size); none otherwise */
    int         s_ms;           /* its S heard, ms from our training 1's first sample; -1 none */
    int         s_dbm10;        /* the loudest 5 ms our S watch measured after our switch,
                                   0.1 dBm0; ST_VFC_NO_DB none */
    int         res_dbm10;      /* our echo's residue late in our training 1, 0.1 dBm0;
                                   ST_VFC_NO_DB none */
    int         e_after_sw;     /* its E heard, symbols after its switch; -1 none */
    /* (0.8.13) with the WebTV adaptations on: a caller that trains after us,
     * a lock dropped and listened for again, the caller's message records.
     * have_rec 0: the library did not fill them (by its size), all none */
    int         have_rec;
    int         s_late;         /* 1: its S heard in our silence, after our zeros */
    int         s_drops;        /* locks on its training dropped */
    int         drop_bad;       /* the last dropped lock's known_bad; 0 none */
    int         n_rec;          /* records of its sequence 2's message read, 0..6 */
    uint32_t    rec[6];         /* each tag << 20 | value as sent */
    /* (0.8.16) the caller's clock, measured as our sequence 2 began (r_ours
     * set): a Courier's within some 100 ppm of ours, a Rockwell's (D-Modem)
     * about 1855 ppm longer. have_clock 0: the library did not fill them
     * (by its size), all none */
    int         have_clock;
    int         clock_ppm;      /* its symbols against ours, ppm, positive: its longer */
    int         rockwell;       /* 1: taken for a Rockwell's, our sequence 2 and data at it */
    int         have_repeat;    /* library provided both WebTV fields */
    int         post_ones;      /* consecutive ones after the sixth record, at most 4096 */
    int         r_repeated;     /* repeated rate delimiter during start-up */
} st_vfc_start_t;
#define ST_VFC_NO_DB    (-999)  /* a level of st_vfc_start_t not measured */
/* the clock_ppm libv90modem takes for a Rockwell's (its VFC_RW_PPM_MIN/MAX,
 * 0.8.16): a caller in it not taken for one had the WebTV adaptations off */
#define ST_VFC_RW_PPM_MIN 1000
#define ST_VFC_RW_PPM_MAX 2700
/* A stop of the data in a call, after data first moved: a retrain or a
 * rate renegotiation (dce's dce_stop_t, for the call's log). Times on the
 * timeline's clock (ms since the answer); rates in bit/s. */
#define STATUS_STOPS 4
typedef struct {
    uint32_t    at_ms;          /* the data stopped */
    uint32_t    dur_ms;         /* for how long; open: until the call ended */
    int32_t     since_ip_ms;    /* after PPP's IP came up; -1 it was not up */
    const char *cause;          /* who began it, libv90modem's name ("far", "ours",
                                   "rx_errors", ...; v90m_cause_name), NULL not known */
    const char *whose;          /* the same for people (" begun by the caller"), "" none */
    uint16_t    tx_before, rx_before, tx_after, rx_after;
    uint8_t     retrain;        /* 1 a retrain, 0 a rate renegotiation */
    uint8_t     open;           /* 1: data never moved again: the call ended in it */
    uint8_t     mod_before, mod_after;  /* ST_MOD_V32, _V32BIS or _V32TERBO named
                                   on a V.32 family stop where it says something
                                   (V.32terbo's rates, a V.32 modem), else ST_MOD_NONE */
} st_stop_t;
typedef struct {
    int         valid;          /* 0 = no modem ran for this call */
    uint32_t    offered;        /* what we offered: bit (1u << ST_MOD_x) each */
    int         used_v8;
    int         data_reached;
    const char *stage, *modulation, *error;
    const char *trying;         /* as in the events, the last one */
    int         basis;
    int         quick_connect;  /* V.92 Quick Connect stood in V.8's place: no menus */
    int         far_menu;       /* the caller's V.8 menu came: the next four */
    uint32_t    cm_modes, cm_pcm, jm_modes, jm_pcm;    /* ST_V8_*, ST_V8_PCM_* */
    unsigned    n_events, dropped;
    st_neg_event_t events[STATUS_NEG_EVENTS];
    st_vfc_start_t vfc;         /* V.FC answering's start-up; valid 0 in any other call */
    /* (libv90modem 0.8.12) V.92's answerer gave PCM upstream up, no rate the
     * caller's Ja enables fitting its design: a retrain to V.90 (decision
     * v92_no_rate). n 0: none this call; at_ms on the timeline's clock */
    struct {
        unsigned    n;
        uint32_t    at_ms;
        const char *action;
        /* (libv90modem 0.8.14) the first record's own figures: made in the
         * call's first start-up, its ms is the call's from its first sample,
         * the modulation V.92, tx_bps the downstream rate the caller chose
         * (0 before it), rx_bps 0, snr_db10 the PCM upstream training's;
         * made later, the data mode's. Before 0.8.14 a start-up's record
         * had 0, none, 0/0 and no SNR */
        uint32_t    ms;
        const char *modulation; /* its modulation named exactly (v90m_conn_name), NULL none */
        int         tx_bps, rx_bps;
        int         snr_db10;   /* 0.1 dB; ST_NO_FIGURE not measured */
    } no_rate;
    /* (libv90modem 0.8.14, v90m_get_step) answering a caller without V.8:
     * the start-up step our modem began last (HST, V.22bis, Bell 212A, V.21,
     * Bell 103, V.23, V.32bis, V.FC; v90m_conn_name) and when, ms after our
     * answer tone began; and when the tone began, ms into the call by the
     * modem's clock. name NULL: no step (V.8, calling, or before the first) */
    struct { const char *name; int ms; int ans_ms; } step;
    /* (libv90modem 0.8.15, whose V.FC answerer answers a caller's retrain)
     * retrains begun in the call (v90m_stats.retrains), either role, every
     * modulation that has them */
    unsigned    retrains;
    st_link_t   link;
    /* the call's stops of the data after it first moved, oldest first: the
     * newest STATUS_STOPS of n_stops (the system log's "data stopped"
     * lines, kept with the call) */
    unsigned    n_stops, kept_stops;
    st_stop_t   stops[STATUS_STOPS];
} st_neg_t;
#define ST_NO_FIGURE    (-32768)    /* a figure not measured (libv90modem's V90M_NA) */

/* ---- the line report of a call (report.h writes it) -------------------------
 * down is towards the caller (what we send), up what we receive. A figure the
 * call does not have is ST_NO_FIGURE. */

/* the V.34 coding of one direction */
typedef struct {
    int32_t carrier_x10;        /* 0.1 Hz */
    int16_t trellis;            /* states of the trellis code */
    int16_t nonlinear;          /* 1 on */
    int16_t shaping;            /* 1 expanded, 0 minimum */
    int16_t precoding;          /* 1 on */
    int16_t preemph;            /* filter index, 0 to 10 */
} st_coding_t;
#define ST_TONES 25             /* the line probing's: tone k at 150 (k + 1) Hz */
/* the link at one moment */
typedef struct {
    uint32_t    down_bps, up_bps;
    int16_t     down_sym, up_sym;       /* symbols a second, 0 none */
    st_coding_t down, up;
    int16_t     pwr_red;        /* the reduction of our power the far end asked, dB */
    int16_t     level_x10;      /* received, 0.1 dBm0 */
    int16_t     snr_x10;        /* 0.1 dB */
    int16_t     rtd_ms;
    int16_t     near_x10, far_x10;      /* echo loss, 0.1 dB */
    int16_t     carrier_off_x100;       /* 0.01 Hz */
    int32_t     clock_x10;      /* the far end's symbol clock against ours, 0.1 ppm */
    int16_t     tone_x10[ST_TONES];     /* received level of each probing tone, 0.1 dBm0 */
} st_snap_t;
/* a value taken once a second */
typedef struct { int16_t min, max; int32_t sum; uint32_t n; } st_range_t;
enum { ST_SHIFT_UP = 0, ST_SHIFT_DOWN, ST_SHIFT_SAME, ST_SHIFT_KINDS };
#define ST_REMOTE_ID_MAX 64     /* octets of it kept */
/* a signal's levels (libv90modem's v90m_levels_t): 64 bands of 62.5 Hz from
 * 0 Hz, each 2 (dBm0 + 100) */
#define ST_BANDS 64
typedef struct {
    int         valid;          /* 1: data has moved in this call */
    int         complete;       /* 1: first is complete */
    int         steady;         /* 1: the latest second was one of undisturbed data */
    int         tx_level;       /* the setting that holds for this call, dBm0 */
    int         tx_most;        /* 1: tx_level is the highest power of a V.90 or V.92 downstream */
    st_snap_t   first, last;    /* at connect; the latest while data moved */
    int16_t     tone_snr_x10[ST_TONES];     /* of last's probing, 0.1 dB */
    st_range_t  level, snr;     /* since connect, the last seconds of a call left out */
    uint32_t    down_min, down_max, up_min, up_max;     /* bit/s */
    /* changes of speed without a retrain, by who began them, and those of
     * ours that did not complete; retrains begun by us and by the far end */
    uint32_t    shift_ours[ST_SHIFT_KINDS], shift_far[ST_SHIFT_KINDS], shift_unfinished;
    uint32_t    retrain_ours, retrain_far;
    /* error control: blocks (I frames), and compression in octets */
    st_v42_t    protocol;
    uint16_t    block_tx, block_rx, window_tx, window_rx;
    uint32_t    blocks_tx, blocks_again, blocks_rx, blocks_dropped;
    uint32_t    rej_tx, rej_rx, timeouts;
    int         compressed;
    uint32_t    comp_in, comp_out, decomp_in, decomp_out;
    /* the manufacturer ID of the far end's V.42 XID: its whole length, and
     * the octets as received, not to be trusted */
    int         id_len;
    uint8_t     id[ST_REMOTE_ID_MAX];
    /* the spectrum in data mode, levels as in st_live_t: the received signal's
     * least, greatest and average and its last, and the last of the sent one;
     * the last seconds of a call are left out */
    int         have_bands;
    uint8_t     rx_lo[ST_BANDS], rx_hi[ST_BANDS], rx_avg[ST_BANDS], rx_last[ST_BANDS], tx_last[ST_BANDS];
} st_report_t;
/* the average of a value with n above 0, rounded */
int status_average(const st_range_t *v);
/* the levels of the signals now, measured once a second in data mode */
typedef struct { uint8_t have_rx, have_tx, rx[ST_BANDS], tx[ST_BANDS]; } st_live_t;

/* Who dialed a call to a line: a telephone or modem on a line, the computer
 * on a line's serial port, the server itself, or the server for a callback */
enum { ST_SRC_NONE = 0, ST_SRC_LINE, ST_SRC_SERIAL, ST_SRC_SERVER, ST_SRC_CALLBACK, ST_SRC_BAP, ST_SRC_COUNT };

typedef struct {
    uint32_t number;        /* set by status_add_call: 1, 2, ... since start-up */
    uint32_t start_time;    /* UTC seconds since 1970, 0 = clock not set */
    uint32_t duration_s;
    uint32_t down_bps;
    uint32_t up_bps;
    st_mod_t modulation;
    st_end_t end;
    char     dialed[STATUS_DIALED_MAX + 1];  /* digits the caller dialed, ""
                               = not known; the renderers stop at NUL or at
                               21 octets */
    int      tel_result;    /* ST_TEL_* */
    char     from[STATUS_DIALED_MAX + 1];   /* outgoing on a phone port: the
                               caller's number it was sent, "" = none */
    int      outgoing;      /* a call of ours to a phone port, or the
                               dial-out modem's (the FXO line): there we
                               called, so the CM was ours and the JM the far
                               end's, and down is what came from the far end */
    int      link_port;     /* callback: the port (1, 2) and number of the other
                               of the two calls, 0 = none */
    uint32_t link_call;
    int      ml_line;       /* multilink: the other line of the connection (1, 2), 0 = none */
    uint8_t  back_state;    /* what callback had to do with it, 0 = nothing. It
                               ended because of one: ST_BACK_AGREED, _GIVEN_UP
                               (agreed, and it came to nothing), _REFUSED or
                               _FAILED. It went on without: ST_BACK_UNUSED */
    uint8_t  back_why;      /* and why: ST_WHY_* */
    uint8_t  back_line;     /* and on line 1 or 2 */
    char     back_user[STATUS_DIALED_MAX + 1];  /* the user called back, or
                               refused that; "" = none */
    int      back_try;      /* and which try it is, 1 to 3; 0 = not a callback */
    int      source;        /* ST_SRC_*: who dialed; ST_SRC_NONE is the
                               telephone or modem on the line itself */
    int      source_line;   /* ST_SRC_LINE, ST_SRC_SERIAL: its line, 1 or 2;
                               ST_SRC_SERVER: the line whose number was shown,
                               0 = the server's own */
    int      login;         /* how its PPP login went: ST_LOGIN_* */
    uint32_t fax;           /* the received fax it left (GET /fax/log?id=), 0 = none */
    st_neg_t neg;
    st_report_t report;
} st_call_t;

/* How a call's PPP login went, and who decided ([radius], srv/radius.h):
 * the local user list alone, or the RADIUS server first and the list after
 * a reject or no answer. status_login_text() says it in words. */
enum { ST_LOGIN_NONE = 0, ST_LOGIN_LOCAL_OK, ST_LOGIN_LOCAL_BAD, ST_LOGIN_RADIUS_OK,
       ST_LOGIN_REJECT_LOCAL_OK, ST_LOGIN_REJECT_LOCAL_BAD,
       ST_LOGIN_SILENT_LOCAL_OK, ST_LOGIN_SILENT_LOCAL_BAD, ST_LOGIN_COUNT };
const char *status_login_text(int login);

/* the port as a modem on a serial port ([line] serial_port; srv/sersvc.h) */
enum { ST_SER_OFF = 0, ST_SER_CLOSED, ST_SER_LISTENING, ST_SER_CONNECTED };  /* CLOSED: the port could not be opened */
typedef struct {
    int       state;            /* ST_SER_* */
    int       tcp_port;
    cfg_net_t allow[CFG_NETS_MAX];          /* the IPs allowed; none = the box's own network */
    uint32_t  host;             /* the computer's address; it and the rest while CONNECTED */
    uint32_t  since_s;          /* how long it has been there */
    uint32_t  baud;             /* as the computer set them (RFC 2217); no effect on the line */
    int       data_bits, parity, stop;      /* parity 1..5 = N O E M S; stop 1, 2, 3 = 1.5 */
    int       dtr, rts, dcd;
    int       ri;               /* from the first ring to the answer or the caller's end, pauses included */
    int       mode;             /* 0 commands, 1 answering, 2 online: data, 3 online: commands, 4 hanging up, 5 calling */
    uint64_t  from_host, to_host;           /* octets of this connection */
} st_serial_t;

/* the line's part in a call to a line's own number (srv/callsvc.h) */
enum { ST_DIAL_NONE = 0, ST_DIAL_CALLS, ST_DIAL_CALLED };
typedef struct status status_t;
typedef struct {
    int       role;             /* ST_DIAL_*; the rest is valid with the other two */
    int       source, source_line;          /* as in st_call_t */
    const status_t *called;     /* ST_DIAL_CALLS: the line that is called */
    char      number[STATUS_DIALED_MAX + 1];    /* what was dialed */
    char      from[STATUS_DIALED_MAX + 1];      /* the number of the source, "" = none */
} st_dial_t;

/* IPv4 addresses in host byte order, 0 = none. */
struct status {
    uint32_t  uptime_s;
    /* line and modem */
    st_line_t line;
    /* the call on the line can be ended from the web page now (srv.h,
     * srv_can_hangup): not yet answered, or answered with its modem
     * running and not already ending. It is the call status_add_call will
     * number calls_total + 1 */
    int       can_hang_up;
    st_mod_t  modulation;
    uint32_t  down_bps;
    uint32_t  up_bps;
    uint32_t  rtd_ms;           /* round-trip delay */
    int32_t   rx_level_x10;     /* receive level, tenths of dBm0 */
    int32_t   snr_x10;          /* receive SNR, tenths of dB */
    /* (libv90modem 0.8.14) while it trains, answering a caller without V.8:
     * the start-up step the modem is on (ST_MOD_*: HST, V.22bis, Bell 212A,
     * V.21, Bell 103, V.23, V.32bis, V.FC) and when it began, ms after our
     * answer tone began. ST_MOD_NONE: none (V.8, calling, connected, idle) */
    st_mod_t  step;
    int32_t   step_ms;
    /* (libv90modem 0.8.15) connected: the modem retrains now (a V.FC
     * caller's retrain answered too, some 0.12 s: read once a second, the
     * page catches few of them), and the retrains begun in this call */
    int       retraining;
    uint32_t  retrains;
    st_report_t report;         /* of the call in progress; valid 0 without one */
    st_live_t live;             /* only in data mode */
#define ST_RATINGS 10
    uint8_t   rating[ST_RATINGS];   /* the call's values, good, fair or poor (rating.h) */
    /* error control */
    st_link_t link;
    st_v42_t  v42;
    int       compression;      /* modem compression active */
    int       service;          /* the port's service, 0 internet, 1 archive, 2 dreamcast, 3 saturn, 4 webtv (the setting) */
    int       v92;              /* V.92 is allowed on this port (the setting, not a measurement) */
    int       startup_rec;      /* the port's calls' start-ups are recorded for diagnosis
                                   ([modem] startup_recording; srv/diagcap.h) */
    /* PPP */
    st_ppp_t  ppp;
    char      peer_name[STATUS_NAME_MAX + 1];  /* as the peer sent it; the
                                    renderers stop at NUL or at 64 octets */
    uint32_t  peer_ip;
    uint32_t  local_ip;
    int       ppp_compression;  /* PPP compression is allowed (the setting, not a measurement) */
    int       ppp_encryption;   /* MPPE is given to a caller that asks (the port's login offers MS-CHAPv2) */
    int       ppp_comp_tx, ppp_comp_rx;     /* ST_COMP_*: agreed towards / from the caller */
    int       ppp_mppe_bits;    /* MPPE key length agreed in this call: 40, 56 or 128 (0: unknown) */
    int       ppp_mppe_weak;    /* that MPPE was keyed from MS-CHAP v1: the same key both
                                   ways (RFC 3079), so weak */
    uint64_t  comp_tx_in, comp_tx_out;      /* this call: octets of IP given to the compressor,
                                               and what went out for them */
    uint64_t  comp_rx_in, comp_rx_out;      /* octets that arrived compressed, and the IP in them */
    st_serial_t serial;
    /* multilink: the lines (bit 0 line 1, bit 1 line 2) of a connection that
     * has or had both, and their speed together; 0 lines: no such connection */
    int       ml_lines;
    uint32_t  ml_down_bps, ml_up_bps;
    int       ml_wait;          /* the line waits for the second modem of the other line's client */
    st_dial_t dial;
    /* counters, since start-up */
    uint64_t  rx_octets, tx_octets;
    uint64_t  rx_packets, tx_packets;
    uint64_t  rx_errors, tx_errors;
    /* call history: ring of the last STATUS_MAX_CALLS finished calls */
    uint32_t  calls_total;
    unsigned  n_calls;          /* valid entries, <= STATUS_MAX_CALLS */
    unsigned  call_next;        /* slot the next call goes to */
    st_call_t calls[STATUS_MAX_CALLS];
};

/* all zero: idle line, no history */
void status_init(status_t *s);

/* The callback of a client on line 1 or 2, always to that line. The states up
 * to ST_BACK_UP are passed in this order. */
enum { ST_BACK_NONE = 0,
       ST_BACK_AGREED,          /* the first call has not ended yet */
       ST_BACK_WAITING,         /* until in_s has passed and the line is free */
       ST_BACK_CALLING,         /* the line rings */
       ST_BACK_LOGIN,           /* picked up, the login is not through yet */
       ST_BACK_UP,
       ST_BACK_DONE,            /* it was up and has ended */
       ST_BACK_UNUSED,          /* the client goes on without it */
       ST_BACK_REFUSED, ST_BACK_GIVEN_UP, ST_BACK_FAILED,       /* for why; failed: after the pick-up */
       ST_BACK_COUNT };
enum { ST_WHY_NONE = 0,
       ST_WHY_NOT_ASKED, ST_WHY_DECLINED,
       ST_WHY_CALLING_OFF, ST_WHY_NO_RING, ST_WHY_FAULT, ST_WHY_SATURN,
       ST_WHY_USER, ST_WHY_LINE,                /* one is under way for the user, on the line */
       ST_WHY_MANY, ST_WHY_NUMBER, ST_WHY_CLIENT,
       ST_WHY_BUSY, ST_WHY_NO_ANSWER, ST_WHY_STAYED, ST_WHY_TURNED_OFF, ST_WHY_CANCELLED, ST_WHY_ENDED_HERE,
       ST_WHY_OTHER_USER, ST_WHY_LOGIN, ST_WHY_NO_MODEM, ST_WHY_NO_PPP, ST_WHY_COUNT };
enum { ST_BACKSRC_LINE = 0, ST_BACKSRC_RADIUS, ST_BACKSRC_CLIENT };
typedef struct {
    int      state, why;        /* ST_BACK_*, ST_WHY_*: of the last try, or of the end */
    int      line;              /* 1 or 2 */
    int      source;            /* ST_BACKSRC_*: who gave number */
    int      is_id;             /* number is a RADIUS Callback-Id */
    int      required;          /* 0: optional, 1: for the user by the settings, 2: by RADIUS */
    int      asked;             /* the callback operation the client asked for (RFC 1570) plus 1, 0 = none */
    int      tries;             /* begun */
    uint32_t in_s;              /* to the next try */
    uint32_t for_s;             /* since the state began */
    uint32_t at_utc;            /* when it began, 0 = clock not set */
    uint32_t first, second;     /* the two calls in the line's history */
    char     user[64], number[41];      /* any octets; number "": none was given */
    char     line_number[16];   /* the line's own, "" none */
} st_back_t;
#define ST_BACK_TRIES 3
/* "Calling back NAME at NUMBER on line 2": what v is at. how: a page escapes
 * for HTML; brief leaves the reason out; ended begins with a small letter;
 * a log does too, puts the name in quotes and is not escaped. */
enum { ST_WORDS_PAGE = 0, ST_WORDS_BRIEF, ST_WORDS_ENDED, ST_WORDS_LOG };
void status_back_words(sbuf_t *b, const st_back_t *v, int how);
/* where the pages and status.json take the callback of the line s from; NULL
 * for a line without one */
void status_callbacks(const st_back_t *(*of)(const status_t *s));
/* the line is on hook and waits to call back, which can be cancelled */
int  status_back_waits(const status_t *s);
/* call number of s, when it is still kept, gets the state of callback v */
void status_back(status_t *s, uint32_t number, const st_back_t *v);

/* append a finished call, dropping the oldest when the ring is full */
void status_add_call(status_t *s, const st_call_t *call);
/* call number of s, when it is still kept, gets its link_port and link_call */
void status_link(status_t *s, uint32_t number, int port, uint32_t call);

/* i-th most recent call (0 = newest), NULL when i >= number kept */
const st_call_t *status_call(const status_t *s, unsigned i);

/* how a call ended, for people (HTML) */
void status_outcome(sbuf_t *b, const st_call_t *c);
/* "202 from serial port, line 1": what was dialed and who dialed it (ST_SRC_*
 * and its line); with html the number is escaped for a page */
void status_call_words(sbuf_t *b, const char *number, int source, int line, int html);
/* the same for a call kept in the history of line port (1, 2) */
void status_call_who(sbuf_t *b, const st_call_t *c, int port, int html);

int status_render_html(const status_t *s, char *buf, size_t cap);
/* The same page for a box with two ports: both ports' state at a glance,
 * links between the two views (/ and /port2), then everything else about
 * port `sel` (0 or 1). */
int status_render_ports(const status_t *const ports[2], int sel, char *buf, size_t cap);
/* The state of a line, in the words of Status > Lines, as HTML. */
void status_line_words(sbuf_t *b, const status_t *s);
/* What every page shows down its left side, the lamps and the lines at a
 * glance (page.h, page_side): from these lines, until called again;
 * port2 NULL on a box with one port, port1 NULL to show none. */
void status_side(const status_t *port1, const status_t *port2);
/* the model the header and the lamps name ("HT802"), NULL = none; kept as
 * a pointer */
void status_model(const char *model);
/* says whether a received fax is still kept: its call then links to its log.
 * NULL, the default: no such links. */
void status_faxes(int (*kept)(uint32_t id));
/* the same for the PPP log of call `number` of port 1 or 2 (/ppp/log) */
void status_ppp_logs(int (*kept)(int port, uint32_t number));
/* writes the value of the System table's row "Time" (HTML); NULL, the
 * default: no such row */
void status_time(void (*item)(sbuf_t *b));
/* The page of the last calls: the newest STATUS_HISTORY finished calls of
 * both ports in one table, newest first (by the time they began; port 1
 * first when two began in the same second), each with the port it came in
 * on. ports[1] is NULL on a box with one port; ports[2] is the dial-out
 * modem's line (the HT813's FXO), "FXO" in the table and port
 * STATUS_PORT_FXO for its logs, NULL on a box without one. The history
 * lives in memory: a restart of the box empties it. */
#define STATUS_PORTS    3
#define STATUS_PORT_FXO 3
int status_render_calls(const status_t *const ports[STATUS_PORTS], char *buf, size_t cap);
/* a modulation's name for people (ST_MOD_*), at the rate bps. Calls are
 * named exactly since libv90modem 0.8.14 (ST_MOD_V32, ST_MOD_V32TERBO); a
 * V.32bis above 14400 still reads V.32terbo (V.32bis with its two more
 * rates, 16800 and 19200), whoever named it */
const char *status_mod_name(int modulation, uint32_t bps);
/* The BBS page: what to dial for the bulletin boards, and the boards, in
 * pages of STATUS_BBS_PAGE with a search. rows writes the boards that
 * answer the search q (letters in lower case and digits, "" = all) as <tr>
 * rows of three cells (name, name at the prompt, number) into its buffer:
 * it passes over the first skip of them, writes at most max, and says how
 * many it wrote and how many more follow; NULL = there is no list. query
 * is what followed the ? in the address (p = page from 1, q = search),
 * NULL if nothing did. */
#define STATUS_BBS_PAGE 25
/* (a rows that cannot give the boards now, while a call is in progress,
 * says *left = -1 and gives none) */
typedef size_t (*status_bbs_rows)(void *ctx, const char *q, int skip, int max, char *buf, size_t cap, int *shown, int *left);
int status_render_bbs(status_bbs_rows rows, void *ctx, const char *query, size_t qlen, char *buf, size_t cap);
int status_render_json(const status_t *s, char *buf, size_t cap);
/* The negotiation log of call `number` of port 1, 2 or STATUS_PORT_FXO
 * (ports as for status_render_calls), as plain text or as a JSON object. Returns the
 * length, -1 if it did not fit, or STATUS_NO_CALL when the history has no
 * such call or the call has no log. */
#define STATUS_NO_CALL (-2)
int status_render_call_log(const status_t *const ports[STATUS_PORTS], int port, uint32_t number, int json,
                           char *buf, size_t cap);
/* The live reply of a line's page: the values of its Connection table as text,
 * with the levels of the received signal, the response and, when tx is set,
 * the sent signal. At most STATUS_LIVE_MAX octets. */
#define STATUS_LIVE_MAX 4096
int status_render_live(const status_t *s, int tx, char *buf, size_t cap);
/* the values at connect of the call in progress as its log will have them;
 * STATUS_NO_CALL before they are complete */
int status_render_connect(const status_t *s, int port, char *buf, size_t cap);
/* The same JSON object of call *c of port `port`, for the start-up
 * recording's diagnostics (srv/diagjson.h): every member but the number
 * the caller dialed, without the line end. Returns the length, or -1 if it
 * did not fit. */
int status_call_json_private(const st_call_t *c, int port, char *buf, size_t cap);
/* Start-up recording on the status page: ports, a text naming the ports
 * that record ("port 1", "ports 1 and 2"), NULL or "" when none; upload,
 * the last upload's result in words, NULL for none yet. Kept as pointers
 * (the daemon's), as status_model. */
#define STATUS_DIAG_UPLOAD_MAX 240   /* the upload's words shown, at most */
void status_diag(const char *ports, const char *upload);

#endif
