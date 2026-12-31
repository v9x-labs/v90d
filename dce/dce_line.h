/* The line half of a call: the answer modem, the V.42 endpoint, the states
 * of the call from training to its end, and the logs of what the line did.
 * The octets V.42 carries belong to its owner: PPP or plain octets (dce.c).
 *
 * The two halves share no variables. The line half calls its owner through
 * dce_owner_t, always from inside a tick, and what it says there comes in
 * the order in which it happened: octets the far end sent before the link
 * went down are given before DCE_LINK_DOWN. An owner may therefore keep the
 * octets and the link's changes in one queue and work on them later.
 *
 * Integer only, no allocation, no globals. */
#ifndef V90D_DCE_LINE_H
#define V90D_DCE_LINE_H
#include <stddef.h>
#include <stdint.h>
#include "v90modem.h"

/* the modem's decision records kept until dce_take_decision (the library
 * keeps four; a host that reads them once a block never loses one) */
#define DCE_DEC_RING 16

typedef enum {
    DCE_TRAINING = 0,
    DCE_NEGOTIATING,
    DCE_ONLINE,
    DCE_CLOSING,
    DCE_ENDED
} dce_state_t;

/* why the call ended (first cause wins) */
typedef enum {
    DCE_END_NONE = 0,
    DCE_END_NO_CARRIER,        /* modem start-up failed: no usable caller */
    DCE_END_CARRIER_LOST,      /* carrier dropped after the modem connected */
    DCE_END_V42_FAILED,        /* error control failed: see v42_reason */
    DCE_END_V42_RELEASED,      /* far end released the LAPM connection */
    DCE_END_AUTH_FAILED,       /* PPP: bad credentials, refused or timed out */
    DCE_END_PEER_CLOSED,       /* PPP: peer sent Terminate-Request */
    DCE_END_PPP_FAILED,        /* PPP: negotiation, keepalive, loop: see ppp_end */
    DCE_END_LOCAL,             /* dce_hangup() */
    DCE_END_CLEARDOWN,         /* the calling modem cleared down (V.90 9.7): its user hung up */
    DCE_END_X2_FAILED,         /* x2: the client took it up and its start-up or a rate change failed */
    DCE_END_RETRAIN_FAILED,    /* a retrain or rate renegotiation could not complete (V.90/V.92
                                  past the retrain limit; or an x2 client's Tone A retrain in data
                                  mode, which x2 cannot serve) */
    DCE_END_K56_FAILED,        /* K56flex: the client took it up and its start-up, a renegotiation
                                  or a retrain did not complete */
    DCE_END_CORE               /* the processor core that ran the line half stopped (dce_lost) */
} dce_end_t;

/* How the modem's start-up went, for the call's negotiation log: what
 * libv90modem tells (v90m_get_diag, v90m_get_negotiation,
 * v90m_state.used_v8) and when it changed, up to data mode. A line is taken
 * at each of the modem's V90M_EV_NEGOTIATION. The names are the library's
 * own, static. */
#define DCE_NEG_EVENTS 16
typedef struct {
    uint32_t    at_ms;         /* call_ms when this was first seen */
    const char *phase;         /* the furthest phase reached: v90m_phase_name */
    const char *selected;      /* the modulation chosen: v90m_conn_name */
    int         used_v8;
    const char *trying;        /* the modulation the start-up is on: v90m_conn_name */
    int         basis;         /* why: v90m_basis */
} dce_neg_event_t;
typedef struct {
    int         used_v8;
    int         data_reached;
    const char *phase, *selected;
    const char *trying;
    int         basis;
    int         quick_connect; /* V.92 Quick Connect taken, no fallback to V.8: v90m_qc */
    /* the caller's V.8 menu (CM) and ours (JM): v90m_negotiation */
    int         far_menu;
    unsigned    cm_modes, cm_pcm, jm_modes, jm_pcm;    /* V90M_V8_*, V90M_V8_PCM_* */
    const char *error;         /* v90m_err_name; "none" while the call goes on */
    unsigned    n_events, dropped;    /* kept in events[]; changes that found no room */
    dce_neg_event_t events[DCE_NEG_EVENTS];
} dce_neg_t;

/* A stop of the data in the middle of a call, after data first moved: a
 * retrain, or a rate renegotiation (V.34 / V.90 / V.92), from either end.
 * Kept for the log (dce_last_stop). */
typedef struct {
    uint32_t at_ms;            /* call_ms when the data stopped */
    int32_t  since_ip_ms;      /* ms since PPP's IP came up; -1 = it was not up */
    uint32_t dur_ms;           /* how long no data moved */
    int      retrain;          /* 1: a retrain; 0: a rate renegotiation */
    int      cause;            /* who began it: v90m_cause (V90M_CAUSE_FAR = the
                                  caller; v90m_get_restarts as data moved again) */
    int      tx_before, rx_before, tx_after, rx_after;     /* bit/s */
    int      open;             /* (dce_stop_log) 1: data has not moved again: the stop
                                  under way, or the one the call ended in. dur_ms up to
                                  now (or the end), the rates after 0, cause the restart
                                  begun last */
} dce_stop_t;
/* The changes of speed of a call without a retrain (rate renegotiations),
 * counted as they complete, by who began them: ours, or the far end's. Each
 * counts once, by the sum of the two rates before and after it: higher is
 * up, lower is down, equal is the same speed. One that turned into a retrain
 * is not counted, nor is one the call ended in; of ours, both are in
 * unfinished, unless it was the renegotiation that clears the call down. */
enum { DCE_SHIFT_UP = 0, DCE_SHIFT_DOWN, DCE_SHIFT_SAME, DCE_SHIFT_KINDS };
typedef struct {
    unsigned ours[DCE_SHIFT_KINDS], far_[DCE_SHIFT_KINDS];
    unsigned unfinished;       /* ours only */
    unsigned retrain_ours, retrain_far;    /* retrains begun */
} dce_shifts_t;
#define DCE_STOP_LOG 4         /* the finished stops dce_stop_log keeps: the newest */

/* where the start-up stands, for the recorder: see dce_rec_phase */
enum { DCE_REC_TRAINING = 0, DCE_REC_DETECT, DCE_REC_EC, DCE_REC_PLAIN };

/* the settings of dce_cfg_t (dce.h) that concern the line, under the same names */
typedef struct {
    int      tx_level, v34_precoding, exact_conn, force_v22;
    unsigned modulations;
    uint32_t options;
    int      alaw, echo_delay, max_down, max_up, rx_linear, max_tx_code;
    v90m_ec_cfg v42;
    int      fixed_timers;
    int      originate;
    int      plain;            /* octets without error control: start-stop at once */
    uint32_t flush_ms, release_ms;
    int      mnp5;
} dce_line_cfg_t;

/* the link's changes, as the owner is told */
typedef enum {
    DCE_LINK_RATES = 0,        /* the rates in dce_now_t are new */
    DCE_LINK_UP,               /* octets move from here on */
    DCE_LINK_DOWN              /* no octet can be sent any more */
} dce_link_t;

/* how an owner ends an online call */
typedef enum {
    DCE_GO_ON = 0,
    DCE_CLOSE_FLUSH,           /* what is pending goes out first, then V.42 is released */
    DCE_CLOSE_RELEASE          /* V.42 is released at once */
} dce_close_t;

typedef struct {
    /* one millisecond of the call, not counted while the modem retrains */
    void   (*tick)(void *ctx);
    void   (*link)(void *ctx, dce_link_t what);
    /* octets from the far end, never more than room() said */
    size_t (*room)(void *ctx);
    void   (*octets)(void *ctx, const uint8_t *b, size_t n);
    /* octets for the far end: whether any wait, and at most max of them */
    int    (*pending)(void *ctx);
    size_t (*fill)(void *ctx, uint8_t *b, size_t max);
    /* every millisecond online: before octets are taken for the line, and
     * after. lost: V.42 is disconnected, the call ends whatever is returned */
    void   (*turn)(void *ctx);
    dce_close_t (*after)(void *ctx, int lost, dce_end_t *why);
} dce_owner_t;

/* what others go by all the time a call lasts */
typedef struct {
    dce_state_t state;
    dce_end_t   end_reason;
    uint32_t    call_ms, online_ms, connect_ms;
    int         sub;           /* samples into the current millisecond */
    int         moving;        /* the modem carried data at the last sample */
    int         retraining;    /* v90m_state.retraining at the last sample */
    int         stopped;       /* data stopped now, after it had moved */
    int         modulation;
    int         conn;          /* modulation named exactly (dce_status_t.conn) */
    int         bitrate, rx_bitrate;   /* transmit, receive */
    unsigned    rate_changes;
    int         v42_on;        /* V.42 has been started */
    int         ec_established;
    int         async;         /* V.42 is in its start-stop mode */
    unsigned    queued;        /* octets in V.42's transmit buffer, after the last millisecond online */
    int         rec_phase;     /* dce_line_rec_phase, kept up only for a line that is away (dce.h) */
} dce_now_t;

/* The line half's object. Contents are private, except now. In whole pages
 * of memory: the second processor core is given them (core/core.c). */
#define DCE_PAGE 4096
typedef struct {
    dce_now_t   now;
    dce_line_cfg_t cfg;
    const dce_owner_t *owner;
    void       *ctx;
    v90m_t     *modem;         /* in modem_mem */
    v90m_ec_t  *v42;           /* in v42_mem */
    size_t      v42_room;      /* what V.42's transmit buffer takes when empty */
    int         modem_ev;      /* an event of the modem's since its state was last read */
    int         hangup;        /* dce_line_hangup */
    uint32_t    ip_ms;         /* dce_line_ip_up */
    int         down_due;      /* the owner had no room for the last octets: DCE_LINK_DOWN waits behind them */
    int         close_step;    /* 0 flush, 1 release, 2 linger, 3 cleardown */
    uint32_t    close_ms;      /* time in the current closing step */
    int         linger_bits;   /* line bits still to send in the linger step */
    int         conn_start;    /* conn at the call's first data mode, for the negotiation
                                  log (dce_get_neg); V90M_CONN_NONE before it */
    dce_neg_t   neg;           /* the events only: the rest is read when asked */
    int         neg_changed;   /* V90M_EV_NEGOTIATION since the last line */
    v90m_decision dec[DCE_DEC_RING];   /* the modem's decisions, until dce_take_decision */
    unsigned    dec_head, dec_n;
    unsigned    dec_lost;      /* dropped from a full ring, oldest first (dce_take_dec_lost) */
    int         dec_pending;   /* V90M_EV_DECISION since the last sample */
    /* (libv90modem 0.8.12) V.92's answerer gave PCM upstream up: no rate the
     * caller's Ja enables fits its design, a retrain to V.90 (decision
     * V90M_RULE_V92_NO_RATE). Kept for the call's log apart from the ring,
     * which the owner empties into its own log as they come. */
    unsigned    no_rate_n;     /* such decisions this call; 0 none */
    uint32_t    no_rate_ms;    /* call_ms when the first was taken from the modem */
    v90m_decision no_rate_rec; /* the first as the modem gave it: its action (V90M_ACT_RETRAIN);
                                  from libv90modem 0.8.14 one made in the call's first
                                  start-up has its own time, V.92, the rates and the SNR */
    /* (libv90modem 0.9.4) V.92's B1u gate: each V.92 start-up's fit, taken
     * as soon as v90m_phase2_t.b1u_fit leaves -1 (a rejected start-up's
     * retrain replaces the record at its Phase 2), for the owner's log */
    unsigned    b1u_tick;      /* samples, to read the record every 10 ms in training */
    int         b1u_taken;     /* this start-up's fit already taken */
    int         b1u_new;       /* taken, not yet given to dce_take_b1u */
    int         b1u_fit, b1u_min;  /* the last taken: fit 0..144, the build's threshold */
    uint32_t    b1u_ms;        /* call_ms when it was taken */
    unsigned    stops;         /* stops finished in this call */
    dce_stop_t  stop;          /* the one under way, or the last */
    dce_stop_t  stop_log[DCE_STOP_LOG];    /* the finished ones, the newest at
                                              stop_log[(stops - 1) % DCE_STOP_LOG] */
    dce_shifts_t shifts;       /* those completed; dce_get_shifts adds the rest */
    unsigned    seen_ours, seen_far, seen_retrain;  /* v90m_restarts already counted */
    uint32_t    moving_ms;     /* call_ms when data last began to move */
    unsigned    retrains;      /* the most v90m_stats.retrains read this call */
    uint64_t    line_bits_tx, line_bits_rx;
    unsigned long octets_down, octets_up;
    union { v90m_align a; uint8_t b[V90M_MEM_SIZE]; } modem_mem;
    union { v90m_align a; uint8_t b[V90M_EC_MEM_SIZE]; } v42_mem;
} __attribute__((aligned(DCE_PAGE))) dce_line_t;

/* d: every octet 0. owner and ctx must stay valid as long as the call. */
void dce_line_init_zeroed(dce_line_t *d, const dce_line_cfg_t *cfg, const dce_owner_t *owner, void *ctx);

/* the samples: as the functions of dce.h without "line_" in their names */
int dce_line_tick_pcm(dce_line_t *d, uint8_t rx, uint8_t *tx);
int dce_line_tick_lin(dce_line_t *d, int16_t rx, uint8_t *tx);
int dce_line_tick(dce_line_t *d, int16_t rx, int16_t *tx);
int dce_line_run_len(const dce_line_t *d);
int dce_line_run_lin(dce_line_t *d, const int16_t *rx, uint8_t *tx, int n);

/* The call is to end. Online this is the owner's to do (dce_owner_t.after);
 * in every other state, and in a retrain, the line half does it. */
void dce_line_hangup(dce_line_t *d);
/* PPP's IP came up at call_ms, for the log of the stops after it */
void dce_line_ip_up(dce_line_t *d, uint32_t call_ms);
/* After the call: what the owner's queue had no room for goes to this
 * owner, and DCE_LINK_DOWN behind it if that has not been said yet. */
void dce_line_finish(dce_line_t *d, const dce_owner_t *owner, void *ctx);

/* Everything a call's owner asks while it lasts, in one piece: for a line
 * half that runs on another processor core. */
#define DCE_REPORT_DECISIONS 4
typedef struct {
    unsigned       stops, log_n, log_total;
    dce_stop_t     last, log[DCE_STOP_LOG + 1];    /* dce_last_stop, dce_stop_log */
    dce_shifts_t   shifts;
    uint32_t       moving_ms;
    int            modem_r, line_r, step_r;        /* what the library's functions returned */
    v90m_status    modem;
    v90m_line      line;
    v90m_step      step;
    v90m_ec_status ec;
    int            id_len;                         /* v90m_ec_get_remote_id */
    uint8_t        id[V90M_REMOTE_ID_MAX + 1];
    int            b1u, b1u_fit, b1u_min;          /* dce_take_b1u */
    uint32_t       b1u_ms;
    unsigned       dec_lost, dec_n;                /* taken by this report */
    v90m_decision  dec[DCE_REPORT_DECISIONS];
    uint32_t       status[128] __attribute__((aligned(8)));     /* the line's part of dce_status_t */
} dce_report_t;
void dce_line_report(dce_line_t *d, dce_report_t *r);

/* the reports, as in dce.h; dce_line_get_status leaves PPP's fields and raw alone */
struct dce_status;
void dce_line_get_status(const dce_line_t *d, struct dce_status *st);
void dce_line_get_neg(const dce_line_t *d, dce_neg_t *n);
unsigned dce_line_last_stop(const dce_line_t *d, dce_stop_t *k);
unsigned dce_line_stop_log(const dce_line_t *d, dce_stop_t *k, unsigned max, unsigned *total);
void dce_line_get_shifts(const dce_line_t *d, dce_shifts_t *k);
uint32_t dce_line_moving_ms(const dce_line_t *d);
int dce_line_rec_phase(const dce_line_t *d);
int dce_line_take_decision(dce_line_t *d, v90m_decision *r);
void dce_line_note_decision(dce_line_t *d, const v90m_decision *r);
unsigned dce_line_take_dec_lost(dce_line_t *d);
int dce_line_take_b1u(dce_line_t *d, int *fit, int *min, uint32_t *ms);
void dce_line_note_b1u(dce_line_t *d, int fit, int min);

#endif
