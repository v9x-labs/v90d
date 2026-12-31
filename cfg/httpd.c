/* v90d/cfg - minimal HTTP/1.0 status and settings server. See httpd.h.
 *
 * Written from RFC 1945 (and RFC 7617 for Basic authentication). A
 * connection walks through these states:
 *
 *   RECV    collect the request head (up to the empty line) in rx[]
 *   BODY    only for a post of the settings form: collect Content-Length
 *           octets of body. They go into tx[], which is idle until the
 *           answer is built, and are decoded into a config on the stack
 *           before the answer overwrites them.
 *   SEND    push the response, built in one piece in tx[]
 *   LINGER  our side is shut down; discard what the client still sends
 *           until it closes, so that closing does not reset the connection
 *           under a response the client has not read yet
 *   TURN    only during a call (httpd_in_call): something is to be answered
 *           and waits until it is this connection's turn
 *
 * Each state but TURN has a deadline. All socket calls are non-blocking and a
 * connection gets a bounded amount of work per httpd_poll(). */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "httpd.h"
#include "cfg_util.h"
#include "sbuf.h"
#include "page.h"
#include "page_gz.h"          /* made by mkpagegz.sh: /ui.css and /ui.js, gzipped */
#include "vpn.h"

enum { HC_FREE = 0, HC_RECV, HC_BODY, HC_SEND, HC_LINGER, HC_WAIT /* held for the owner: dcnow_wait */, HC_TURN };
enum { TURN_HEAD = 0, TURN_BODY, TURN_LATE /* 408 */, TURN_LONG /* 431 */ };     /* what is to be answered */
enum { V_ERROR = 0, V_HTML, V_JSON, V_CONFIG, V_HTML2, V_JSON2 /* port 2 */, V_CALLS, V_BBS, V_LOG, V_CALL_LOG, V_CALL_JSON, V_SYSLOG, V_CALL_SPEC, V_LIVE, V_LIVE_LOG, V_PPP, V_PPP2, V_PPP_LOG, V_PPP_TEXT, V_NTP };
enum { M_GET, M_HEAD, M_POST, M_OTHER };

#define CRED_MAX (6 + CFG_SECRET_MAX)   /* "admin:" and the longest password */

/* the body of a post waits in tx[], and every page fits a response */
typedef char httpd_post_fits_tx[HTTPD_POST_MAX <= HTTPD_TX_MAX && VPN_PROFILE_MAX + 12 <= HTTPD_TX_MAX ? 1 : -1];
typedef char httpd_pages_fit[HTTPD_BODY_MAX >= STATUS_HTML_MAX && HTTPD_BODY_MAX >= STATUS_JSON_MAX &&
                             HTTPD_BODY_MAX >= CFG_TEXT_REDACTED_MAX &&
                             HTTPD_BODY_MAX >= SETTINGS_HTML_MAX && HTTPD_BODY_MAX >= FIRMWARE_HTML_MAX ? 1 : -1];

static const char CT_TEXT[] = "text/plain; charset=us-ascii";
static const char CT_HTML[] = "text/html; charset=utf-8";
static const char CT_JS[]   = "text/javascript; charset=us-ascii";
static const char CT_CSS[]  = "text/css; charset=us-ascii";
static const char CT_BIN[]  = "application/octet-stream";
/* extra header lines of some answers */
static const char ALLOW_READ[] = "Allow: GET, HEAD\r\n";
static const char ALLOW_FORM[] = "Allow: GET, HEAD, POST\r\n";
static const char CHALLENGE[]  = "WWW-Authenticate: Basic realm=\"v90d settings\"\r\n";

static int expired(uint32_t now, uint32_t deadline)
{
    return (int32_t)(now - deadline) >= 0;      /* correct across wrap */
}

static const char *reason(int code)
{
    switch (code) {
    case 200: return "OK";
    case 302: return "Found";
    case 303: return "See Other";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 409: return "Conflict";
    case 411: return "Length Required";
    case 413: return "Request Entity Too Large";
    case 415: return "Unsupported Media Type";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    case 502: return "Bad Gateway";
    case 503: return "Service Unavailable";
    case 504: return "Gateway Timeout";
    default:  return "Internal Server Error";
    }
}

static void conn_close(httpd_conn_t *c)
{
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
    if (c->file_fd >= 0) close(c->file_fd);
    c->audio_port = 0;
    c->fax_id = 0;
    c->file_fd = -1; c->file_left = 0;
    c->state = HC_FREE;
    c->rx_len = c->tx_off = c->tx_end = 0;
    c->body_len = c->body_want = 0;
}

/* extra: further header lines, each with its CR LF, or NULL */
static void put_head(sbuf_t *s, int code, const char *ctype, size_t clen, const char *extra)
{
    sb_puts(s, "HTTP/1.0 "); sb_u64(s, (uint64_t)code); sb_putc(s, ' ');
    sb_puts(s, reason(code));
    sb_puts(s, "\r\nServer: v90d\r\nContent-Type: "); sb_puts(s, ctype);
    sb_puts(s, "\r\nContent-Length: "); sb_u64(s, clen);
    sb_puts(s, "\r\nConnection: close\r\n");
    /* the script is the same for everyone and named with the firmware's
     * version (page.h): kept by the browser; everything else never */
    sb_puts(s, ctype == CT_JS || ctype == CT_CSS ? "Cache-Control: max-age=86400\r\n" : "Cache-Control: no-store\r\n");
    sb_puts(s, ""
               "X-Content-Type-Options: nosniff\r\n"
               "Content-Security-Policy: default-src 'none'; style-src 'self' 'unsafe-inline'; script-src 'self';"
               " connect-src 'self'; form-action 'self'; frame-ancestors 'none'\r\n");
    if (extra) sb_puts(s, extra);
    sb_puts(s, "\r\n");
}

/* "<code> <reason>\n", then the note as a second line if there is one */
static int error_body(int code, const char *note, char *buf, size_t cap)
{
    sbuf_t s;
    sb_init(&s, buf, cap);
    sb_u64(&s, (uint64_t)code); sb_putc(&s, ' '); sb_puts(&s, reason(code)); sb_putc(&s, '\n');
    if (note) { sb_puts(&s, note); sb_putc(&s, '\n'); }
    return sb_end(&s);
}

static void do_send(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    ssize_t r = c->tx_off == c->tx_end ? 0 :
                send(c->fd, c->tx + c->tx_off, c->tx_end - c->tx_off, MSG_NOSIGNAL);
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) h->stats.tx_stalls++;
        else if (errno != EINTR) conn_close(c);
        return;
    }
    c->tx_off += (size_t)r;
    if (c->tx_off < c->tx_end) { h->stats.tx_stalls++; return; }
    if (c->audio_port) {
        size_t n = 0, left = c->audio_len - c->audio_off;
        int truncated;
        const uint8_t *data = h->full_audio && h->cfg->admin_password[0] && h->cfg->diag_full ?
            h->full_audio(c->audio_port, c->audio_call, &n, &truncated) : NULL;
        if (!data || n != c->audio_len) { conn_close(c); return; }
        r = send(c->fd, data + c->audio_off, left < HTTPD_TX_MAX ? left : HTTPD_TX_MAX, MSG_NOSIGNAL);
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) return;
        if (r <= 0) { conn_close(c); return; }
        c->deadline = now + h->tx_timeout_ms;
        c->audio_off += (size_t)r;
        if (c->audio_off < n) return;
        c->audio_port = 0;
    }
    if (c->fax_id && h->fax.tiff) {
        /* the fax's next piece, sent at the next poll; the fax may have gone meanwhile */
        size_t left = c->fax_len - c->fax_off;
        size_t n = left ? h->fax.tiff(h->fax.ctx, c->fax_id, c->fax_off, (uint8_t *)c->tx, left < HTTPD_TX_MAX ? left : HTTPD_TX_MAX) : 0;
        c->deadline = now + h->tx_timeout_ms;
        if (n) { c->fax_off += n; c->tx_off = 0; c->tx_end = n; return; }
        if (left) { conn_close(c); return; }
        h->fax.act(h->fax.ctx, c->fax_id, HTTPD_FAX_DONE);
        c->fax_id = 0;
    }
    if (c->file_fd >= 0) {
        /* a file after the head (/calls/spec): its next piece, sent at the next poll */
        ssize_t k = 0;
        if (c->file_left) {
            do k = read(c->file_fd, c->tx, c->file_left < HTTPD_TX_MAX ? c->file_left : HTTPD_TX_MAX);
            while (k < 0 && errno == EINTR);
        }
        if (k > 0) { c->file_left -= (size_t)k; c->tx_off = 0; c->tx_end = (size_t)k; return; }
        close(c->file_fd); c->file_fd = -1;
        if (c->file_left) { conn_close(c); return; }   /* it came up short of its length: cut */
    }
    /* all sent: end of our stream, then wait for the client to finish */
    shutdown(c->fd, SHUT_WR);
    c->state = HC_LINGER;
    c->deadline = now + h->linger_ms;
}

/* Start sending a response whose body of blen octets is already in place
 * in tx[], behind the room kept for the head: the head is now put right in
 * front of it. blen < 0 (a renderer that did not fit: cannot happen) turns
 * the answer into a 500. clen is the Content-Length: blen, or more for a
 * body whose first blen octets are in place and the rest c->file_fd's
 * (do_send). */
static void finish_len(httpd_t *h, httpd_conn_t *c, int code, const char *ctype, const char *extra,
                       int blen, size_t clen, int head_only, uint32_t now)
{
    char head[HTTPD_HDR_RESERVE];
    char *body = c->tx + HTTPD_HDR_RESERVE;
    sbuf_t s;
    int hlen;

    if (blen < 0) {
        code = 500; ctype = CT_TEXT; extra = NULL;
        blen = error_body(code, NULL, body, HTTPD_BODY_MAX);
        clen = (size_t)blen;
    }
    sb_init(&s, head, sizeof head);
    put_head(&s, code, ctype, clen, extra);
    hlen = sb_end(&s);
    if (hlen < 0) { conn_close(c); return; }
    memcpy(body - hlen, head, (size_t)hlen);

    if (code == 200) h->stats.ok++;
    else if (code >= 400) h->stats.bad++;
    c->tx_off = (size_t)(HTTPD_HDR_RESERVE - hlen);
    c->tx_end = HTTPD_HDR_RESERVE + (head_only ? 0u : (size_t)blen);
    c->state = HC_SEND;
    c->deadline = now + h->tx_timeout_ms;
    do_send(h, c, now);
}

static void finish(httpd_t *h, httpd_conn_t *c, int code, const char *ctype, const char *extra,
                   int blen, int head_only, uint32_t now)
{
    finish_len(h, c, code, ctype, extra, blen, blen < 0 ? 0u : (size_t)blen, head_only, now);
}

/* a short plain-text answer: the status line again, and a note if any */
static void respond_text(httpd_t *h, httpd_conn_t *c, int code, const char *extra, const char *note,
                         int head_only, uint32_t now)
{
    int blen = error_body(code, note, c->tx + HTTPD_HDR_RESERVE, HTTPD_BODY_MAX);
    finish(h, c, code, CT_TEXT, extra, blen, head_only, now);
}

/* "port=1&call=7", in either order and both needed: 1 when it is that */
static int call_query(const char *q, size_t n, int *port, uint32_t *number)
{
    size_t i = 0;
    int seen = 0;
    while (q && i < n) {
        int which = n - i > 5 && memcmp(q + i, "port=", 5) == 0 ? 1 : n - i > 5 && memcmp(q + i, "call=", 5) == 0 ? 2 : 0;
        uint32_t v = 0;
        size_t first;
        if (!which || (seen & which)) return 0;
        first = i += 5;
        while (i < n && q[i] >= '0' && q[i] <= '9' && v < 100000000u) v = v * 10u + (uint32_t)(q[i++] - '0');
        if (i == first || (i < n && q[i] != '&')) return 0;
        if (which == 1) *port = v <= (uint32_t)STATUS_PORTS ? (int)v : 0;
        else *number = v;
        seen |= which;
        if (i < n) i++;
    }
    return seen == 3;
}

/* "id=5&page=1&from=0" in any order: 1 when each of the names, n_names of
 * them (4 at most), is there once with a number, and nothing else is */
static int num_query(const char *q, size_t n, const char *const *names, int n_names, uint32_t *v)
{
    unsigned seen = 0;
    size_t i = 0;
    while (q && i < n) {
        int k;
        size_t l = 0, first;
        uint32_t x = 0;
        for (k = 0; k < n_names; k++) {
            l = strlen(names[k]);
            if (n - i > l && memcmp(q + i, names[k], l) == 0 && q[i + l] == '=') break;
        }
        if (k == n_names || (seen >> k & 1u)) return 0;
        first = i += l + 1;
        while (i < n && q[i] >= '0' && q[i] <= '9' && x < 100000000u) x = x * 10u + (uint32_t)(q[i++] - '0');
        if (i == first || (i < n && q[i] != '&')) return 0;
        v[k] = x;
        seen |= 1u << k;
        if (i < n) i++;
    }
    return seen == (1u << n_names) - 1u;
}

/* GET /calls/spec?port=N&call=M: the call's start-up picture as the daemon
 * keeps it (srv/callspec.h), the first piece of it now and the rest as the
 * connection takes it (do_send). */
static void spec_send(httpd_t *h, httpd_conn_t *c, int head_only, uint32_t now)
{
    char path[300], *body = c->tx + HTTPD_HDR_RESERVE;
    struct stat st;
    int port = 0, fd;
    uint32_t number = 0;
    ssize_t k;
    size_t want;
    if (!call_query(h->query, h->query_len, &port, &number) || port < 1) {
        respond_text(h, c, 400, NULL, "Say which call: port=1, 2 or 3 and call=N.", head_only, now);
        return;
    }
    if (!h->spec_dir || snprintf(path, sizeof path, "%s/%d-%lu.bin", h->spec_dir, port, (unsigned long)number) >= (int)sizeof path
        || (fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC)) < 0) {
        respond_text(h, c, 404, NULL, "No start-up picture kept for this call.", head_only, now);
        return;
    }
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (uintmax_t)st.st_size > HTTPD_SPEC_MAX) {
        close(fd);
        respond_text(h, c, 404, NULL, "No start-up picture kept for this call.", head_only, now);
        return;
    }
    want = (size_t)st.st_size < HTTPD_BODY_MAX ? (size_t)st.st_size : HTTPD_BODY_MAX;
    do k = head_only ? 0 : read(fd, body, want); while (k < 0 && errno == EINTR);
    if (k < 0) { close(fd); respond_text(h, c, 500, NULL, NULL, head_only, now); return; }
    if (head_only) close(fd);
    else { c->file_fd = fd; c->file_left = (size_t)st.st_size - (size_t)k; }
    finish_len(h, c, 200, CT_BIN, NULL, (int)k, (size_t)st.st_size, head_only, now);
}

/* GET /syslog: the log of /log in the frame of the pages, under Status. As
 * much of its end as fits once escaped, from the start of a line, the
 * newest at the bottom; the whole file is a click away (Download log). The
 * raw log is read into the page's own buffer and escaped from its far end
 * forward: a character never takes less room escaped, so what is written
 * cannot catch up with what is still to be read. */
static size_t html_width(char ch) { return ch == '&' ? 5u : ch == '<' || ch == '>' ? 4u : 1u; }

static int render_syslog(httpd_t *h, char *buf, size_t cap)
{
    static const char tail[] = "</pre></section>\n" PAGE_END;
    sbuf_t b;
    char *raw;
    int n = 0;
    size_t room, i, start, need = 0;

    sb_init(&b, buf, cap);
    page_top(&b, "system log", "", PAGE_TAB_SYSLOG, NULL);
    sb_puts(&b, "<div class=head><h1>System Log</h1><a href=/calls>Call log</a></div>"
                "<section><h2>Recent Events<a href=\"/log\" download=\"v90d-log.txt\">Download log</a></h2>\n"
                "<pre class=\"log\">");
    if (b.ovf) return -1;
    room = b.len + sizeof tail + 40 < cap ? cap - b.len - sizeof tail - 40 : 0;
    raw = buf + b.len;
    if (h->diag && room) n = h->diag(h->diag_ctx, raw, room);
    if (n < 0) n = 0;
    if (n > 0 && (size_t)n > room - 1) n = (int)room - 1;
    start = (size_t)n;
    while (start > 0) {                 /* from the end back, while it fits */
        size_t w = html_width(raw[start - 1]);
        if (need + w > room) break;
        need += w;
        start--;
    }
    while (start > 0 && start < (size_t)n && raw[start - 1] != '\n') start++;
    n -= (int)start;
    memmove(buf + cap - (size_t)n, raw + start, (size_t)n);
    raw = buf + cap - (size_t)n;
    for (i = 0; i < (size_t)n; ) {
        size_t k = i;                       /* a run of plain text in one move */
        while (k < (size_t)n && raw[k] >= 32 && raw[k] < 127 && html_width(raw[k]) == 1) k++;
        if (k > i) { memmove(b.p + b.len, raw + i, k - i); b.len += k - i; i = k; continue; }
        if (raw[i] == '&') sb_puts(&b, "&amp;");
        else if (raw[i] == '<') sb_puts(&b, "&lt;");
        else if (raw[i] == '>') sb_puts(&b, "&gt;");
        else sb_putc(&b, raw[i] == '\n' || raw[i] == '\t' ? raw[i] : '?');
        i++;
    }
    if (!n) sb_puts(&b, h->diag ? "(the log is empty)" : "(this box keeps no log)");
    sb_puts(&b, tail);
    return b.ovf ? -1 : (int)b.len;
}

/* one of the status views, or with V_ERROR the plain answer for code */
static void respond(httpd_t *h, httpd_conn_t *c, int code, int view, int head_only, uint32_t now)
{
    char *body = c->tx + HTTPD_HDR_RESERVE;

    switch (view) {
    case V_HTML:
    case V_HTML2:
        if (h->status2) {
            const status_t *both[2];
            both[0] = h->status; both[1] = h->status2;
            finish(h, c, code, CT_HTML, NULL, status_render_ports(both, view == V_HTML2, body, HTTPD_BODY_MAX),
                   head_only, now);
        } else {
            finish(h, c, code, CT_HTML, NULL, status_render_html(h->status, body, HTTPD_BODY_MAX),
                   head_only, now);
        }
        break;
    case V_CALLS: {
        const status_t *both[STATUS_PORTS];
        both[0] = h->status; both[1] = h->status2; both[2] = h->status_fxo;
        finish(h, c, code, CT_HTML, NULL, status_render_calls(both, body, HTTPD_BODY_MAX), head_only, now);
        break;
    }
    case V_CALL_LOG:
    case V_CALL_JSON: {
        const status_t *both[STATUS_PORTS];
        int port, n; uint32_t number;
        both[0] = h->status; both[1] = h->status2; both[2] = h->status_fxo;
        n = call_query(h->query, h->query_len, &port, &number)
            ? status_render_call_log(both, port, number, view == V_CALL_JSON, body, HTTPD_BODY_MAX) : STATUS_NO_CALL;
        if (n == STATUS_NO_CALL) respond_text(h, c, 404, NULL, "No log for that call.\n", head_only, now);
        else finish(h, c, code, view == V_CALL_JSON ? "application/json" : CT_TEXT, NULL, n, head_only, now);
        break;
    }
    case V_CALL_SPEC:
        spec_send(h, c, head_only, now);
        break;
    case V_BBS:
        finish(h, c, code, CT_HTML, NULL, status_render_bbs(h->bbs, h->bbs_ctx, h->bbs_query, h->bbs_qlen, body, HTTPD_BODY_MAX), head_only, now);
        break;
    case V_JSON:
    case V_JSON2:
        finish(h, c, code, "application/json", NULL,
               status_render_json(view == V_JSON2 ? h->status2 : h->status, body, HTTPD_BODY_MAX), head_only, now);
        break;
    case V_LIVE:
    case V_LIVE_LOG: {
        /* "port=1" or "port=2", and for the graph's window "&tx=1" behind it */
        const char *q = h->query;
        int tx = h->query_len == 11 && !memcmp(q + 6, "&tx=1", 5);
        int p = q && (h->query_len == 6 || tx) && !memcmp(q, "port=", 5) ? q[5] - '1' : -1, n;
        const status_t *s = p == 0 ? h->status : p == 1 ? h->status2 : NULL;
        if (!s) { respond_text(h, c, 404, NULL, "No such line.", head_only, now); break; }
        if (view == V_LIVE) {
            finish(h, c, code, "application/json", NULL, status_render_live(s, tx, body, HTTPD_BODY_MAX), head_only, now);
            break;
        }
        n = status_render_connect(s, p + 1, body, HTTPD_BODY_MAX);
        if (n == STATUS_NO_CALL) respond_text(h, c, 404, NULL, "The values at connect are not complete yet.", head_only, now);
        else finish(h, c, code, CT_TEXT, NULL, n, head_only, now);
        break;
    }
    case V_CONFIG:
        finish(h, c, code, CT_TEXT, NULL, cfg_write(h->cfg, 0, body, HTTPD_BODY_MAX), head_only, now);
        break;
    case V_SYSLOG:
        finish(h, c, code, CT_HTML, NULL, render_syslog(h, body, HTTPD_BODY_MAX), head_only, now);
        break;
    case V_PPP: case V_PPP2: case V_PPP_LOG: case V_PPP_TEXT: {
        static const char *const name[] = { "port", "call", "group" };
        uint32_t v[3] = { view == V_PPP2 ? 2 : 1, 0, 0 };
        int log = view == V_PPP_LOG || view == V_PPP_TEXT, n = STATUS_NO_CALL;
        if (!log || num_query(h->query, h->query_len, name, 2, v) || num_query(h->query, h->query_len, name, 3, v))
            n = h->ppp(h->ppp_ctx, !log ? HTTPD_PPP_STATUS : view == V_PPP_LOG ? HTTPD_PPP_LOG : HTTPD_PPP_TEXT,
                       (int)v[0], v[1], (int)v[2], body, HTTPD_BODY_MAX);
        if (n == STATUS_NO_CALL) respond_text(h, c, 404, NULL, log ? "No PPP log for that call." : "No such line.", head_only, now);
        else finish(h, c, code, view == V_PPP_TEXT ? CT_TEXT : CT_HTML, NULL, n, head_only, now);
        break;
    }
    case V_NTP:
        finish(h, c, code, CT_TEXT, NULL, (size_t)h->ntp(NULL, body, HTTPD_BODY_MAX), head_only, now);
        break;
    case V_LOG:
        if (h->diag)
            finish(h, c, code, CT_TEXT, NULL, (size_t)h->diag(h->diag_ctx, body, HTTPD_BODY_MAX), head_only, now);
        else
            respond_text(h, c, code, NULL, "no diagnostics source\n", head_only, now);
        break;
    default:
        respond_text(h, c, code, code == 405 ? ALLOW_READ : NULL, NULL, head_only, now);
        break;
    }
}

/* Length of the request head in p[0..n) including its empty line, or 0 if
 * the empty line is not there yet. A line ends in LF, CR before it is
 * optional. Only the part from `from` on needs a look. */
static size_t head_end(const char *p, size_t n, size_t from)
{
    size_t i = from > 2 ? from - 2 : 0;
    for (; i < n; i++) {
        if (p[i] != '\n') continue;
        if (i + 1 < n && p[i + 1] == '\n') return i + 2;
        if (i + 2 < n && p[i + 1] == '\r' && p[i + 2] == '\n') return i + 3;
    }
    return 0;
}

/* ---- request headers ------------------------------------------------------- */

typedef struct {
    const char *v;      /* value of the first occurrence, blanks trimmed */
    size_t      len;
    int         count;  /* how many lines carry this name */
} hdr_t;

/* 1 if a[0..n) is b[0..n) apart from the case of ASCII letters */
static int ieq(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned x = (unsigned char)a[i], y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'Z') x += 32u;
        if (y >= 'A' && y <= 'Z') y += 32u;
        if (x != y) return 0;
    }
    return 1;
}

/* Look up a header by name (any case) in the head p[0..n). The request
 * line is skipped; a continuation line (one that starts with a blank) is
 * not a header and is not part of a value either. */
static void hdr_find(const char *p, size_t n, const char *name, hdr_t *o)
{
    size_t nl = strlen(name), i = 0;

    o->v = ""; o->len = 0; o->count = 0;
    while (i < n && p[i] != '\n') i++;
    i++;
    while (i < n) {
        size_t b = i, e;
        while (i < n && p[i] != '\n') i++;
        e = i++;
        if (e > b && p[e - 1] == '\r') e--;
        if (e - b <= nl || p[b + nl] != ':' || !ieq(p + b, name, nl)) continue;
        if (o->count++) continue;
        b += nl + 1;
        while (b < e && cfg_is_blank(p[b])) b++;
        while (e > b && cfg_is_blank(p[e - 1])) e--;
        o->v = p + b;
        o->len = e - b;
    }
}

static int b64_val(char ch)
{
    if (ch >= 'A' && ch <= 'Z') return ch - 'A';
    if (ch >= 'a' && ch <= 'z') return ch - 'a' + 26;
    if (ch >= '0' && ch <= '9') return ch - '0' + 52;
    if (ch == '+') return 62;
    if (ch == '/') return 63;
    return -1;
}

/* strict base64: whole quanta, padding only at the very end. -1 if it is
 * malformed or decodes to more than cap octets. */
static int b64_decode(const char *p, size_t n, unsigned char *out, size_t cap, size_t *olen)
{
    size_t i, o = 0;

    if (n == 0 || n % 4u) return -1;
    for (i = 0; i < n; i += 4) {
        int a = b64_val(p[i]), b = b64_val(p[i + 1]), c = b64_val(p[i + 2]), d = b64_val(p[i + 3]);
        size_t pad = 0;
        if (i + 4 == n && p[i + 3] == '=') {
            pad = 1; d = 0;
            if (p[i + 2] == '=') { pad = 2; c = 0; }
        }
        if (a < 0 || b < 0 || c < 0 || d < 0) return -1;
        if (o + 3 - pad > cap) return -1;
        out[o++] = (unsigned char)((a << 2) | (b >> 4));
        if (pad < 2) out[o++] = (unsigned char)(((b & 15) << 4) | (c >> 2));
        if (pad < 1) out[o++] = (unsigned char)(((c & 3) << 6) | d);
    }
    *olen = o;
    return 0;
}

/* 1 if the Authorization value v[0..len) is "Basic" with the credentials
 * admin:<pw>. The comparison takes the same time whatever the credentials
 * are: both sides are laid out in buffers of the same fixed size and every
 * octet is compared. */
static int auth_ok(const char *v, size_t len, const char *pw)
{
    unsigned char got[CRED_MAX], want[CRED_MAX];
    size_t glen, pl = 0;
    unsigned diff;

    if (len < 6 || !ieq(v, "basic", 5) || !cfg_is_blank(v[5])) return 0;
    for (v += 5, len -= 5; len && cfg_is_blank(*v); v++, len--) ;
    memset(got, 0, sizeof got);
    if (b64_decode(v, len, got, sizeof got, &glen)) return 0;
    memset(want, 0, sizeof want);
    memcpy(want, "admin:", 6);
    while (pl < CFG_SECRET_MAX && pw[pl]) { want[6 + pl] = (unsigned char)pw[pl]; pl++; }
    diff = (unsigned)(glen ^ (6 + pl)) | cfg_ct_diff(got, want, CRED_MAX);
    return diff == 0;
}

/* 1 if the Origin header names the host the request was sent to: what
 * follows "://" in it is the Host header, apart from case. An Origin
 * without that (such as "null") or a missing, empty or repeated Host is
 * not the same origin. */
static int same_origin(const hdr_t *origin, const hdr_t *host)
{
    size_t i;
    if (origin->count != 1 || host->count != 1 || host->len == 0) return 0;
    for (i = 0; i + 3 <= origin->len; i++)
        if (memcmp(origin->v + i, "://", 3) == 0) break;
    if (i + 3 > origin->len) return 0;
    i += 3;
    return origin->len - i == host->len && ieq(origin->v + i, host->v, host->len);
}

/* 1 if the Referer header names the host the request was sent to: it
 * starts with a scheme of letters and "://", and what follows up to the
 * first '/', '?' or '#' is the Host header, apart from case. A missing,
 * empty or repeated Host is not the same host. */
static int same_referer(const hdr_t *ref, const hdr_t *host)
{
    size_t i = 0, e;
    if (ref->count != 1 || host->count != 1 || host->len == 0) return 0;
    while (i < ref->len && ((ref->v[i] >= 'a' && ref->v[i] <= 'z') || (ref->v[i] >= 'A' && ref->v[i] <= 'Z'))) i++;
    if (i == 0 || ref->len - i < 3 || memcmp(ref->v + i, "://", 3) != 0) return 0;
    i += 3;
    for (e = i; e < ref->len && ref->v[e] != '/' && ref->v[e] != '?' && ref->v[e] != '#'; e++) ;
    return e - i == host->len && ieq(ref->v + i, host->v, host->len);
}

enum { FROM_HERE, FROM_ELSEWHERE, FROM_UNSAID };

/* Where the request in p[0..n) comes from: a page of this host, another
 * site, or it does not say. An Origin decides when there is one; without
 * it a Referer stands in, since an old browser or a proxy may drop the
 * Origin. */
static int where_from(const char *p, size_t n)
{
    hdr_t og, ref, host;
    hdr_find(p, n, "origin", &og);
    hdr_find(p, n, "host", &host);
    if (og.count) return same_origin(&og, &host) ? FROM_HERE : FROM_ELSEWHERE;
    hdr_find(p, n, "referer", &ref);
    if (!ref.count) return FROM_UNSAID;
    return same_referer(&ref, &host) ? FROM_HERE : FROM_ELSEWHERE;
}

#define NO_ORIGIN "This request does not say which page it comes from. A script can send" \
                  " an Origin header naming this box, for example Origin: http://192.168.1.2."

/* A request that may come from another site (a form there, posting through
 * the user's browser, which carries the session cookie or cached Basic
 * credentials, or needs none without a password): answered 403 here, and 1
 * returned. One that does not say where it comes from is refused when it is
 * a post (post 1), as it cannot be told from a forged one; any other
 * request (a download) is let through. */
static int cross_site(httpd_t *h, httpd_conn_t *c, const char *p, size_t n, int post, uint32_t now)
{
    int w = where_from(p, n);
    if (w == FROM_HERE || (w == FROM_UNSAID && !post)) return 0;
    respond_text(h, c, 403, NULL, w == FROM_UNSAID ? NO_ORIGIN : "This request comes from another site.", 0, now);
    return 1;
}

#define FORM_TYPE "application/x-www-form-urlencoded"

/* /ui.js is served from one answer buffer: it must fit (C99, no static assert) */
typedef char page_js_fits[sizeof page_js_gz <= HTTPD_BODY_MAX ? 1 : -1];
typedef char page_style_fits[sizeof page_style_gz <= HTTPD_BODY_MAX ? 1 : -1];

/* /ui.css and /ui.js go out as they are kept, gzipped (page_gz.h), whatever
 * the request's Accept-Encoding says: every browser that runs these pages
 * takes gzip, and a plain copy for one that did not ask would put the 35 KB
 * back into RAM. A client without gzip (curl without --compressed) still
 * gets octets that say what they are. */
#define GZIPPED "Content-Encoding: gzip\r\n"

/* the Content-Type value is the media type t (any case), alone or with parameters */
static int media_is(const hdr_t *hd, const char *t)
{
    size_t l = strlen(t);
    return hd->len >= l && ieq(hd->v, t, l) && (hd->len == l || hd->v[l] == ';' || cfg_is_blank(hd->v[l]));
}

/* the Content-Length of a post, at most max, into *cl: 1. Otherwise it
 * answers (411 none, 400 not a plain number or twice, 413 too large) and
 * returns 0. */
static int body_length(httpd_t *h, httpd_conn_t *c, const char *p, size_t n, size_t max, size_t *cl, uint32_t now)
{
    hdr_t hd;
    size_t i, v = 0;
    hdr_find(p, n, "content-length", &hd);
    if (hd.count == 0) { respond_text(h, c, 411, NULL, NULL, 0, now); return 0; }
    for (i = 0; i < hd.len; i++) {
        if (hd.v[i] < '0' || hd.v[i] > '9') break;
        if (i < 9) v = v * 10u + (size_t)(hd.v[i] - '0');
    }
    if (hd.count > 1 || hd.len == 0 || i < hd.len) { respond_text(h, c, 400, NULL, NULL, 0, now); return 0; }
    if (hd.len > 9 || v > max) { respond_text(h, c, 413, NULL, NULL, 0, now); return 0; }
    *cl = v;
    return 1;
}

/* ---- who may see the pages -------------------------------------------------- */

#define SESSION_MS    (15u * 60u * 1000u)   /* a session ends this long after its last use */
#define LOGIN_HOLD_MS     1000u             /* the first hold of an address after a wrong login */
#define LOGIN_HOLD_MAX_MS 60000u            /* holds double up to this; an address quiet this
                                               long after its hold is forgotten */
#define SID_LEN       32

/* The look the request's theme cookie asks for (page.h, page_theme): 1
 * light, 2 dark, 0 none or anything else (the browser's). */
static int theme_of(const char *p, size_t n)
{
    hdr_t ck;
    size_t i = 0;
    hdr_find(p, n, "cookie", &ck);
    while (i < ck.len) {
        size_t b, e;
        while (i < ck.len && (cfg_is_blank(ck.v[i]) || ck.v[i] == ';')) i++;
        b = i;
        while (i < ck.len && ck.v[i] != ';') i++;
        e = i;
        while (e > b && cfg_is_blank(ck.v[e - 1])) e--;
        if (e - b == 11 && memcmp(ck.v + b, "theme=light", 11) == 0) return 1;
        if (e - b == 10 && memcmp(ck.v + b, "theme=dark", 10) == 0) return 2;
    }
    return 0;
}

/* /theme?t=light|dark|auto&r=/page: keep the choice in a cookie (a year;
 * auto takes it away) and go back to the page. r is a path of this box
 * only, of plain characters; anything else goes back to /. */
static void theme_set(httpd_t *h, httpd_conn_t *c, const char *q, size_t qn, int head_only, uint32_t now)
{
    char hd[160], back[64];
    const char *t = "auto";
    size_t i = 0;
    sbuf_t s;
    strcpy(back, "/");
    while (q && i < qn) {
        size_t e = i, k;
        while (e < qn && q[e] != '&') e++;
        if (e - i == 7 && memcmp(q + i, "t=light", 7) == 0) t = "light";
        else if (e - i == 6 && memcmp(q + i, "t=dark", 6) == 0) t = "dark";
        else if (e - i > 3 && e - i - 2 < sizeof back && q[i] == 'r' && q[i + 1] == '=' && q[i + 2] == '/' && q[i + 3] != '/') {
            for (k = i + 2; k < e; k++) {
                char ch = q[k];
                if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')
                      || ch == '/' || ch == '.' || ch == '_' || ch == '-')) break;
            }
            if (k == e) { memcpy(back, q + i + 2, e - i - 2); back[e - i - 2] = 0; }
        }
        i = e + 1;
    }
    sb_init(&s, hd, sizeof hd);
    sb_puts(&s, "Location: "); sb_puts(&s, back);
    sb_puts(&s, "\r\nSet-Cookie: theme="); sb_puts(&s, t);
    sb_puts(&s, strcmp(t, "auto") ? "; Path=/; Max-Age=31536000; SameSite=Lax\r\n" : "; Path=/; Max-Age=0\r\n");
    sb_end(&s);
    respond_text(h, c, 303, hd, NULL, head_only, now);
}

/* The session whose cookie the request carries, or -1; finding it counts
 * as a use of it. */
static int session_find(httpd_t *h, const char *p, size_t n, uint32_t now)
{
    hdr_t ck;
    size_t i = 0;
    int j, live = 0;

    for (j = 0; j < HTTPD_SESSIONS; j++) {
        if (h->sess[j].on && (uint32_t)(now - h->sess[j].seen) > SESSION_MS) h->sess[j].on = 0;
        live |= h->sess[j].on;
    }
    if (!live) return -1;
    hdr_find(p, n, "cookie", &ck);
    if (ck.count != 1) return -1;
    while (i < ck.len) {
        size_t b, e;
        while (i < ck.len && (cfg_is_blank(ck.v[i]) || ck.v[i] == ';')) i++;
        b = i;
        while (i < ck.len && ck.v[i] != ';') i++;
        e = i;
        while (e > b && cfg_is_blank(ck.v[e - 1])) e--;
        if (e - b == 4 + SID_LEN && memcmp(ck.v + b, "sid=", 4) == 0) {
            int hit = -1;
            /* every session is compared in full, so that the time taken
             * says nothing about a value that is partly right */
            for (j = 0; j < HTTPD_SESSIONS; j++) {
                unsigned diff = 0;
                size_t k;
                for (k = 0; k < SID_LEN; k++) diff |= (unsigned)(unsigned char)(ck.v[b + 4 + k] ^ h->sess[j].sid[k]);
                if (!diff && h->sess[j].on) hit = j;
            }
            /* keep looking on no match: a browser may send more than one
             * sid cookie (a stale one from an earlier session alongside the
             * live one), and the stale one often comes first */
            if (hit >= 0) { h->sess[hit].seen = now; return hit; }
        }
    }
    return -1;
}

static int session_ok(httpd_t *h, const char *p, size_t n, uint32_t now)
{
    return session_find(h, p, n, now) >= 0;
}

static void sessions_end(httpd_t *h)
{
    int j;
    for (j = 0; j < HTTPD_SESSIONS; j++) h->sess[j].on = 0;
}

/* ---- wrong logins, held per client address --------------------------------- */

/* the milliseconds left of the hold of place j; 0 when none runs (a hold is
 * never longer than LOGIN_HOLD_MAX_MS, which keeps this right across wrap) */
static uint32_t hold_left(const httpd_t *h, int j, uint32_t now)
{
    uint32_t left = h->hold[j].until - now;
    return h->hold[j].on && left <= LOGIN_HOLD_MAX_MS ? left : 0;
}

/* The place of addr in the table, or -1. A place whose hold ended
 * LOGIN_HOLD_MAX_MS ago with no wrong login since is freed on the way. */
static int hold_find(httpd_t *h, uint32_t addr, uint32_t now)
{
    int j, at = -1;
    for (j = 0; j < HTTPD_HOLD_HOSTS; j++) {
        if (h->hold[j].on && !hold_left(h, j, now) && (uint32_t)(now - h->hold[j].until) >= LOGIN_HOLD_MAX_MS)
            h->hold[j].on = 0;
        if (h->hold[j].on && h->hold[j].addr == addr) at = j;
    }
    return at;
}

/* the milliseconds addr still has to wait before a login is looked at; 0: none */
static uint32_t held(httpd_t *h, uint32_t addr, uint32_t now)
{
    int j = hold_find(h, addr, now);
    return j < 0 ? 0 : hold_left(h, j, now);
}

/* A wrong login from addr. The hold starts at a second and doubles with
 * each further one, to LOGIN_HOLD_MAX_MS. A mistyped Basic password is no
 * attack, so before an address's first hold Basic credentials get three
 * tries in a row. */
static void hold_wrong(httpd_t *h, uint32_t addr, int basic, uint32_t now)
{
    int j = hold_find(h, addr, now);
    if (j < 0) {
        /* a free place, or that of the oldest wrong login */
        int k;
        for (j = k = 0; k < HTTPD_HOLD_HOSTS; k++) {
            if (!h->hold[k].on) { j = k; break; }
            if ((uint32_t)(now - h->hold[k].last) > (uint32_t)(now - h->hold[j].last)) j = k;
        }
        h->hold[j].addr = addr;
        h->hold[j].on = 1;
        h->hold[j].bad = 0;
        h->hold[j].hold_ms = LOGIN_HOLD_MS;
        h->hold[j].until = now;
    }
    h->hold[j].last = now;
    if (basic && h->hold[j].hold_ms == LOGIN_HOLD_MS && ++h->hold[j].bad < 3) {
        h->hold[j].until = now;             /* no hold yet; quiet from now */
        return;
    }
    h->hold[j].bad = 0;
    h->hold[j].until = now + h->hold[j].hold_ms;
    h->hold[j].hold_ms = h->hold[j].hold_ms >= LOGIN_HOLD_MAX_MS / 2 ? LOGIN_HOLD_MAX_MS : 2u * h->hold[j].hold_ms;
}

/* a right login from addr: its slate is clean */
static void hold_clear(httpd_t *h, uint32_t addr, uint32_t now)
{
    int j = hold_find(h, addr, now);
    if (j >= 0) h->hold[j].on = 0;
}

/* Without an admin password everybody may. With one: the session cookie
 * of the login page, or Basic credentials (scripts). 1 = may, 0 = may not
 * and offered nothing, -1 = offered Basic credentials that are wrong. */
static int authorised(httpd_t *h, const httpd_conn_t *c, size_t n, uint32_t now)
{
    const char *p = c->rx;
    hdr_t hd;

    if (!h->cfg->admin_password[0]) return 1;
    hdr_find(p, n, "authorization", &hd);
    if (hd.count) {
        /* the same hold as for a wrong login: while it lasts no password is
         * even looked at, so guessing goes no faster this way than by /login */
        if (held(h, c->peer, now)) return -1;
        if (hd.count == 1 && auth_ok(hd.v, hd.len, h->cfg->admin_password)) { hold_clear(h, c->peer, now); return 1; }
        hold_wrong(h, c->peer, 1, now);
        return -1;
    }
    return session_ok(h, p, n, now);
}

static const char NEED_LOGIN[] = "Location: /login\r\n";
#define NEED_PW "This needs the user name admin and the admin password."

/* the answer to a request that authorised() turned down; html: a page a
 * browser shows, so it is sent to the login page */
static void refuse(httpd_t *h, httpd_conn_t *c, int a, int html, int head_only, uint32_t now)
{
    if (a < 0) respond_text(h, c, 401, CHALLENGE, NEED_PW, head_only, now);
    else if (html) respond_text(h, c, 303, NEED_LOGIN, NULL, head_only, now);
    else respond_text(h, c, 401, NULL, NEED_PW, head_only, now);
}

/* a new session: SID_LEN hex digits from the kernel's random numbers */
static int session_new(httpd_t *h, uint32_t now)
{
    static const char hx[] = "0123456789abcdef";
    unsigned char rnd[SID_LEN / 2];
    size_t got = 0;
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC), i, j, at = 0;

    if (fd < 0) return -1;
    while (got < sizeof rnd) {
        ssize_t r = read(fd, rnd + got, sizeof rnd - got);
        if (r <= 0) { if (r < 0 && errno == EINTR) continue; break; }
        got += (size_t)r;
    }
    close(fd);
    if (got != sizeof rnd) return -1;
    for (i = 0; i < SID_LEN / 2; i++) {
        h->sid[2 * i] = hx[rnd[i] >> 4];
        h->sid[2 * i + 1] = hx[rnd[i] & 15];
    }
    h->sid[SID_LEN] = '\0';
    /* a free place, or that of the session unused the longest */
    for (j = 0; j < HTTPD_SESSIONS; j++) {
        if (h->sess[j].on && (uint32_t)(now - h->sess[j].seen) > SESSION_MS) h->sess[j].on = 0;
        if (!h->sess[j].on) { at = j; break; }
        if ((uint32_t)(now - h->sess[j].seen) > (uint32_t)(now - h->sess[at].seen)) at = j;
    }
    memcpy(h->sess[at].sid, h->sid, SID_LEN + 1);
    h->sess[at].on = 1;
    h->sess[at].seen = now;
    return 0;
}

/* the body of a posted login form is complete in tx[0..body_want) */
static void login_done(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    char *body = c->tx + HTTPD_HDR_RESERVE;
    char extra[128];
    sbuf_t s;
    int r = login_check(c->tx, c->body_want, h->cfg->admin_password);

    if (r < 0) { respond_text(h, c, 400, NULL, NULL, 0, now); return; }
    if (r == 0) {
        hold_wrong(h, c->peer, 0, now);
        finish(h, c, 401, CT_HTML, NULL, login_render_html(1, body, HTTPD_BODY_MAX), 0, now);
        return;
    }
    hold_clear(h, c->peer, now);
    if (session_new(h, now)) { respond_text(h, c, 500, NULL, NULL, 0, now); return; }
    sb_init(&s, extra, sizeof extra);
    sb_puts(&s, "Location: /\r\nSet-Cookie: sid="); sb_puts(&s, h->sid);
    /* Lax, not Strict: the session cookie is carried by ordinary top-level
     * navigations, including the server's own redirects between / and /login.
     * With Strict some browsers (Firefox) withhold it on a redirected GET, so
     * / -> /login -> / loops forever on a blank page. Lax still keeps the
     * cookie off cross-site POSTs and subresources, and the Host/Origin check
     * above guards the forms, so CSRF stays covered. */
    sb_puts(&s, "; Path=/; HttpOnly; SameSite=Lax\r\n");
    sb_end(&s);
    respond_text(h, c, 303, extra, NULL, 0, now);
}

/* ---- the settings form ----------------------------------------------------- */

/* The body of a post to /dreamcast/vpn is complete in tx[0..body_want): as
 * a form of type text/plain sends it, `profile=` and the text and CR LF, or
 * `remove=1`. */
static void vpn_done(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    char *text = c->tx + 8;                 /* where it came, behind `profile=`; read before any page is made */
    char *body = c->tx + HTTPD_HDR_RESERVE;
    char msg[VPN_MSG_MAX], remote[48];
    size_t n = c->body_want, len = 0;
    int page = h->cfg->service != CFG_SERVICE_DREAMCAST && h->cfg->port2.service == CFG_SERVICE_DREAMCAST
               ? SETTINGS_CONSOLES2 : SETTINGS_CONSOLES;

    while (n && (c->tx[n - 1] == '\n' || c->tx[n - 1] == '\r')) n--;
    if (n == 8 && memcmp(c->tx, "remove=1", 8) == 0) {
        len = 0;
    } else if (n >= 8 && memcmp(c->tx, "profile=", 8) == 0) {
        len = n - 8;
        if (len > VPN_PROFILE_MAX) { respond_text(h, c, 413, NULL, NULL, 0, now); return; }
        text[len++] = '\n';                 /* the end of its last line */
        if (vpn_profile_check(text, len, msg, sizeof msg) != 0) {
            finish(h, c, 400, CT_HTML, NULL, settings_render_page(h->cfg, page, 0, msg, body, HTTPD_BODY_MAX), 0, now);
            return;
        }
    } else {
        respond_text(h, c, 400, NULL, NULL, 0, now);
        return;
    }
    if (h->vpn(h->vpn_ctx, text, len) != 0) {
        respond_text(h, c, 500, NULL, "The profile could not be kept.", 0, now);
        return;
    }
    settings_set_vpn(len && vpn_profile_remote(text, len, remote, sizeof remote) == 0 ? remote : len ? "" : NULL);
    {
        char at[64]; sbuf_t l, s; int blen;
        sb_init(&s, body, HTTPD_BODY_MAX);
        sb_puts(&s, "<!DOCTYPE html>\n<html lang=\"en\"><head><title>" PAGE_NAME " settings</title></head><body>\n<p>Done. <a href=\"");
        sb_puts(&s, settings_page_path(page)); sb_puts(&s, "?saved=1\">Continue</a></p>\n</body></html>\n");
        blen = sb_end(&s);
        sb_init(&l, at, sizeof at);
        sb_puts(&l, "Location: "); sb_puts(&l, settings_page_path(page)); sb_puts(&l, "?saved=1\r\n");
        sb_end(&l);
        finish(h, c, 303, CT_HTML, at, blen, 0, now);
    }
}

/* The body of a post is complete in tx[0..body_want): decode it, and save
 * or say why not. */
/* POST /hangup, its body port=N&call=M (the button's hidden fields): the
 * call goes to the owner (hangup_call) if it is still that line's call and
 * can be ended, or a callback waits there, and the browser back to the Lines; 409 when it is not, 400
 * for a port the box lacks or a body that is not that */
#define HANGUP_BODY_MAX 32
static void hangup_done(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    const status_t *st = NULL;
    int port = 0;
    uint32_t number = 0;
    if (call_query(c->tx, c->body_want, &port, &number)) st = port == 1 ? h->status : port == 2 ? h->status2 : NULL;
    if (!st || !(st->can_hang_up || status_back_waits(st)) || number != st->calls_total + 1u) { respond_text(h, c, st ? 409 : 400, NULL, NULL, 0, now); return; }
    h->hangup_call[port - 1] = number;
    respond_text(h, c, 303, "Location: /\r\n", NULL, 0, now);
}

/* POST /calling/dial, its body number=DIGITS&from=N: the digits, * and # of
 * the number, a # as the browser writes it (%23); blanks are left out */
#define POST_DIAL 20            /* post_login */
#define DIAL_BODY_MAX 96
static int dial_number(const char *q, size_t n, char out[CFG_SVC_NUMBER_MAX + 1], size_t *end)
{
    size_t i = 7, o = 0;
    if (n < 7 || memcmp(q, "number=", 7)) return 0;
    for (; i < n && q[i] != '&'; i++) {
        char ch = q[i];
        if (ch == '+') continue;
        if (ch == '%' && n - i > 2 && q[i + 1] == '2' && (q[i + 2] == '3' || q[i + 2] == 'A' || q[i + 2] == 'a')) { ch = q[i + 2] == '3' ? '#' : '*'; i += 2; }
        if (!((ch >= '0' && ch <= '9') || ch == '*' || ch == '#') || o == CFG_SVC_NUMBER_MAX) return 0;
        out[o++] = ch;
    }
    out[o] = 0;
    *end = i < n ? i + 1 : n;
    return o > 0;
}
static void dial_done(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    static const char *const name[] = { "from" };
    const char *why;
    char number[CFG_SVC_NUMBER_MAX + 1];
    size_t at;
    uint32_t from;
    if (!dial_number(c->tx, c->body_want, number, &at)) { respond_text(h, c, 400, NULL, "Number: up to 15 digits, * and #.", 0, now); return; }
    if (!num_query(c->tx + at, c->body_want - at, name, 1, &from) || from > (h->status2 ? 2u : 1u)) { respond_text(h, c, 400, NULL, NULL, 0, now); return; }
    why = h->dial ? h->dial(h->dial_ctx, number, (int)from) : "This server does not ring its phone lines.";
    if (why) respond_text(h, c, 409, NULL, why, 0, now);
    else respond_text(h, c, 303, "Location: /calling\r\n", NULL, 0, now);
}

/* ---- the received faxes (httpd_on_fax) -------------------------------------- */

static const char *const FAX_ID[] = { "id" };

/* the body of a post to /fax/done, /fax/delete or /fax/post is complete in tx[] */
static void fax_done(httpd_t *h, httpd_conn_t *c, int what, uint32_t now)
{
    uint32_t id;
    if (!num_query(c->tx, c->body_want, FAX_ID, 1, &id)) respond_text(h, c, 400, NULL, NULL, 0, now);
    else if (!h->fax.act || h->fax.act(h->fax.ctx, id, what)) respond_text(h, c, 409, NULL, "That fax is gone, or in use just now.", 0, now);
    else respond_text(h, c, 303, "Location: /fax\r\n", NULL, 0, now);
}

/* ---- the Dreamcast Now profile (httpd_on_dcnow) ----------------------------- */

static int dcnow_page(httpd_conn_t *c, const char *user, const char *note, const char *error, int saved)
{
    return settings_render_dcnow(user, note, error, saved, c->tx + HTTPD_HDR_RESERVE, HTTPD_BODY_MAX);
}

/* ask the owner to read (user NULL) or save, and hold the request: kind is
 * c->dcnow's */
static void dcnow_hold(httpd_t *h, httpd_conn_t *c, const char *user, const char *hash, int kind, uint32_t now)
{
    int i;
    /* one read is held at a time: a reload's old request, whose browser has
     * gone (a held connection is not polled), does not keep its place */
    for (i = 0; kind != 3 && i < HTTPD_MAX_CONN; i++)
        if (h->conn[i].state == HC_WAIT && h->conn[i].dcnow != 3) conn_close(&h->conn[i]);
    if (h->dcnow.start(h->dcnow.ctx, settings_dcnow(), user, hash, now) != 0) {
        const char *busy = settings_dcnow_reason(DCPROF_BUSY);
        finish(h, c, 503, CT_HTML, NULL, user ? dcnow_page(c, user, NULL, busy, 0) : dcnow_page(c, "", busy, NULL, 0), 0, now);
        return;
    }
    c->dcnow = kind;
    c->state = HC_WAIT;
    c->deadline = now + HTTPD_DCNOW_WAIT_MS;
}

/* a held request, at each poll: answered once the owner has an outcome */
static void dcnow_wait(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    char user[DCPROF_USER_MAX + 1];
    int r;
    user[0] = 0;
    r = h->dcnow.poll ? h->dcnow.poll(h->dcnow.ctx, user, sizeof user, now) : DCPROF_UNREACHABLE;
    if (r == DCPROF_RUNNING && !expired(now, c->deadline)) return;
    if (r == DCPROF_RUNNING) r = DCPROF_TIMEOUT;
    page_theme = c->dcnow_theme;
    if (c->dcnow != 3)
        finish(h, c, 200, CT_HTML, NULL, dcnow_page(c, user, r ? settings_dcnow_reason(r) : NULL, NULL, c->dcnow == 2), 0, now);
    else if (r == DCPROF_OK)
        respond_text(h, c, 303, "Location: /dreamcast/now?saved=1\r\n", NULL, 0, now);
    else
        finish(h, c, r == DCPROF_TIMEOUT ? 504 : 502, CT_HTML, NULL, dcnow_page(c, user, NULL, settings_dcnow_reason(r), 0), 0, now);
}

/* the form posted to /dreamcast/now is complete in tx[0..body_want) */
static void dcnow_post(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    char user[DCPROF_USER_MAX + 1], hash[33];
    const char *error;
    int r = settings_dcnow_form(c->tx, c->body_want, user, hash, &error);
    /* the email as it came: in the body, and in the head's buffer when it came with it */
    memset(c->tx, 0, c->body_want);
    memset(c->rx, 0, sizeof c->rx);
    if (r) respond_text(h, c, 400, NULL, NULL, 0, now);
    else if (error) finish(h, c, 400, CT_HTML, NULL, dcnow_page(c, user, NULL, error, 0), 0, now);
    else dcnow_hold(h, c, user, hash, 3, now);
}

static void post_done(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    char *body = c->tx + HTTPD_HDR_RESERVE;
    char err[SETTINGS_MSG_MAX];
    cfg_t cand;
    sbuf_t s;
    int r;

    if (c->post_login == 1) { login_done(h, c, now); return; }
    if (c->post_login == 2) { vpn_done(h, c, now); return; }
    if (c->post_login == 3) { hangup_done(h, c, now); return; }
    if (c->post_login == 4) { dcnow_post(h, c, now); return; }
    if (c->post_login == POST_DIAL) { dial_done(h, c, now); return; }
    if (c->post_login >= 5) { fax_done(h, c, c->post_login - 4, now); return; }
    {
        /* the port is the page's: a post to a port-2 page says port=2, any
         * other page's does not (settings_apply reads it from the body) */
        size_t pos = 0, len = c->body_want; int two = 0;
        while (pos < len) {
            size_t pl = 0;
            while (pos + pl < len && c->tx[pos + pl] != '&') pl++;
            if (pl == 6 && memcmp(c->tx + pos, "port=2", 6) == 0) two = 1;
            pos += pl + 1;
        }
        r = two != settings_page_port2(c->post_page) ? SETTINGS_BAD
          : settings_apply(h->cfg, c->tx, c->body_want, &cand, err, sizeof err);
    }

    /* from here on the posted octets are no longer needed and the answer
     * may be written over them */
    if (r == SETTINGS_BAD) {
        respond_text(h, c, 400, NULL, NULL, 0, now);
    } else if (r == SETTINGS_INVALID) {
        finish(h, c, 400, CT_HTML, NULL, settings_render_page(&cand, c->post_page, 0, err, body, HTTPD_BODY_MAX),
               0, now);
    } else if (h->save(h->save_ctx, &cand) != 0) {
        respond_text(h, c, 500, NULL, "The settings could not be saved.", 0, now);
    } else {
        /* a new admin password: whoever holds a session logs in again */
        if (strcmp(h->cfg->admin_password, cand.admin_password) != 0) sessions_end(h);
        *h->cfg = cand;
        h->stats.saves++;
        /* the link is for browsers older than the 303 status code */
        sb_init(&s, body, HTTPD_BODY_MAX);
        sb_puts(&s, "<!DOCTYPE html>\n<html lang=\"en\"><head><title>" PAGE_NAME " settings</title></head><body>\n"
                    "<p>Settings saved. <a href=\"");
        sb_puts(&s, c->post_firmware ? "/firmware" : settings_page_path(c->post_page));
        sb_puts(&s, settings_added() ? "?saved=1&amp;add=1\">Continue</a></p>\n</body></html>\n"
                                     : "?saved=1\">Continue</a></p>\n</body></html>\n");
        {
            /* back to the page the form was on */
            char at[64];
            sbuf_t l;
            int blen = sb_end(&s);
            sb_init(&l, at, sizeof at);
            sb_puts(&l, "Location: "); sb_puts(&l, c->post_firmware ? "/firmware" : settings_page_path(c->post_page));
            sb_puts(&l, settings_added() ? "?saved=1&add=1\r\n" : "?saved=1\r\n");
            sb_end(&l);
            finish(h, c, 303, CT_HTML, at, blen, 0, now);
        }
    }
}

/* DNS rebinding: a page on some other site whose name has been pointed at
 * our address is the same origin as far as the browser can tell, so it
 * could read and post the settings; Host and Origin then both carry that
 * name. A browser that was sent to us by address says so in Host. Returns 1
 * if the request has no Host at all (not a browser of this century) or one
 * that is a dotted address with an optional port. */
static int host_is_address(const char *p, size_t n)
{
    hdr_t host;
    size_t i = 0;
    int part;
    hdr_find(p, n, "host", &host);
    if (host.count == 0) return 1;
    if (host.count != 1) return 0;
    for (part = 0; part < 4; part++) {
        size_t d = 0;
        while (i < host.len && host.v[i] >= '0' && host.v[i] <= '9' && d < 3) { i++; d++; }
        if (d == 0) return 0;
        if (part < 3) { if (i >= host.len || host.v[i] != '.') return 0; i++; }
    }
    if (i == host.len) return 1;
    if (host.v[i] != ':' || i + 1 == host.len) return 0;
    for (i++; i < host.len; i++) if (host.v[i] < '0' || host.v[i] > '9') return 0;
    return 1;
}

#define BY_ADDRESS "Open this page by the address of the box, for example http://192.168.1.2/settings."

/* The door of the pages that show or change the settings: logged in (a page
 * is sent to the login, a post gets 401), and without a password reached by
 * the box's address, not a name (with a password set a rebound page gets
 * nowhere: it has no credentials). 1 when the request may go on; otherwise
 * it has been answered. */
static int admin_door(httpd_t *h, httpd_conn_t *c, size_t n, int method, uint32_t now)
{
    int a = authorised(h, c, n, now);
    if (a != 1) { refuse(h, c, a, method != M_POST, method == M_HEAD, now); return 0; }
    if (!h->cfg->admin_password[0] && !host_is_address(c->rx, n)) {
        respond_text(h, c, 403, NULL, BY_ADDRESS, method == M_HEAD, now);
        return 0;
    }
    return 1;
}

static void take_body(httpd_t *h, httpd_conn_t *c, size_t n, size_t max, int login, uint32_t now);

/* A request for /settings whose head is c->rx[0..n). query is what follows
 * the ? in the target (qlen octets), NULL if there is none. */
static void settings_request(httpd_t *h, httpd_conn_t *c, size_t n, int method, int page,
                             const char *query, size_t qlen, uint32_t now)
{
    char *body = c->tx + HTTPD_HDR_RESERVE;
    int head_only = method == M_HEAD;

    if (method == M_OTHER) { respond_text(h, c, 405, ALLOW_FORM, NULL, 0, now); return; }
    if (!admin_door(h, c, n, method, now)) return;

    if (method != M_POST) {
        /* ?saved=1 after a save, &add=1 after the Add button (or ?add=1 alone) */
        int both = query && qlen == 13 && memcmp(query, "saved=1&add=1", 13) == 0;
        int saved = both || (query && qlen == 7 && memcmp(query, "saved=1", 7) == 0);
        int add = both || (query && qlen == 5 && memcmp(query, "add=1", 5) == 0);
        finish(h, c, 200, CT_HTML, NULL, settings_render_page_add(h->cfg, page, saved, add, NULL, body, HTTPD_BODY_MAX),
               head_only, now);
        return;
    }

    if (!h->save) {
        respond_text(h, c, 403, NULL, "Settings cannot be changed here.", 0, now);
        return;
    }
    c->post_firmware = page == SETTINGS_SYSTEM && query && qlen == 8 && !memcmp(query, "firmware", 8);
    c->post_page = page;
    take_body(h, c, n, HTTPD_POST_MAX, 0, now);
}

/* GET, HEAD or POST /dreamcast/now, the head c->rx[0..n) (httpd_on_dcnow) */
static void dcnow_request(httpd_t *h, httpd_conn_t *c, size_t n, int method, const char *query, size_t qlen, uint32_t now)
{
    if (method == M_OTHER) { respond_text(h, c, 405, ALLOW_FORM, NULL, 0, now); return; }
    if (!admin_door(h, c, n, method, now)) return;
    if (!h->dcnow.start || !settings_dcnow()[0] || (h->cfg->dc_now != 1 && h->cfg->port2.dc_now != 1)) {
        respond_text(h, c, 403, NULL, "Dreamcast Now is off.", method == M_HEAD, now);
        return;
    }
    c->dcnow_theme = page_theme;
    if (method == M_POST) take_body(h, c, n, SETTINGS_DCNOW_BODY_MAX, 4, now);
    else if (method == M_HEAD) finish(h, c, 200, CT_HTML, NULL, dcnow_page(c, "", NULL, NULL, 0), 1, now);
    else dcnow_hold(h, c, NULL, NULL, query && qlen == 7 && memcmp(query, "saved=1", 7) == 0 ? 2 : 1, now);
}

/* A request for a path that begins with /fax and is not the page: what is
 * uri[4..plen), the head c->rx[0..n). 0: no such path. */
#define FAX_BODY_MAX 16
static int fax_request(httpd_t *h, httpd_conn_t *c, size_t n, int method, const char *what, size_t wlen,
                       const char *query, size_t qlen, uint32_t now)
{
    static const char *const page[] = { "id", "page", "from" }, *const live[] = { "port", "view", "from" };
    static const char *const paths[] = { ".json", "/data", "/live", "/tiff", "/log", "/done", "/delete", "/post" };
    char *body = c->tx + HTTPD_HDR_RESERVE;
    uint32_t v[3];
    int k, a, head_only = method == M_HEAD;

    for (k = 0; k < 8; k++) if (strlen(paths[k]) == wlen && memcmp(paths[k], what, wlen) == 0) break;
    if (k == 8 || !h->fax.json) return 0;
    if (k >= 5) {
        if (method != M_POST) respond_text(h, c, 405, "Allow: POST\r\n", NULL, head_only, now);
        else if (admin_door(h, c, n, method, now)) take_body(h, c, n, FAX_BODY_MAX, k, now);
        return 1;
    }
    if (method != M_GET && method != M_HEAD) { respond_text(h, c, 405, ALLOW_READ, NULL, 0, now); return 1; }
    a = authorised(h, c, n, now);
    if (a != 1) { refuse(h, c, a, 0, head_only, now); return 1; }
    if (!h->cfg->admin_password[0] && !host_is_address(c->rx, n)) { respond_text(h, c, 403, NULL, BY_ADDRESS, head_only, now); return 1; }
    if (cross_site(h, c, c->rx, n, 0, now)) return 1;
    if (k == 0) {
        finish(h, c, 200, "application/json", NULL, h->fax.json(h->fax.ctx, body, HTTPD_BODY_MAX), head_only, now);
    } else if (!num_query(query, qlen, k == 1 ? page : k == 2 ? live : FAX_ID, k < 3 ? 3 : 1, v)) {
        respond_text(h, c, 400, NULL, NULL, head_only, now);
    } else if (k == 1) {
        int end = 0, len = h->fax.data(h->fax.ctx, v[0], (int)v[1], v[2], (uint8_t *)body, HTTPD_BODY_MAX, &end);
        if (len < 0) respond_text(h, c, 404, NULL, NULL, head_only, now);
        else finish(h, c, 200, CT_BIN, end ? "X-Fax-End: 1\r\n" : "X-Fax-End: 0\r\n", len, head_only, now);
    } else if (k == 2) {
        int len = h->fax.live(h->fax.ctx, (int)v[0], v[1], v[2], (uint8_t *)body, HTTPD_BODY_MAX);
        if (len < 0) respond_text(h, c, 404, NULL, NULL, head_only, now);
        else finish(h, c, 200, CT_BIN, NULL, len, head_only, now);
    } else if (k == 4) {
        int len = h->fax.log ? h->fax.log(h->fax.ctx, v[0], body, HTTPD_BODY_MAX) : -1;
        if (len < 0) respond_text(h, c, 404, NULL, NULL, head_only, now);
        else finish(h, c, 200, CT_TEXT, NULL, len, head_only, now);
    } else {
        char extra[80];
        size_t len = h->fax.tiff(h->fax.ctx, v[0], 0, NULL, 0);
        if (!len) { respond_text(h, c, 404, NULL, "No such fax, or its rows are still being counted.", head_only, now); return 1; }
        snprintf(extra, sizeof extra, "Content-Disposition: attachment; filename=\"fax-%lu.tif\"\r\n", (unsigned long)v[0]);
        if (!head_only) { c->fax_id = v[0]; c->fax_off = 0; c->fax_len = len; }
        finish_len(h, c, 200, "image/tiff", extra, 0, len, head_only, now);
    }
    return 1;
}

/* The head c->rx[0..n) announces a posted form: check it, collect the body
 * of at most max octets and hand it to post_done(). */
static void take_body(httpd_t *h, httpd_conn_t *c, size_t n, size_t max, int login, uint32_t now)
{
    const char *p = c->rx;
    hdr_t hd;
    size_t cl = 0, have;

    c->post_login = login;
    /* a form on some other site must not be able to post here through the
     * user's browser */
    if (cross_site(h, c, p, n, 1, now)) return;
    hdr_find(p, n, "transfer-encoding", &hd);
    if (hd.count) goto bad;
    hdr_find(p, n, "content-type", &hd);
    if (hd.count > 1) goto bad;
    if (hd.count == 0 || !media_is(&hd, login == 2 ? "text/plain" : FORM_TYPE)) {
        respond_text(h, c, 415, NULL, NULL, 0, now);
        return;
    }
    if (!body_length(h, c, p, n, max, &cl, now)) return;

    /* the part of the body that came with the head, then the rest */
    have = c->rx_len - n;
    if (have > cl) have = cl;
    memcpy(c->tx, c->rx + n, have);
    c->body_len = have;
    c->body_want = cl;
    if (have == cl) post_done(h, c, now);
    else c->state = HC_BODY;                    /* same deadline as the head */
    return;

bad:
    respond_text(h, c, 400, NULL, NULL, 0, now);
}

/* ---- the Firmware page ------------------------------------------------------ */

/* A request for /firmware (sub 0), /firmware/upload (1) or /firmware/stock
 * (2) whose head is c->rx[0..n). */
static void firmware_request(httpd_t *h, httpd_conn_t *c, size_t n, int method, int sub, uint32_t now)
{
    const char *p = c->rx, *why;
    char *body = c->tx + HTTPD_HDR_RESERVE;
    char where[FIRMWARE_TEXT_MAX], state[FIRMWARE_TEXT_MAX], ctype[HTTPD_CTYPE_MAX + 1];
    int head_only = method == M_HEAD;
    hdr_t hd;
    size_t cl = 0, max, have;

    if (method == M_OTHER || (sub == 0 && method == M_POST) || ((sub == 1 || sub == 3) && method != M_POST)) {
        respond_text(h, c, 405, (sub == 1 || sub == 3) ? "Allow: POST\r\n" : sub == 2 ? ALLOW_FORM : ALLOW_READ, NULL, head_only, now);
        return;
    }
    if (!admin_door(h, c, n, method, now)) return;
    if (method != M_POST) {
        where[0] = state[0] = '\0';
        if (h->fw.text) {
            (void)h->fw.text(h->fw.ctx, HTTPD_FW_WHERE, where, sizeof where);
            (void)h->fw.text(h->fw.ctx, HTTPD_FW_STATE, state, sizeof state);
            where[sizeof where - 1] = state[sizeof state - 1] = '\0';
        }
        finish(h, c, 200, CT_HTML, NULL,
               sub == 2 ? firmware_render_stock(where, body, HTTPD_BODY_MAX)
                        : firmware_render_settings(h->fw.version, where, state, h->fw.take != NULL, h->cfg->update_check, body, HTTPD_BODY_MAX),
               head_only, now);
        return;
    }

    /* a post: everything about it is checked here, its body is not ours */
    if (cross_site(h, c, p, n, 1, now)) return;
    if (sub == 3) {
        const char *why;
        if (!h->fw.install) { respond_text(h, c, 501, NULL, "This firmware cannot update itself.", 0, now); return; }
        why = h->fw.install(h->fw.ctx);
        if (why) { respond_text(h, c, 409, NULL, why, 0, now); return; }
        respond_text(h, c, 200, NULL, "The box is fetching the update, and will check it, write the spare flash"
                     " copy and restart into it. Leave the power on; this takes a few minutes. The settings are kept.", 0, now);
        return;
    }
    if (!h->fw.take) { respond_text(h, c, 403, NULL, "The firmware cannot be changed here.", 0, now); return; }
    hdr_find(p, n, "transfer-encoding", &hd);
    if (hd.count) goto bad;
    hdr_find(p, n, "content-type", &hd);
    if (hd.count > 1 || hd.len > HTTPD_CTYPE_MAX) goto bad;
    if (sub == 2 && (hd.count == 0 || !media_is(&hd, FORM_TYPE))) {
        respond_text(h, c, 415, NULL, NULL, 0, now);
        return;
    }
    memcpy(ctype, hd.v, hd.len); ctype[hd.len] = '\0';
    max = sub == 1 ? HTTPD_FW_UPLOAD_MAX : HTTPD_FW_STOCK_MAX;
    if (!body_length(h, c, p, n, max, &cl, now)) return;

    have = c->rx_len - n;
    if (have > cl) have = cl;
    why = h->fw.take(h->fw.ctx, sub == 1 ? HTTPD_FW_UPLOAD : HTTPD_FW_STOCK, c->fd, c->rx + n, have, cl, ctype);
    if (why) { respond_text(h, c, 409, NULL, why, 0, now); return; }
    /* taken: the answer comes from there, and our descriptor goes */
    h->stats.handed++;
    conn_close(c);
    return;

bad:
    respond_text(h, c, 400, NULL, NULL, 0, now);
}

/* Parse the request head p[0..n) and decide the answer. Nothing in it is
 * trusted: the head must be free of control bytes, the request line must
 * be exactly "METHOD SP path SP HTTP/1.digits", and the path is only ever
 * compared with the paths we serve. It is never decoded, never used as a
 * file name. */
static void handle(httpd_t *h, httpd_conn_t *c, size_t n, uint32_t now)
{
    const char *p = c->rx, *e, *q, *uri, *ver;
    size_t i, mlen, ulen, plen;
    int method, head_only, view;

    h->stats.requests++;
    for (i = 0; i < n; i++) {
        unsigned ch = (unsigned char)p[i];
        if ((ch < 0x20 && ch != '\r' && ch != '\n' && ch != '\t') || ch == 0x7f) goto bad;
    }
    e = memchr(p, '\n', n);                     /* there is one: head_end found it */
    if (e > p && e[-1] == '\r') e--;

    /* method: 1..16 upper case letters */
    for (q = p; q < e && *q >= 'A' && *q <= 'Z'; q++) ;
    mlen = (size_t)(q - p);
    if (mlen < 1 || mlen > 16 || q == e || *q != ' ') goto bad;

    /* request target: visible ASCII, must be an absolute path */
    uri = ++q;
    for (; q < e && *q > 0x20 && *q < 0x7f; q++) ;
    ulen = (size_t)(q - uri);
    if (ulen < 1 || uri[0] != '/' || q == e || *q != ' ') goto bad;

    /* version: HTTP/1.x, then the line must end */
    ver = ++q;
    if ((size_t)(e - ver) < 8 || memcmp(ver, "HTTP/1.", 7) != 0) goto bad;
    for (q = ver + 7; q < e && *q >= '0' && *q <= '9'; q++) ;
    if (q != e) goto bad;

    if (mlen == 3 && memcmp(p, "GET", 3) == 0) method = M_GET;
    else if (mlen == 4 && memcmp(p, "HEAD", 4) == 0) method = M_HEAD;
    else if (mlen == 4 && memcmp(p, "POST", 4) == 0) method = M_POST;
    else method = M_OTHER;

    q = memchr(uri, '?', ulen);
    plen = q ? (size_t)(q - uri) : ulen;
    settings_set_two_ports(h->status2 != NULL);    /* one port (HT801): no port-2 pages */
    status_side(h->status, h->status2);            /* the left side of every page */
    page_auto_reports = h->cfg->diag_auto;
    page_full_recording = h->cfg->diag_full;
    page_theme = theme_of(c->rx, n);               /* and its look */
    if (plen >= 9 && memcmp(uri, "/firmware", 9) == 0) {
        int sub = plen == 9 ? 0 : plen == 16 && memcmp(uri + 9, "/upload", 7) == 0 ? 1
                : plen == 15 && memcmp(uri + 9, "/stock", 6) == 0 ? 2
                : plen == 16 && memcmp(uri + 9, "/update", 7) == 0 ? 3 : -1;
        if (sub >= 0) { firmware_request(h, c, n, method, sub, now); return; }
    }
    if (settings_page_of(uri, plen) >= 0) {
        settings_request(h, c, n, method, settings_page_of(uri, plen), q ? q + 1 : NULL, q ? ulen - plen - 1 : 0, now);
        return;
    }
    if (plen > 4 && memcmp(uri, "/fax", 4) == 0 &&
        fax_request(h, c, n, method, uri + 4, plen - 4, q ? q + 1 : NULL, q ? ulen - plen - 1 : 0, now)) return;
    if (plen == 14 && memcmp(uri, "/dreamcast/now", 14) == 0) {
        dcnow_request(h, c, n, method, q ? q + 1 : NULL, q ? ulen - plen - 1 : 0, now);
        return;
    }
    if (plen == 14 && memcmp(uri, "/dreamcast/vpn", 14) == 0) {
        int a;
        if (method != M_POST) { respond_text(h, c, 405, "Allow: POST\r\n", NULL, method == M_HEAD, now); return; }
        a = authorised(h, c, n, now);
        if (a != 1) { refuse(h, c, a, 0, 0, now); return; }
        if (!h->cfg->admin_password[0] && !host_is_address(c->rx, n)) { respond_text(h, c, 403, NULL, BY_ADDRESS, 0, now); return; }
        if (!h->vpn) { respond_text(h, c, 403, NULL, "A profile cannot be kept here.", 0, now); return; }
        take_body(h, c, n, VPN_PROFILE_MAX + 12, 2, now);
        return;
    }
    if ((plen == 16 && memcmp(uri, "/calls/recording", 16) == 0) ||
        (plen == 12 && memcmp(uri, "/calls/audio", 12) == 0)) {
        char info[96] = "";
        size_t bytes = 0;
        int truncated = 0, full;
        if (plen == 12 && method != M_GET) {
            respond_text(h, c, 405, "Allow: GET\r\n", NULL, method == M_HEAD, now); return;
        }
        int a, port = 0;
        uint32_t number = 0;
        hdr_t dest = {0};
        const char *state;
        if (method != M_GET && method != M_POST) {
            respond_text(h, c, 405, "Allow: GET, POST\r\n", NULL, method == M_HEAD, now); return;
        }
        a = authorised(h, c, n, now);
        if (a != 1) { refuse(h, c, a, 0, 0, now); return; }
        if (!h->cfg->admin_password[0] && !host_is_address(c->rx, n)) {
            respond_text(h, c, 403, NULL, BY_ADDRESS, 0, now); return;
        }
        if (method == M_POST) {
            if (cross_site(h, c, c->rx, n, 1, now)) return;
            hdr_find(c->rx, n, "x-send-recording", &dest);
            if (dest.count != 1 || !dest.len) { respond_text(h, c, 403, NULL, NULL, 0, now); return; }
        }
        if (!q || !call_query(q + 1, ulen - plen - 1, &port, &number) || !number || port < 1 || port > 2) {
            respond_text(h, c, 400, NULL, NULL, 0, now); return;
        }
        full = h->full_audio && h->cfg->diag_full && h->cfg->admin_password[0] &&
               h->full_audio(port, number, &bytes, &truncated);
        if (plen == 12) {
            if (!full) { respond_text(h, c, 404, NULL, NULL, 0, now); return; }
            if (cross_site(h, c, c->rx, n, 0, now)) return;
            c->audio_port = port; c->audio_call = number; c->audio_len = bytes; c->audio_off = 0;
            finish_len(h, c, 200, CT_BIN, truncated ?
                "Content-Disposition: attachment; filename=\"full-call-truncated.cap\"\r\n" :
                "Content-Disposition: attachment; filename=\"full-call.cap\"\r\n", 0, bytes, 0, now);
            return;
        }
        if (method == M_POST && h->cfg->diag_full) {
            hdr_t consent;
            hdr_find(c->rx, n, "x-full-call-consent", &consent);
            if (!full || consent.count != 1 || consent.len != 1 || consent.v[0] != '1') {
                respond_text(h, c, 403, NULL, NULL, 0, now); return;
            }
        }
        if (full) snprintf(info, sizeof info, "X-Full-Call: %s\r\nX-Capture-Bytes: %lu\r\n",
                           truncated ? "truncated" : "complete", (unsigned long)bytes);
        state = h->recording ? h->recording(port, number, dest.v, dest.len, now) : NULL;
        if (!state) { respond_text(h, c, 404, NULL, NULL, 0, now); return; }
        memcpy(c->tx + HTTPD_HDR_RESERVE, state, strlen(state));
        finish(h, c, 200, CT_TEXT, info, (int)strlen(state), 0, now);
        return;
    }
    if (plen == 8 && memcmp(uri, "/restart", 8) == 0) {
        char *body = c->tx + HTTPD_HDR_RESERVE;
        sbuf_t s;

        if (method != M_POST) { respond_text(h, c, 405, "Allow: POST\r\n", NULL, method == M_HEAD, now); return; }
        if (!admin_door(h, c, n, method, now) || cross_site(h, c, c->rx, n, 1, now)) return;
        /* the owner of the server looks at restart_asked and does it, once
         * this answer is out; whatever body came with the post is not read */
        h->restart_asked = 1;
        sb_init(&s, body, HTTPD_BODY_MAX);
        page_top(&s, "restart", "<meta http-equiv=\"refresh\" content=\"25;url=/\">\n", -1, "Restart");
        sb_puts(&s, "<section class=\"hero\"><span class=\"b s1\">restarting</span>\n"
                    "<p class=\"sum\">The box is restarting. This page comes back by itself in"
                    " 25 seconds.</p></section>\n" PAGE_END);
        finish(h, c, 200, CT_HTML, NULL, sb_end(&s), 0, now);
        return;
    }
    if (plen == 7 && memcmp(uri, "/hangup", 7) == 0) {
        /* a line's Hang up button on Status > Lines posts here, with the
         * checks of /restart and of every form (take_body): hangup_done */
        if (method != M_POST) { respond_text(h, c, 405, "Allow: POST\r\n", NULL, method == M_HEAD, now); return; }
        if (admin_door(h, c, n, method, now)) take_body(h, c, n, HANGUP_BODY_MAX, 3, now);
        return;
    }
    if (plen == 13 && memcmp(uri, "/calling/dial", 13) == 0) {
        if (method != M_POST) { respond_text(h, c, 405, "Allow: POST\r\n", NULL, method == M_HEAD, now); return; }
        if (admin_door(h, c, n, method, now)) take_body(h, c, n, DIAL_BODY_MAX, POST_DIAL, now);
        return;
    }
    if (plen == 6 && memcmp(uri, "/login", 6) == 0) {
        char *body = c->tx + HTTPD_HDR_RESERVE;
        if (method == M_OTHER) { respond_text(h, c, 405, ALLOW_FORM, NULL, 0, now); return; }
        if (!h->cfg->admin_password[0]) {       /* nothing to log in to */
            respond_text(h, c, 303, "Location: /settings\r\n", NULL, method == M_HEAD, now);
        } else if (method == M_POST) {
            uint32_t wait = held(h, c->peer, now);
            if (wait) {
                /* whole seconds, rounded up */
                char ra[40]; sbuf_t s;
                sb_init(&s, ra, sizeof ra);
                sb_puts(&s, "Retry-After: "); sb_u64(&s, (wait + 999u) / 1000u); sb_puts(&s, "\r\n");
                sb_end(&s);
                respond_text(h, c, 429, ra, "Too many wrong logins from this address. Wait and try again.", 0, now);
            } else take_body(h, c, n, LOGIN_BODY_MAX, 1, now);
        } else if (authorised(h, c, n, now) == 1) {
            respond_text(h, c, 303, "Location: /\r\n", NULL, method == M_HEAD, now);
        } else {
            finish(h, c, 200, CT_HTML, NULL, login_render_html(0, body, HTTPD_BODY_MAX),
                   method == M_HEAD, now);
        }
        return;
    }
    if (plen == 7 && memcmp(uri, "/logout", 7) == 0) {
        /* Ending a session changes something, so another site's page must
         * not be able to do it through the user's browser. A GET from a page
         * of this host (the Logout link) does it, as does a post that passes
         * the checks of every post; any other GET or HEAD gets a button that
         * posts here. */
        char *body = c->tx + HTTPD_HDR_RESERVE;
        if (method == M_OTHER) { respond_text(h, c, 405, ALLOW_FORM, NULL, 0, now); return; }
        if (method == M_POST ? !cross_site(h, c, c->rx, n, 1, now) : method == M_GET && where_from(c->rx, n) == FROM_HERE) {
            int j = session_find(h, c->rx, n, now);
            if (j >= 0) h->sess[j].on = 0;
            respond_text(h, c, 303, "Location: /\r\nSet-Cookie: sid=; Path=/; Max-Age=0\r\n", NULL, 0, now);
        } else if (method != M_POST) {
            sbuf_t s;
            sb_init(&s, body, HTTPD_BODY_MAX);
            page_top(&s, "logout", "", -1, "Logout");
            sb_puts(&s, "<div class=\"lg\"><form method=\"post\" action=\"/logout\">\n<section><h2>Log Out</h2>\n"
                        "<p>End this session of the " PAGE_NAME " settings?</p>\n"
                        "<p class=\"act\"><input type=\"submit\" value=\"Log Out\"></p></section>\n"
                        "</form></div>\n" PAGE_ALONE_END);
            finish(h, c, 200, CT_HTML, NULL, sb_end(&s), method == M_HEAD, now);
        }
        return;
    }
    /* the status views: read only, a query string is ignored but for /bbs
     * and the log of a call */
    if (method != M_GET && method != M_HEAD) { respond(h, c, 405, V_ERROR, 0, now); return; }
    head_only = method == M_HEAD;
    if (plen == 1) view = V_HTML;
    else if (plen == 12 && memcmp(uri, "/status.json", 12) == 0) view = V_JSON;
    else if (h->status2 && plen == 6 && memcmp(uri, "/port2", 6) == 0) view = V_HTML2;
    else if (h->status2 && plen == 13 && memcmp(uri, "/status2.json", 13) == 0) view = V_JSON2;
    else if (plen == 6 && memcmp(uri, "/calls", 6) == 0) view = V_CALLS;
    else if ((plen == 10 && memcmp(uri, "/live.json", 10) == 0) || (plen == 9 && memcmp(uri, "/live.txt", 9) == 0)) {
        view = plen == 10 ? V_LIVE : V_LIVE_LOG;
        h->query = q ? q + 1 : NULL; h->query_len = q ? ulen - plen - 1 : 0;
    }
    else if ((plen == 10 && memcmp(uri, "/calls/log", 10) == 0) ||
             (plen == 15 && memcmp(uri, "/calls/log.json", 15) == 0) ||
             (plen == 11 && memcmp(uri, "/calls/spec", 11) == 0)) {
        view = plen == 10 ? V_CALL_LOG : plen == 15 ? V_CALL_JSON : V_CALL_SPEC;
        h->query = q ? q + 1 : NULL; h->query_len = q ? ulen - plen - 1 : 0;
    }
    else if (plen == 4 && memcmp(uri, "/bbs", 4) == 0) {         /* its page and its search are in the query */
        view = V_BBS; h->bbs_query = q ? q + 1 : NULL; h->bbs_qlen = q ? ulen - plen - 1 : 0;
    }
    else if (plen == 7 && memcmp(uri, "/config", 7) == 0) view = V_CONFIG;
    else if (plen == 4 && memcmp(uri, "/log", 4) == 0) view = V_LOG;
    else if (plen == 7 && memcmp(uri, "/syslog", 7) == 0) view = V_SYSLOG;
    else if (h->ppp && plen == 11 && memcmp(uri, "/ppp/status", 11) == 0) view = V_PPP;
    else if (h->ppp && plen == 12 && memcmp(uri, "/ppp/status2", 12) == 0) view = V_PPP2;
    else if (h->ppp && ((plen == 8 && memcmp(uri, "/ppp/log", 8) == 0) || (plen == 12 && memcmp(uri, "/ppp/log.txt", 12) == 0))) {
        view = plen == 8 ? V_PPP_LOG : V_PPP_TEXT;
        h->query = q ? q + 1 : NULL; h->query_len = q ? ulen - plen - 1 : 0;
    }
    else if (h->ntp && plen == 8 && memcmp(uri, "/ntp.txt", 8) == 0) view = V_NTP;
    else if (plen == 6 && memcmp(uri, "/theme", 6) == 0) {
        /* the light and dark switch in the pages' header: no login needed, it
         * keeps nothing but the viewer's own look */
        theme_set(h, c, q ? q + 1 : NULL, q ? ulen - plen - 1 : 0, head_only, now);
        return;
    }
    else if (plen == 7 && memcmp(uri, "/ui.css", 7) == 0) {
        /* the pages' style sheet (page.h): the same for everyone, as /ui.js */
        char *body = c->tx + HTTPD_HDR_RESERVE;
        memcpy(body, page_style_gz, sizeof page_style_gz);
        finish(h, c, 200, CT_CSS, GZIPPED, (int)sizeof page_style_gz, head_only, now);
        return;
    }
    else if (plen == 6 && memcmp(uri, "/ui.js", 6) == 0) {
        /* the pages' script (page.h): the same for everyone, nothing of the box in it */
        char *body = c->tx + HTTPD_HDR_RESERVE;
        memcpy(body, page_js_gz, sizeof page_js_gz);
        finish(h, c, 200, CT_JS, GZIPPED, (int)sizeof page_js_gz, head_only, now);
        return;
    }
    else if (plen == 14 && memcmp(uri, "/cgi-bin/login", 14) == 0) {
        /* where the stock firmware of the box sent browsers for good */
        respond_text(h, c, 302, "Location: /\r\n", NULL, head_only, now);
        return;
    }
    else { respond(h, c, 404, V_ERROR, head_only, now); return; }
    /* /config, /log and the PPP pages carry the box's own detail (settings, logs, dmesg, users).
     * With no admin password set they are served only to a request that named
     * the box by its address, not by a host name: a name can be pointed at the
     * box by a hostile page (DNS rebinding) to read them from a browser on the
     * LAN. */
    if ((view == V_CONFIG || view == V_LOG || view == V_SYSLOG || view >= V_PPP || view == V_NTP) && !h->cfg->admin_password[0] && !host_is_address(c->rx, n)) {
        respond_text(h, c, 403, NULL, BY_ADDRESS, head_only, now);
        return;
    }
    {
        int a = authorised(h, c, n, now);
        if (a != 1) { refuse(h, c, a, view != V_JSON && view != V_JSON2 && view != V_LIVE && view != V_CALL_JSON && view != V_CALL_SPEC, head_only, now); return; }
    }
    respond(h, c, 200, view, head_only, now);
    return;

bad:
    respond(h, c, 400, V_ERROR, 0, now);
}

/* ---- one answer at a time during a call ------------------------------------- */

static uint64_t monotonic_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}

/* Microseconds until the next answer may be made. More than the longest rest
 * can only be a clock that was set back: no rest then. */
static uint32_t rest_left(const httpd_t *h)
{
    uint64_t left = h->rest_until - h->clock_us();
    return left <= HTTPD_REST_MAX_US ? (uint32_t)left : 0;
}

/* an answer was made, begun at t0 (h->clock_us) */
static void rest_after(httpd_t *h, uint64_t t0, uint32_t now)
{
    uint64_t t1 = h->clock_us(), rest = (t1 - t0) * HTTPD_REST_TIMES;
    if (rest > HTTPD_REST_MAX_US) rest = HTTPD_REST_MAX_US;
    if (rest >= rest_left(h)) h->rest_until = t1 + rest;
    /* now is from before the answer */
    h->next_turn = now + (uint32_t)((h->rest_until - t0 + 999u) / 1000u);
}

/* The connection has something to be answered: at once, or during a call when
 * its turn comes (turns). n: the length of the request's head, for TURN_HEAD. */
static void answer(httpd_t *h, httpd_conn_t *c, int what, size_t n, uint32_t now)
{
    if (h->in_call && c->state != HC_TURN) {
        c->state = HC_TURN;
        c->turn_what = what;
        c->turn_head = n;
        c->turn_no = h->turn_no++;
        c->turn_since = now;
        c->turn_first = what == TURN_HEAD ? c->rx_len > 12 && (memcmp(c->rx, "POST /hangup ", 13) == 0 || memcmp(c->rx, "POST /hangup?", 13) == 0)
                      : what == TURN_BODY && c->post_login == 3;
        return;
    }
    switch (what) {
    case TURN_HEAD: handle(h, c, n, now); break;
    case TURN_BODY: post_done(h, c, now); break;
    default:        respond(h, c, what == TURN_LATE ? 408 : 431, V_ERROR, 0, now); break;
    }
}

/* whose turn it is: a Hang up, then the one that waits the longest */
static httpd_conn_t *turn_of(httpd_t *h)
{
    httpd_conn_t *best = NULL;
    int i;
    for (i = 0; i < HTTPD_MAX_CONN; i++) {
        httpd_conn_t *c = &h->conn[i];
        if (c->state != HC_TURN) continue;
        if (!best || c->turn_first > best->turn_first ||
            (c->turn_first == best->turn_first && (int32_t)(c->turn_no - best->turn_no) < 0)) best = c;
    }
    return best;
}

/* During a call one answer is made, unless the rest after the last one is not
 * over; a Hang up does not wait for that. After the call: all that wait. */
static void turns(httpd_t *h, uint32_t now)
{
    httpd_conn_t *c;
    while ((c = turn_of(h)) != NULL) {
        uint32_t left = h->in_call && !c->turn_first ? rest_left(h) : 0;
        uint64_t t0;
        if (left) { h->next_turn = now + (left + 999u) / 1000u; return; }
        t0 = h->clock_us();
        c->deadline += now - c->turn_since;         /* the wait is not the client's */
        answer(h, c, c->turn_what, c->turn_head, now);
        if (!h->in_call) continue;
        rest_after(h, t0, now);
        c = turn_of(h);
        if (c && c->turn_first) h->next_turn = now;
        return;
    }
}

/* During a call a further connection waits in the listening socket's queue
 * until there is room for it, instead of being refused. */
static int no_room(const httpd_t *h) { return h->in_call && httpd_active(h) == HTTPD_MAX_CONN; }

void httpd_in_call(httpd_t *h, int on) { h->in_call = on; }

static void do_recv(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    size_t old = c->rx_len, n;
    ssize_t r = recv(c->fd, c->rx + old, HTTPD_REQ_MAX - old, 0);
    if (r < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) conn_close(c);
        return;
    }
    if (r == 0) { conn_close(c); return; }      /* gone before finishing the head */
    c->rx_len += (size_t)r;
    n = head_end(c->rx, c->rx_len, old);
    if (n) answer(h, c, TURN_HEAD, n, now);
    else if (c->rx_len >= HTTPD_REQ_MAX) answer(h, c, TURN_LONG, 0, now);
}

static void do_body(httpd_t *h, httpd_conn_t *c, uint32_t now)
{
    ssize_t r = recv(c->fd, c->tx + c->body_len, c->body_want - c->body_len, 0);
    if (r < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) conn_close(c);
        return;
    }
    if (r == 0) { conn_close(c); return; }      /* gone before finishing the body */
    c->body_len += (size_t)r;
    if (c->body_len == c->body_want) answer(h, c, TURN_BODY, 0, now);
}

static void do_linger(httpd_conn_t *c)
{
    char junk[1024];
    int i;
    for (i = 0; i < 4; i++) {
        ssize_t r = recv(c->fd, junk, sizeof junk, 0);
        if (r > 0) continue;
        if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) conn_close(c);
        return;
    }
}

void httpd_init(httpd_t *h, cfg_t *cfg, const status_t *status)
{
    int i;
    memset(h, 0, sizeof *h);
    h->cfg = cfg;
    h->status = status;
    h->status2 = NULL;
    {   /* the mark in the addresses of /ui.css and /ui.js (page.h, page_mark):
         * FNV-1a of what both serve (their gzip octets), so a browser fetches
         * them afresh whenever either changes, even between two builds of
         * the same version */
        static const char hex[] = "0123456789abcdef";
        uint32_t m = 2166136261u;
        size_t k;
        for (k = 0; k < sizeof page_style_gz; k++) m = (m ^ page_style_gz[k]) * 16777619u;
        for (k = 0; k < sizeof page_js_gz; k++) m = (m ^ page_js_gz[k]) * 16777619u;
        for (k = 0; k < 8; k++) page_mark[k] = hex[(m >> (28 - 4 * k)) & 15u];
        page_mark[8] = 0;
    }
    h->clock_us = monotonic_us;
    h->listen_fd = -1;
    h->rx_timeout_ms = HTTPD_RX_TIMEOUT_MS;
    h->tx_timeout_ms = HTTPD_TX_TIMEOUT_MS;
    h->linger_ms = HTTPD_LINGER_MS;
    for (i = 0; i < HTTPD_MAX_CONN; i++) { h->conn[i].fd = -1; h->conn[i].file_fd = -1; }
}

void httpd_on_firmware(httpd_t *h, const httpd_fw_t *fw)
{
    if (fw) h->fw = *fw;
    else memset(&h->fw, 0, sizeof h->fw);
}

void httpd_on_bbs(httpd_t *h, status_bbs_rows rows, void *ctx) { h->bbs = rows; h->bbs_ctx = ctx; }

void httpd_on_dcnow(httpd_t *h, const httpd_dcnow_t *d)
{
    if (d) h->dcnow = *d;
    else memset(&h->dcnow, 0, sizeof h->dcnow);
}

void httpd_on_dial(httpd_t *h, const char *(*fn)(void *ctx, const char *number, int from), void *ctx) { h->dial = fn; h->dial_ctx = ctx; }

void httpd_on_fax(httpd_t *h, const httpd_fax_t *f)
{
    if (f) h->fax = *f;
    else memset(&h->fax, 0, sizeof h->fax);
}

void httpd_on_vpn(httpd_t *h, int (*keep)(void *ctx, const char *profile, size_t len), void *ctx)
{
    h->vpn = keep;
    h->vpn_ctx = ctx;
}

void httpd_on_save(httpd_t *h, int (*save)(void *ctx, const cfg_t *newcfg), void *ctx)
{
    h->save = save;
    h->save_ctx = ctx;
}

void httpd_on_ppp(httpd_t *h, httpd_ppp_t fn, void *ctx) { h->ppp = fn; h->ppp_ctx = ctx; }

void httpd_on_ntp(httpd_t *h, int (*text)(void *ctx, char *buf, size_t cap)) { h->ntp = text; }
void httpd_on_diag(httpd_t *h, int (*diag)(void *ctx, char *buf, size_t cap), void *ctx)
{
    h->diag = diag;
    h->diag_ctx = ctx;
}

static int set_nonblock_cloexec(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return -1;
    fl = fcntl(fd, F_GETFD);
    if (fl >= 0) fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    return 0;
}

int httpd_adopt(httpd_t *h, int fd, uint32_t now_ms)
{
    struct sockaddr_in sa;
    socklen_t sl = sizeof sa;
    uint32_t peer = 0;
    memset(&sa, 0, sizeof sa);
    if (fd >= 0 && getpeername(fd, (struct sockaddr *)&sa, &sl) == 0 && sa.sin_family == AF_INET)
        peer = ntohl(sa.sin_addr.s_addr);
    return httpd_adopt_from(h, fd, peer, now_ms);
}

int httpd_adopt_from(httpd_t *h, int fd, uint32_t peer, uint32_t now_ms)
{
    httpd_conn_t *c;
    int i;

    if (fd < 0 || set_nonblock_cloexec(fd) < 0) {
        if (fd >= 0) close(fd);
        h->stats.rejected++;
        return -1;
    }
    for (i = 0; i < HTTPD_MAX_CONN; i++)
        if (h->conn[i].state == HC_FREE) break;
    if (i == HTTPD_MAX_CONN) {
        /* table full: say so if the socket takes it right now, and go */
        char msg[HTTPD_HDR_RESERVE + 64], body[64];
        sbuf_t s;
        int blen = error_body(503, NULL, body, sizeof body), len;
        sb_init(&s, msg, sizeof msg);
        put_head(&s, 503, CT_TEXT, (size_t)blen, NULL);
        sb_puts(&s, body);
        len = sb_end(&s);
        if (len > 0 && send(fd, msg, (size_t)len, MSG_NOSIGNAL) < 0) { /* best effort */ }
        close(fd);
        h->stats.rejected++;
        return -1;
    }
    c = &h->conn[i];
    c->fd = fd;
    c->peer = peer;
    c->state = HC_RECV;
    c->deadline = now_ms + h->rx_timeout_ms;
    c->rx_len = c->tx_off = c->tx_end = 0;
    c->body_len = c->body_want = 0;
    h->stats.adopted++;
    return i;
}

void httpd_wait(const httpd_t *h, wake_t *w)
{
    int i;
    if (!no_room(h)) wake_fd(w, h->listen_fd, POLLIN);
    for (i = 0; i < HTTPD_MAX_CONN; i++) {
        const httpd_conn_t *c = &h->conn[i];
        if (c->state == HC_FREE) continue;
        if (c->state == HC_WAIT) { wake_in(w, WAKE_BLOCK_MS); continue; }
        if (c->state == HC_TURN) { if (h->in_call) wake_at(w, h->next_turn); else wake_in(w, 0); continue; }
        wake_fd(w, c->fd, (short)(c->state == HC_SEND ? POLLOUT : POLLIN));
        wake_at(w, c->deadline);
    }
}

void httpd_poll(httpd_t *h, uint32_t now_ms)
{
    struct pollfd p[HTTPD_MAX_CONN + 1];
    httpd_conn_t *who[HTTPD_MAX_CONN + 1];
    int n = 0, i, k;

    if (h->listen_fd >= 0 && !no_room(h)) {
        p[n].fd = h->listen_fd; p[n].events = POLLIN; p[n].revents = 0;
        who[n++] = NULL;
    }
    for (i = 0; i < HTTPD_MAX_CONN; i++) {
        httpd_conn_t *c = &h->conn[i];
        if (c->state == HC_WAIT && !(h->in_call && rest_left(h))) {    /* nothing to poll for while held */
            uint64_t t0 = h->in_call ? h->clock_us() : 0;
            dcnow_wait(h, c, now_ms);
            if (h->in_call && c->state != HC_WAIT) rest_after(h, t0, now_ms);
        }
        if (c->state == HC_FREE || c->state == HC_WAIT || c->state == HC_TURN) continue;
        if (expired(now_ms, c->deadline)) {
            h->stats.timeouts++;
            if (c->state == HC_RECV || c->state == HC_BODY) answer(h, c, TURN_LATE, 0, now_ms);
            else conn_close(c);
            if (c->state == HC_FREE || c->state == HC_TURN) continue;
        }
        p[n].fd = c->fd;
        p[n].events = (short)(c->state == HC_SEND ? POLLOUT : POLLIN);
        p[n].revents = 0;
        who[n++] = c;
    }
    if (n && poll(p, (nfds_t)n, 0) <= 0) n = 0;

    for (i = 0; i < n; i++) {
        httpd_conn_t *c = who[i];
        if (!p[i].revents) continue;
        if (!c) {
            /* the listening socket comes first in p[], so the slots handed
             * out here are ones no later entry of who[] points to */
            for (k = 0; k < HTTPD_MAX_CONN && !no_room(h); k++) {
                int fd = accept(h->listen_fd, NULL, NULL);
                if (fd < 0) break;
                httpd_adopt(h, fd, now_ms);
            }
            continue;
        }
        if (p[i].revents & POLLNVAL) { conn_close(c); continue; }
        switch (c->state) {
        case HC_RECV:   do_recv(h, c, now_ms); break;
        case HC_BODY:   do_body(h, c, now_ms); break;
        case HC_SEND:   do_send(h, c, now_ms); break;
        case HC_LINGER: do_linger(c); break;
        default: break;
        }
    }
    turns(h, now_ms);
}

int httpd_active(const httpd_t *h)
{
    int i, n = 0;
    for (i = 0; i < HTTPD_MAX_CONN; i++)
        if (h->conn[i].state != HC_FREE) n++;
    return n;
}

void httpd_close_recordings(httpd_t *h)
{
    int i;
    for (i = 0; i < HTTPD_MAX_CONN; i++) {
        httpd_conn_t *c = &h->conn[i];
        if (c->state == HC_SEND && (c->audio_port || c->fax_id || c->file_fd >= 0)) conn_close(c);
    }
}

void httpd_close(httpd_t *h)
{
    int i;
    if (h->listen_fd >= 0) close(h->listen_fd);
    h->listen_fd = -1;
    for (i = 0; i < HTTPD_MAX_CONN; i++)
        if (h->conn[i].state != HC_FREE) conn_close(&h->conn[i]);
}

int httpd_listen(httpd_t *h, uint32_t bind_addr, uint16_t port, const char *ifname)
{
    struct sockaddr_in sa;
    int fd, one = 1, saved;

    if (port == 0 || h->listen_fd >= 0) { errno = EINVAL; return -1; }
#ifdef SO_BINDTODEVICE
    if (bind_addr == 0 && !ifname) { errno = EINVAL; return -1; }
#else
    if (bind_addr == 0) { errno = EINVAL; return -1; }
#endif
    fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    if (set_nonblock_cloexec(fd) < 0) goto fail;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one) < 0) goto fail;
#ifdef SO_BINDTODEVICE
    if (ifname && setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, ifname,
                             (socklen_t)(strlen(ifname) + 1)) < 0) goto fail;
#else
    (void)ifname;
#endif
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = htonl(bind_addr);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) goto fail;
    if (listen(fd, HTTPD_MAX_CONN) < 0) goto fail;
    h->listen_fd = fd;
    return 0;

fail:
    saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

void httpd_status2(httpd_t *h, const status_t *status2) { h->status2 = status2; }
void httpd_status_fxo(httpd_t *h, const status_t *fxo) { h->status_fxo = fxo; }
void httpd_spec_dir(httpd_t *h, const char *dir) { h->spec_dir = dir; }
