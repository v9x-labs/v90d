/* See zone.h. */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "zone.h"

extern char **environ;
static int is_set;

/* a number of one to three digits, up to max; NULL when there is none */
static const char *number(const char *p, int min, int max)
{
    int v = 0, n = 0;
    while (*p >= '0' && *p <= '9' && n < 3) { v = v * 10 + *p++ - '0'; n++; }
    return n && v >= min && v <= max ? p : NULL;
}

/* hours, and minutes and seconds after colons */
static const char *clock_time(const char *p)
{
    int i;
    p = number(p, 0, 24);
    for (i = 0; p && *p == ':' && i < 2; i++) p = number(p + 1, 0, 59);
    return p;
}

static const char *zone_name(const char *p)
{
    int quoted = *p == '<', n = 0;
    p += quoted;
    for (;; p++, n++) {
        int letter = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z');
        if (!letter && !(quoted && ((*p >= '0' && *p <= '9') || *p == '+' || *p == '-'))) break;
    }
    if (n < 3 || n > 6 || (quoted && *p++ != '>')) return NULL;
    return p;
}

/* the day and time of a change: Mmonth.week.day, Jday or day, /time */
static const char *change(const char *p)
{
    if (*p == 'M') {
        p = number(p + 1, 1, 12);
        p = p && *p == '.' ? number(p + 1, 1, 5) : NULL;
        p = p && *p == '.' ? number(p + 1, 0, 6) : NULL;
    } else p = *p == 'J' ? number(p + 1, 1, 365) : number(p, 0, 365);
    return p && *p == '/' ? clock_time(p + 1) : p;
}

int zone_ok(const char *p)
{
    if (!*p) return 1;
    if (strlen(p) > ZONE_MAX || (p = zone_name(p)) == NULL) return 0;
    if ((p = clock_time(p + (*p == '-' || *p == '+'))) == NULL) return 0;
    if (!*p) return 1;
    if ((p = zone_name(p)) == NULL) return 0;
    if (*p != ',' && (p = clock_time(p + (*p == '-' || *p == '+'))) == NULL) return 0;
    if (*p != ',' || (p = change(p + 1)) == NULL || *p != ',') return 0;
    p = change(p + 1);
    return p && !*p;
}

/* TZ goes into the environment without setenv(), which would bring 1 KB of
 * the C library into the daemon: the first call copies the list of
 * variables, with room for this one. A longer list is left as it is, and
 * the time is UTC. */
#define VARIABLES 256
void zone_set(const char *rule)
{
    static char tz[3 + ZONE_MAX + 1] = "TZ=", *list[VARIABLES + 2];
    int i, n = 1;
    if (!list[0]) {
        list[0] = tz;
        for (i = 0; environ && environ[i]; i++) {
            if (!strncmp(environ[i], tz, 3)) continue;
            if (n > VARIABLES) { list[0] = NULL; return; }
            list[n++] = environ[i];
        }
        list[n] = NULL;
        environ = list;
    }
    is_set = rule[0] != 0;
    snprintf(tz + 3, sizeof tz - 3, "%s", is_set ? rule : "UTC0");
    tzset();
}

int32_t zone_ahead(uint32_t t, const char **name)
{
    time_t at = (time_t)t;
    struct tm l;
    int32_t d;
    if (name) *name = "UTC";
    if (!is_set || !localtime_r(&at, &l)) return 0;
    if (name) *name = tzname[l.tm_isdst > 0];
    d = l.tm_hour * 3600 + l.tm_min * 60 + l.tm_sec - (int32_t)(t % 86400u);
    /* 1 January 1970 was a Thursday; on another day than UTC's, the
     * difference of the times of day is a day off, the other way */
    if (l.tm_wday != (int)((t / 86400u + 4u) % 7u)) d += d < 0 ? 86400 : -86400;
    return d;
}

void sb_local(sbuf_t *b, uint32_t t, char sep, int named)
{
    const char *name;
    int32_t d = zone_ahead(t, &name);
    sb_time(b, t + (uint32_t)d, sep, named ? " " : "");
    if (named) sb_html(b, name, 8, 0);
}

const char *zone_word(void) { return is_set ? "local" : "UTC"; }
