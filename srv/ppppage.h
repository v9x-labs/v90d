/* The web pages about a line's PPP: /ppp/status and /ppp/status2, the session
 * in progress and its counters, or the last call; /ppp/log, a call of the call
 * log, and /ppp/log.txt, the same as text. Each has the table of what the two
 * sides asked and what came of it, made from the call's packets (ppplog.h).
 * On the pages the two sides are the server (this device) and the client (the
 * computer that connects). */
#ifndef V90D_PPPPAGE_H
#define V90D_PPPPAGE_H
#include "srv.h"

/* n lines, 1 or 2; they stay the caller's */
void ppppage_init(const srv_t *const *ports, int n);
/* the newest call of port p's call log has just been added to it: its
 * figures are put to its PPP log */
void ppppage_ended(int p);
/* httpd_on_ppp's function */
int ppppage_render(void *ctx, int what, int port, uint32_t call, int group, char *buf, size_t cap);

#endif
