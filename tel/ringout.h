/* Ringing the telephone or modem on a port, with caller ID: what the line
 * does from the first ring to the answer or to the last ring. One sample at a
 * time; the line itself (ringing voltage, polarity, transmission on hook) is
 * worked by the owner after `line`. With CID_NTT the telephone closes the loop
 * to get the caller ID and opens it again: that is no answer yet. Integer
 * only, no allocation. */
#ifndef V90D_RINGOUT_H
#define V90D_RINGOUT_H
#include <stdint.h>
#include "cid.h"

#define RINGOUT_RINGS_MAX 10

/* ringout_t.line: what the line has to do now */
#define RINGOUT_RING     1      /* ringing voltage */
#define RINGOUT_REVERSED 2      /* polarity reversed */
#define RINGOUT_ONHOOK   4      /* what we send is to be heard on hook */

typedef struct {
    int      eu;                /* cadence: 1 s in 5 s, else 2 s in 6 s */
    int      rings;             /* 1..10, then no answer */
    int      format;            /* CID_* */
    int      data_amp;          /* peak of the caller ID data */
    int      tone_amp;          /* peak of each of the alert's two tones */
    int      digit_amp;         /* peak of a digit's lower tone */
    cid_info who;
} ringout_cfg;

typedef enum { RINGOUT_OFF = 0, RINGOUT_RINGING, RINGOUT_ANSWERED, RINGOUT_NO_ANSWER } ringout_state;

typedef struct {
    ringout_state state;
    int           line;         /* RINGOUT_RING and so on, for this sample */
    int           rung;         /* rings begun */
    ringout_cfg   cfg;
    /* private */
    int           step;         /* of the caller ID before the first ring */
    int           said;         /* the caller ID is over, or given up */
    int32_t       left;         /* samples left of the step, or into the cadence */
    int32_t       off_hook;     /* samples the loop has been closed; open, once NTT's data goes out */
    cid_tx        tx;
} ringout_t;

void    ringout_start(ringout_t *r, const ringout_cfg *cfg);
/* closed: the loop is closed, or the line has tripped the ringing. Returns
 * the sample to send. */
int16_t ringout_tick(ringout_t *r, int closed);

#endif
