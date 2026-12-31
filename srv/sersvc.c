/* The phone ports as modems on a serial port (sersvc.h). Ours; written for
 * this project. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE                 /* MAP_ANONYMOUS, MAP_POPULATE */
#endif
#include <sys/mman.h>
#include <unistd.h>
#include "daemon.h"
#include "sersvc.h"
#include "comhost.h"

#define OUTQ 8192       /* to the computer: over a second of the fastest call */
#define SPARE_KIB 4096  /* no memory is reserved for faxes with less than this available */
#define RETRY_MS 30000

static struct {
    comport_t tcp;
    comhost_t h;
    dialout_t modem;
    uint8_t   q[OUTQ];
    cfg_net_t allow[CFG_NETS_MAX];      /* [line] serial_allow */
    uint32_t  from_s;                   /* the box's up time when the computer came */
    int       ask;                      /* the allowed IPs are to be checked */
    int       have_kept;                /* the modem has had a computer: kept is &W's */
    void      *mem;                     /* for a fax call: class2_memory() octets while the TCP port is on, or NULL */
    faxcall_t *fax;                     /* it, from +FCLASS=2.0 to the end of the call */
    int        retry;                   /* there was no memory: asked for again at retry_ms */
    uint32_t   retry_ms;
    int        waits;                   /* the TCP port to open when all lines are on hook, or 0 */
    int        told;                    /* the log says so */
} P[PORTS];
static const char *const NAME[PORTS] = { "port 1 as a serial port", "port 2 as a serial port" };

/* ctx: the port's comhost_t */
static srv_t *srv_of(void *ctx) { return &S[ctx == &P[0].h ? 0 : 1]; }
static int answer(void *ctx)
{
    srv_t *s = srv_of(ctx);
    dialout_t *m = &P[s - S].modem;
    srv_host_fax(s, m->fax.run ? class2_begin(m) : NULL, m->fax.v[C2_AA]);
    return srv_host_answer(s, dialout_narrow, m);
}
static void hangup(void *ctx) { srv_host_hangup(srv_of(ctx)); }
static size_t to_line(void *ctx, const uint8_t *oct, size_t n) { return srv_send_raw(srv_of(ctx), oct, n); }

/* octets that surely fit into the computer's queue with each of them doubled;
 * the rest of the queue is for the lines of text after them */
static size_t room(void *ctx)
{
    const comhost_t *h = ctx;
    size_t n = h->cap - h->n;
    return n > 1024 ? (n - 1024) / 2 : 0;
}

static void *memory(void *ctx, int take)
{
    int k = (int)(srv_of(ctx) - S), i;
    char say[400];
    if (take) return P[k].fax = P[k].mem;
    srv_host_fax(&S[k], NULL, 0);
    for (i = 0; i < 2 && P[k].fax->last.state == FAX_KEPT; i++) {
        faxlog_line(&P[k].fax->last, i, say, sizeof say);
        if (say[0]) logf_(CFG_LOG_INFO, "%s: %s", NAME[k], say);
    }
    P[k].fax->last.state = FAX_FREE;        /* told: the next +FCLASS=2.0 may end without a call */
    P[k].fax = NULL;
    return NULL;
}

static void set_port(int k, int port)
{
    P[k].waits = P[k].told = 0;
    P[k].ask = 1;
    comport_allow(&P[k].tcp, P[k].allow, NAME[k]);
    if (comport_set(&P[k].tcp, port, NAME[k])) comhost_drop(&P[k].h, "the settings changed");
}

void sersvc_reserve(unsigned long (*available)(void))
{
    size_t n = class2_memory();
    int k;
    for (k = 0; k < n_ports; k++) {
        void *p = MAP_FAILED;
        if (!P[k].tcp.port && !P[k].waits) {
            if (P[k].mem && !P[k].fax) { (void)munmap(P[k].mem, n); P[k].mem = NULL; }
            P[k].retry = 0;
            continue;
        }
        if (P[k].mem || (P[k].retry && (int32_t)(loop_ms - P[k].retry_ms) < 0)) continue;
        if (available() >= SPARE_KIB) p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);
        if (p != MAP_FAILED) P[k].mem = p;
        else {
            P[k].retry = 1; P[k].retry_ms = loop_ms + RETRY_MS;
            logf_(CFG_LOG_WARN, "%s: not enough free memory, AT+FCLASS=2.0 is an error", NAME[k]);
        }
        if (P[k].waits) set_port(k, P[k].waits);
    }
}

void sersvc_waits(void)
{
    int k;
    for (k = 0; k < n_ports; k++) {
        if (!P[k].waits || P[k].told) continue;
        P[k].told = 1;
        logf_(CFG_LOG_INFO, "%s: TCP port %d starts when the lines are free", NAME[k], P[k].waits);
    }
}

void sersvc_reserve_wait(wake_t *w)
{
    int k;
    for (k = 0; k < n_ports; k++) if (P[k].tcp.port && !P[k].mem && P[k].retry) wake_at(w, P[k].retry_ms);
}

void sersvc_init(void)
{
    int k;
    for (k = 0; k < PORTS; k++) {
        P[k].tcp.fd = -1;
        comhost_init(&P[k].h, &P[k].modem, NAME[k], P[k].q, OUTQ);
    }
}

void sersvc_apply(const cfg_t *c)
{
    int k;
    for (k = 0; k < n_ports; k++) {
        int port = k ? c->port2.serial_port : c->serial_port;
        P[k].ask = 1;
        memcpy(P[k].allow, k ? c->port2.serial_allow : c->serial_allow, sizeof P[k].allow);
        if (!port) P[k].retry = 0;
        if (!port || P[k].tcp.port || P[k].mem) set_port(k, port);
        else if (port != P[k].waits) { P[k].waits = port; P[k].told = 0; }
    }
}

void sersvc_address(void)
{
    int k;
    for (k = 0; k < n_ports; k++) P[k].ask = 1;
}

void sersvc_from_modem(void *ctx, const uint8_t *oct, size_t n)
{
    dialout_rx(&P[(srv_t *)ctx - S].modem, oct, n);
}

/* what the status page tells */
static void show(int k)
{
    static const uint8_t mode[] = { 0, 0, 0, 1, 2, 3, 4, 5 };   /* DIALOUT_* to st_serial_t.mode */
    st_serial_t *s = &S[k].status.serial;
    const comhost_t *h = &P[k].h;
    s->state = P[k].waits ? ST_SER_WAITING : !P[k].tcp.port ? ST_SER_OFF : h->fd >= 0 ? ST_SER_CONNECTED : P[k].tcp.fd >= 0 ? ST_SER_LISTENING : ST_SER_CLOSED;
    s->tcp_port = P[k].waits ? P[k].waits : P[k].tcp.port; s->host = h->peer;
    memcpy(s->allow, P[k].allow, sizeof s->allow);
    s->since_s = S[k].status.uptime_s - P[k].from_s;
    s->baud = h->t.baud; s->data_bits = h->t.datasize; s->parity = h->t.parity; s->stop = h->t.stopsize;
    s->dtr = h->t.dtr; s->rts = h->t.rts;
    s->dcd = dialout_dcd(&P[k].modem); s->ri = srv_host(&S[k]) == SRV_HOST_CALLING;
    s->mode = mode[P[k].modem.state];
    s->from_host = h->from_host; s->to_host = h->to_host;
}

void sersvc_wait(wake_t *w)
{
    int k;
    for (k = 0; k < n_ports; k++) {
        const comhost_t *h = &P[k].h;
        int idle = P[k].modem.state == DIALOUT_IDLE;
        /* a call keeps its computer, and a new list waits for its end */
        if (P[k].ask && (idle || !P[k].tcp.port)) wake_in(w, 0);
        comport_wait(&P[k].tcp, w);
        if (S[k].host_there != (h->fd >= 0)) wake_in(w, 0);
        if (!idle || (h->fd >= 0 && S[k].tel.state != TEL_ONHOOK)) wake_in(w, WAKE_BLOCK_MS);
        /* the modem counts the pause after the last RING in blocks; the Status
         * page has the seconds since the computer connected */
        else if (h->fd >= 0) wake_in(w, P[k].modem.rings ? WAKE_BLOCK_MS : 1000);
        comhost_wait(h, w);
    }
}

void sersvc_poll(uint32_t now_ms)
{
    static const dialout_line_t line = { answer, hangup, to_line, memory, room };
    int k, fd;
    for (k = 0; k < n_ports; k++) {
        comhost_t *h = &P[k].h;
        /* the list or the box's address has changed; a computer keeps the call
         * it has, and is looked at after it */
        if (P[k].ask && P[k].tcp.port) comport_allow(&P[k].tcp, P[k].allow, NAME[k]);
        if (!P[k].tcp.port || P[k].modem.state == DIALOUT_IDLE) {
            if (P[k].ask && h->fd >= 0 && !comhost_allows(P[k].allow, h->peer)) comhost_drop(h, "its IP is no longer allowed");
            P[k].ask = 0;
        }
        if ((fd = comport_accept(&P[k].tcp, now_ms, NAME[k])) >= 0) {
            /* each computer finds the modem as &W left it, or as after AT&F */
            if (h->fd < 0 && P[k].modem.state == DIALOUT_IDLE) {
                dialout_set_t kept = P[k].modem.kept;
                dialout_init_port(&P[k].modem, &line, &S[k].dce, comhost_out, NULL, h);
                if (P[k].have_kept) dialout_restore(&P[k].modem, &kept);
                P[k].have_kept = 1;
            }
            if (h->fd < 0) P[k].from_s = S[k].status.uptime_s;
            comhost_take(h, fd, 0, P[k].allow);
        }
        if (h->fd < 0 && P[k].modem.state == DIALOUT_IDLE) { srv_set_host(&S[k], 0); show(k); continue; }
        srv_set_host(&S[k], h->fd >= 0);
        dialout_block(&P[k].modem, srv_host_ringing(&S[k]) ? DIALOUT_LINE_RINGING : 0, srv_host(&S[k]) == SRV_HOST_UP);
        comhost_poll(h);
        show(k);
    }
}

void sersvc_stop(void)
{
    int k;
    for (k = 0; k < n_ports; k++) {
        if (P[k].h.fd >= 0) close(P[k].h.fd);
        P[k].h.fd = -1;
        comport_close(&P[k].tcp);
    }
}
