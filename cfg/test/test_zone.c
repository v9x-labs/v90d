/* the time zone (zone.h): which rules are taken, and the time they give */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "test.h"
#include "zone.h"

#define CHECK_EQ_S(got, want) do { if (strcmp((got), (want)) != 0) printf("    got:  %s\n    want: %s\n", (got), (want)); CHECK(strcmp((got), (want)) == 0); } while (0)

static const char *at(uint32_t t)
{
    static char s[64];
    sbuf_t b;
    sb_init(&b, s, sizeof s);
    sb_local(&b, t, ' ', 1);
    (void)sb_end(&b);
    return s;
}

int main(void)
{
    static const char *const good[] = { "", "UTC0", "CET-1CEST,M3.5.0,M10.5.0/3", "<-01>1<+00>,M3.5.0/0,M10.5.0/1", "IST-5:30",
        "NST3:30NDT,M3.2.0,M11.1.0", "<+0530>-5:30", "EST5EDT4,M3.2.0/2:00:00,M11.1.0", "ABC+3", "NZST-12NZDT,J60,300/24" };
    static const char *const bad[] = { "CET", "CE-1", "CETCETC-1", "CET-25", "CET-1:60", "CET-1CEST", "CET-1CEST,M3.5.0", "CET-1CEST,M3.5.0,",
        "CET-1CEST,M13.5.0,M10.5.0", "CET-1CEST,M3.6.0,M10.5.0", "CET-1CEST,M3.5.7,M10.5.0", "CET-1CEST,M3.5.0,M10.5.0/25", "CET-1CEST,M3.5.0,M10.5.0 ",
        "<+01-1", "<+01>", "<b>-1", "Europe/Berlin", ":Europe/Berlin", "CET-1 ", "CET-0001", "CET-1CEST,M3.5.0/-1,M10.5.0",
        "CETxxx-1CESTxx,M3.5.0/02:00:00,M10.5.0/03:00:00x" };
    size_t i;
    const char *name;

    for (i = 0; i < sizeof good / sizeof good[0]; i++) { CHECK(zone_ok(good[i])); if (!zone_ok(good[i])) printf("    %s\n", good[i]); }
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) { CHECK(!zone_ok(bad[i])); if (zone_ok(bad[i])) printf("    %s\n", bad[i]); }

    CHECK_EQ_S(at(0), "1970-01-01 00:00:00 UTC");       /* before a zone is set */
    CHECK_EQ_S(zone_word(), "UTC");
    /* the last second of winter and of summer time, and the ones after */
    setenv("TZ", "JST-9", 1);           /* one that was there is replaced, the others stay */
    setenv("OTHER", "kept", 1);
    zone_set("CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK_EQ_S(getenv("TZ"), "CET-1CEST,M3.5.0,M10.5.0/3");
    CHECK_EQ_S(getenv("OTHER"), "kept");
    CHECK_EQ_S(zone_word(), "local");
    CHECK_EQ_S(at(1774745999u), "2026-03-29 01:59:59 CET");
    CHECK_EQ_S(at(1774746000u), "2026-03-29 03:00:00 CEST");
    CHECK_EQ_S(at(1792889999u), "2026-10-25 02:59:59 CEST");
    CHECK_EQ_S(at(1792890000u), "2026-10-25 02:00:00 CET");
    /* another day than UTC's, both ways, and over the end of a year */
    CHECK_EQ_S(at(1798758000u), "2027-01-01 00:00:00 CET");
    zone_set("HST10");
    CHECK_EQ_S(at(1798761600u), "2026-12-31 14:00:00 HST");
    CHECK_EQ_I(zone_ahead(1798761600u, NULL), -36000);
    zone_set("<+14>-14");
    CHECK_EQ_S(at(1798718400u), "2027-01-01 02:00:00 +14");
    /* south of the equator summer is over the new year */
    zone_set("AEST-10AEDT,M10.1.0,M4.1.0/3");
    CHECK_EQ_S(at(1798761600u), "2027-01-01 11:00:00 AEDT");
    CHECK_EQ_I(zone_ahead(1782864000u, &name), 36000); CHECK_EQ_S(name, "AEST");

    /* half hours, ahead (minus in the rule) and behind */
    zone_set("<+0530>-5:30"); CHECK_EQ_I(zone_ahead(1798761600u, NULL), 19800);
    zone_set("<-0330>3:30"); CHECK_EQ_I(zone_ahead(1798761600u, NULL), -12600);
    zone_set("");
    CHECK_EQ_S(at(1798761600u), "2027-01-01 00:00:00 UTC");
    T_REPORT("test_zone");
}
