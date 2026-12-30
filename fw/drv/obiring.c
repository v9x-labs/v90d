/* See obiring.h. */
#include "obiring.h"

#define FAULT_MS 5000           /* the line stays open after an alarm */
#define TRIP_MS  300            /* ring trip counts as off hook this long, until the hook is believed */

/* The original firmware is set to 70 V of peak and limits that to 65 V on this
 * converter. 46.0 V effective; the battery is 78.1 V, under the 80.0 V that
 * slic_init sets; 90 mA; ring trip at 73 mA at 20 Hz and 59 mA at 25 Hz;
 * converter limit 86 V. */
static const slic_ring_set sets[2] = {
    { .family = SLIC_FAM_3226X, .lines = 1, .hz = 20, .amp = 0x00191815, .bat = 0x05000000,
      .iring = 0x00D16348, .trip = 0x00849950, .limit = 0x00500000 },
    { .family = SLIC_FAM_3226X, .lines = 1, .hz = 25, .amp = 0x001F63E1, .bat = 0x05000000,
      .iring = 0x00D16348, .trip = 0x006A81A0, .limit = 0x00500000 },
};

/* written after those of slic_ring_setup, at 20 and at 25 Hz */
static const struct { uint16_t addr; uint32_t val[2]; } own[] = {
    { 844, { 0x07EFD9D5, 0x07E6C925 } },    /* RINGFR */
    { 850, { 0x00008000, 0x0000A000 } },    /* RTACDB, RTDCDB: 100 and 125 ms */
    { 849, { 0x00008000, 0x0000A000 } },
};

int obiring_setup(const ps_bus *b, int hz)
{
    const int k = hz == 25;
    unsigned i;
    int r = slic_ring_setup(b, &sets[k]);
    for (i = 0; !r && i < sizeof own / sizeof own[0]; i++)
        if (ps_ram_wr(b, own[i].addr, own[i].val[k])) r = SLIC_E_BUS;
    return r;
}

void obiring_start(obiring *r)
{
    slic_feed_start(&r->feed);
    r->ringing = r->tripped = r->audio = r->bits = 0;
    r->standby = SLIC_STANDBY_MAX_V;        /* set by slic_init */
}

static int passed(uint32_t now, uint32_t end) { return (int32_t)(now - end) >= 0; }

static unsigned failed(obiring *r, uint32_t now, unsigned what)
{
    r->fault = r->waits = 1;
    r->fault_end = now + FAULT_MS;
    return what;
}

/* The voltage on hook, when it is not the one asked for: on hook only, once. */
static unsigned standby(const ps_bus *b, obiring *r, int volts)
{
    int e = slic_standby(b, volts);
    if (e == SLIC_E_STATE) return 0;        /* just taken off hook: later */
    r->standby = (uint8_t)volts;
    return e ? OBIRING_STANDBY : 0;
}

/* a burst goes on, or ends */
static unsigned rings(const ps_bus *b, obiring *r, const obiring_want *w, uint32_t now)
{
    int st = slic_ring_poll(b);
    if (!st && w->ring && !passed(now, r->ring_end)) return 0;
    if (slic_ring(b, 0)) st |= SLIC_RING_FAULT;
    r->ringing = 0;
    slic_feed_over(&r->feed, now);
    if (st & SLIC_RING_TRIP) { r->tripped = 1; r->trip_end = now + TRIP_MS; }
    return (w->ring ? OBIRING_OVER : 0) | (st & SLIC_RING_FAULT ? failed(r, now, OBIRING_ALARM) : 0);
}

unsigned obiring_step(const ps_bus *b, obiring *r, const obiring_want *w, int hook, uint32_t now)
{
    unsigned told = 0;
    if (w->forget) {
        r->fault = 0;
        if (r->feed.given_up) r->feed = (slic_feed){ 0 };
    }
    if (w->standby != r->standby && !hook && !r->ringing && !r->waits) told |= standby(b, r, w->standby);
    if (r->ringing) told |= rings(b, r, w, now);
    else if (r->waits) {
        /* the line has been opened: in service again, also when the fault
         * has been forgotten in the meantime */
        if (passed(now, r->fault_end)) {
            r->waits = 0;
            if (!(ps_rd(b, PS_LINEFEED) & 7)) slic_service(b);
        }
    } else if (w->may && w->ring && !hook && !r->fault && !r->feed.ending && !r->feed.bad) {
        if (obiring_setup(b, w->may) || slic_ring(b, 1)) told |= OBIRING_OVER | failed(r, now, OBIRING_REFUSED);
        else { r->ringing = 1; r->audio = 0; r->ring_end = now + SLIC_RING_MAX_MS; }
    }
    if (w->may && !r->ringing && !r->waits) {
        switch (slic_feed_poll(b, &r->feed, now, w->audio)) {
        case SLIC_FEED_LATE:  told |= OBIRING_LATE; break;
        case SLIC_FEED_BAD:   told |= OBIRING_OVER | OBIRING_BAD; break;
        case SLIC_FEED_AGAIN: told |= OBIRING_OVER | failed(r, now, OBIRING_AGAIN); break;
        }
    }
    if (!r->ringing && !r->fault && !r->waits) {
        const uint8_t audio = w->may && w->audio;
        if (audio != r->audio && (!audio || slic_feed_audio(&r->feed)) && !slic_line_state(b, audio)) r->audio = audio;
    }
    if (hook || (r->tripped && passed(now, r->trip_end))) r->tripped = 0;
    if (slic_free_poll(&r->free, r->feed.bad, hook || r->ringing || w->ring, now)) told |= OBIRING_RESTART;
    r->bits = (uint8_t)((w->may ? OBIRING_CAN : 0) | (r->ringing ? OBIRING_RINGS : 0) |
                        (r->tripped ? OBIRING_ANSWERED : 0) | (r->fault || r->feed.bad ? OBIRING_FAULT : 0));
    return told;
}
