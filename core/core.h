/* The variables of the second core's program (core.c). They lie in its data
 * memory, below the stack. */
#ifndef V90D_CORE_H
#define V90D_CORE_H
#include "dce_line.h"
#include "xchg.h"

struct core_line {
    dce_line_t *line;                   /* NULL: the daemon has it */
    volatile struct xchg_line *x;
    const dce_owner_t *owner; void *ctx;/* the daemon's own, put back when the line goes back */
    uint32_t n;                         /* blocks answered */
    uint32_t up_w, up_r;                /* up_r: as read before this block */
    uint32_t down_r, down_w;            /* down_w: likewise */
    uint32_t left, time;                /* octets of the message under way, and when they are due */
    uint32_t word, have;                /* the word they are taken from */
    uint32_t ticks;                     /* milliseconds not reported yet */
    uint32_t close;                     /* as last read from the exchange area */
    int      codec;                     /* samples as the codec gives them */
    int      hung_up, ip_said;
    uint32_t work, longest, lost;
};

struct core_slot { uint32_t va, entry; int line; };

struct core_vars {
    struct core_line line[XCHG_LINES];
    struct core_slot slot[CORE_SLOTS];
    uint32_t done, beat, beat_at;
    uint32_t report[CORE_REPORT_MAX / 4] __attribute__((aligned(8)));
};

int core_round(void);

/* for XC_CALL: a dce_report_t of the line half at line */
uint32_t core_report(void *line, void *buf, uint32_t n);
#endif
