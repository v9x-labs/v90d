/* The start-up recorder: a call's start-up as the modem heard and sent it,
 * kept in memory for the owner to send for diagnosis (the [modem] switch
 * startup_recording, cfg/config.h; the daemon sends it, srv/diagsvc.h).
 *
 * What it keeps, per sample at 8 kHz from the modem's first sample (our
 * answer: nothing of the dialing before it), both directions aligned to
 * the sample: the 16-bit linear value handed to libv90modem's receiver and
 * the G.711 codeword it gave back to send. It stops for good, and keeps
 * nothing after that point, at the first of:
 *   - error control coming up (dce_ec_reached: V.42's LAPM or MNP found by
 *     the detection, or the call going on in start-stop without it), the
 *     first moment the line can carry the caller's own data;
 *   - DIAGCAP_MAX_S seconds;
 *   - the end of the call (a start-up that failed is kept whole up to the
 *     cap).
 *
 * The memory is the recording file itself, in libv90modem's call recording
 * format (tools/README.md, "linear receive"): the 8 octets "V90DLIN1", then
 * per 10 ms block 80 heard samples (little-endian signed 16-bit, the
 * scale of V.90 Table 1) and the 80 codewords sent. A last block cut short
 * is filled up with silence (heard 0, sent the line's silence codeword);
 * the samples that are real are diagcap_t.n. It starts at the answer, so
 * it replays with v90m-replay -W -s 0.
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
#define DIAGCAP_BYTES     (DIAGCAP_HDR + (DIAGCAP_SAMPLES / DIAGCAP_BLOCK) * DIAGCAP_BLOCK_OCTETS)  /* 960008 */
#define DIAGCAP_DECISIONS 16                            /* the modem's decisions kept with it */

typedef enum {
    DIAGCAP_EMPTY = 0,          /* nothing recorded (or it was dropped) */
    DIAGCAP_RECORDING,          /* a call's start-up is being taken */
    DIAGCAP_DONE                /* stopped: the recording is whole */
} diagcap_state_t;

typedef enum {
    DIAGCAP_CUT_NONE = 0,
    DIAGCAP_CUT_EC,             /* error control came up */
    DIAGCAP_CUT_CAP,            /* DIAGCAP_MAX_S reached */
    DIAGCAP_CUT_END             /* the call ended first: the start-up whole */
} diagcap_cut_t;

typedef struct {
    uint8_t        *buf;        /* DIAGCAP_BYTES, the caller's; NULL: records nothing */
    diagcap_state_t state;
    diagcap_cut_t   cut;
    uint32_t        n;          /* samples kept */
    uint32_t        seq;        /* counts the recordings begun, from 1 */
    const void     *owner;      /* whose call it is (the srv_t that began it) */
    uint8_t         silence;    /* the line's silence codeword, for the last block */
    v90m_decision   dec[DIAGCAP_DECISIONS];     /* the call's decisions, the first ones */
    unsigned        n_dec;      /* kept in dec */
    unsigned        dec_more;   /* not kept: more than DIAGCAP_DECISIONS */
} diagcap_t;

/* An empty recorder over buf (DIAGCAP_BYTES octets; NULL: it never records). */
void   diagcap_init(diagcap_t *r, uint8_t *buf);
/* A new recording for owner's call, replacing what was kept. 0, or -1 when
 * there is no buffer or a recording is being taken (by another call). */
int    diagcap_begin(diagcap_t *r, const void *owner, uint8_t silence);
/* one sample: heard is what the modem was handed, sent what it gave back.
 * Ignored unless recording; the last sample the cap holds stops it
 * (DIAGCAP_CUT_CAP). */
void   diagcap_put(diagcap_t *r, int16_t heard, uint8_t sent);
/* stop for good (why: DIAGCAP_CUT_*): the last block filled with silence.
 * Nothing unless recording. */
void   diagcap_cut(diagcap_t *r, diagcap_cut_t why);
/* forget the recording (the switch turned off) */
void   diagcap_drop(diagcap_t *r);
/* a decision of the recording's call (v90m_get_decision), kept in order */
void   diagcap_note_decision(diagcap_t *r, const v90m_decision *d);
/* the octets of the recording file in buf (header and whole blocks); 0
 * when there is none, or it is still being taken */
size_t diagcap_size(const diagcap_t *r);
/* the name of a cut for a log or the diagnostics: "error_control",
 * "cap", "call_end", "none" */
const char *diagcap_cut_name(diagcap_cut_t c);

#endif
