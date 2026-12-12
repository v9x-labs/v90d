/* The start-up recorder: a call's start-up as the modem heard and sent it,
 * kept in memory for the owner to send for diagnosis (the [modem] switch
 * startup_recording, cfg/config.h; the daemon sends it, srv/diagsvc.h).
 *
 * What it keeps, per sample at 8 kHz from the modem's first sample (our
 * answer: nothing of the dialing before it), both directions aligned to
 * the sample: the 16-bit linear value handed to libv90modem's receiver and
 * the G.711 codeword it gave back to send. Data mode (the modem connected,
 * diagcap_mark_data) is the line between the start-up and the call's
 * data, and V.42's detection phase decides after it whether error control
 * comes up. So the initial segment stops at the first of:
 *   - error control coming up (dce_rec_phase DCE_REC_EC: LAPM or MNP found
 *     by the detection): kept up to that sample, the detection exchange
 *     after data mode (the caller's ODP or first link frame) included;
 *   - data mode without error control (start-stop, the detection given
 *     up: the caller's own characters may be on the line): everything
 *     from data mode on is erased, so the recording ends where data mode
 *     began;
 *   - DIAGCAP_MAX_S seconds, or the end of the call: a start-up that
 *     failed before data mode is kept whole up to the cap; one that got to
 *     data mode and no further is cut back to data mode, as above.
 * What is erased is overwritten in memory too, not only left out.
 *
 * The memory is the recording file itself, in libv90modem's call recording
 * format (tools/README.md, "linear receive"): the 8 octets "V90DLIN1", then
 * per 10 ms block 80 heard samples (little-endian signed 16-bit, the
 * scale of V.90 Table 1) and the 80 codewords sent. A last block cut short
 * is filled up with silence (heard 0, sent the line's silence codeword);
 * the samples that are real are diagcap_t.n. It starts at the answer, so
 * it replays with v90m-replay -W -s 0.
 *
 * After startup only the latest detected retrain is kept, block aligned
 * after startup, without intervening data. Its own sample origin, length
 * and receiver state are in recording.retrain in the accompanying JSON.
 *
 * One recorder serves every port: the call that begins one replaces the
 * one before (a call while another port records keeps none). No
 * allocation: the caller owns the DIAGCAP_BYTES of buf. Ours. */
#ifndef V90D_SRV_DIAGCAP_H
#define V90D_SRV_DIAGCAP_H
#include <stddef.h>
#include <stdint.h>
#include "v90modem.h"

#define DIAGCAP_RATE      8000
#define DIAGCAP_MAX_S     40                            /* the cap, seconds */
#define DIAGCAP_SAMPLES   (DIAGCAP_RATE * DIAGCAP_MAX_S)  /* 320000 */
#define DIAGCAP_BLOCK     80                            /* samples a block (10 ms) */
#define DIAGCAP_BLOCK_OCTETS (DIAGCAP_BLOCK * 3)        /* 160 heard, 80 sent */
#define DIAGCAP_HDR       8                             /* "V90DLIN1" */
#define DIAGCAP_START_BYTES     (DIAGCAP_HDR + (DIAGCAP_SAMPLES / DIAGCAP_BLOCK) * DIAGCAP_BLOCK_OCTETS)  /* 960008 */
#define DIAGCAP_RETRAIN_SAMPLES (15u * DIAGCAP_RATE)
#define DIAGCAP_BYTES (DIAGCAP_START_BYTES + 3u * DIAGCAP_RETRAIN_SAMPLES)
#define DIAGCAP_LOG_LINES 10
#define DIAGCAP_DECISIONS 16                            /* the modem's decisions kept with it */
#define DIAGCAP_NO_DATA   UINT32_MAX                    /* diagcap_t.data_at: not in data mode */

typedef enum {
    DIAGCAP_EMPTY = 0,          /* nothing recorded (or it was dropped) */
    DIAGCAP_RECORDING,          /* a call's start-up is being taken */
    DIAGCAP_DONE                /* stopped: the recording is whole */
} diagcap_state_t;

typedef enum {
    DIAGCAP_CUT_NONE = 0,
    DIAGCAP_CUT_EC,             /* error control came up */
    DIAGCAP_CUT_CAP,            /* DIAGCAP_MAX_S reached */
    DIAGCAP_CUT_END,            /* the call ended first: the start-up whole */
    DIAGCAP_CUT_NO_EC           /* data mode without error control: back to data mode */
} diagcap_cut_t;

typedef struct {
    uint8_t        *buf;        /* DIAGCAP_BYTES, the caller's; NULL: records nothing */
    diagcap_state_t state;
    diagcap_cut_t   cut;
    uint32_t        n;          /* samples kept */
    uint32_t        data_at;    /* the first sample of data mode, DIAGCAP_NO_DATA before it */
    uint32_t        seq;        /* counts the recordings begun, from 1 */
    const void     *owner;      /* whose call it is (the srv_t that began it) */
    uint8_t         silence;    /* the line's silence codeword, for the last block */
    v90m_decision   dec[DIAGCAP_DECISIONS];     /* the call's decisions, the first ones */
    int automatic;              /* enabled at answer and never withdrawn */
    unsigned log_count;
    char system_log[DIAGCAP_LOG_LINES][256]; /* allowlisted modem events only */
    unsigned        n_dec;      /* kept in dec */
    unsigned        dec_more;   /* not kept: more than DIAGCAP_DECISIONS */
    struct {
        uint32_t start, offset, n;
        int active, resumed;
        v90m_stats stats;
        v90m_restarts cause;
        v90m_vfc vf;
        v90m_vfc_start vs;
        int vf_result, vs_result;
    } rt;
} diagcap_t;

/* After startup, pass only samples explicitly marked as retraining with
 * data stopped. NULL modem closes the window before any resumed data. */
void diagcap_retrain(diagcap_t *r, const v90m_t *modem, uint32_t sample, int16_t heard, uint8_t sent);

/* An empty recorder over buf (DIAGCAP_BYTES octets; NULL: it never records). */
void   diagcap_init(diagcap_t *r, uint8_t *buf);
/* A new recording for owner's call, replacing what was kept. 0, or -1 when
 * there is no buffer or a recording is being taken (by another call). */
int    diagcap_begin(diagcap_t *r, const void *owner, uint8_t silence);
/* one sample: heard is what the modem was handed, sent what it gave back.
 * Ignored unless recording; the last sample the cap holds stops it
 * (DIAGCAP_CUT_CAP, cut back to data mode as diagcap_cut does). */
void   diagcap_put(diagcap_t *r, int16_t heard, uint8_t sent);
/* data mode from the next sample on (the modem connected): the first call
 * counts, later ones change nothing. Nothing unless recording. */
void   diagcap_mark_data(diagcap_t *r);
/* stop startup (why: DIAGCAP_CUT_*): the last block filled with silence.
 * Unless why is DIAGCAP_CUT_EC, a recording that reached data mode is cut
 * back to the sample before it, and every sample from data mode on is
 * overwritten in buf (heard 0, sent silence). Nothing unless recording. */
void   diagcap_cut(diagcap_t *r, diagcap_cut_t why);
/* forget the recording (the switch turned off) */
void   diagcap_drop(diagcap_t *r);
/* a decision of the recording's call (v90m_get_decision), kept in order */
void   diagcap_note_decision(diagcap_t *r, const v90m_decision *d);
/* the octets of the recording file in buf (header and whole blocks); 0
 * when there is none, or it is still being taken */
size_t diagcap_size(const diagcap_t *r);
/* the name of a cut for a log or the diagnostics: "error_control",
 * "cap", "call_end", "no_error_control", "none" */
const char *diagcap_cut_name(diagcap_cut_t c);

#endif
