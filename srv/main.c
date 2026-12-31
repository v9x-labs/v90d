/* v90d - the dial-up server daemon (Linux).
 *
 *   v90d [-c FILE] -l LINE [-l LINE2] [-d N] [-i LAN-IF] [-t TUN] [-L LED-PREFIX] [-v]
 *   v90d [-c FILE] -p          print the LAN settings for the boot script
 *
 *   -c FILE    configuration file            [/etc/v90d.conf]
 *   -l LINE    telephone line, see line.h    (required unless -p). Given
 *              twice: the box's two ports; the second one runs on the
 *              [modem2] / [line2] settings and hands out ppp_peer2
 *   -d N       the line's echo bulk delay in samples, if the driver knows it
 *              (see line.h)                  [measured in every V.90 call]
 *   -i LAN-IF  LAN interface: the status and settings pages are served on
 *              its address only              [eth0]
 *   -t TUN     name of the PPP-side network device [ppp0]; the second
 *              port's is the same name with the next digit (ppp1)
 *   -v         log at debug level whatever the file says
 *
 * For the bench (none of these is a setting of the box; DESIGN.md "Linear
 * receive"):
 *   -R FORMATS receive format of the line's codec, one letter per port in
 *              the order of the -l options: l = 16-bit linear, c = companded
 *              (G.711, as the driver starts). "l" or "lc" or "ll" ... Only a
 *              dev: line can be linear; what we send is G.711 levels either
 *              way. Without -R a dev: line is asked for linear (measured
 *              on the unit: 2400 to 5300 bit/s more upstream) and stays
 *              companded if its driver cannot; other lines are left alone.
 *   -P CODE    the most downstream power a V.90 / V.92 caller may ask for,
 *              as INFO0d announces it: -0.5 dBm0 less 0.5 dB per step,
 *              1..31                         [23: -12 dBm0]
 *   -w FILE    record port 1's line while it is off hook, one call: per
 *              10 ms block the 80 codewords heard and the 80 sent. With
 *              linear receive the file begins with the 8 octets "V90DLIN1"
 *              and a block is 80 little-endian 16-bit samples heard and
 *              the 80 codewords sent (live/replay reads both kinds)
 *   -W FILE    the same for port 2
 *
 * One loop, clocked by the lines: every 10 ms each line delivers a block of
 * 80 samples, which goes through that port's server core (srv.h) and is
 * answered at once; between blocks IP packets move between the TUN devices
 * and the calls, and the HTTP server gets its turn. Nothing is allocated
 * after start-up and nothing blocks but the wait for the next block. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/klog.h>
#include <sys/timerfd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include <netinet/in.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include "srv.h"
#include "v90modem.h"
#include "httpd.h"
#include "settings.h"
#include "line.h"
#include "tun.h"
#include "nat.h"
#include "dclist.h"
#include "dcnow.h"
#include "dcnowsvc.h"
#include "faxsvc.h"
#include "upnp.h"
#include "daemon.h"
#include "job.h"
#include "satlink.h"
#include "bbslink.h"
#include "dialmark.h"
#include "termsvc.h"
#include "dialsvc.h"
#include "sersvc.h"
#include "ppplog.h"
#include "ppppage.h"
#include "callsvc.h"
#include "callback.h"
#include "bap.h"
#include "actsvc.h"
#include "l2tp.h"
#include "dnsrelay.h"
#include "ra6.h"
#include "clat.h"
#include "bbsdial.h"
#include "update.h"
#include "netsvc.h"
#include "vpn.h"
#include "radsvc.h"
#include "ntpsvc.h"
#include "diagjson.h"
#include "diagsvc.h"
#include "capup.h"
#include "wideband.h"
#include "logout.h"
#include "settings.h"

#define PORTS CFG_PORTS
static int volts_told[PORTS], standby_v[PORTS] = { -1, -1 }, ring_hz[PORTS];   /* told to the line driver (line_volts) */
static int ring_err[PORTS] = { ENOENT, ENOENT }, standby_err[PORTS] = { ENOENT, ENOENT };    /* its answers */
srv_t           S[PORTS];
int             n_ports;
int             heavy_inflight; /* shared heavy-call arbiter: calls now offering x2 or K56flex (one at a time) */
static httpd_t  H;
static cfg_t    live;               /* what the settings page shows and edits */
static const char *cfg_path = "/etc/v90d.conf";
/* the calls' start-up pictures (callspec.h); V90D_SPEC_DIR for the tests */
const char     *spec_dir = CALLSPEC_DIR;
#define RESTART_NOTE "/tmp/v90d.restart"
const char *lan_if = "eth0";
uint32_t        loop_ms; int loop_changed;
char            tun_name[PORTS][16] = { "ppp0", "ppp1" };
int             tun_fd[PORTS] = { -1, -1 };
static cfg_t    unsaved; static int have_unsaved;   /* saved from the form during a call */
static int      log_level = CFG_LOG_INFO, force_debug;
static volatile sig_atomic_t stop, tell_runs;


/* The Firmware page (cfg/firmware.h). Both things it can do write the flash,
 * and one of them first takes a megabyte from a browser: neither is done
 * here. A request that may go ahead is handed, connection and all, to the
 * flash tool of the image (fw/tools/v90nv, nvhttp.c) as a child of ours.
 * What the page shows comes from two small files in memory: what the boot
 * script noted about how the box was started, and what that child noted
 * about its last write. */
static const char *fw_tool = "/usr/sbin/v90nv";
static const char *fw_update_cmd = "sh /etc/fwupdate.sh";    /* run as CMD VERSION to install an update */
static job_t    fw_job;
static int      fw_restarting;

/* The recent daemon log, kept in memory so the owner can read it on the /log
 * page without a serial console. The newest LOG_RING octets at most, oldest
 * first; whole lines are dropped from the front to make room. */
#define LOG_RING 8192
static char   log_ring[LOG_RING];
static size_t log_ring_len;
static logout_t log_out;           /* stderr, non-blocking when it is the console */
static int log_out_ready;

static void log_ring_add(const char *s, size_t len)
{
    if (len > LOG_RING) { s += len - LOG_RING; len = LOG_RING; }     /* a line longer than the ring: keep its tail */
    if (log_ring_len + len > LOG_RING) {
        size_t need = log_ring_len + len - LOG_RING, drop = need;
        char *nl = memchr(log_ring + need, '\n', log_ring_len - need);
        if (nl) drop = (size_t)(nl + 1 - log_ring);                  /* drop whole lines, not a fragment */
        memmove(log_ring, log_ring + drop, log_ring_len - drop);
        log_ring_len -= drop;
    }
    memcpy(log_ring + log_ring_len, s, len);
    log_ring_len += len;
}

void logf_(int level, const char *fmt, ...)
{
    static const char *const tag[] = { "error", "warn", "info", "debug" };
    char line[512]; int p, q; va_list ap;
    if (level > log_level) return;
    p = snprintf(line, sizeof line, "v90d %s: ", tag[level]);
    if (p < 0) p = 0;
    if (p > (int)sizeof line - 2) p = (int)sizeof line - 2;
    va_start(ap, fmt);
    q = vsnprintf(line + p, sizeof line - (size_t)p, fmt, ap);
    va_end(ap);
    if (q > 0) p += q;
    if (p > (int)sizeof line - 2) p = (int)sizeof line - 2;          /* truncated: still leave room for \n and NUL */
    line[p++] = '\n';
    line[p] = 0;
    /* the serial console must never hold up the call loop (logout.h): on a
     * tty a line that does not fit now is dropped there, kept in the ring */
    if (!log_out_ready) { fflush(stderr); logout_open(&log_out, STDERR_FILENO); log_out_ready = 1; }
    logout_write(&log_out, line, (size_t)p);
    log_ring_add(line, (size_t)p);
}

/* GET /log (httpd_on_diag): the daemon's recent log and the kernel's, as plain
 * text, for the owner to read or save and attach to a bug report. No config
 * secrets are here (that is /config, redacted); any addresses in the log are
 * the owner's own network. */
static int diag_fill(void *ctx, char *buf, size_t cap)
{
    int n, k;
    (void)ctx;
    if (cap == 0) return 0;
    n = snprintf(buf, cap, "v90d %s (built %s)\nlibv90modem %s\nconsole lines dropped (all kept here): %lu\n\n=== daemon log ===\n",
                 V90D_VERSION, __DATE__, v90m_version(), log_out.dropped);
    if (n < 0) n = 0;
    if ((size_t)n > cap - 1) n = (int)cap - 1;
    if (log_ring_len && (size_t)n + log_ring_len < cap) {
        memcpy(buf + n, log_ring, log_ring_len);
        n += (int)log_ring_len;
    }
    if ((size_t)n < cap - 1) {
        int m = snprintf(buf + n, cap - (size_t)n, "\n=== kernel log ===\n");
        if (m > 0) n += m;
        if ((size_t)n > cap - 1) n = (int)cap - 1;
    }
    if ((size_t)n < cap - 1) {
        k = klogctl(3 /* SYSLOG_ACTION_READ_ALL: the kernel's buffer, left in place */, buf + n, (int)(cap - 1 - (size_t)n));
        if (k > 0) n += k;
    }
    buf[n] = 0;
    return n;
}

static void on_term(int sig) { (void)sig; stop = 1; }
static void on_usr1(int sig) { (void)sig; tell_runs = 1; }

/* an IP packet from the caller: into the kernel */
static void ip_to_kernel(void *ctx, const uint8_t *pkt, size_t len)
{
    int i = (int)(((srv_t *)ctx) - S);
    if (clat_from_caller(i, pkt, len)) return;      /* over IPv6 (#7) */
    if (tun_fd[i] >= 0 && tun_write(tun_fd[i], pkt, len) < 0) S[i].status.rx_errors++;
}

/* The network's side of a call. Its device is read in the line's block while
 * tun_busy is set: from the pick-up, or a packet that poll() found, until a
 * read gives nothing. In between it is only in the poll set (tun_watch). */
static uint8_t tun_busy[PORTS];
static int     tun_watch[PORTS] = { -1, -1 };
static uint8_t pending[PORTS][1600];    /* a packet for the port's client that waits for room */
static ssize_t pending_n[PORTS];
static int     swapped;                 /* the ports have each other's client address and TUN device */

/* the ports exchange the addresses of their clients: a connection of both
 * lines has lost the one it began on, and keeps its address (srv_set_pair) */
static void swap_ports(void)
{
    swapped = !swapped;
    srv_swap_address(&S[0], &S[1]);
    netsvc_swap_tun();
    netsvc_exchange(pending[0], pending[1], sizeof pending[0]);
    netsvc_exchange(&pending_n[0], &pending_n[1], sizeof pending_n[0]);
    tun_busy[0] = tun_busy[1] = 1;      /* either may have got a packet that waits */
    loop_changed = 1;
}

/* the terminal menu ([services] menu) is for the PPP services' numbers */
/* the callers' name server ([network] dns_relay): on the PPP address */
static void relay_want(const cfg_t *c)
{
    const uint32_t peers[2] = { c->ppp_peer, c->port2.ppp_peer };
    dnsrelay_set(c->dns_relay, &c->ppp_local, 1, peers, 2, c->dns);
    ra6_want(lan_if, c->ipv6);
    clat_want(c->ipv6, lan_if);
    dnsrelay_set_standin(clat_standin);
}

/* what the network's IPv6 router says, in the log when it changes */
static void ra6_log(void)
{
    static ra6_info last;
    const ra6_info *r = ra6_now();
    char d[RA6_DNS_MAX * 48 + 1] = "", p[64] = "none";
    int i;
    if (r->n_dns == last.n_dns && r->pref64_len == last.pref64_len
        && memcmp(r->dns, last.dns, sizeof last.dns) == 0 && memcmp(r->pref64, last.pref64, sizeof last.pref64) == 0) return;
    last = *r;
    for (i = 0; i < r->n_dns; i++) {
        char a[INET6_ADDRSTRLEN];
        inet_ntop(AF_INET6, r->dns[i], a, sizeof a);
        snprintf(d + strlen(d), sizeof d - strlen(d), "%s%s", i ? ", " : "", a);
    }
    if (r->pref64_len) {
        char a[INET6_ADDRSTRLEN];
        inet_ntop(AF_INET6, r->pref64, a, sizeof a);
        snprintf(p, sizeof p, "%s/%d", a, r->pref64_len);
    }
    logf_(CFG_LOG_INFO, "ipv6: the router gives name servers %s; NAT64 prefix %s", r->n_dns ? d : "none", p);
    bbsdial_set_pref64(r->pref64, r->pref64_len);     /* its addresses are judged by their IPv4 */
}

static int menu_wanted(const cfg_t *c)
{
    int ppp1 = c->service == CFG_SERVICE_INTERNET || c->service == CFG_SERVICE_ARCHIVE;
    int ppp2 = n_ports > 1 && (c->port2.service == CFG_SERVICE_INTERNET || c->port2.service == CFG_SERVICE_ARCHIVE);
    return c->svc_menu && (ppp1 || ppp2);
}

static int all_onhook(void)
{
    int i;
    for (i = 0; i < n_ports; i++) if (S[i].tel.state != TEL_ONHOOK) return 0;
    return !dialsvc_in_use();       /* the dial-out modem's line too */
}

/* One RAM recorder shared by both lines. Change allocation only while idle. */
#include "diagtoken.h"
#define DIAG_ISP "https://netstalgia.online/debug/capture"
static diagcap_t rec;
static struct {
    int port, offered, automatic;
    uint32_t number, seq, ended;
} saved;
static char rec_json[DIAGJSON_MAX];
static char rec_ports[32];          /* "line 1", "line 1 and line 2", ...: for the status page */

/* what the box has to spare, KiB; 0: not known */
static unsigned long mem_available(void)
{
    char line[128];
    unsigned long kib = 0;
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "MemAvailable: %lu", &kib) == 1) break;
        if (!kib) (void)sscanf(line, "MemFree: %lu", &kib);
    }
    fclose(f);
    return kib;
}

static int rec_retry; static uint32_t rec_retry_ms;     /* there was no memory: asked again at rec_retry_ms */
static int rec_shared;              /* a full-call recording's memory leaves the faxes their part */

static int fax_memory(void) { return live.fax_number[0] || faxsvc_size(); }

/* The uploader forks with borrowed audio and JSON. Reap it first. The
 * anonymous mapping lets us release every page without first faulting in
 * the unused tail of a full-call buffer on a memory-constrained box. */
static void rec_release(int updating)
{
    int i;
    if (updating && diagsvc_pending()) diagsvc_cancel_for_update();
    else diagsvc_drop();
    for (i = 0; i < n_ports; i++) srv_set_recorder(&S[i], NULL);
    if (rec.buf) {
        size_t bytes = rec.full_limit ? DIAGCAP_HDR + 3u * rec.full_limit : DIAGCAP_BYTES;
        (void)munmap(rec.buf, bytes);
    }
    diagcap_init(&rec, NULL);
    memset(&saved, 0, sizeof saved);
    memset(rec_json, 0, sizeof rec_json);
    rec_ports[0] = '\0';
    rec_retry = 0;
}

/* rec_ports for the lines in mask, with the full-call cap when there is one */
static int rec_ports_mask = -1; static uint32_t rec_ports_limit;
static void rec_ports_fill(int mask, int with_limit)
{
    char *w = rec_ports; int i, any = 0;
    rec_ports[0] = '\0';
    for (i = 0; i < n_ports; i++) {
        if (!(mask & (1 << i))) continue;
        w += snprintf(w, (size_t)(rec_ports + sizeof rec_ports - w), "%sline %d", any ? " and " : "", i + 1);
        any = 1;
    }
    if (with_limit && rec.full_limit)
        snprintf(w, (size_t)(rec_ports + sizeof rec_ports - w), ", max %u s", rec.full_limit / DIAGCAP_RATE);
    rec_ports_mask = with_limit ? mask : -1;
    rec_ports_limit = rec.full_limit;
}

/* a recorder of another size than the settings want gives its memory back,
 * before the faxes' memory is measured */
static void rec_fit(void)
{
    if (rec.buf && (!!rec.full_limit != live.diag_full || (rec.full_limit && rec_shared != fax_memory()))) rec_release(0);
}

/* With all lines free: the recorder's memory as the settings want it. The
 * status text is rebuilt only when it changes. */
static void rec_apply(void)
{
    int i, mask = 0;
    if (fw_job.pid > 0 || fw_restarting) return;
    rec_fit();
    for (i = 0; i < n_ports; i++)
        if (CFG_ON(&S[i].cfg, CFG_OPT_STARTUP_REC)) mask |= 1 << i;
    if (!mask) {
        rec_ports[0] = '\0';
        if (rec.buf) rec_release(0);
        rec_retry = 0;
        return;
    }
    if (saved.port && (saved.seq != rec.seq || !CFG_ON(&S[saved.port - 1].cfg, CFG_OPT_STARTUP_REC))) {
        saved.port = 0;
        diagsvc_drop();
    }
    if (!rec.buf) {
        size_t bytes;
        uint8_t *m;
        if (rec_retry && (int32_t)(loop_ms - rec_retry_ms) < 0) { rec_ports[0] = '\0'; return; }
        rec_retry = 0;
        rec_shared = fax_memory();
        bytes = !live.diag_full ? DIAGCAP_BYTES :
                rec_shared ? diagcap_budget_fax(mem_available(), (unsigned long)(faxsvc_taken() / 1024), (unsigned long)(faxsvc_size() / 1024)) :
                diagcap_budget(mem_available());
        m = bytes ? mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) : MAP_FAILED;
        if (m == MAP_FAILED) {
            rec_ports[0] = '\0';
            rec_retry = 1; rec_retry_ms = loop_ms + 30000u;
            logf_(CFG_LOG_WARN, "recording unavailable: insufficient memory");
            return;
        }
        diagcap_init(&rec, m);
        if (live.diag_full) rec.full_limit = (uint32_t)((bytes - DIAGCAP_HDR) / 3);
        for (i = 0; i < n_ports; i++) srv_set_recorder(&S[i], &rec);
        rec_ports_fill(mask, 0);
        logf_(CFG_LOG_INFO, "%s recording on (%s): %u octets of memory",
              live.diag_full ? "full call" : "start-up", rec_ports, (unsigned)bytes);
    }
    if (!rec_ports[0] || mask != rec_ports_mask || rec.full_limit != rec_ports_limit)
        rec_ports_fill(mask, 1);
}

static const char *rec_submit(int port, uint32_t number, const char *dest, size_t len, uint32_t now, int automatic);

/* Recovered calls with repeated retrains are manual only. The capture and JSON share
 * the recorder generation. Automatic reports require continuous consent. */
static void rec_save(int port, uint32_t now_ms)
{
    const st_call_t *c = status_call(&S[port].status, 0);
    if (!srv_recording_done(&S[port])) return;
    saved.port = 0;
    diagsvc_drop();
    if (!c || c->tel_result != ST_TEL_ANSWERED) return;
    if (rec.full_limit) {
        if (!live.diag_full || !live.admin_password[0] || !diagcap_size(&rec)) return;
        rec.automatic = 0;
    } else switch (c->end) {
    case ST_END_TRAIN_FAILED: case ST_END_RETRAIN_FAILED: case ST_END_CARRIER_LOST:
    case ST_END_AUTH_FAILED: case ST_END_ECHO_TIMEOUT: case ST_END_ERROR: case ST_END_ENCRYPTION: break;
    case ST_END_CALLER_HANGUP: case ST_END_PPP_CLOSED:
        if (!c->neg.valid || !c->neg.data_reached || c->neg.retrains < 2) return;
        rec.automatic = 0;
        break;
    default: return;
    }
    rec.automatic = rec.automatic && live.diag_auto;
    if (diagjson_build(&S[port], port + 1, &rec, rec_json, sizeof rec_json) < 0) {
        rec_json[0] = 0;
        if (!rec.full_limit) return; /* still allow a local download */
    }
    saved.port = port + 1;
    saved.number = c->number;
    saved.seq = rec.seq;
    saved.ended = now_ms;
    saved.offered = 0;
    saved.automatic = rec.automatic;
    if (saved.automatic)
        rec_submit(saved.port, saved.number, DIAG_ISP, strlen(DIAG_ISP), now_ms, 1);
}

static const char *rec_submit(int port, uint32_t number, const char *dest, size_t len, uint32_t now, int automatic)
{
    const char *url = !automatic && live.diag_url[0] ? live.diag_url : DIAG_ISP;
    const char *token = !automatic && live.diag_url[0] ? live.diag_token : "";
    const char *header = automatic ? CFG_DIAG_HEADER_DEFAULT : live.diag_header;
    uint8_t mac[6];
    char serial[24] = "unknown", call[24];
    if (port != saved.port || !saved.port || number != saved.number || saved.seq != rec.seq ||
        rec.state != DIAGCAP_DONE || !CFG_ON(&S[port - 1].cfg, CFG_OPT_STARTUP_REC)) return NULL;
    if (rec.full_limit) {
        if (automatic || !live.diag_full || !live.admin_password[0]) return NULL;
        url = DIAGSVC_FULL_URL;
        token = FULL_CALL_TOKEN;
        header = CFG_DIAG_HEADER_DEFAULT;
        if (!*token || !rec_json[0]) return dest ? NULL : "Local download only.";
    }
    if (saved.offered && diagsvc_pending()) return "Queued. Waiting for upload.";
    if (saved.offered && diagsvc_delivered()) return "Recording sent.";
    if (!*token && !strcmp(url, DIAG_ISP) && !strcmp(header, CFG_DIAG_HEADER_DEFAULT))
        token = FIRMWARE_TOKEN;
    if (!*token) return "Configure upload in Administration / Diagnostics.";
    if (!dest) return url;
    if (strlen(url) != len || memcmp(url, dest, len)) return NULL;
    if (if_mac(lan_if, mac) == 0)
        snprintf(serial, sizeof serial, "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    diagsvc_set_box(serial, V90D_VERSION);
    diagsvc_config(url, header, token);
    if (saved.automatic && !automatic) {
        /* A separate manual retry after cancellation or a terminal error.
         * Keep the original snapshot, including its exact event window. */
        char *mode = strstr(rec_json, "\"submission_mode\":\"automatic\"");
        if (!mode) return NULL;
        memcpy(mode + strlen("\"submission_mode\":"), "\"manual\"   ", 11);
        saved.automatic = 0;
    }
    snprintf(call, sizeof call, "%d-%lu", port, (unsigned long)number);
    if (rec.full_limit)
        diagsvc_offer_full(rec.buf, diagcap_size(&rec), rec_json, strlen(rec_json), rec.seq, call, saved.ended, now);
    else diagsvc_offer(rec.buf, diagcap_size(&rec), rec_json, strlen(rec_json), rec.seq, call, saved.ended, now);
    saved.offered = 1;
    return "Queued. Waiting for upload.";
}

static const char *rec_request(int port, uint32_t number, const char *dest, size_t len, uint32_t now)
{
    return rec_submit(port, number, dest, len, now, 0);
}

/* Borrowed for one send() only. Recheck identity before every chunk. */
static const uint8_t *full_audio(int port, uint32_t number, size_t *len, int *truncated)
{
    if (!live.diag_full || !live.admin_password[0] || !rec.full_limit ||
        !saved.port || saved.port != port || saved.number != number || saved.seq != rec.seq ||
        !CFG_ON(&S[port - 1].cfg, CFG_OPT_STARTUP_REC) || !(*len = diagcap_size(&rec))) return NULL;
    *truncated = rec.cut == DIAGCAP_CUT_CAP;
    return rec.buf;
}

static void rec_consent(int enabled)
{
    if (enabled) return;
    rec.automatic = 0;
    if (saved.automatic && saved.offered && diagsvc_pending()) {
        diagsvc_cancel();
        saved.offered = 0;
    }
}

static int fw_text(void *ctx, int which, char *buf, size_t cap)
{
    const char *path = which == HTTPD_FW_WHERE ? getenv("V90D_WHERE") : getenv("V90NV_STATE");
    ssize_t n = 0;
    int fd;
    (void)ctx;
    if (!path) path = which == HTTPD_FW_WHERE ? "/tmp/v90d.where" : "/tmp/v90d.fwstate";
    buf[0] = '\0';
    if ((fd = open(path, O_RDONLY | O_CLOEXEC)) >= 0) {
        n = read(fd, buf, cap - 1);
        close(fd);
        if (n < 0) n = 0;
    }
    buf[n] = '\0';
    /* let the Firmware page see an available update as one more WHERE line */
    if (which == HTTPD_FW_WHERE) {
        char ver[32];
        if (update_available(ver, sizeof ver)) {
            size_t have = (size_t)n;
            if (have && buf[have - 1] != '\n' && have + 1 < cap) buf[have++] = '\n';
            n = (ssize_t)have + snprintf(buf + have, cap - have, "update_avail=%s\n", ver);
            if (n >= (ssize_t)cap) n = (ssize_t)cap - 1;
            buf[n] = '\0';
        }
    }
    return (int)n;
}

/* Do not recreate the recorder while the helper is downloading, checking
 * or writing an image. A failed helper leaves no restart note. */
static int fw_busy(void)
{
    if (fw_job.pid > 0) {
        if (job_poll(&fw_job) == JOB_RUNNING) return 1;
        const char *note = getenv("V90NV_RESTART_NOTE");
        fw_restarting = access(note && *note ? note : RESTART_NOTE, F_OK) == 0;
    }
    return fw_restarting;
}

static void fw_clear_recordings(void)
{
    httpd_close_recordings(&H);
    rec_release(1);
    faxsvc_release();
    callspec_clear(spec_dir);
    logf_(CFG_LOG_INFO, "firmware update: cleared recordings and call pictures");
}

/* writing the flash ends in a restart, and the faxes are in memory only */
static const char *fw_faxes(void)
{
    return faxsvc_unfetched() ? "There are faxes that nobody has downloaded, and the restart would lose them."
                                " Download or delete them on the Fax page, then try again." : NULL;
}

/* this process's environment with V90NV_EARLY_FD=3 for the flash tool
 * (its child cannot setenv: started with vfork, it would change the
 * daemon's own); NULL when it does not fit */
static const char *const *fw_env(void)
{
    static const char *env[512];
    size_t n = 0;
    char **e;
    for (e = environ; e && *e; e++) {
        if (strncmp(*e, "V90NV_EARLY_FD=", 15) == 0) continue;
        if (n >= sizeof env / sizeof env[0] - 2) return NULL;
        env[n++] = *e;
    }
    env[n++] = "V90NV_EARLY_FD=3";
    env[n] = NULL;
    return env;
}

static const char *fw_take(void *ctx, int what, int fd, const char *early, size_t early_len, size_t content_length, const char *ctype)
{
    char len[24];
    int pfd[2], fds[4], r;
    const char *const *env = fw_env();
    (void)ctx;
    /* flash writes hold the processor in bursts: not under a call */
    if (!all_onhook()) return "A call is in progress. Try again when the lines are free.";
    if (fw_busy()) return "The flash is being written already. Wait until that is done.";
    if (fw_faxes()) return fw_faxes();
    if (what == HTTPD_FW_UPLOAD && !content_length) return "The firmware upload is empty.";
    /* what we have of the body goes ahead through a pipe (it holds 64 kB,
     * the request buffer is two) */
    if (!env || pipe(pfd) < 0) return "The box cannot start its flash tool just now.";
    if (early_len && write(pfd[1], early, early_len) != (ssize_t)early_len) { close(pfd[0]); close(pfd[1]); return "The box cannot start its flash tool just now."; }
    snprintf(len, sizeof len, "%lu", (unsigned long)content_length);
    if (what == HTTPD_FW_UPLOAD) fw_clear_recordings();
    fds[0] = fd; fds[1] = fd; fds[2] = -1; fds[3] = pfd[0];
    {
        /* the lines, the listener: none of its business (JOB_CLOSE_REST) */
        const char *const argv[] = { fw_tool, what == HTTPD_FW_UPLOAD ? "serve-upgrade" : "serve-stock", len,
                                     what == HTTPD_FW_UPLOAD ? ctype : NULL, NULL };
        r = job_spawn(&fw_job, fw_tool, argv, env, fds, 4, JOB_CLOSE_REST);
    }
    close(pfd[0]); close(pfd[1]);
    if (r < 0) return "The box cannot start its flash tool just now.";
    logf_(CFG_LOG_INFO, "firmware page: %s handed to %s", what == HTTPD_FW_UPLOAD ? "an upload" : "back to stock", fw_tool);
    return NULL;
}

/* POST /firmware/update: install the release the daily check found. Same
 * guards as an upload. A child fetches our own release image and hands it to
 * the flash tool; the daemon keeps serving while it runs, and the child
 * leaves the restart note when it is done. Its words go to the state file,
 * so the Firmware page's "Last upload" shows how it went. */
static const char *fw_install(void *ctx)
{
    char ver[32], cmd[160];
    const char *st = getenv("V90NV_STATE");
    int fd, fds[3], r;
    (void)ctx;
    if (!update_available(ver, sizeof ver)) return "There is no update to install.";
    if (!all_onhook()) return "A call is in progress. Try again when the lines are free.";
    if (fw_busy()) return "The flash is being written already. Wait until that is done.";
    if (fw_faxes()) return fw_faxes();
    /* ver is digits and dots only (update_available checks), so the command is safe to build */
    if (snprintf(cmd, sizeof cmd, "%s %s", fw_update_cmd, ver) >= (int)sizeof cmd) return "The box cannot start the update just now.";
    fw_clear_recordings();
    if (!st) st = "/tmp/v90d.fwstate";
    fd = open(st, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);   /* the script's words land where the page reads them */
    fds[0] = -1; fds[1] = fd; fds[2] = fd;  /* (-1 when it cannot be made: the daemon's own) */
    r = job_shell(&fw_job, cmd, fds, 3, JOB_CLOSE_REST);
    if (fd >= 0) close(fd);
    if (r < 0) return "The box cannot start the update just now.";
    logf_(CFG_LOG_INFO, "firmware page: installing update %s with %s", ver, fw_update_cmd);
    return NULL;
}

/* TUN devices, forwarding and NAT as the configuration in force wants them */

/* a new configuration is in force from the next call */
static void adopt(const cfg_t *n)
{
    static cfg_t view;
    int i;
    rec_consent(n->diag_auto);
    if (rec.full_limit) {
        for (i = 0; i < n_ports; i++) {
            if (rec.owner != &S[i]) continue;
            if (!n->diag_full || !(i ? CFG_ON(&n->port2, CFG_OPT_STARTUP_REC) : CFG_ON(n, CFG_OPT_STARTUP_REC))) {
                S[i].rec_now = S[i].rec_call = 0;
                diagcap_drop(&rec);
                saved.port = 0;
                diagsvc_drop();
            }
        }
    }
    if (!force_debug) log_level = n->log_level;
    for (i = 0; i < n_ports; i++) {
        cfg_for_port(n, i, &view);
        netsvc_set_peer_conf(i, view.ppp_peer);
        if (swapped) view.ppp_peer = i ? n->ppp_peer : n->port2.ppp_peer;
        if (cfg_dc_live(&view) && view.dc_lan && netsvc_lan_ip(i)) view.ppp_peer = netsvc_lan_ip(i);
        if (view.dc_lan != S[i].cfg.dc_lan || cfg_dc_live(&view) != cfg_dc_live(&S[i].cfg)) net_dirty = 1;
        if (view.webtv_server != S[i].cfg.webtv_server || view.webtv_addr != S[i].cfg.webtv_addr) net_dirty = 1;   /* a Dreamcast's 10.0.1.129 */
        if (view.ppp_local != S[i].cfg.ppp_local || view.ppp_peer != S[i].cfg.ppp_peer || view.nat != S[i].cfg.nat || view.service != S[i].cfg.service || view.mru != S[i].cfg.mru
            || srv_tun_mtu(&view) != srv_tun_mtu(&S[i].cfg))
            net_dirty = 1;
        srv_reconfigure(&S[i], &view);
        volts_told[i] = 0;
    }
    update_config(n->update_check, V90D_VERSION);
    bbslink_svc_want(n->svc_netstalgia);
    termsvc_want(menu_wanted(n));
    relay_want(n);
    dialsvc_apply(n);
    sersvc_apply(n);
    callsvc_apply(n);
    callback_apply();
    radsvc_apply(n);
    zone_set(n->time_zone);
    ntpsvc_apply(n);
}

static int store(const cfg_t *n)
{
    char err[CFG_ERR_MAX];
    if (cfg_save(n, cfg_path, err, sizeof err) != CFG_OK) {
        logf_(CFG_LOG_ERROR, "settings not saved: %s", err);
        return -1;
    }
    logf_(CFG_LOG_INFO, "settings saved to %s; they apply from the next call", cfg_path);
    return 0;
}

/* The settings page was posted. Writing the file can stall for as long as
 * the flash takes, and a call does not survive missing its samples: while
 * the line is in use the file is written after the call. */
static int on_save(void *ctx, const cfg_t *n)
{
    (void)ctx;
    if (!all_onhook()) {
        unsaved = *n; have_unsaved = 1;
        adopt(n);
        logf_(CFG_LOG_INFO, "settings accepted; the file is written when the lines are free");
        return 0;
    }
    if (store(n) != 0) return -1;
    have_unsaved = 0;
    adopt(n);
    return 0;
}

/* The time of a line on hook: a call to it shows it, a callback notes it. */
static void line_clocks(void)
{
    time_t t = time(NULL);
    int p;
    for (p = 0; p < n_ports && t > 1600000000; p++) if (S[p].tel.state == TEL_ONHOOK) srv_set_clock(&S[p], (uint32_t)t);
}

/* the Dial form of the Calling page */
static const char *dial_form(void *ctx, const char *number, int from)
{
    call_req_t q;
    (void)ctx;
    memset(&q, 0, sizeof q);
    q.source = ST_SRC_SERVER; q.source_line = from;
    snprintf(q.number, sizeof q.number, "%s", number);
    loop_changed = 1;
    return callsvc_place(&q, NULL, NULL) ? NULL : callsvc_why();
}
static void call_log(int port, const char *text) { logf_(CFG_LOG_INFO, "port %d: %s", port + 1, text); }

static const char *const tel_name[] = { "answered", "busy", "wrong number", "hung up, aborted", "line dropped", "session limit", "idle timeout", "dialed",
                                         "hung up from the web page", "no answer", "joined with the other port" };
static const char *const mod_name[] = { "no carrier", "V.90", "V.34", "V.32bis", "V.22bis", "V.22", "V.21", "V.92", "Bell 103", "Bell 212A", "x2", "K56flex", "V.23", "HST", "V.FC", "V.32terbo", "V.32", "fax" };
typedef char mod_names_whole[sizeof mod_name / sizeof mod_name[0] == ST_MOD_COUNT ? 1 : -1];

/* memory for one more block of the PPP log: none is taken from the last megabyte */
static int ppplog_spare(void)
{
    unsigned long kib = mem_available();
    return !kib || kib >= 1024;
}
static int ppplog_kept(int port, uint32_t call)
{
    return ppplog_count(port - 1, call) != NULL;
}

/* each PPP control packet of a call: for the PPP log, and at debug level (set
 * the log level to debug) for the system log */
static void ppp_trace_log(void *ctx, int out, uint32_t ms, uint16_t proto, const uint8_t *pkt, size_t pn, size_t len)
{
    char who[12] = "", t[300];
    unsigned port = (unsigned)((srv_t *)ctx - S) + 1u;
    ppplog_add((int)port - 1, S[port - 1].status.calls_total + 1u, out, ms, proto, pkt, pn);
    if (log_level < CFG_LOG_DEBUG) return;
    if (n_ports > 1) snprintf(who, sizeof who, "port %u: ", port % 10u);
    srv_ppp_trace_text(out, ms, proto, pkt, pn, len, t, sizeof t);
    logf_(CFG_LOG_DEBUG, "%s%s", who, t);
}

/* the call that ended came from Windows 98 (its first LCP request said so):
 * MS-CHAP v1 was offered first, which its encryption needs */
static void log_ppp_win98(const char *who, const ppp_t *ppp)
{
    ppp_status_t ps;
    ppp_get_status(ppp, &ps);
    if (ps.counters.win98)
        logf_(CFG_LOG_INFO, "%s  PPP: the caller is Windows 98 (by its first LCP request): MS-CHAP v1 offered first", who);
}

/* PPP compression (CCP) of the call that ended: one line, only if it was used */
static void log_ppp_comp(const char *who, const ppp_t *ppp)
{
    static const char *const alg[] = { "none", "Deflate", "MPPC", "?", "MPPE", "MPPC and MPPE",
                                        "MPPE stateful", "MPPC and MPPE stateful" };
    ppp_status_t ps;
    const ppp_counters_t *k = &ps.counters;
    unsigned at, ar;
    ppp_get_status(ppp, &ps);
    if (!k->ccp_opens) return;
    at = k->comp_tx < 5 ? (unsigned)srv_ppp_comp(k, k->comp_tx, 0) : 0;
    ar = k->comp_rx < 5 ? (unsigned)srv_ppp_comp(k, k->comp_rx, 1) : 0;
    char key[48] = "";
    if (at >= ST_COMP_MPPE && (k->mppe_stateful & 1)) at += 2;
    if (ar >= ST_COMP_MPPE && (k->mppe_stateful & 2)) ar += 2;
    if (k->mppe_keybits) snprintf(key, sizeof key, ", %u-bit keys%s", (unsigned)k->mppe_keybits, srv_mppe_weak(k));
    logf_(CFG_LOG_INFO, "%s  PPP compression: to caller %s %lu -> %lu octets (%lu packets sent as they were), from caller %s %lu -> %lu;"
          " resets asked of us %lu, by us %lu (%lu packets dropped), CCP opened %lu time(s)%s",
          who, alg[at], (unsigned long)k->comp_tx_in, (unsigned long)k->comp_tx_out,
          (unsigned long)k->comp_tx_native, alg[ar],
          (unsigned long)k->comp_rx_in, (unsigned long)k->comp_rx_out,
          (unsigned long)k->comp_tx_resets, (unsigned long)k->comp_rx_errors, (unsigned long)k->comp_rx_dropped,
          (unsigned long)k->ccp_opens, key);
    if (k->mppe_again)
        logf_(CFG_LOG_INFO, "%s  PPP: the client negotiated encryption again during the call, %u time(s); it went on with the"
              " same key", who, (unsigned)k->mppe_again);
}

/* Only use with fixed modem vocabulary and numeric fields. Never copy
 * the general log ring, which also contains peer names and addresses. */
static void modem_event(int port, int level, const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    logf_(level, "%s", line);
    if (S[port].rec_call && rec.owner == &S[port]) {
        char *row = rec.system_log[rec.log_count++ % DIAGCAP_LOG_LINES];
        snprintf(row, sizeof rec.system_log[0], "%lums %.235s", (unsigned long)dce_now(&S[port].dce)->call_ms, line);
    }
}

/* How PPP ended, when it was not an ordinary hang-up; with encryption
 * required and MPPE never agreed, what the caller asked for (option 18) */
static void log_ppp_end(int port, const char *who, const dce_t *d)
{
    static const char *const why[] = {
        "", "closed here", "the caller hung up", "the line went", "LCP did not converge",
        "the caller refused every login method allowed", "wrong name or password",
        "the caller never logged in", "the caller stopped answering echo requests",
        "looped back (heard our own magic number)", "IPCP did not converge",
        "encryption is required and MPPE was not agreed",
        "encryption fell out of step after a long outage", "the user is called back",
        "callback was refused or not agreed", "the user has no more links", "no memory for a second line" };
    ppp_status_t ps;
    const ppp_counters_t *k = &ps.counters;
    char mppe[96] = "", note[200];
    ppp_get_status(&d->ppp, &ps);
    /* a caller that wanted encryption and did not get it, however the call
     * ended (Windows hangs up itself, error 742) */
    if (d->ppp_end != PPP_END_ENCRYPT_REQUIRED && srv_mppe_note(k, note, sizeof note))
        logf_(CFG_LOG_INFO, "%s  PPP: %s", who, note);
    /* a caller that takes packets smaller than ours (a WebTV box, say) */
    if (srv_mtu_note(&ps, note, sizeof note))
        logf_(CFG_LOG_INFO, "%s  PPP: %s", who, note);
    /* a Windows 95 login taken from an MS-CHAP v1 LM-only response */
    if (k->auth_lm)
        logf_(CFG_LOG_INFO, "%s  PPP: logged in with an MS-CHAP v1 LM-only response (Windows 95; no encryption keys)", who);
    if (d->ppp_end == PPP_END_NONE || d->ppp_end == PPP_END_PEER_TERMINATED ||
        d->ppp_end == PPP_END_LOWER_DOWN || d->ppp_end == PPP_END_LOCAL_CLOSE ||
        (unsigned)d->ppp_end >= sizeof why / sizeof why[0]) return;
    modem_event(port, CFG_LOG_INFO, "PPP ended: %s", why[d->ppp_end]);
    if (d->ppp_end == PPP_END_ENCRYPT_REQUIRED) {
        int n = 0;
        if (k->mppe_seen & PPP_MPPE_SEEN_REQ)
            n += snprintf(mppe + n, sizeof mppe - (size_t)n, "; caller asked for option 18 %08lx", (unsigned long)k->mppe_peer_req);
        if (k->mppe_seen & PPP_MPPE_SEEN_NAK)
            n += snprintf(mppe + n, sizeof mppe - (size_t)n, "; Nak'd ours with %08lx", (unsigned long)k->mppe_peer_nak);
        if (!k->mppe_seen)
            snprintf(mppe, sizeof mppe, "; the caller asked for no MPPE");
    }
    if (d->ppp_end == PPP_END_AUTH_FAILED)      /* who tried, and why it failed */
        snprintf(mppe, sizeof mppe, " (%s%s%s%s)", ps.peer_name[0] ? "\"" : "", ps.peer_name,
                 ps.peer_name[0] ? "\": " : "", k->auth_why ? ppp_auth_why_name(k->auth_why) : "?");
    logf_(CFG_LOG_INFO, "%s  PPP ended: %s%s", who, why[d->ppp_end], mppe);
}

/* each stop of the data in a call, as it ends: a box that renegotiates on
 * a timer, or hangs up after a stop it took for call waiting, shows here */
static void log_stops(int port)
{
    static unsigned seen[PORTS];
    dce_stop_t k;
    dce_status_t ds;
    char who[12] = "", since[40] = "";
    unsigned n = dce_last_stop(&S[port].dce, &k);
    const char *whose, *mb = "", *ma = "";
    char nb[16], na[16];
    st_mod_t m_before, m_after;
    if (n == seen[port]) return;
    seen[port] = n;
    if (n == 0) return;                 /* a new call */
    if (n_ports > 1) snprintf(who, sizeof who, "port %d: ", port + 1);
    if (k.since_ip_ms >= 0)
        snprintf(since, sizeof since, ", %ld.%01ld s after PPP came up",
                 (long)k.since_ip_ms / 1000, (long)k.since_ip_ms % 1000 / 100);
    /* who began it, as libv90modem tells (v90m_get_restarts) */
    whose = srv_retrain_whose(k.cause);
    /* V.32terbo is V.32bis with two more rates: named on either side of a
     * stop that has one of them; a V.32 modem's stops (libv90modem 0.8.14,
     * dce_status_t.conn) say V.32 (other stops read as they always did) */
    dce_get_status(&S[port].dce, &ds);
    srv_stop_mods(ds.modulation, ds.conn, &k, &m_before, &m_after);
    if (m_before != ST_MOD_NONE) { snprintf(nb, sizeof nb, "%s ", mod_name[m_before]); mb = nb; }
    if (m_after != ST_MOD_NONE) { snprintf(na, sizeof na, "%s ", mod_name[m_after]); ma = na; }
    modem_event(port, CFG_LOG_INFO, "%s  data stopped %lu.%02lu s%s: %s%s, %s%d/%d -> %s%d/%d bit/s",
          who, (unsigned long)k.dur_ms / 1000, (unsigned long)k.dur_ms % 1000 / 10, since,
          k.retrain ? "a retrain" : "a rate renegotiation", whose,
          mb, k.tx_before, k.rx_before, ma, k.tx_after, k.rx_after);
}

/* a 0.1 dB figure for the log, "-" where the modulation does not measure it */
static const char *db10(char *b, size_t n, int v)
{
    if (v == V90M_NA) snprintf(b, n, "-");
    else snprintf(b, n, "%s%d.%d", v < 0 ? "-" : "", abs(v) / 10, abs(v) % 10);
    return b;
}

/* the modem's decisions (dce_take_decision): a renegotiation, a retrain, a
 * slip mended, a rate up or down, each with what it saw; one at info
 * level, a shadow (what a rule would have done, not done) at debug */
static void log_decisions(int port)
{
    v90m_decision r;
    char who[12] = "", snr[16], avg[16], mg[16], st[16], lv[16];
    dce_t *d = &S[port].dce;
    unsigned lost;
    if (n_ports > 1) snprintf(who, sizeof who, "port %d: ", port + 1);
    lost = dce_take_dec_lost(d);
    if (lost) modem_event(port, CFG_LOG_INFO, "%s  decisions: %u not logged (more than %d at once)", who, lost, DCE_DEC_RING);
    while (dce_take_decision(d, &r)) {
        char to[48];
        /* (0.8.14) the modulation named exactly, if the library filled it */
        v90m_conn m = r.size >= offsetof(v90m_decision, conn) + sizeof r.conn ? r.conn : r.modulation;
        if (S[port].rec_now) diagcap_note_decision(&rec, &r);      /* the start-up recording's, while it runs */
        srv_decision_text(&r, to, sizeof to);
        modem_event(port, r.shadow ? CFG_LOG_DEBUG : CFG_LOG_INFO,
              "%s  decision %lu%s at %lu.%03lu s: %s -> %s, %s %d/%d bit/s%s, "
              "snr %s avg %s margin %s step %s level %s dB, evid 0x%04x, echo_move %d",
              who, (unsigned long)r.seq, r.shadow ? " (shadow)" : "",
              (unsigned long)r.ms / 1000, (unsigned long)r.ms % 1000,
              v90m_rule_name(r.rule), v90m_action_name(r.action), v90m_conn_name(m),
              r.tx_bps, r.rx_bps, to,
              db10(snr, sizeof snr, r.snr_db10), db10(avg, sizeof avg, r.avg_db10),
              db10(mg, sizeof mg, r.margin_db10), db10(st, sizeof st, r.step_db10),
              db10(lv, sizeof lv, r.level_db10), (unsigned)r.evid, r.echo_move);
    }
}

/* (libv90modem 0.9.4) each V.92 start-up's B1u gate: how well the caller's
 * B1u sat on its points, and whether the start-up went on to PCM upstream
 * or failed there (the call retrains; after a failed one libv90modem may
 * offer PCM upstream once more, so the next start-up says which) */
static void log_b1u(int port)
{
    int fit, min;
    uint32_t ms;
    char who[12] = "";
    if (!dce_take_b1u(&S[port].dce, &fit, &min, &ms)) return;
    if (n_ports > 1) snprintf(who, sizeof who, "port %d: ", port + 1);
    modem_event(port, CFG_LOG_INFO, "%s  V.92 start-up at %lu.%03lu s: B1u fit %d of 144, gate %d: %s",
                who, (unsigned long)ms / 1000, (unsigned long)ms % 1000, fit, min,
                fit >= min ? "passed" : "failed, retraining");
}

/* a tenths figure after its label, nothing for one the call does not have */
static void put_x10(char *b, size_t n, const char *label, int v, const char *unit)
{
    char t[16];
    if (v == ST_NO_FIGURE) b[0] = 0;
    else snprintf(b, n, "%s%s%s", label, db10(t, sizeof t, v), unit);
}

/* one line once a call's values at connect are complete */
static void log_connect(int port)
{
    static int said[PORTS];
    const st_report_t *r = &S[port].report;
    const st_snap_t *p = &r->first;
    char who[12] = "", sym[24] = "", lvl[40], snr[40], rtd[32] = "";
    int now = S[port].in_call && r->complete;
    if (now == said[port]) return;
    said[port] = now;
    if (!now) return;
    if (n_ports > 1) snprintf(who, sizeof who, "port %d: ", port + 1);
    if (p->down_sym || p->up_sym) snprintf(sym, sizeof sym, ", sym %d/%d", p->down_sym, p->up_sym);
    put_x10(lvl, sizeof lvl, ", level ", p->level_x10, " dBm0");
    put_x10(snr, sizeof snr, ", SNR ", p->snr_x10, " dB");
    if (p->rtd_ms != ST_NO_FIGURE) snprintf(rtd, sizeof rtd, ", round trip %d ms", p->rtd_ms);
    modem_event(port, CFG_LOG_INFO, "%sconnected: %s %u/%u bit/s%s%s%s%s", who,
                status_mod_name(srv_mod_of(S[port].ds.conn), p->down_bps), (unsigned)p->down_bps, (unsigned)p->up_bps, sym, lvl, snr, rtd);
}

static void put_range(char *b, size_t n, const char *label, const st_range_t *v, const char *unit)
{
    char lo[16], av[16], hi[16];
    b[0] = 0;
    if (!v->n) return;
    snprintf(b, n, "%s%s/%s/%s%s", label, db10(lo, sizeof lo, v->min), db10(av, sizeof av, status_average(v)),
             db10(hi, sizeof hi, v->max), unit);
}

/* one line of the line's values over a call that has ended */
static void log_line_values(int port, const char *who, const st_report_t *r)
{
    char lvl[64], snr[64];
    unsigned ours = r->shift_unfinished, far_ = 0;
    int i;
    if (!r->valid) return;
    for (i = 0; i < ST_SHIFT_KINDS; i++) { ours += r->shift_ours[i]; far_ += r->shift_far[i]; }
    put_range(lvl, sizeof lvl, "level ", &r->level, " dBm0, ");
    put_range(snr, sizeof snr, "SNR ", &r->snr, " dB (min/avg/max), ");
    modem_event(port, CFG_LOG_INFO, "%sline: %s%sshifts %u requested %u granted, retrains %u/%u",
                who, lvl, snr, ours, far_, (unsigned)r->retrain_ours, (unsigned)r->retrain_far);
}

static void log_last_call(int port)
{
    const st_call_t *h = status_call(&S[port].status, 0);
    char who[12] = "", rate[28], why[80], call[120];
    sbuf_t b;
    if (!h) return;
    if (h->modulation == ST_MOD_FAX) snprintf(rate, sizeof rate, "%u", (unsigned)h->up_bps);
    else snprintf(rate, sizeof rate, "%u/%u", (unsigned)h->down_bps, (unsigned)h->up_bps);
    if (n_ports > 1) snprintf(who, sizeof who, "port %d: ", port + 1);
    sb_init(&b, call, sizeof call); status_call_who(&b, h, port + 1, 0); (void)sb_end(&b);
    logf_(CFG_LOG_INFO, "%scall %s: %s; %s %s bit/s, %u s",
          who, call, (unsigned)h->tel_result < sizeof tel_name / sizeof tel_name[0] ? tel_name[h->tel_result] : "?",
          h->modulation == ST_MOD_V32BIS && h->down_bps > 14400 ? status_mod_name(h->modulation, h->down_bps)
          : (unsigned)h->modulation < sizeof mod_name / sizeof mod_name[0] ? mod_name[h->modulation] : "?",
          rate, (unsigned)h->duration_s);
    if (h->tel_result == ST_TEL_JOINED) return;     /* no modem of ours ran */
    if (S[port].fax_call && h->modulation == ST_MOD_FAX) {
        /* no modem ran: s->dce is an earlier call's */
        char say[400];
        int i;
        for (i = 0; i < 2; i++) {
            faxlog_line(&S[port].fax->last, i, say, sizeof say);
            if (say[0]) logf_(CFG_LOG_INFO, "%s  %s", who, say);
        }
        return;
    }
    modem_event(port, CFG_LOG_INFO, "call ended: %s, %u/%u bit/s, duration %u s",
                h->end == ST_END_OPERATOR ? "hung up from the web page"
                : h->end == ST_END_ENCRYPTION ? "encryption required, not agreed"
                : h->end == ST_END_LINE_FAULT ? "line fault" : dce_end_text(&S[port].ds, why, sizeof why), (unsigned)h->down_bps, (unsigned)h->up_bps, (unsigned)h->duration_s);
    if (h->neg.valid)
        modem_event(port, CFG_LOG_INFO, "%s  negotiation: V.8 %s, reached %s, chose %s, last on %s%s, error %s",
              who, h->neg.used_v8 ? "yes" : "no", h->neg.stage, h->neg.modulation, h->neg.trying,
              h->neg.basis == ST_BASIS_TRYING ? " (fallback)" : "", h->neg.error);
    if (h->modulation) {
        /* the call object is left as it ended: what the link layer did */
        v90m_ec_status v;
        char comp[96];
        (void)dce_ec_status(&S[port].dce, &v);
        /* send/receive direction; V.44 has its values per direction */
        if (v.comp_alg == V90M_EC_COMP_V44)
            snprintf(comp, sizeof comp, "V.44 %s/%s %d/%d codewords, string %d/%d, history %d/%d",
                     v.comp_tx ? "on" : "off", v.comp_rx ? "on" : "off", v.v44_n2_tx, v.v44_n2_rx,
                     v.v44_n7_tx, v.v44_n7_rx, v.v44_n8_tx, v.v44_n8_rx);
        else if (v.comp_alg == V90M_EC_COMP_MNP5)
            snprintf(comp, sizeof comp, "MNP 5 %s/%s", v.comp_tx ? "on" : "off", v.comp_rx ? "on" : "off");
        else
            snprintf(comp, sizeof comp, "V.42bis %s/%s %d codewords, string %d",
                     v.comp_tx ? "on" : "off", v.comp_rx ? "on" : "off", v.comp_n2, v.comp_n7);
        modem_event(port, CFG_LOG_INFO, "%s  link: k %d/%d, N401 %d/%d, %s; I frames %lu sent (%lu again), %lu received (%lu dropped), REJ %lu sent %lu received, T401 ran out %lu times; compressor %lu -> %lu octets, expander %lu -> %lu",
              who, v.k_tx, v.k_rx, v.n401_tx, v.n401_rx, comp,
              v.tx_i, v.tx_i_retx, v.rx_i, v.rx_i_dropped, v.tx_rej, v.rx_rej, v.t401_expiries, v.comp_in, v.comp_out, v.decomp_in, v.decomp_out);
        log_ppp_win98(who, &S[port].dce.ppp);
        log_ppp_comp(who, &S[port].dce.ppp);
        {
            ppp_status_t ps; char t[200];
            ppp_get_status(&S[port].dce.ppp, &ps);
            if (srv_vj_text(&ps.counters, t, sizeof t)) logf_(CFG_LOG_INFO, "%s  %s", who, t);
        }
        log_ppp_end(port, who, &S[port].dce);
    }
    if (S[port].dce.line.modem) {
        /* an answered V.34 call: what the caller projected for our transmit
         * against what its MP asked (a box that asks above its projection
         * and fails error control is what the cap is for) */
        v90m_v34_cap k;
        v90m_get_v34_cap(S[port].dce.line.modem, &k);
        if (k.proj_bps || k.ask_bps)
            logf_(CFG_LOG_INFO, "%s  V.34: the caller projected %d bit/s for us, asked %d; %s",
                  who, k.proj_bps, k.ask_bps, k.capped ? "kept to the projection" : "not capped");
        /* an answered K56flex offer: which version the client chose, and
         * whether we took it (a version-1 client is declined and goes on
         * as V.34 or V.90) */
        v90m_k56 f; v90m_qc qc; v90m_data_end de; char t[240];
        /* a call that reached data mode: which of the modem's checks ended
         * it, and where (nothing when the caller or v90d hung up first) */
        v90m_get_data_end(S[port].dce.line.modem, &de);
        if (srv_data_end_text(&de, t, sizeof t)) logf_(CFG_LOG_INFO, "%s  %s", who, t);
        v90m_get_k56(S[port].dce.line.modem, &f);
        if (srv_k56_text(&f, t, sizeof t)) logf_(CFG_LOG_INFO, "%s  %s", who, t);
        /* a caller that asked for V.92 Quick Connect: what came of it */
        v90m_get_qc(S[port].dce.line.modem, &qc);
        if (srv_qc_text(&qc, t, sizeof t)) logf_(CFG_LOG_INFO, "%s  %s", who, t);
    }
    log_line_values(port, who, &h->report);
}

/* fresh randomness for port p's next call (its PPP challenges and magic
 * numbers): /dev/urandom does not block once the system has started */
static void feed_entropy(int p)
{
    static int fd = -2; uint8_t b[32]; ssize_t r;
    if (fd == -2) fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return;
    r = read(fd, b, sizeof b);
    if (r > 0) srv_set_entropy(&S[p], b, (size_t)r);
}

/* port p's newest call's start-up picture, for its page (callspec.h) */
static void store_spec(int p)
{
    const callspec_t *sp;
    const st_call_t *h = status_call(&S[p].status, 0);
    if (!h || !srv_spec(&S[p], &sp)) return;
    if (callspec_store(spec_dir, p + 1, h->number, sp, CALLSPEC_KEEP) < 0)
        logf_(CFG_LOG_WARN, "port %d: the start-up picture of call %lu was not kept: %s", p + 1,
              (unsigned long)h->number, strerror(errno));
}

/* the octets of a call without PPP: a bulletin board call, or the port's saturn service */
static void raw_from_modem(void *ctx, const uint8_t *oct, size_t n)
{
    uint32_t addr; int on;
    int kind = srv_link((srv_t *)ctx, &addr, &on);
    if (kind == SRV_LINK_BBS && bbslink_operator((int)((srv_t *)ctx - S))) termsvc_from_modem(ctx, oct, n);   /* 1 800 BBS DIAL */
    else if (kind == SRV_LINK_BBS || kind == SRV_LINK_SVC) bbslink_from_modem(ctx, oct, n);
    else if (kind == SRV_LINK_MENU) termsvc_from_modem(ctx, oct, n);
    else if (kind == SRV_LINK_ACTS) actsvc_from_modem(ctx, oct, n);
    else if (kind == SRV_LINK_L2TP) l2tp_from_modem(ctx, oct, n);
    else if (kind == SRV_LINK_HOST) sersvc_from_modem(ctx, oct, n);
    else satlink_from_modem(ctx, oct, n);
}

static void usage(void)
{
    fprintf(stderr, "usage: v90d [-c FILE] -l LINE [-l LINE2] [-d N] [-i LAN-IF] [-t TUN] [-A GATEWAY] [-D FETCH-COMMAND] [-G REPORT-PROGRAM] [-E LEASE-COMMAND] [-v]\n       v90d [-c FILE] -p\n"
                    "bench: [-R l|c per port, e.g. lc] [-P 1..31: maximum downstream power code] [-w|-W FILE: record port 1|2]\n"
                    "dial-out: [-x FXO device, e.g. /dev/v90fxo; its TCP ports are in the settings] [-j FILE: record its next call] [-g: its polarity is reversed]\n"
                    "       [-o: the box calls a modem that goes off hook (told ATA): V.34, V.32bis, V.22bis, V.22, V.21]\n");
    exit(2);
}

/* the box's model for the web pages ("HT802"), from its device tree
 * ("Grandstream HT802 (v90d)"); none on a box whose tree does not say */
static void read_model(void)
{
    static char model[24];
    char line[96];
    const char *p;
    size_t n;
    FILE *f = fopen("/proc/device-tree/model", "r");
    if (!f) return;
    if (fgets(line, sizeof line, f)) {
        p = strstr(line, "HT8");
        if (!p) p = strstr(line, "OBi");
        n = p ? strcspn(p, " (\n") : 0;
        if (n && n < sizeof model) { memcpy(model, p, n); model[n] = 0; status_model(model); }
    }
    fclose(f);
}

/* One tick per 10 ms audio block on this port. Wait for error control
 * (or its fallback), independent of the service or PPP login. */
static int phone_light(const srv_t *s, int offhook, unsigned *phase)
{
    if (!offhook || (s->tel.state != TEL_DIALTONE && s->tel.state != TEL_DIALING &&
                     s->tel.state != TEL_CONNECTING && s->tel.state != TEL_ANSWERED)) {
        *phase = 0;
        return 0;
    }
    if (s->tel.state == TEL_ANSWERED && s->fax_call && s->fax && s->fax->st.bitrate) {
        *phase = 0;
        return 1;
    }
    if (s->tel.state == TEL_ANSWERED && s->in_call) {
        if (dce_now(&s->dce)->state == DCE_ONLINE && !dce_now(&s->dce)->retraining) {
            *phase = 0;
            return 1;
        }
        if (dce_now(&s->dce)->state == DCE_CLOSING || dce_now(&s->dce)->state == DCE_ENDED) {
            *phase = 0;
            return 0;
        }
    }
    int on = *phase < 25;
    if (++*phase == 50) *phase = 0;
    return on;
}

/* what the port's caller takes may have changed */
static void call_mtu(void *port)
{
    netsvc_mtu(port);
    clat_mtu();
}

/* ---- the services: everything that is not a line. Each is called when its
 * X_wait() says so (wake.h), at most once in a block, and after the lines. */

static void apply_poll(uint32_t now)
{
    (void)now;
    if (!all_onhook()) return;
    if (swapped) swap_ports();
    if (have_unsaved) { have_unsaved = 0; (void)store(&unsaved); }
    if (net_dirty) { netsvc_apply(); clat_mtu(); loop_changed = 1; }
}
static void apply_wait(wake_t *w) { if ((swapped || have_unsaved || net_dirty) && all_onhook()) wake_in(w, 0); }

static void reap_poll(uint32_t now) { (void)now; job_reap(); }
static void reap_wait(wake_t *w) { if (job_dying()) wake_in(w, WAKE_CHILD_MS); }

static void time_poll(uint32_t now) { (void)now; actsvc_poll(); }

static const st_back_t *back_of(const status_t *s)
{
    int i;
    for (i = 0; i < n_ports; i++) if (s == &S[i].status) return callback_on(i);
    return NULL;
}
static void back_poll(uint32_t now) { line_clocks(); callback_poll(now); }
static void second_poll(uint32_t now) { line_clocks(); bap_poll(now); }
static void calls_poll(uint32_t now) { line_clocks(); callsvc_poll(now); }

/* the packets the kernel has for a port without a call go nowhere */
static void tun_poll(uint32_t now)
{
    static uint8_t pkt[1600];
    int p, i;
    (void)now;
    for (p = 0; p < n_ports; p++)
        if (tun_fd[p] >= 0 && S[p].tel.state == TEL_ONHOOK) for (i = 0; i < 16 && tun_read(tun_fd[p], pkt, sizeof pkt) > 0; i++) { }
}
static void tun_wait(wake_t *w)
{
    int p;
    for (p = 0; p < n_ports; p++) if (S[p].tel.state == TEL_ONHOOK) wake_fd(w, tun_fd[p], POLLIN);
}

static void ra_poll(uint32_t now) { ra6_poll(now); ra6_log(); }

/* the memory of the faxes and of the recorder, with every line free: the
 * faxes' first, a full-call recording takes the rest of the half they share */
static void memory_poll(uint32_t now)
{
    (void)now;
    if (all_onhook()) {
        if (fw_job.pid <= 0 && !fw_restarting) { rec_fit(); faxsvc_apply(&live, mem_available); }
        rec_apply();
    }
    status_diag(rec_ports, diagsvc_result());
}
static void memory_wait(wake_t *w)
{
    if (!all_onhook() || fw_job.pid > 0 || fw_restarting) return;
    faxsvc_apply_wait(w);
    if (rec_retry) wake_at(w, rec_retry_ms);
}

static int may_send(void) { return all_onhook() && fw_job.pid <= 0 && !fw_restarting; }
static void rows_poll(uint32_t now) { (void)now; faxsvc_step(); }
static void fax_poll(uint32_t now) { faxsvc_send(&live, now, may_send()); }
static void fax_wait(wake_t *w) { faxsvc_send_wait(&live, may_send(), w); }

/* the v90line boards write the filter here; it is quietly idle where that
 * driver is absent (the OBi, told over its socket from main) */
static void band_poll(uint32_t now)
{
    int i;
    for (i = 0; i < n_ports; i++) wideband_poll(i, CFG_ON(&S[i].cfg, CFG_OPT_WIDE_BAND), all_onhook(), now);
}
static void band_wait(wake_t *w)
{
    int i;
    for (i = 0; i < n_ports; i++) wideband_wait(i, CFG_ON(&S[i].cfg, CFG_OPT_WIDE_BAND), all_onhook(), w);
}

static void diag_poll(uint32_t now) { diagsvc_poll(now, all_onhook(), rec.seq); status_diag(rec_ports, diagsvc_result()); }
static void diag_wait(wake_t *w) { diagsvc_wait(all_onhook(), rec.seq, w); }

static void fw_poll(uint32_t now) { (void)now; if (!fw_busy()) loop_changed = 1; }
static void fw_wait(wake_t *w) { if (fw_job.pid > 0) wake_in(w, 500); }

/* The box's address on the network (DHCP may change it): the status page's
 * listener, NAS-IP-Address for RADIUS, the subnet that may use the serial
 * ports, and the network time, which starts when there is an address. The
 * kernel tells of a change (rtnetlink); without that, and while the listener
 * cannot be had, it is looked up every second. */
static int addr_fd = -1, addr_run, listen_warned;
static uint32_t listen_addr;
static int addr_wanted(void)
{
    return live.status_listen == CFG_LISTEN_LAN || live.radius_on || live.serial_port || live.port2.serial_port || ntpsvc_on();
}
static void addr_poll(uint32_t now)
{
    char b[16];
    uint32_t a;
    (void)now;
    addr_run = addr_wanted();
    if (live.status_listen != CFG_LISTEN_LAN && H.listen_fd >= 0) { httpd_close(&H); listen_addr = 0; loop_changed = 1; }
    if (!addr_run) { if (addr_fd >= 0) close(addr_fd); addr_fd = -1; return; }
    if (addr_fd < 0) {
        struct sockaddr_nl nl;
        memset(&nl, 0, sizeof nl);
        nl.nl_family = AF_NETLINK; nl.nl_groups = RTMGRP_IPV4_IFADDR;
        addr_fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
        if (addr_fd >= 0 && bind(addr_fd, (struct sockaddr *)(void *)&nl, sizeof nl) < 0) { close(addr_fd); addr_fd = -1; }
    } else {
        char m[4096]; int i;
        for (i = 0; i < 16 && recv(addr_fd, m, sizeof m, 0) > 0; i++) { }
    }
    a = if_address(lan_if);
    radsvc_set_nas(a);
    sersvc_address();
    ntpsvc_address(a, lan_if);
    if (live.status_listen != CFG_LISTEN_LAN || (a == listen_addr && H.listen_fd >= 0)) return;
    httpd_close(&H); listen_addr = a; loop_changed = 1;
    /* on every address of the LAN interface where the system lets us
     * tie the socket to it, so also on the image's rescue address, and
     * so even while the interface has no address of its own (DHCP has
     * not answered, or cannot): the rescue address is the way in then.
     * Where the socket cannot be tied, on the interface's address. */
    if (httpd_listen(&H, 0, (uint16_t)live.status_port, lan_if) == 0 ||
        (a && httpd_listen(&H, a, (uint16_t)live.status_port, lan_if) == 0)) {
        listen_warned = 0;
        if (a) logf_(CFG_LOG_INFO, "status and settings on http://%s:%d/", ip_str(a, b), live.status_port);
        else logf_(CFG_LOG_INFO, "status and settings on %s (no address yet; the rescue address answers)", lan_if);
    } else if (a && !listen_warned) {
        listen_warned = 1;
        logf_(CFG_LOG_WARN, "cannot listen on %s:%d: %s", ip_str(a, b), live.status_port, strerror(errno));
    }
}
static void addr_wait(wake_t *w)
{
    if (addr_wanted() != addr_run || (H.listen_fd >= 0 && live.status_listen != CFG_LISTEN_LAN)) { wake_in(w, 0); return; }
    if (!addr_run) return;
    wake_fd(w, addr_fd, POLLIN);
    if (addr_fd < 0 || (live.status_listen == CFG_LISTEN_LAN && H.listen_fd < 0)) wake_in(w, 1000);
}

/* The marks of the Dialplan page: worked out while the lines are on hook, when
 * what they depend on has changed. The first setting of the clock, which the
 * time service waits for, is told by a timer that a jump of the clock ends. */
#ifndef TFD_TIMER_CANCEL_ON_SET
#define TFD_TIMER_CANCEL_ON_SET 2       /* the kernel's value; uClibc's header has no name for it */
#endif
static int clock_ok, clock_fd = -1;
static int clock_is_set(void) { return clock_ok; }
static void clock_look(void)
{
    static const struct itimerspec far = { { 0, 0 }, { INT32_MAX, 0 } };
    uint64_t v;
    if (clock_ok) return;
    if (clock_fd < 0 && (clock_fd = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC)) >= 0)
        (void)timerfd_settime(clock_fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &far, NULL);
    if (clock_fd >= 0 && read(clock_fd, &v, sizeof v) < 0) { }
    clock_ok = time(NULL) > 1600000000;
    if (clock_ok && clock_fd >= 0) { close(clock_fd); clock_fd = -1; }
}
static void marks_poll(uint32_t now) { (void)now; clock_look(); if (all_onhook()) (void)dialmark_step(&live); }
static void marks_wait(wake_t *w)
{
    if (!clock_ok) wake_fd(w, clock_fd, POLLIN);
    if (all_onhook() && dialmark_wanted(&live)) wake_in(w, 0);
}
static void marks_page(const cfg_t *c) { clock_look(); dialmark_page(c); }

static void web_poll(uint32_t now)
{
    int i;
    httpd_in_call(&H, !all_onhook());
    httpd_poll(&H, now);
    loop_changed = 1;                    /* a request may have changed anything */
    /* a line's Hang up button (POST /hangup): that port's call, if it is
     * still the one the page showed, or the callback that waits there */
    for (i = 0; i < n_ports; i++)
        if (H.hangup_call[i]) {
            uint32_t want = H.hangup_call[i];
            H.hangup_call[i] = 0;
            if (want != S[i].status.calls_total + 1u) continue;
            if (srv_operator_hangup(&S[i])) logf_(CFG_LOG_INFO, "port %d: call hung up from the web page", i + 1);
            else callback_cancel(i);
        }
    /* the Restart button, once its answer has gone out */
    if (H.restart_asked && httpd_active(&H) == 0) {
        int fd;
        H.restart_asked = 0;
        logf_(CFG_LOG_INFO, "restart asked on the settings page");
        /* The daemon does not restart the machine it runs on: it leaves a
         * note, and the image's boot script (fw/rcS) keeps what must be
         * kept and restarts. */
        fd = open(RESTART_NOTE, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
        if (fd >= 0) close(fd);
        else logf_(CFG_LOG_WARN, "cannot write %s: %s", RESTART_NOTE, strerror(errno));
    }
}
static void web_wait(wake_t *w) { httpd_wait(&H, w); }

/* In the order they are called in. on_change: called once after every
 * loop_changed, since what it does depends on settings and lines that its
 * X_wait() does not compare. tells: another service whose answer a run may
 * change; 0, the first, none, since that one is asked after every run. */
enum { SVC_APPLY, SVC_SAT, SVC_BBS, SVC_MENU, SVC_FXO, SVC_SERIAL, SVC_BACK, SVC_BAP, SVC_CALLS, SVC_TIME, SVC_L2TP, SVC_DNS, SVC_RADIUS, SVC_RA, SVC_CLAT, SVC_UPDATE, SVC_NET,
       SVC_TUN, SVC_MEMORY, SVC_ROWS, SVC_FAX, SVC_BAND, SVC_DIAG, SVC_FW, SVC_ADDR, SVC_NTP, SVC_WEB, SVC_MARKS, SVC_REAP, SVC_COUNT };
static const struct {
    const char *name;
    void (*poll)(uint32_t now_ms);
    void (*wait)(wake_t *w);
    int on_change, tells;
} service[SVC_COUNT] = {
    [SVC_APPLY]  = { "apply",   apply_poll,    apply_wait,       0, 0 },
    [SVC_SAT]    = { "saturn",  satlink_poll,  satlink_wait,     0, 0 },
    [SVC_BBS]    = { "bbs",     bbslink_poll,  bbslink_wait,     0, SVC_MENU },
    [SVC_MENU]   = { "menu",    termsvc_poll,  termsvc_wait,     0, SVC_BBS },
    [SVC_FXO]    = { "fxo",     dialsvc_poll,  dialsvc_wait,     0, 0 },
    [SVC_SERIAL] = { "serial",  sersvc_poll,   sersvc_wait,      0, SVC_CALLS },
    [SVC_BACK]   = { "callback", back_poll,    callback_wait,    0, SVC_CALLS },
    [SVC_BAP]    = { "bap",     second_poll,   bap_wait,         0, SVC_CALLS },
    [SVC_CALLS]  = { "calls",   calls_poll,    callsvc_wait,     0, SVC_BACK },
    [SVC_TIME]   = { "time",    time_poll,     actsvc_wait,      0, 0 },
    [SVC_L2TP]   = { "l2tp",    l2tp_poll,     l2tp_wait,        0, 0 },
    [SVC_DNS]    = { "dns",     dnsrelay_poll, dnsrelay_wait,    0, 0 },
    [SVC_RADIUS] = { "radius",  radsvc_poll,   radsvc_wait,      0, 0 },
    [SVC_RA]     = { "ra",      ra_poll,       ra6_wait,         0, SVC_CLAT },
    [SVC_CLAT]   = { "clat",    clat_poll,     clat_wait,        0, 0 },
    [SVC_UPDATE] = { "update",  update_poll,   update_wait,      0, 0 },
    [SVC_NET]    = { "net",     netsvc_poll,   netsvc_wait,      0, 0 },
    [SVC_TUN]    = { "tun",     tun_poll,      tun_wait,         0, 0 },
    [SVC_MEMORY] = { "memory",  memory_poll,   memory_wait,      1, 0 },
    [SVC_ROWS]   = { "rows",    rows_poll,     faxsvc_step_wait, 0, 0 },
    [SVC_FAX]    = { "fax",     fax_poll,      fax_wait,         1, 0 },
    [SVC_BAND]   = { "filter",  band_poll,     band_wait,        0, 0 },
    [SVC_DIAG]   = { "upload",  diag_poll,     diag_wait,        0, 0 },
    [SVC_FW]     = { "flash",   fw_poll,       fw_wait,          0, 0 },
    [SVC_ADDR]   = { "address", addr_poll,     addr_wait,        0, SVC_NTP },
    [SVC_NTP]    = { "ntp",     ntpsvc_poll,   ntpsvc_wait,      0, 0 },
    [SVC_WEB]    = { "web",     web_poll,      web_wait,         0, SVC_MARKS },
    [SVC_MARKS]  = { "marks",   marks_poll,    marks_wait,       0, 0 },
    [SVC_REAP]   = { "reap",    reap_poll,     reap_wait,        0, 0 },
};
static wake_t   wake[SVC_COUNT];
static uint8_t  ready[SVC_COUNT];       /* a descriptor of it is ready, or it is to be called anyway */
static unsigned runs[SVC_COUNT];
static int      any_ready, next_timed, fds_changed = 1;
static uint32_t next_due;               /* the earliest of all, with next_timed */

/* the poll set: the lines, the calls' network devices, then the services' descriptors */
static struct pollfd pfd[PORTS + 1 + PORTS + SVC_COUNT * WAKE_FDS];
static uint8_t       pfd_of[PORTS + 1 + PORTS + SVC_COUNT * WAKE_FDS];     /* a service, or SVC_COUNT and the port */

/* ran: 0 when only the answer is asked for again; a time once given is kept
 * then, or one counted from now would move away with every question */
static void ask(int i, int ran)
{
    wake_t was = wake[i];
    wake_t *w = &wake[i];
    int k;
    w->now = loop_ms; w->timed = 0; w->n = 0;
    service[i].wait(w);
    if (!ran && w->timed && was.timed) wake_at(w, was.due);
    if (w->n != was.n) fds_changed = 1;
    for (k = 0; k < w->n && !fds_changed; k++) if (w->fd[k].fd != was.fd[k].fd || w->fd[k].events != was.fd[k].events) fds_changed = 1;
}

/* once per block, after the lines */
static void services(void)
{
    int i;
    if (loop_changed) {
        loop_changed = 0;
        for (i = 0; i < SVC_COUNT; i++) {
            if (service[i].on_change) ready[i] = 1;
            ask(i, 0);
        }
    } else if (!any_ready && !(next_timed && (int32_t)(loop_ms - next_due) >= 0)) return;
    any_ready = 0;
    for (i = 0; i < SVC_COUNT; i++) {
        if (!ready[i] && !(wake[i].timed && (int32_t)(loop_ms - wake[i].due) >= 0)) continue;
        if (ready[i]) fds_changed = 1;  /* its descriptors are back in the set */
        ready[i] = 0;
        service[i].poll(loop_ms);
        runs[i]++;
        ask(i, 1);
        if (service[i].tells) ask(service[i].tells, 0);
    }
    ask(SVC_APPLY, 0);
    ask(SVC_REAP, 0);
    ask(SVC_MARKS, 0);
    ask(SVC_SERIAL, 0);     /* the address (SVC_ADDR) is news for it too */
    next_timed = 0;
    for (i = 0; i < SVC_COUNT; i++) {
        if (!wake[i].timed) continue;
        if (!next_timed || (int32_t)(wake[i].due - next_due) < 0) next_due = wake[i].due;
        next_timed = 1;
    }
}

/* what is no line, behind the first n of the set; the number in all */
static int poll_set(int n)
{
    int i, k;
    for (i = 0; i < n_ports; i++) {
        if (tun_watch[i] < 0) continue;
        pfd[n].fd = tun_watch[i]; pfd[n].events = POLLIN; pfd[n].revents = 0;
        pfd_of[n++] = (uint8_t)(SVC_COUNT + i);
    }
    for (i = 0; i < SVC_COUNT; i++)
        for (k = 0; k < wake[i].n && !ready[i]; k++, n++) {
            pfd[n].fd = wake[i].fd[k].fd; pfd[n].events = wake[i].fd[k].events; pfd[n].revents = 0;
            pfd_of[n] = (uint8_t)i;
        }
    fds_changed = 0;
    return n;
}
/* What poll() found, from entry n on. A service is called, and a network
 * device read, once in a block: until then the descriptor stays out of the
 * set. */
static void poll_found(int n, int end)
{
    for (; n < end; n++) {
        if (!pfd[n].revents) continue;
        if (pfd_of[n] >= SVC_COUNT) {
            tun_busy[pfd_of[n] - SVC_COUNT] = 1; tun_watch[pfd_of[n] - SVC_COUNT] = -1; fds_changed = 1;
            continue;
        }
        ready[pfd_of[n]] = 1; any_ready = fds_changed = 1;
    }
}

/* What the services see of a port, in one number: they are asked again when
 * it changes. */
static uint64_t port_state(const srv_t *s)
{
    uint32_t addr;
    char number[PPP_CB_NUMBER_MAX + 1];
    unsigned delay_s;
    int online, kind = srv_link(s, &addr, &online);
    uint64_t v = (uint64_t)s->status.calls_total << 32;
    v |= (uint64_t)((unsigned)s->tel.state & 15u) | (uint64_t)((unsigned)kind & 31u) << 4 | (uint64_t)((unsigned)s->cfg.service & 15u) << 9;
    v |= (uint64_t)((unsigned)s->lent & 15u) << 13 | (uint64_t)!!online << 17 | (uint64_t)!!s->in_call << 18 | (uint64_t)!!s->have_next << 19;
    v |= (uint64_t)!!srv_ip_up(s) << 20 | (uint64_t)!!srv_protoweb(s) << 21 | (uint64_t)!!srv_webtv(s) << 22 | (uint64_t)!!s->tel.hold_answer << 23;
    v |= (uint64_t)(s->fax && s->fax->running) << 24 | (uint64_t)!!s->dc_remote << 25;
    v |= (uint64_t)!!srv_wants_far(s) << 26 | (uint64_t)(s->in_call && ppp_callback(&s->dce.ppp, number, &delay_s)) << 27;
    v |= (uint64_t)(s->in_call && s->dce.ppp.phase == PPP_PHASE_NETWORK) << 28;
    return v;
}

/* kill -USR1: how often each service was called since the last time */
static void log_runs(void)
{
    char b[400] = "";
    int i;
    for (i = 0; i < SVC_COUNT; i++) {
        size_t n = strlen(b);
        if (runs[i]) snprintf(b + n, sizeof b - n, " %s %u", service[i].name, runs[i]);
        runs[i] = 0;
    }
    logf_(CFG_LOG_INFO, "services called:%s", b[0] ? b : " none");
}

/* ---- lines that wait, and the loop's clock ----
 *
 * A line on hook with nothing to do is put to sleep (line_sleep): it gives
 * no blocks until it is picked up. While a line gives blocks, one such line
 * (clock_line) counts the time, 10 ms each. With none, the time is the
 * kernel's, looked at when poll() returns. */
static int line_law[PORTS] = { 0, 0 }, line_wide[PORTS] = { -1, -1 };   /* as the line driver was told */
#define SLEEP_AFTER_MS 1000u            /* idle for so long */
#define SLEEP_WAKE_MS  10000            /* a signal between the look at `stop` and poll() waits so long at most */
static line_t   line[PORTS];
static int      asleep[PORTS], clock_line;
static uint32_t idle_since[PORTS];      /* awake: idle since then */
static uint32_t skipped_to[PORTS];      /* asleep: the server knows the time up to here */
static struct timespec clock_was;       /* no line awake: the kernel's time at loop_ms */
static uint32_t services_ms;            /* no line awake: when the services ran last */

/* The pages have settings for ringing only where a line can ring: the driver
 * lets the port ring, or says so with its blocks. */
static void ring_pages(void)
{
    int p, ring = 0, standby = 0, hz = 0;
    for (p = 0; p < n_ports; p++) {
        ring |= !ring_err[p] || (line[p].state & LINE_CAN_RING);
        standby |= !standby_err[p];
        hz |= !ring_err[p];
    }
    settings_set_ringing(ring, standby, hz);
}

/* that the line may ring, at what frequency, and its voltage on hook: after
 * the start and after each saving, which also lets a line ring again that had a fault */
static void line_volts(int p)
{
    const int standby = S[p].cfg.standby_voltage, hz = S[p].cfg.ring_25hz ? 25 : 20;
    const int news = standby != standby_v[p] || hz != ring_hz[p];
    const int r = line_set_ring(p, hz), s = line_set_standby_v(p, standby);
    volts_told[p] = 1; standby_v[p] = standby; ring_hz[p] = hz;
    ring_err[p] = r; standby_err[p] = s; ring_pages();
    if (!news || (r == ENOENT && s == ENOENT)) return;
    if (s) logf_(CFG_LOG_WARN, "port %d: standby voltage: %s", p + 1, strerror(s));
    if (r == EOPNOTSUPP) logf_(CFG_LOG_INFO, "port %d: does not ring: its line chip is not one the driver rings with", p + 1);
    else if (r) logf_(CFG_LOG_WARN, "port %d: ringing: %s", p + 1, strerror(r));
    else logf_(CFG_LOG_INFO, "port %d: can ring at %d Hz, standby voltage %d V", p + 1, hz, standby);
}

/* the law, the receive band and the voltages of the settings in force (the port's own,
 * taken on hook), told to the line driver when they change */
static void line_settings(int p)
{
    if (S[p].tel.state != TEL_ONHOOK) return;
    if (line_law[p] != (S[p].cfg.law == CFG_LAW_ALAW)) {
        line_law[p] = S[p].cfg.law == CFG_LAW_ALAW;
        (void)line_set_law(&line[p], line_law[p]);
    }
    if (line_wide[p] != (CFG_ON(&S[p].cfg, CFG_OPT_WIDE_BAND) ? 1 : 0)) {
        line_wide[p] = CFG_ON(&S[p].cfg, CFG_OPT_WIDE_BAND) ? 1 : 0;
        (void)line_set_wideband(&line[p], line_wide[p]);
    }
    if (!volts_told[p] && !S[p].have_next && !line[p].on) line_volts(p);       /* not while it rings */
}

static int any_awake(void)
{
    int p;
    for (p = 0; p < n_ports; p++) if (!asleep[p]) return 1;
    return 0;
}

/* with no line awake: loop_ms brought up to now, whole milliseconds */
static void clock_catch_up(void)
{
    struct timespec t;
    int64_t us;
    clock_gettime(CLOCK_MONOTONIC, &t);
    us = (int64_t)(t.tv_sec - clock_was.tv_sec) * 1000000 + (t.tv_nsec - clock_was.tv_nsec) / 1000;
    if (us < 1000) return;
    loop_ms += (uint32_t)(us / 1000);
    clock_was = t;
    clock_was.tv_nsec -= (long)(us % 1000) * 1000;
    if (clock_was.tv_nsec < 0) { clock_was.tv_nsec += 1000000000L; clock_was.tv_sec--; }
}

/* how long poll() may wait, ms */
static int wait_ms(void)
{
    int32_t d = SLEEP_WAKE_MS, slot;
    if (any_awake()) return 1000;
    if (loop_changed || any_ready) d = 0;
    else if (next_timed && (int32_t)(next_due - loop_ms) < d) d = (int32_t)(next_due - loop_ms);
    /* the services run once in 10 ms at most, also without a line's blocks */
    slot = (int32_t)(services_ms + WAKE_BLOCK_MS - loop_ms);
    if (d < slot) d = slot;
    return d > 0 ? (int)d : 0;
}

static void woken(int p)
{
    asleep[p] = 0;
    srv_skipped(&S[p], loop_ms - skipped_to[p]);
    idle_since[p] = loop_ms;
}

/* A line awake, after its block; light: its phone light is on. */
static void maybe_sleep(int p, int light)
{
    int q, had;
    if (!line[p].sleeps || light || !srv_idle(&S[p])) { idle_since[p] = loop_ms; return; }
    if (loop_ms - idle_since[p] < SLEEP_AFTER_MS) return;
    idle_since[p] = loop_ms;                    /* refused: again after as long */
    if (line_sleep(&line[p])) return;
    had = clock_line;
    asleep[p] = 1; skipped_to[p] = loop_ms;
    if (had != p) return;
    for (q = 0; q < n_ports; q++) if (!asleep[q]) { clock_line = q; return; }
    clock_gettime(CLOCK_MONOTONIC, &clock_was);
    services_ms = loop_ms;
}

int main(int argc, char **argv)
{
    static cfg_t view;
    const char *line_spec[PORTS] = { NULL, NULL };
    char err[CFG_ERR_MAX];
    uint8_t rx[LINE_BLOCK], tx[LINE_BLOCK];
    int16_t lin[LINE_BLOCK]; int is_lin = 0, blk_lin[PORTS] = { 0, 0 }, cap_lin = 0, max_tx_code = 0;
    const char *rx_formats = "";        /* -R */
    uint32_t seed = 0, calls_seen[PORTS] = { 0, 0 };
    int opt, print_net = 0, r, waited, offhook = 0, i, p, tick, n_poll = 0, fxo_used = 0, echo_delay = -1, originate = 0;
    struct sigaction sa;
    const char *cap_path = NULL; int cap_fd = -1, cap_port = 0; long cap_n = 0;
    const char *fxo_path = NULL; int n_fds;      /* -x: the dial-out modem; the lines in the poll set */
    uint64_t port_was[PORTS] = { 0, 0 };
    /* Each phone light uses sysfs or the OBi line helper. */
    unsigned led_phase[PORTS] = { 0 };
    int led_socket[PORTS] = { 0 };
    const char *led_prefix = "/sys/class/leds/ht802:phone"; int led_fd[PORTS] = { -1, -1 }, led_on[PORTS] = { -1, -1 };

    /* the start-up recording's TLS client is this same file under
     * another name (capup.h): run as that, it is only that */
    if (argc > 0 && argv[0]) {
        const char *b = strrchr(argv[0], '/');
        if (strcmp(b ? b + 1 : argv[0], DIAGSVC_CAPUP_NAME) == 0) return capup_main(argc, argv);
    }
    /* the modules whose tables start with descriptors of -1, set here
     * rather than by initialisers that would put them in the image's
     * data: before the options, which already reach two of them */
    clat_init();
    satlink_init();
    bbslink_init();
    /* tests: the loop's millisecond clock may start anywhere, so that its
     * wrap at 2^32 can be crossed in a test run */
    { const char *c0 = getenv("V90D_CLOCK0"); if (c0) loop_ms = (uint32_t)strtoul(c0, NULL, 0); }
    while ((opt = getopt(argc, argv, "c:l:d:i:t:vpow:W:L:A:N:R:P:D:G:E:O:V:M:S:XB:b:J:T:u:U:Y:F:f:K:z:Z:Q:x:j:g")) != -1) {
        switch (opt) {
        case 'c': cfg_path = optarg; break;
        case 'l': if (n_ports >= PORTS) usage(); line_spec[n_ports++] = optarg; break;
        case 'd': echo_delay = atoi(optarg); if (echo_delay < 0 || echo_delay > 1900) usage(); break;
        case 'i': lan_if = optarg; break;
        case 't': {
            size_t n = strlen(optarg);
            if (n == 0 || n >= sizeof tun_name[0] - 1) usage();
            strcpy(tun_name[0], optarg); strcpy(tun_name[1], optarg);
            /* the second port's device: the next digit, or a 1 appended */
            if (optarg[n - 1] >= '0' && optarg[n - 1] < '9') tun_name[1][n - 1]++;
            else { tun_name[1][n] = '1'; tun_name[1][n + 1] = '\0'; }
            break;
        }
        case 'v': force_debug = 1; log_level = CFG_LOG_DEBUG; break;
        case 'p': print_net = 1; break;
        case 'o': originate = 1; break;   /* bench: the box calls (srv_set_originate) */
        case 'L': led_prefix = optarg; break;
        case 'N': fw_tool = optarg; break;      /* the flash tool behind the Firmware page */
        case 'O': netsvc_set_vpnprog(optarg); break;  /* the OpenVPN program; "" = none */
        case 'M': satlink_set_match(optarg); break;   /* run instead of wget for a match query: CMD action game ip port */
        case 'X': satlink_set_any(1); break;          /* accept any matchmaking opponent address (testing only) */
        case 'S': {                              /* the STUN server as A.B.C.D[:port] (the test gives a stand-in) */
            unsigned q0, q1, q2, q3, pp = SATURN_STUN_PORT;
            if (sscanf(optarg, "%u.%u.%u.%u:%u", &q0, &q1, &q2, &q3, &pp) >= 4 && q0 < 256 && q1 < 256 && q2 < 256 && q3 < 256) {
                satlink_set_stun(q0 << 24 | q1 << 16 | q2 << 8 | q3, (uint16_t)pp);
            }
            break; }
        case 'B': bbslink_set_builtin(optarg); break; /* the bbs list in the image */
        case 'b': bbslink_set_fetch(optarg); break;   /* the command that prints the bbs list; "" = never fetch */
        case 'J': bbslink_set_live(optarg); break;    /* where a fetched bbs list is kept */
        case 'F': bbslink_svc_set_builtin(optarg); break; /* the list of services' numbers in the image */
        case 'f': bbslink_svc_set_fetch(optarg); break;   /* the command that prints it; "" = never fetch */
        case 'K': bbslink_svc_set_live(optarg); break;    /* where a fetched one is kept */
        case 'z': bbslink_info_set_fetch(optarg); break;  /* the command that prints the board details; "" = never fetch */
        case 'Z': bbslink_info_set_live(optarg); break;   /* where fetched ones are kept */
        case 'T': bbslink_set_prog(optarg); break;    /* run instead of nc to reach a board: PROG HOST PORT */
        case 'u': update_set_cmd(optarg); break;      /* the command that prints the latest release version; "" = never check */
        case 'U': fw_update_cmd = optarg; break;      /* run as CMD VERSION to install an update (instead of fwupdate.sh) */
        case 'Y': update_set_state(optarg); break;    /* where the available-update result is kept */
        case 'V': netsvc_set_vpnpath(optarg); break;  /* where the VPN profile is kept */
        case 'E': netsvc_set_lease(optarg); break;    /* prints the console's address on the network (instead of udhcpc) */
        case 'G': netsvc_set_dcnow(optarg); break;    /* run instead of wget for the Dreamcast Now report: PROG URL BODY */
        case 'Q': netsvc_set_webtv(optarg); break;     /* WebTV Redialed's address, no lookup; "" = its stand-in */
        case 'D': netsvc_set_dclist(optarg); break;   /* the command that fetches the console address list; "" = none */
        case 'A': netsvc_set_arch(optarg); break;     /* the archive gateway program; "" = do not start one */
        case 'R': rx_formats = optarg; if (strlen(optarg) > PORTS || strspn(optarg, "lc") != strlen(optarg)) usage(); break;
        case 'P': max_tx_code = atoi(optarg); if (max_tx_code < 1 || max_tx_code > 31) usage(); break;
        case 'w': cap_path = optarg; break;
        case 'W': cap_path = optarg; cap_port = 1; break;    /* the same for port 2 */   /* bring-up: record port 1's line while off hook */
        case 'x': fxo_path = optarg; break;          /* the FXO line of the dial-out modem (dialsvc.h) */
        case 'j': dialsvc_capture(optarg); break;    /* bring-up: record the dial-out modem's next call */
        case 'g': dialsvc_invert(1); break;          /* the FXO line's polarity is reversed */
        default: usage();
        }
    }
    r = cfg_load(&live, cfg_path, err, sizeof err);
    if (r == CFG_ERR) { fprintf(stderr, "v90d: %s\n", err); return 1; }
    if (print_net) {
        char a[16], b[16], g[16], d1[16], d2[16];
        printf("LAN_MODE=%s\nLAN_ADDRESS=%s\nLAN_NETMASK=%s\n", live.lan_dhcp ? "dhcp" : "static",
               ip_str(live.lan_addr, a), ip_str(live.lan_netmask, b));
        /* empty = none */
        printf("LAN_GATEWAY=%s\nLAN_DNS1=%s\nLAN_DNS2=%s\n", live.lan_gateway ? ip_str(live.lan_gateway, g) : "",
               live.dns[0] ? ip_str(live.dns[0], d1) : "", live.dns[1] ? ip_str(live.dns[1], d2) : "");
        printf("LAN_IPV6=%s\n", live.ipv6 ? "on" : "off");
        return 0;
    }
    if (!n_ports) usage();
    if (!force_debug) log_level = live.log_level;
    if (r == CFG_DEFAULTS) logf_(CFG_LOG_WARN, "%s not found: running on the defaults", cfg_path);
    if (live.old_encryption)
        logf_(CFG_LOG_WARN, "%s: encryption = on is set aside: a client that does not ask for encryption"
              " is served without it, unless [ppp] mppe = required", cfg_path);

    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term; sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = on_usr1; sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = SIG_IGN; sigaction(SIGPIPE, &sa, NULL);

    i = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (i >= 0) { if (read(i, &seed, sizeof seed) != (ssize_t)sizeof seed) seed = 0; close(i); }
    if (!seed) seed = (uint32_t)time(NULL) ^ ((uint32_t)getpid() << 16);

    ppplog_init(ppplog_spare);
    for (p = 0; p < n_ports; p++) {
        if (line_open(&line[p], line_spec[p]) < 0) { logf_(CFG_LOG_ERROR, "line %s: %s", line_spec[p], strerror(errno)); return 1; }
        cfg_for_port(&live, p, &view);
        line_law[p] = view.law == CFG_LAW_ALAW;
        if (line_set_law(&line[p], line_law[p]) < 0) logf_(CFG_LOG_WARN, "line %s: cannot set the law: %s", line_spec[p], strerror(errno));
        srv_init(&S[p], &view, seed + 0x9E3779B9u * (uint32_t)p, ip_to_kernel, &S[p]);
        srv_set_raw(&S[p], raw_from_modem);
        srv_set_svc_lookup(&S[p], bbslink_svc_known);
        srv_set_protoweb(&S[p], netsvc_has_arch());
        feed_entropy(p);
        srv_set_echo_delay(&S[p], echo_delay);
        srv_set_max_tx_code(&S[p], max_tx_code);
        srv_set_originate(&S[p], originate);
        srv_set_ppp_trace(&S[p], ppp_trace_log);
        srv_set_heavy_slot(&S[p], &heavy_inflight);   /* one heavy call (x2 or K56flex) at a time across the ports */
        srv_set_mtu_fn(&S[p], call_mtu, &S[p]);
        radsvc_attach(&S[p], p);                     /* [radius]: each login to the server first */
        if ((size_t)p < strlen(rx_formats)) {
            if (line_set_linear(&line[p], rx_formats[p] == 'l') < 0)
                logf_(CFG_LOG_WARN, "line %s: cannot set the receive format: %s", line_spec[p], strerror(errno));
        } else if (line[p].dev && line_set_linear(&line[p], 1) < 0) {
            /* a driver from before the linear format: companded it stays */
            logf_(CFG_LOG_INFO, "line %s: no linear receive (%s), staying companded", line_spec[p], strerror(errno));
        }
        line_wide[p] = CFG_ON(&view, CFG_OPT_WIDE_BAND) ? 1 : 0;
        if (line_set_wideband(&line[p], line_wide[p]) < 0)
            logf_(CFG_LOG_WARN, "line %s: cannot set the receive filter: %s", line_spec[p], strerror(errno));
        pfd[p].fd = line[p].fd; pfd[p].events = POLLIN;
        logf_(CFG_LOG_INFO, "port %d ready on line %s; number \"%s\"", p + 1, line_spec[p], view.line_number[0] ? view.line_number : "any");
    }
    n_fds = n_ports;
    if (fxo_path) {
        /* the dial-out modem: the calling side's modulations at the
         * configuration's level; the FXO line is mu-law into linear */
        dce_cfg_t dc;
        dce_cfg_default(&dc);
        dc.modulations = V90M_MOD_V92 | V90M_MOD_V90 | V90M_MOD_V34 | V90M_MOD_V32BIS | V90M_MOD_V22 | V90M_MOD_V21;   /* AT+MS chooses within these */
        dc.tx_level = srv_level_rms(live.tx_level);
        dc.rx_linear = 1;
        if (dialsvc_open(fxo_path, &dc) == 0) {
            pfd[n_fds].fd = dialsvc_fd(); pfd[n_fds].events = POLLIN; n_fds++;
            dialsvc_apply(&live);
            settings_set_fxo(1);        /* its page, Modem (FXO) */
        }
    }
    if (n_ports > 1) {
        uint8_t m[6];
        srv_set_pair(&S[0], &S[1], if_mac(lan_if, m) == 0 ? m : NULL, swap_ports);
    }
    sersvc_init();
    sersvc_apply(&live);
    {
        srv_t *port[PORTS];
        for (p = 0; p < PORTS; p++) port[p] = &S[p];
        callsvc_init(port, n_ports);
        callsvc_on_log(call_log);
        callsvc_apply(&live);
        callback_init(port, n_ports);
        callback_on_log(call_log);
        callback_apply();
        bap_init(port, n_ports);
        bap_on_log(call_log);
    }
    netsvc_apply();
    httpd_init(&H, &live, &S[0].status);
    if (n_ports > 1) httpd_status2(&H, &S[1].status);
    if (dialsvc_fd() >= 0) httpd_status_fxo(&H, dialsvc_status());
    read_model();
    httpd_on_save(&H, on_save, NULL);
    httpd_on_vpn(&H, netsvc_on_vpn, NULL);
    httpd_on_bbs(&H, bbslink_rows, NULL);
    httpd_on_diag(&H, diag_fill, NULL);
    {
        const srv_t *port[PORTS];
        for (p = 0; p < PORTS; p++) port[p] = &S[p];
        ppppage_init(port, n_ports);
        httpd_on_ppp(&H, ppppage_render, NULL);
        status_ppp_logs(ppplog_kept);
        status_callbacks(back_of);
    }
    { const char *sd = getenv("V90D_SPEC_DIR"); if (sd && sd[0]) spec_dir = sd; }
    callspec_clear(spec_dir);           /* the numbers begin again at 1 */
    httpd_spec_dir(&H, spec_dir);
    { char r[48]; settings_set_vpn(netsvc_vpn_remote(r, sizeof r) ? r : NULL); }
    {   /* this box's name at Dreamcast Now, for its profile there (read and
         * saved by wget children: dcnowsvc.h) */
        static const httpd_dcnow_t dn = { dcnowsvc_start, dcnowsvc_poll, NULL };
        uint8_t m[6]; char box[65];
        if (if_mac(lan_if, m) == 0) { dcnow_box(m, box); settings_set_dcnow(box); }
        httpd_on_dcnow(&H, &dn);
    }
    httpd_on_fax(&H, &faxsvc_http);
    settings_set_fax(faxsvc_list);
    httpd_on_dial(&H, dial_form, NULL);
    settings_set_calling(callsvc_html);
    status_faxes(faxsvc_kept);
    status_time(ntpsvc_item);
    httpd_on_ntp(&H, ntpsvc_text);
    {
        static const httpd_fw_t fw = { V90D_VERSION " (built " __DATE__ ")", fw_text, fw_take, fw_install, NULL };
        httpd_on_firmware(&H, &fw);
    }
    update_config(live.update_check, V90D_VERSION);
    bbslink_svc_want(live.svc_netstalgia);
    termsvc_want(menu_wanted(&live));
    relay_want(&live);
    settings_set_svc_rows(bbslink_svc_rows);
    settings_set_numbers(bbslink_numbers);
    {
        static const dialmark_from_t marks_from = { bbslink_svc_number, bbslink_svc_gen, clock_is_set };
        clock_look();
        dialmark_init(S, n_ports, &marks_from);
        settings_set_marks(dialmark_row, marks_page);
    }
    radsvc_set_nas(if_address(lan_if));
    radsvc_apply(&live);
    zone_set(live.time_zone);
    ntpsvc_apply(&live);
    H.recording = rec_request;
    H.full_audio = full_audio;

    /* The line gives us 10 ms blocks and wants each answered in time; a late
     * one costs the caller's modem its training. So: ahead of everything
     * else on the box, and never waiting for a page. */
    {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp); sp.sched_priority = 50;
        if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0) logf_(CFG_LOG_WARN, "no real-time priority: %s", strerror(errno));
        if (mlockall(MCL_CURRENT | MCL_FUTURE) < 0) logf_(CFG_LOG_WARN, "cannot lock the memory: %s", strerror(errno));
    }

    for (p = 0; p < n_ports; p++) {
        char path[300];
        if (!strcmp(led_prefix, "seq") && !strncmp(line_spec[p], "seq:", 4)) {
            led_socket[p] = 1;
            continue;
        }
        snprintf(path, sizeof path, "%s%d/brightness", led_prefix, p + 1);
        led_fd[p] = open(path, O_WRONLY | O_CLOEXEC);       /* no such light: nothing is shown */
    }

    for (p = 0; p < n_ports; p++) idle_since[p] = loop_ms;
    loop_changed = 1;
    while (!stop) {
        if (tell_runs) { tell_runs = 0; log_runs(); }
        /* the next block of either line, or work for a service */
        if (fds_changed) n_poll = poll_set(n_fds);
        waited = !any_awake();
        r = poll(pfd, (nfds_t)n_poll, wait_ms());
        if (waited) clock_catch_up();
        if (r < 0) { if (errno == EINTR) continue; logf_(CFG_LOG_ERROR, "poll: %s", strerror(errno)); break; }
        if (r == 0 && !waited) continue;
        poll_found(n_fds, n_poll);
        tick = 0;
        if (n_fds > n_ports && (pfd[n_ports].revents & (POLLIN | POLLHUP | POLLERR))) {
            dialsvc_block();
            if (dialsvc_fd() < 0) { n_fds = n_ports; fds_changed = 1; }     /* the line is gone */
            if (dialsvc_in_use() != fxo_used) { fxo_used = dialsvc_in_use(); loop_changed = 1; }
        }
        for (p = 0; p < n_ports && !stop; p++) {
            if (!(pfd[p].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            r = line_read2(&line[p], rx, lin, &is_lin, &offhook);
            if (r == 0) { logf_(CFG_LOG_INFO, "line closed"); stop = 1; break; }
            if (r < 0) { logf_(CFG_LOG_ERROR, "line: %s", strerror(errno)); stop = 1; break; }
            if (asleep[p]) {
                if (!any_awake()) clock_line = p;
                woken(p);
            }
            if (callsvc_line(p, !!(line[p].state & LINE_CAN_RING), !!(line[p].state & LINE_FAULT))) { ring_pages(); loop_changed = 1; }
            if (is_lin != blk_lin[p]) {
                blk_lin[p] = is_lin;
                srv_set_rx_linear(&S[p], is_lin);      /* from the next call on */
                logf_(CFG_LOG_INFO, "port %d: the line now gives %s samples", p + 1, is_lin ? "16-bit linear" : "companded (G.711)");
            }
            if (offhook && S[p].tel.state == TEL_ONHOOK) {
                time_t t = time(NULL);                 /* the call's; from here it runs on the samples */
                if (t > 1600000000) srv_set_clock(&S[p], (uint32_t)t);
            }
            if (is_lin) srv_run_lin(&S[p], offhook, lin, tx, LINE_BLOCK);
            else for (i = 0; i < LINE_BLOCK; i++) tx[i] = srv_tick(&S[p], offhook, rx[i]);
            if (line_ring(&line[p], srv_line(&S[p]), offhook) < 0) logf_(CFG_LOG_WARN, "port %d: the line driver took no ringing command: %s", p + 1, strerror(errno));
            log_stops(p);
            log_decisions(p);
            log_b1u(p);
            log_connect(p);
            if (p == cap_port && cap_path) {
                /* 80 codewords heard, then the 80 sent in answer, per block; 8 MB at most */
                if (offhook && cap_fd < 0 && cap_n == 0) {
                    cap_fd = open(cap_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
                    cap_lin = is_lin;                   /* a recording is of one kind */
                    if (cap_fd >= 0 && cap_lin && write(cap_fd, "V90DLIN1", 8) < 0) cap_n = 50000;
                }
                if (cap_fd >= 0 && offhook && cap_n < 50000 && is_lin != cap_lin) cap_n = 50000;
                if (cap_fd >= 0 && offhook && cap_n < 50000) {
                    uint8_t heard[2 * LINE_BLOCK]; size_t hn = LINE_BLOCK;
                    if (!is_lin) memcpy(heard, rx, LINE_BLOCK);
                    else for (hn = 0; hn < 2 * LINE_BLOCK; hn += 2) { heard[hn] = (uint8_t)((uint16_t)lin[hn / 2] & 255); heard[hn + 1] = (uint8_t)((uint16_t)lin[hn / 2] >> 8); }
                    if (write(cap_fd, heard, hn) < 0 || write(cap_fd, tx, LINE_BLOCK) < 0) cap_n = 50000;
                    cap_n++;
                }
                if (!offhook && cap_fd >= 0) { close(cap_fd); cap_fd = -1; }
                if (!offhook && cap_n && access(cap_path, F_OK) != 0) cap_n = 0;   /* file taken away: record the next call */
            }
            if (line_write(&line[p], tx) < 0) { logf_(CFG_LOG_ERROR, "line: %s", strerror(errno)); stop = 1; break; }
            if (led_fd[p] >= 0 || led_socket[p]) {
                int on = phone_light(&S[p], offhook, &led_phase[p]);
                if (on != led_on[p]) {
                    const char *value = on ? "1\n" : "0\n";
                    /* Audio goes first. Retry a busy socket on the next block. */
                    if (led_socket[p]) {
                        if (send(line[p].fd, value, 1, MSG_DONTWAIT | MSG_NOSIGNAL) == 1) led_on[p] = on;
                    } else if (pwrite(led_fd[p], value, 2, 0) == 2) led_on[p] = on;
                    else { close(led_fd[p]); led_fd[p] = -1; }
                }
            }
            /* packets for the caller; one that does not fit yet is kept */
            if (S[p].tel.state == TEL_ONHOOK) { pending_n[p] = 0; tun_busy[p] = 1; }
            else if (tun_fd[p] >= 0) {
                tun_flush(tun_fd[p]);               /* (the rest of a frame to the kernel, the PPP way) */
                for (i = 0; i < 16 && tun_busy[p]; i++) {
                    if (pending_n[p] <= 0) pending_n[p] = tun_read(tun_fd[p], pending[p], sizeof pending[p]);
                    if (pending_n[p] <= 0) { tun_busy[p] = 0; break; }
                    r = srv_send_ip(&S[p], pending[p], (size_t)pending_n[p]);
                    if (r == PPP_ERR_FULL) break;
                    pending_n[p] = 0;               /* sent, or nobody to send it to */
                }
            }
            i = tun_busy[p] ? -1 : tun_fd[p];
            if (tun_watch[p] != i) { tun_watch[p] = i; fds_changed = 1; }
            if (S[p].status.calls_total != calls_seen[p]) { calls_seen[p] = S[p].status.calls_total; ppppage_ended(p); log_last_call(p); feed_entropy(p); store_spec(p); rec_save(p, loop_ms); }
            line_settings(p);
            if (S[p].tel.state != TEL_ONHOOK || (port_was[p] & 15u) != TEL_ONHOOK || S[p].have_next) {
                uint64_t now = port_state(&S[p]);
                if (now != port_was[p]) { port_was[p] = now; loop_changed = 1; }
            }
            if (p == clock_line) { loop_ms += WAKE_BLOCK_MS; tick = 1; }
            if (!(cap_path && p == cap_port)) maybe_sleep(p, led_on[p] == 1);
        }
        for (p = 0; p < n_ports; p++) {
            if (!asleep[p]) continue;
            if (loop_ms - skipped_to[p] >= 1000) { srv_skipped(&S[p], loop_ms - skipped_to[p]); skipped_to[p] = loop_ms; }
        }
        if (!any_awake() && loop_ms - services_ms >= WAKE_BLOCK_MS) { services_ms = loop_ms; tick = 1; }
        if (tick && !stop) services();
        /* what the services left for a line that sleeps: settings, for which
         * the driver wakes it, or work */
        for (p = 0; p < n_ports; p++) {
            if (!asleep[p]) continue;
            line_settings(p);
            if (!srv_idle(&S[p]) && line_wake(&line[p]) < 0) { logf_(CFG_LOG_ERROR, "line: %s", strerror(errno)); stop = 1; }
        }
    }

    httpd_close(&H);
    dialsvc_stop();
    sersvc_stop();
    radsvc_stop();
    l2tp_stop();
    diagsvc_stop();
    faxsvc_stop();
    netsvc_stop();
    bbslink_stop();
    update_stop();
    ntpsvc_stop();
    for (p = 0; p < n_ports; p++) {
        if (led_fd[p] >= 0) {
            if (led_on[p] == 1 && pwrite(led_fd[p], "0\n", 2, 0) < 0) { }
            close(led_fd[p]);
        }
        line_close(&line[p]);
    }
    logf_(CFG_LOG_INFO, "stopped");
    return 0;
}
