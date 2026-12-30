/* Ringing, polarity and on-hook transmission of one FXS port (slic.h), for
 * the Si3226x and Si3217x rev C.
 *
 * Values: those of the original firmware for each board, at 20 and at 25 Hz
 * (sine, 100 ohm source). The part and the number of FXS ports tell the
 * board. Between the wires with nothing connected they are 67.2 to 74.1 V
 * peak.
 *
 * A port rings only when the driver is told that it may. */
#ifndef V90D_FW_SLICRING_H
#define V90D_FW_SLICRING_H
#include "slic.h"

#define SLIC_RING_MAX_MS 2500   /* the longest burst a driver lets through */

enum { SLIC_RING_TRIP = 1, SLIC_RING_FAULT = 2 };   /* slic_ring_poll */
enum { SLIC_E_RING = -6 };      /* not a board that rings, or the line is not in a state to ring from */

/* What a board rings with. */
typedef struct {
    int8_t   family, lines;     /* SLIC_FAM_*, FXS ports */
    int8_t   hz;                /* 20 or 25 */
    uint32_t amp, bat;          /* RINGAMP, for a volt of peak 25301 at 20 Hz, 31649 at 25 Hz; VBATR_EXPECT, 12 V above the peak */
    uint32_t iring, trip;       /* IRING_LIM; RTACTH, 118674 for a milliampere AC */
    uint32_t limit;             /* DCDC_OVTHRESH as slic_init sets it */
} slic_ring_set;
/* NULL: no ringing at hz on such a board */
const slic_ring_set *slic_ring_board(int family, int lines, int hz);

/* Load the values of set, on hook and not ringing: after slic_init, and
 * again before each burst. The converter's over-voltage limit is not
 * written; when it is above that of slic_init, or not above the battery
 * needed, nothing is loaded. 0, SLIC_E_RING or SLIC_E_BUS. */
int  slic_ring_setup(const ps_bus *b, const slic_ring_set *set);
/* on: ring, only from a line in service and on hook. Until it is turned off
 * a power or thermal alarm opens the line: the Si3226x does it by itself, on
 * the Si3217x slic_ring_poll does. Off: back to service, unless the line has
 * been opened.
 * 0, SLIC_E_RING, or SLIC_E_BUS when the part does not take the state. */
int  slic_ring(const ps_bus *b, int on);
/* While ringing, every 10 ms: SLIC_RING_TRIP the phone has answered,
 * SLIC_RING_FAULT an alarm, after which the line is open, or the part has
 * left ringing by itself. Either ends in slic_ring(b, 0) by the caller. */
int  slic_ring_poll(const ps_bus *b);
/* The line in service: reversed polarity, audio path open on hook. Does
 * nothing (SLIC_E_RING) while it rings or is open. */
int  slic_line_state(const ps_bus *b, int reversed, int onhook_audio);

/* The end of a burst, and the line feed after it.
 *
 * The part marks a line as ringing (bit 22 of RDC_SUM). It sets the mark in
 * a burst and clears it some 60 ms after the line has been ordered back to
 * service. An order for another state before that leaves the mark set and the
 * line feed out of order, on hook and off, until the part is started again.
 *
 * All times are a millisecond clock that may wrap. */
#define SLIC_RING_END_MS  300   /* the longest wait for the end of a burst; caller ID data starts 700 ms after it */
#define SLIC_FEED_LOOK_MS 1000  /* between two looks at a line that does not ring */
#define SLIC_FEED_FREE_MS 5000  /* both lines free before the part is started again: longer than the pause between two rings */

typedef struct {
    uint32_t over, last;        /* the end of the last burst, the last look */
    uint8_t  ending;            /* the part is still busy with the end of a burst */
    uint8_t  late;              /* it took too long: no on-hook audio in this pause */
    uint8_t  soon;              /* look at the next pass: the line has just been answered */
    uint8_t  marked;            /* the last look found the mark */
    uint8_t  bad;               /* fault: the part has to be started again */
    uint8_t  tried;             /* it has been, and no burst has ended well since */
    uint8_t  given_up;          /* the fault came back after that */
} slic_feed;                    /* all 0 at first */
enum { SLIC_FEED_LATE = 1, SLIC_FEED_BAD, SLIC_FEED_AGAIN };    /* slic_feed_poll */

/* slic_ring(b, 0) has been called. */
void slic_feed_over(slic_feed *f, uint32_t now);
/* Every 10 ms while the line does not ring; audio: on-hook audio is wanted.
 * Reads the part until a burst has ended, then once in SLIC_FEED_LOOK_MS.
 * SLIC_FEED_LATE the burst has not ended in time. SLIC_FEED_BAD two looks in
 * a row have found the mark: a fault. SLIC_FEED_AGAIN the same after a new
 * start. Each is told once. */
int  slic_feed_poll(const ps_bus *b, slic_feed *f, uint32_t now, int audio);
/* 1: the burst has ended, on-hook audio may be turned on */
int  slic_feed_audio(const slic_feed *f);
/* The part is about to be started again, for whatever reason. */
void slic_feed_start(slic_feed *f);

/* A new start resets the part and would cut a call or a ring on its lines:
 * 1 once a line has been bad and all of them free for SLIC_FEED_FREE_MS. */
typedef struct { uint32_t since; uint8_t waits; } slic_free;
int  slic_free_poll(slic_free *w, int bad, int in_use, uint32_t now);

#endif
