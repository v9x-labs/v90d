/* See slicring.h. */
#include "slicring.h"

/* LINEFEED states (data sheet, linefeed states) */
enum { LF_OPEN = 0, LF_ACTIVE = 1, LF_ONHOOK = 2, LF_RINGING = 4, LF_REV_ACTIVE = 5, LF_REV_ONHOOK = 6 };

/* Event bits: set only while the same bit of the enable register is, cleared
 * by reading. */
#define PS_IRQ2   19
#define TRIP      0x01          /* ring trip: the phone has answered */
#define PS_IRQ3   20
#define ALARMS    0x03          /* power and thermal alarm */
#define PS_IRQEN2 23
#define PS_IRQEN3 24
#define PS_USERSTAT 66
#define AUTO_OPEN 0x01          /* PS_AUTO: the line opens on an alarm */

#define BAT_PER_V 1073741ul     /* VBATR_EXPECT for one volt */
#define OVTHRESH 1547           /* DCDC_OVTHRESH: 71 V and 3 V for each 0x00100000 */
#define LIMIT_86V  0x00500000ul
#define LIMIT_128V 0x01300000ul
#define LIMIT_V(ram) (71 + 3 * ((ram) >> 20))

/* volts of peak, effective and battery; ring trip */
static const slic_ring_set sets[] = {
    { SLIC_FAM_3226X, 2, 20, 0x0019EFF5, 0x05113219, 0x0045CD65, 0x0039F240, LIMIT_86V },   /* 67.2, 47.5, 79.2; 32 mA */
    { SLIC_FAM_3226X, 2, 25, 0x002073B5, 0x0511686B, 0x0045CD65, 0x0039F240, LIMIT_86V },   /* 67.2, 47.5, 79.2; 32 mA */
    { SLIC_FAM_3226X, 1, 20, 0x001AD989, 0x0537E974, 0x004D8EE2, 0x00534C3C, LIMIT_86V },   /* 69.5, 49.2, 81.5; 46 mA */
    { SLIC_FAM_3226X, 1, 25, 0x002198F8, 0x053843FD, 0x004D8EE2, 0x00534C3C, LIMIT_86V },   /* 69.6, 49.2, 81.6; 46 mA */
    { SLIC_FAM_3217X, 2, 20, 0x001AFD79, 0x053DDE47, 0x004D8EE2, 0x00534C3C, LIMIT_128V },  /* 69.9, 49.4, 81.9; 46 mA */
    { SLIC_FAM_3217X, 2, 25, 0x0021C615, 0x053E3E62, 0x004D8EE2, 0x0044CFAC, LIMIT_128V },  /* 69.9, 49.5, 81.9; 38 mA */
    { SLIC_FAM_3217X, 1, 20, 0x001C9ABA, 0x05825DC0, 0x004D8EE2, 0x00534C3C, LIMIT_128V },  /* 74.1, 52.4, 86.1; 46 mA */
    { SLIC_FAM_3217X, 1, 25, 0x0023CCED, 0x0582FDEE, 0x004D8EE2, 0x0044CFAC, LIMIT_128V },  /* 74.1, 52.4, 86.1; 38 mA */
};

const slic_ring_set *slic_ring_board(int family, int lines, int hz)
{
    unsigned i;
    for (i = 0; i < sizeof sets / sizeof sets[0]; i++)
        if (sets[i].family == family && sets[i].lines == lines && sets[i].hz == hz) return &sets[i];
    return 0;
}

static const struct { uint16_t addr; uint32_t val; } preset[] = {
    { 846, 0 }, { 843, 0 },     /* RINGPHAS, RINGOF: no DC offset */
    { 637, 0x15E5200E },        /* SLOPE_RING: 100 ohms */
    { 847, 0x0FFFFFFF },        /* RTDCTH: DC ring trip not used */
    { 753, 0x00C49BA0 }, { 896, 0 },            /* VOV_RING_BAT 12 V, VOV_RING_GND */
    { 920, 0x01893740 },        /* VBAT_TRACK_MIN_RNG */
    { 483, 0x003126E8 },        /* DELTA_VCM */
    { 1560, 0 },                /* DCDC_RNGTYPE: 0, a fixed battery while ringing (VBATR_EXPECT) */
};
/* by the frequency, at 20 and at 25 Hz */
static const struct { uint16_t addr; uint32_t val[2]; } by_hz[] = {
    { 844, { 0x07EFE000, 0x07E6C000 } },    /* RINGFR */
    { 755, { 0x00050000, 0x00040000 } },    /* RTPER: ring trip averaging */
    { 850, { 0x00006000, 0x00008000 } },    /* RTACDB, RTDCDB: 75 and 100 ms */
    { 849, { 0x00006000, 0x00008000 } },
};

static int state(const ps_bus *b) { return ps_rd(b, PS_LINEFEED) & 0x07; }

static int go(const ps_bus *b, int s)
{
    ps_wr(b, PS_LINEFEED, (uint8_t)s);
    return state(b) == s ? 0 : SLIC_E_BUS;
}

int slic_ring_setup(const ps_bus *b, const slic_ring_set *set)
{
    uint32_t limit; unsigned i;
    if (!set || slic_family(b) != set->family) return SLIC_E_RING;
    if (state(b) == LF_RINGING || slic_offhook(b)) return SLIC_E_RING;
    if (ps_ram_rd(b, OVTHRESH, &limit)) return SLIC_E_BUS;
    if (limit > set->limit || set->bat / BAT_PER_V >= LIMIT_V(limit)) return SLIC_E_RING;
    for (i = 0; i < sizeof preset / sizeof preset[0]; i++)
        if (ps_ram_wr(b, preset[i].addr, preset[i].val)) return SLIC_E_BUS;
    for (i = 0; i < sizeof by_hz / sizeof by_hz[0]; i++)
        if (ps_ram_wr(b, by_hz[i].addr, by_hz[i].val[set->hz == 25])) return SLIC_E_BUS;
    if (ps_ram_wr(b, 860, set->iring) || ps_ram_wr(b, 848, set->trip) ||
        ps_ram_wr(b, 845, set->amp) || ps_ram_wr(b, 768, set->bat) ||
        ps_ram_wr(b, 749, set->bat / 2) || ps_ram_wr(b, 482, set->bat / 2))   /* VCM_RING, VCM_RING_FIXED: half the battery */
        return SLIC_E_BUS;
    ps_wr(b, PS_RINGCON, 0x80);     /* sine; no cadence timers of the part's */
    ps_wr(b, PS_USERSTAT, 0);
    return ps_rd(b, PS_RINGCON) == 0x80 ? 0 : SLIC_E_BUS;
}

static void events(const ps_bus *b, int on)
{
    ps_wr(b, PS_IRQEN2, on ? TRIP : 0);
    ps_wr(b, PS_IRQEN3, on ? ALARMS : 0);
    (void)ps_rd(b, PS_IRQ2);        /* those from before */
    (void)ps_rd(b, PS_IRQ3);
}

/* Whether the Si3226x opens the line by itself on an alarm; the Si3217x is
 * never told to. 0: the part has not taken it. */
static int auto_open(const ps_bus *b, int on)
{
    if (slic_family(b) != SLIC_FAM_3226X) return 1;
    ps_wr(b, PS_AUTO, (uint8_t)((ps_rd(b, PS_AUTO) & ~AUTO_OPEN) | (on ? AUTO_OPEN : 0)));
    return !on || (ps_rd(b, PS_AUTO) & AUTO_OPEN);
}

int slic_ring(const ps_bus *b, int on)
{
    int s = state(b), r;
    if (!on) {
        r = s == LF_RINGING ? go(b, LF_ACTIVE) : 0;
        auto_open(b, 0);
        events(b, 0);
        return r;
    }
    if (s == LF_OPEN || s == LF_RINGING || slic_offhook(b)) return SLIC_E_RING;
    events(b, 1);
    if (auto_open(b, 1) && go(b, LF_RINGING) == 0) return 0;
    ps_wr(b, PS_LINEFEED, LF_ACTIVE);
    auto_open(b, 0);
    events(b, 0);
    return SLIC_E_BUS;
}

int slic_ring_poll(const ps_bus *b)
{
    int r = 0;
    /* not the ring trip bit of PS_LCRRTP: it stays set after an answer */
    if (ps_rd(b, PS_IRQ2) & TRIP) r |= SLIC_RING_TRIP;
    if (ps_rd(b, PS_IRQ3) & ALARMS) {
        r |= SLIC_RING_FAULT;
        ps_wr(b, PS_LINEFEED, LF_OPEN);
    }
    if (!r && state(b) != LF_RINGING) r |= SLIC_RING_FAULT;
    return r;
}

int slic_line_state(const ps_bus *b, int reversed, int onhook_audio)
{
    int s = state(b);
    if (s == LF_OPEN || s == LF_RINGING) return SLIC_E_RING;
    return go(b, reversed ? (onhook_audio ? LF_REV_ONHOOK : LF_REV_ACTIVE) : onhook_audio ? LF_ONHOOK : LF_ACTIVE);
}

#define RDC_SUM   1499
#define RINGING_MARK 0x00400000ul

/* 1 the part rings or has the mark of it, 0 not, -1 not read, or the wires
 * are exchanged: the mark is only known for the normal polarity */
static int mark(const ps_bus *b)
{
    uint32_t v;
    int s = ps_rd(b, PS_LINEFEED), ordered = s & 7, is = s >> 4 & 7;
    if (is == LF_RINGING || ordered == LF_RINGING) return 1;
    if (is > LF_RINGING || ordered > LF_RINGING) return -1;
    if (ps_ram_rd(b, RDC_SUM, &v)) return -1;
    return (v & RINGING_MARK) != 0;
}

void slic_feed_over(slic_feed *f, uint32_t now)
{
    f->over = now; f->ending = 1;
    f->late = f->marked = 0;
}

int slic_feed_poll(const ps_bus *b, slic_feed *f, uint32_t now, int audio)
{
    int m;
    if (f->bad || f->given_up) return 0;
    if (!audio) f->late = 0;
    if (f->ending) {
        m = mark(b);
        if (m && now - f->over < SLIC_RING_END_MS) return 0;
        f->ending = 0; f->last = now; f->marked = m > 0;
        if (!m) { f->tried = 0; return 0; }
        f->late = 1;
        return SLIC_FEED_LATE;
    }
    if (now - f->last < SLIC_FEED_LOOK_MS && (f->marked || !f->soon)) return 0;
    f->last = now; f->soon = 0;
    m = mark(b);
    if (m <= 0 || !f->marked) { f->marked = m > 0; return 0; }
    f->marked = 0;
    if (f->tried) { f->given_up = 1; return SLIC_FEED_AGAIN; }
    f->bad = 1;
    return SLIC_FEED_BAD;
}

int slic_feed_audio(const slic_feed *f) { return !f->ending && !f->late && !f->bad && !f->given_up; }

void slic_feed_start(slic_feed *f)
{
    if (f->bad) f->tried = 1;
    f->ending = f->late = f->soon = f->marked = f->bad = 0;
}

int slic_free_poll(slic_free *w, int bad, int in_use, uint32_t now)
{
    if (!bad) { w->waits = 0; return 0; }
    if (in_use || !w->waits) { w->waits = 1; w->since = now; return 0; }
    if (now - w->since < SLIC_FEED_FREE_MS) return 0;
    w->waits = 0;
    return 1;
}
