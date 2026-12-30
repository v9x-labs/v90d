/* v90d/cfg - the time zone the pages show the time in.
 *
 * A zone is a rule as POSIX has it for the variable TZ: the zone's short
 * name, the hours it is behind UTC (so west is plus), and where the clocks
 * change, the name of the summer time and the two dates:
 *   CET-1CEST,M3.5.0,M10.5.0/3    the last Sunday of March (month 3, week 5
 *                                 for the last, day 0) and of October, there
 *                                 at 3:00, at 2:00 where no hour is given
 *   <+0530>-5:30                  a name with digits stands in < >
 * The empty rule is UTC. The C library works the time out. */
#ifndef V90D_CFG_ZONE_H
#define V90D_CFG_ZONE_H

#include "sbuf.h"

#define ZONE_MAX 47             /* characters of a rule */

/* 1: rule is one (or empty), of the kind every C library here takes: names
 * of 3 to 6 characters, hours up to 24 */
int  zone_ok(const char *rule);
/* from now on the time is shown by this rule */
void zone_set(const char *rule);
/* seconds the zone is ahead of UTC at t (seconds since 1970); *name its
 * short name then (name may be NULL) */
int32_t zone_ahead(uint32_t t, const char **name);
/* the zone's date and time of t: 2026-01-31, sep, 23:59:59, and with named
 * set a blank and the zone's short name */
void sb_local(sbuf_t *b, uint32_t t, char sep, int named);
/* what a table's heading says of its times: "UTC", or "local" with a zone set */
const char *zone_word(void);

#endif
