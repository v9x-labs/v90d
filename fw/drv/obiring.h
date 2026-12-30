/* Ringing on the phone port of the OBi200, for its line program (fw/obi): the
 * values of its original firmware, and what the port does every 10 ms. The
 * line chip is worked with slicring.h.
 *
 * The box has one Si3226x with the LCQCUK converter and channel 0 wired. */
#ifndef V90D_FW_OBIRING_H
#define V90D_FW_OBIRING_H
#include "slicring.h"

/* For the first octet of a block, beside the hook in bit 0 (srv/line.h) */
enum { OBIRING_CAN = 0x10, OBIRING_RINGS = 0x20, OBIRING_ANSWERED = 0x40, OBIRING_FAULT = 0x80 };

/* What the daemon has asked for. */
typedef struct {
    uint8_t may;                /* the port may ring, at this frequency: 20 or 25 Hz; 0 not */
    uint8_t forget;             /* and a fault is forgotten: once */
    uint8_t ring, audio;        /* ring now; the audio path open on hook */
    uint8_t standby;            /* the voltage on hook, SLIC_STANDBY_MIN_V to _MAX_V */
} obiring_want;

typedef struct {
    slic_feed feed;             /* the line feed after ringing */
    slic_free free;
    uint32_t  ring_end, trip_end, fault_end;
    uint8_t   ringing;
    uint8_t   tripped;          /* ring trip, until trip_end or the hook is believed */
    uint8_t   fault;            /* no ringing until it is forgotten */
    uint8_t   waits;            /* the line is left alone until fault_end */
    uint8_t   audio;            /* the audio path is open on hook */
    uint8_t   standby;          /* the voltage in the part */
    uint8_t   bits;             /* OBIRING_* */
} obiring;                      /* all 0 at first */

/* what obiring_step has to tell */
enum {
    OBIRING_OVER    = 0x01,     /* the burst has ended without an order: want.ring is to be cleared */
    OBIRING_REFUSED = 0x02,     /* the part does not ring */
    OBIRING_ALARM   = 0x04,     /* an alarm while ringing: the line has been opened */
    OBIRING_LATE    = 0x08,     /* the burst did not end in SLIC_RING_END_MS: no on-hook audio in this pause */
    OBIRING_BAD     = 0x10,     /* line feed fault */
    OBIRING_AGAIN   = 0x20,     /* the same after a new start */
    OBIRING_RESTART = 0x40,     /* the part is to be started again now */
    OBIRING_STANDBY = 0x80      /* the part has not taken the voltage on hook */
};

/* The values for a burst at hz, 20 or 25: 65 V of peak between the wires with
 * nothing connected. As slic_ring_setup. */
int  obiring_setup(const ps_bus *b, int hz);
/* The part has been started, or is about to be started again. */
void obiring_start(obiring *r);
/* Every 10 ms with the part in service. hook: as last believed; the caller
 * takes the line as on hook while r->ringing. now: a millisecond clock that
 * may wrap. Returns OBIRING_OVER ... */
unsigned obiring_step(const ps_bus *b, obiring *r, const obiring_want *w, int hook, uint32_t now);

#endif
