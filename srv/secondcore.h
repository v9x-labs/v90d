/* The calls of the phone ports on the second processor core of the DVF99
 * (core/core.c, driver /dev/v90core), for the lines with second_core = on.
 *
 * A call starts on this processor. Once the core runs, the call's line half
 * (dce_line.h) is handed over between two blocks, and from then on the line
 * driver passes the samples to the core by itself; PPP and everything else
 * stay here. At the call's end the line half comes back, so that the reports
 * read it as they always did. The core is started when a phone is picked up
 * and stopped when all are back on hook.
 *
 * Without the driver, or after two faults within ten minutes, the calls run
 * on this processor as if the setting were off. A fault ends the calls that
 * the core has; the next one starts it afresh. */
#ifndef V90D_SRV_SECONDCORE_H
#define V90D_SRV_SECONDCORE_H
#include "line.h"
#include "srv.h"

typedef void (*secondcore_log_fn)(int level, const char *fmt, ...);

/* s, line: one for each of n ports, valid until secondcore_stop */
void secondcore_init(srv_t *s, line_t *line, int n, secondcore_log_fn log);
/* port p's block was read (line_read2) and is about to be given to srv_run_lin */
void secondcore_block(int p);
/* it was, and its answer is written; linear: the line gives linear samples */
void secondcore_after(int p, int linear, uint32_t now_ms);
void secondcore_stop(void);

#endif
