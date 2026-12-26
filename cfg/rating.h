/* v90d/cfg - whether the line values of a call are good, fair or poor. One
 * table (rating.c) holds every limit and the words of the page's popups; the
 * page and status.json read the results. Where each limit comes from is in
 * README.md, "The ratings".
 *
 * rating_second takes plain numbers, once a second, so it needs no modem.
 * Level, SNR and echo loss are rated on their average over the last ten
 * seconds of undisturbed data, once there are five; the counts from ten
 * seconds after the start of data. The blocks are those of the last minute,
 * from 100 of them. A value
 * without enough data, or that the modulation does not have, is not rated.
 * A rating changes only when the new one has held for five seconds. */
#ifndef V90D_CFG_RATING_H
#define V90D_CFG_RATING_H
#include "status.h"
#include "sbuf.h"

enum { RATE_NONE = 0, RATE_GOOD, RATE_FAIR, RATE_POOR };
/* the rated values, in status_t's rating[]. RT_LINE is the call's own: the
 * worst of the downstream, SNR, response, blocks, retrains and shifts. */
enum { RT_LINE = 0, RT_DOWN, RT_RTD, RT_LEVEL, RT_SNR, RT_ECHO, RT_RESP, RT_BLOCKS, RT_RETRAINS, RT_SHIFTS, RT_COUNT };

typedef struct {
    st_mod_t modulation;
    uint32_t down_bps, up_bps;
    uint32_t down_max;          /* the port's setting, bit/s */
    int      steady;            /* 1: a second of undisturbed data */
    /* ST_NO_FIGURE for one there is not */
    int      level_x10, snr_x10, near_x10, far_x10;
    int      loss_x10;          /* the tone at 3000 Hz against the strongest, 0.1 dB, 0 or less */
    int      rtd_ms;
    uint32_t blocks, blocks_bad;        /* of the call: sent and received; sent again and dropped */
    uint32_t retrains, shifts_down;     /* since data began, by either side */
} rating_in_t;

#define RATING_AVERAGE 10
#define RATING_TENS 6           /* the blocks count for this many times ten seconds */
typedef struct {
    int16_t  ring[4][RATING_AVERAGE];   /* level, SNR, near and far echo loss */
    uint8_t  n, at;
    uint32_t seconds;                   /* since data began */
    uint32_t past[RATING_TENS], past_bad[RATING_TENS];  /* the blocks at each ten seconds, a ring */
    uint8_t  next[RT_COUNT], held[RT_COUNT];
} rater_t;

/* a call begins: nothing is rated */
void rating_start(rater_t *t, uint8_t *rating);
/* a second of a call in data mode has passed; rating has RT_COUNT members */
void rating_second(rater_t *t, uint8_t *rating, const rating_in_t *v);

extern const char *const rating_name[RATE_POOR + 1];
/* the value's key and its label on the page */
const char *rating_key(int which);
const char *rating_label(int which);
/* What a popup says: the explanation, then the limits of good, fair and poor
 * for this call, each after a '|'. The last is empty where nothing is poor. */
void rating_limits(sbuf_t *b, int which, st_mod_t modulation, uint32_t up_bps);
void rating_text(sbuf_t *b, int which, st_mod_t modulation, uint32_t up_bps);
/* the value that holds the line's rating down; -1 when it is good or none */
int  rating_worst(const uint8_t *rating);

#endif
