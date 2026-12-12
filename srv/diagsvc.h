/* Sending a start-up recording (diagcap.h) and its diagnostics
 * (diagjson.h) to the owner's diagnosis server, [diag] upload_url.
 *
 * Only when every line of the box is free (no call, none ringing, the
 * dial-out modem idle): a line that becomes busy stops a send under way at
 * once (it is tried again later, not counted). One recording at a time,
 * the newest: a new one replaces one not yet sent. DIAGSVC_TRIES tries,
 * DIAGSVC_FIRST_MS after the call and then further apart
 * (DIAGSVC_RETRY_MS), and then it is dropped.
 *
 * The request: POST to the URL, the box's token in the header
 * DIAGSVC_TOKEN_HEADER (none when no token is set), Content-Type
 * application/json, one object:
 *   {"diag":{...diagjson...},"cap_octets":N,"cap_base64":"..."}
 * the recording file whole in base64 (the image's wget sends a body only
 * up to its first zero octet, so the binary file cannot go as it is).
 * The server answers 200 or 204 for success; anything else (another 2xx
 * included, as busybox wget reads it) is a failed try.
 *
 * The send is a child process: the image's busybox wget (http:// or
 * https://; its TLS checks no certificate), fed the body on its standard
 * input by the child that forked it. The daemon never waits on it. Daemon
 * only; ours. */
#ifndef V90D_SRV_DIAGSVC_H
#define V90D_SRV_DIAGSVC_H
#include <stddef.h>
#include <stdint.h>
#include "config.h"

/* Placeholders until the server's terms are agreed: the header the token
 * goes in, and the largest body the box sends (a 40 s recording's is
 * 1280012 octets of base64 and the diagnostics, some 1.3 MB). */
#define DIAGSVC_TOKEN_HEADER CFG_DIAG_TOKEN_HEADER
#define DIAGSVC_BODY_MAX     (2u * 1024u * 1024u)
#define DIAGSVC_TRIES        3
#define DIAGSVC_FIRST_MS     5000u      /* after the call, the lines free */
#define DIAGSVC_RETRY_MS     60000u     /* the wait after try n is n times this */
#define DIAGSVC_RUN_MAX_MS   180000u    /* a try that takes longer is stopped (failed) */

/* where to send and the token ("" none: nothing is sent while the URL is
 * empty; the recording waits); copied */
void diagsvc_config(const char *url, const char *token);
/* A recording to send: cap (cap_len octets) and json (json_len) stay
 * the caller's and unchanged until it is sent or dropped (seq names it,
 * diagcap_t.seq). Replaces any not yet sent. */
void diagsvc_offer(const uint8_t *cap, size_t cap_len, const char *json, size_t json_len,
                   uint32_t seq, uint32_t now_ms);
/* Call often (every 10 ms block is fine): lines_free 0 stops a send under
 * way; current_seq is the recorder's diagcap_t.seq: a recording with
 * another is no longer the newest and is dropped. */
void diagsvc_poll(uint32_t now_ms, int lines_free, uint32_t current_seq);
/* forget the recording, stopping a send under way (the switch turned off) */
void diagsvc_drop(void);
/* the last outcome in words for the status page, NULL before any */
const char *diagsvc_result(void);
/* 1 while a recording waits to be sent or is being sent */
int  diagsvc_pending(void);
/* end the child, if any (the daemon stops) */
void diagsvc_stop(void);
/* tests: the program run in wget's place (the same arguments), NULL the
 * image's wget; and the waits, in ms, before the first try and after
 * each failed one (count DIAGSVC_TRIES), NULL the defaults */
void diagsvc_set_prog(const char *prog);
void diagsvc_set_waits(const uint32_t *ms);

#endif
