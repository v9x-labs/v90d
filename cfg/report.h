/* v90d/cfg - the line report of a call (status.h, st_report_t) in words:
 * the two blocks of the call log, their JSON, and the cells of the status
 * page's Connection table. Integer only; everything goes through sbuf.h.
 *
 * Pairs of figures are towards the caller / from the caller. A value the
 * call does not have gets no line. "Requested" is what this box began,
 * "granted" what the caller began and the box followed.
 *
 * A speed shift is a stop of the data for a change of rate that did not
 * become a retrain. It is counted once, by the sum of the two rates before
 * and after it: up when the sum is higher, down when it is lower, same speed
 * when it is equal (so one direction up and the other down by as much is the
 * same speed). */
#ifndef V90D_CFG_REPORT_H
#define V90D_CFG_REPORT_H
#include "status.h"
#include "sbuf.h"

void report_connect_text(sbuf_t *b, const st_report_t *r);
void report_end_text(sbuf_t *b, const st_report_t *r);
/* an object, or null when r is not valid; id 0 leaves the Remote ID out */
void report_json(sbuf_t *b, const st_report_t *r, int id);

/* the changing cells of the Connection table, in the order of the page; the
 * key names the cell in the page and in the live reply */
enum { RC_DOWN = 0, RC_UP, RC_RTD, RC_LEVEL, RC_SNR, RC_TXLEVEL, RC_ECHO, RC_RESP, RC_BLOCKS, RC_BLOCKERR,
       RC_RETRAINS, RC_SHIFTS, RC_ID, RC_COUNT };
extern const char *const report_key[RC_COUNT];
extern const char *const report_label[RC_COUNT];
/* a cell's text, and what stands beside it (min and max); plain ASCII, not
 * escaped. "" when there is nothing to show. */
#define REPORT_CELL_MAX 440
void report_cell(const status_t *s, int cell, char *buf, size_t cap);
void report_cell_range(const status_t *s, int cell, char *buf, size_t cap);
/* the far end's ID: printable ASCII as it is, any other octet as <0xNN> */
void report_id(sbuf_t *b, const st_report_t *r);
/* who made the modem that sends this ID; NULL when that is not known */
const char *report_id_name(const st_report_t *r);
/* a tone's level below the strongest one's, 0.1 dB, 0 or less;
 * ST_NO_FIGURE when it was not measured */
int  report_tone(const st_snap_t *p, int tone);
#define TONE_3000 19            /* the tones at 3000 and 3300 Hz */
#define TONE_3300 21

#endif
