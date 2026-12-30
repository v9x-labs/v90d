/* v90capup (capup.c), the start-up recording's TLS client, and what the
 * daemon's sender (diagsvc.c) shares with it.
 *
 *   v90capup [-D] HOST PORT
 *   v90capup -p HOST PORT        plain HTTP: no TLS, nothing is checked
 *
 * (the daemon's own file run with argv[0] "v90capup": main.c hands it to
 * capup_main, so the box carries no second copy of the C library)
 *
 * connects to HOST:PORT, makes a TLS 1.2 connection, checks the server's
 * certificate chain against the roots compiled into it (ISRG Root X1 and
 * X2, roots/) and its name against HOST, then sends what comes on its
 * standard input (the whole HTTP request, the daemon's) and writes the
 * server's answer on its standard output (its first CAPUP_REPLY_MAX
 * octets). The token is in the request: nothing secret is on its command
 * line. A failure is one line on standard error, in words for the status
 * page, and the exit status says which kind (CAPUP_*). Nothing on standard
 * input at all: the connection and the certificate are checked, nothing is
 * sent (on the box: v90capup netstalgia.online 443 </dev/null).
 *
 * The certificate's dates need the time of day: before CAPUP_CLOCK_FLOOR,
 * the firmware's build time (build/build_epoch.h), the clock is taken as
 * not set yet (the box has no battery clock; NTP sets it after start,
 * srv/ntpsvc.h) and nothing is tried. -D, for a box whose clock NTP has
 * not set (diagsvc gives it DIAGSVC_CLOCK_WAIT_MS first): the clock is not
 * looked at, and the build time stands for it: a certificate of the chain
 * that expired before it is refused, one issued after it is not (the time
 * of day is later than the build, whatever the clock says). The chain to
 * X1 or X2 and the name are checked as always. What -D lets through is a
 * certificate that expired after the build, and only on a box without a
 * clock. Ours. */
#ifndef V90D_SRV_CAPUP_H
#define V90D_SRV_CAPUP_H

#ifndef CAPUP_CLOCK_FLOOR
#include "build_epoch.h"
#define CAPUP_CLOCK_FLOOR V90D_BUILD_EPOCH  /* the build time: earlier is a clock not set */
#endif
#define CAPUP_CONNECT_S  20             /* to connect, each address */
#define CAPUP_IO_S       30             /* the longest wait for the server to take or give anything */
#define CAPUP_REPLY_MAX  8192           /* the answer passed on; the rest is read and dropped */

enum {
    CAPUP_OK = 0,       /* the request went (or as much as the server took) and its answer is on stdout */
    CAPUP_USAGE = 1,
    CAPUP_NET = 2,      /* name, connection, sending or receiving */
    CAPUP_CLOCK = 3,    /* the clock is not set: nothing tried */
    CAPUP_CERT = 4,     /* the server's certificate is not good: nothing sent */
    CAPUP_TLS = 5       /* the TLS connection failed otherwise: nothing sent */
};

/* the client: argc and argv as main's (argv[0] not read); the exit status */
int capup_main(int argc, char **argv);

#endif
