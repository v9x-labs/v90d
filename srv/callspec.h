/* The start-up picture of a call: a spectrogram of the first seconds each
 * way, from the answer (or the dial) to data mode, made by libv90modem's
 * helper (v90m_spec_*) and kept as a small file for the call's page
 * (cfg/httpd.h, GET /calls/spec). No audio is kept: band levels only, and
 * nothing after data mode starts.
 *
 * A call owner (srv.c for the phone ports, dialout.c for the FXO line)
 * holds a callspec_t next to its call object, calls callspec_begin right
 * after dce_init, callspec_watch after every sample and callspec_end when
 * the call is over. The daemon then writes it with callspec_store.
 * Ours; written for this project. */
#ifndef V90D_SRV_CALLSPEC_H
#define V90D_SRV_CALLSPEC_H
#include <stdint.h>
#include "dce.h"

/* where the daemon keeps the pictures (tmpfs: gone with a restart of the
 * box, as the call history is), and how many per port */
#define CALLSPEC_DIR  "/tmp/v90d.spec"
#define CALLSPEC_KEEP 4
/* one V9SP block of a full picture: the 14-octet header and the levels */
#define CALLSPEC_BLOCK_MAX ((unsigned)V90M_SPEC_HDR + (unsigned)V90M_SPEC_SLICES * V90M_SPEC_BANDS)

typedef struct {
    v90m_spec_t rx, tx;         /* what the modem heard, what it sent */
    v90m_t     *m;              /* attached to this modem, NULL = none */
    int         live;           /* still taking levels */
    int         kept;           /* this call has a picture */
    int         ready;          /* made empty ahead (callspec_ready) and not used
                                   since: 1 rx, 2 tx */
} __attribute__((aligned(DCE_PAGE))) callspec_t;    /* whole pages, as dce_line_t */

/* A call's modem was just made (m = dce_t.modem; NULL when the modem
 * refused its configuration): both pictures empty and attached to it.
 * Nothing is kept when there is no modem or the helper refuses. Returns
 * the octets it cleared: each half not made ready ahead, 64 kB. */
size_t callspec_begin(callspec_t *p, v90m_t *m);
/* While no call is running: one half (part 0 rx, 1 tx) made empty ahead
 * of the next call, whose callspec_begin then leaves it as it is, so that
 * the clear is not in the sample of the answer. The last call's picture
 * is gone with it (kept 0). Returns the octets cleared (64 kB). */
size_t callspec_ready(callspec_t *p, int part);
/* After each sample: once the call has left its start-up (dce_state_t past
 * DCE_TRAINING: data mode, or the end), both are frozen. The library freezes
 * them itself at data mode and the end (0.8.11); this keeps it so on our
 * side too, and a second v90m_spec_freeze changes nothing. */
void callspec_watch(callspec_t *p, int dce_state);
/* The call is over: both frozen and taken off the modem. */
void callspec_end(callspec_t *p);

/* Write the picture of call number `call` of port 1, 2 or 3 (the FXO line)
 * to dir/<port>-<call>.bin (dir NULL: CALLSPEC_DIR, made if missing): the
 * received block, then the sent one. Written to a temporary name and
 * renamed, so a reader sees all of it or none. Then only the newest keep
 * pictures of that port stay. 0, or -1 with errno (nothing written). */
int  callspec_store(const char *dir, int port, uint32_t call, const callspec_t *p, int keep);
/* Remove every picture in dir (NULL: CALLSPEC_DIR): at the daemon's start,
 * whose call numbers begin again at 1. */
void callspec_clear(const char *dir);

#endif
