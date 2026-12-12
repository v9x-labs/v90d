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
 * Nothing is sent while the URL or the token is empty: the recording
 * waits, and waiting is not a try. Nor while the clock is not set (before
 * CAPUP_CLOCK_FLOOR, the firmware's build time: the box has no battery
 * clock; fw/ntpsync.sh asks NTP every 30 s from the start until it is
 * set, and while a recording waits for it diagsvc asks too, at most once a
 * minute, DIAGSVC_NTP_CMD), for DIAGSVC_CLOCK_WAIT_MS from the first time
 * a recording found it so; after that, while it is still not set, the
 * client runs with -D: the build time stands for the time of day (capup.h:
 * a certificate that expired before the build is refused), the chain to
 * X1 or X2 and the name are checked, and the result says "certificate
 * dates not checked: clock not set".
 *
 * The request: one HTTP/1.1 POST over TLS to the URL (https:// only),
 * the token in the header [diag] token_header, the body
 * multipart/form-data, streamed as it is made:
 *   serial  the box: its LAN interface's hardware address
 *   fw      the firmware's version
 *   call    "<port>-<n>": the port and the call's number since start-up
 *   ended   when the call ended, UTC, ISO 8601 (2026-12-11T10:22:33Z)
 *           (with no clock a time in 1970, sent as it is)
 *   diag    file diag.json, application/json: the diagnostics
 *   cap     file startup.cap, application/octet-stream: the recording
 *           file as it is (V90DLIN1)
 * The text fields are printable ASCII, DIAGSVC_FIELD_MAX characters at
 * most (diagsvc_field). The server's answer:
 *   2xx           sent; {"stored":"NAME"} in the body names what it kept
 *   401           the token is not good: final, the recording dropped
 *   400, 413      the server will not take it: final, dropped
 *   429           too many: tried again after its Retry-After (at most
 *                 DIAGSVC_RETRY_AFTER_MAX_S), within the tries
 *   408, 5xx      tried again; so is a connection, TLS or certificate
 *                 failure (nothing is sent on a bad certificate)
 *   anything else final, dropped
 *
 * The send is a child process (its own process group, stopped whole). It
 * makes the request and runs the TLS client (capup.h) as a new program:
 * the daemon's own file run as "v90capup HOST PORT", the request on its
 * standard input, its answer on its standard output. The token is in the
 * request only, never on a command line. The daemon never waits on it.
 * Daemon only; ours. */
#ifndef V90D_SRV_DIAGSVC_H
#define V90D_SRV_DIAGSVC_H
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "config.h"

#define DIAGSVC_BODY_MAX     (2u * 1024u * 1024u)   /* the server's limit; a 40 s recording's body is some 970 KB */
#define DIAGSVC_TRIES        3
#define DIAGSVC_FIRST_MS     5000u      /* after the call, the lines free */
#define DIAGSVC_RETRY_MS     60000u     /* the wait after try n is n times this */
#define DIAGSVC_RUN_MAX_MS   180000u    /* a try that takes longer is stopped (failed) */
#define DIAGSVC_CLOCK_WAIT_MS 120000u  /* the clock not set this long: sent with its dates not checked */
#define DIAGSVC_NTP_CMD      "ntpd -q -p pool.ntp.org"  /* asked while a recording waits for the clock */
#define DIAGSVC_NTP_EVERY_MS 60000u     /* not more often than this */
#define DIAGSVC_RETRY_AFTER_MAX_S 3600u /* the longest Retry-After honoured */
#define DIAGSVC_FIELD_MAX    64         /* a text field's characters, at most */
#define DIAGSVC_NAME_MAX     80         /* the server's name for what it stored, as shown */
#define DIAGSVC_CAPUP_NAME   "v90capup" /* argv[0] that makes the daemon's file the TLS client */

/* where to send, the token's header and the token ("" none: nothing is
 * sent while the URL or the token is empty; the recording waits); copied */
void diagsvc_config(const char *url, const char *header, const char *token);
/* the box's text fields: serial (diagsvc_field cleans it) and fw; copied */
void diagsvc_set_box(const char *serial, const char *fw);
/* A recording to send: cap (cap_len octets) and json (json_len) stay
 * the caller's and unchanged until it is sent or dropped (seq names it,
 * diagcap_t.seq). call is its "call" field, end_ms when the call ended on
 * the now_ms clock. Replaces any not yet sent. */
void diagsvc_offer(const uint8_t *cap, size_t cap_len, const char *json, size_t json_len,
                   uint32_t seq, const char *call, uint32_t end_ms, uint32_t now_ms);
/* Call often (every 10 ms block is fine): lines_free 0 stops a send under
 * way; current_seq is the recorder's diagcap_t.seq: a recording with
 * another is no longer the newest and is dropped. */
void diagsvc_poll(uint32_t now_ms, int lines_free, uint32_t current_seq);
/* forget the recording, stopping a send under way (the switch turned off) */
void diagsvc_cancel(void);
void diagsvc_drop(void);
/* the last outcome in words for the status page, NULL before any */
const char *diagsvc_result(void);
/* 1 while a recording waits to be sent or is being sent */
int  diagsvc_pending(void);
int  diagsvc_delivered(void); /* last offer received a 2xx */
/* end the child, if any (the daemon stops) */
void diagsvc_stop(void);

/* A text field's value from src: printable ASCII (0x20..0x7e; anything
 * else becomes '?'), cut at DIAGSVC_FIELD_MAX. Its length. */
size_t diagsvc_field(char dst[DIAGSVC_FIELD_MAX + 1], const char *src);

/* The server's answer (its first octets, n of them) read: status the HTTP
 * status code; retry_after its Retry-After in seconds (delta-seconds
 * only), -1 none; stored the "stored" member of a JSON object in the body
 * (chunked or not), "" none, kept to [A-Za-z0-9._:+/-] (others '_') and
 * DIAGSVC_NAME_MAX characters. 0, or -1 when it is not an HTTP answer. */
typedef struct {
    int  status;
    long retry_after;
    char stored[DIAGSVC_NAME_MAX + 1];
} diagsvc_reply_t;
int diagsvc_parse_reply(const char *buf, size_t n, diagsvc_reply_t *out);

/* tests: the program run as the TLS client (argv[0] DIAGSVC_CAPUP_NAME,
 * then HOST PORT), NULL the daemon's own file; the waits, in ms, before
 * the first try and after each failed one (count DIAGSVC_TRIES), NULL the
 * defaults; the time of day, NULL time(); the wait for an unset clock
 * before -D, 0 DIAGSVC_CLOCK_WAIT_MS */
void diagsvc_set_prog(const char *prog);
void diagsvc_set_waits(const uint32_t *ms);
void diagsvc_set_clock(time_t (*now)(void));
void diagsvc_set_clock_wait(uint32_t ms);
/* tests: the command NTP is asked with (NULL never asked), and how often
 * at most (0 DIAGSVC_NTP_EVERY_MS) */
void diagsvc_set_ntp(const char *cmd, uint32_t every_ms);

#endif
