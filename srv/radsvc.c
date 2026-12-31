/* The daemon's RADIUS client. See radsvc.h. */
#define _GNU_SOURCE                     /* MAP_ANONYMOUS */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "daemon.h"
#include "ppp_crypto.h"
#include "radius.h"
#include "radsvc.h"

static radius_t R;
static radius_acct_t A;
static int inited, on, acct_used, acct_on, rnd_fd = -1;
static uint32_t nas_ip;
static cfg_t was;                       /* the [radius] in force, for the log */
/* What a port's EAP logins need. It is there while RADIUS is on, and until
 * the last call that began with it is over. */
typedef struct {
    ppp_eap_t ppp;
    uint8_t   state[RADIUS_STATE_MAX]; size_t state_n;     /* for the next request */
    uint8_t   req[RADIUS_EAP_REQ_MAX];                     /* the request in flight */
} eap_port_t;
static eap_port_t *eap_mem;             /* CFG_PORTS of them, NULL = none */
static struct {
    srv_t   *s;
    uint32_t serial;                    /* of the login in flight */
    unsigned method;
    int checking;
    /* the login in force or in flight, and what its accept brought */
    int      remote;                    /* the RADIUS server accepted it */
    uint8_t  user[253]; size_t ulen;    /* the name as the client gave it, or as the accept has it */
    uint8_t  login[PPP_NAME_MAX]; size_t llen;     /* always as the client gave it, for Port-Limit; not for EAP */
    uint8_t  cls[RADIUS_CLASS_MAX]; size_t clen;
    uint32_t interim_s;
    /* the session of the call in progress */
    int      ip_seen;                   /* its IP has been up */
    uint32_t session;                   /* 0 = not accounted */
    char     id[32];                    /* Acct-Session-Id */
    char     multi[32];                 /* Acct-Multi-Session-Id: the first link's session, "" without multilink */
    unsigned links;                     /* Acct-Link-Count */
    uint32_t from_s, next_s;            /* call_s at its start, and when the next interim record is due */
    uint32_t client_ip;
    uint64_t in_octets, out_octets, in_packets, out_packets;    /* the port's totals at its login: no IP passes before it */
    uint32_t link_in, link_out;         /* the octets of this link at its login */
} P[CFG_PORTS];
static uint32_t sessions;               /* sessions begun since the start of the program */
static char boot_id[17];                /* 64 random bits in hexadecimal: sets this run's session names apart */
/* an L2TP secret from RADIUS (Tunnel-Password) is copied whole, NUL and
 * all, into the call's settings (on_answer): the settings' field must hold
 * all that the result's can */
typedef char tunnel_secret_fits[sizeof ((cfg_t *)0)->tunnel_secret >= sizeof ((radius_result_t *)0)->password ? 1 : -1];

static const char *who(int port, char buf[12])
{
    buf[0] = 0;
    if (n_ports > 1) snprintf(buf, 12, "port %u: ", (unsigned)(port + 1) % 10u);
    return buf;
}

static const char *method_name(unsigned m)
{
    return m == PPP_AUTH_PAP ? "PAP" : m == PPP_AUTH_CHAP ? "CHAP"
         : m == PPP_AUTH_MSCHAPV1 ? "MS-CHAP v1" : m == PPP_AUTH_MSCHAPV2 ? "MS-CHAPv2"
         : m == PPP_AUTH_EAP ? "EAP" : "?";
}

/* what becomes of a login that the RADIUS server does not decide: EAP's
 * methods are the server's, and the local list has none */
static const char *without(unsigned m)
{
    return m == PPP_AUTH_EAP ? "the login is refused" : "the local list decides";
}

/* 16 unpredictable octets for a Request Authenticator (RFC 2865 3): from
 * the system's generator, or none, and then the login is not sent */
static int random16(uint8_t out[16])
{
    size_t got = 0;
    if (rnd_fd < 0) rnd_fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    while (rnd_fd >= 0 && got < 16) {
        ssize_t n = read(rnd_fd, out + got, 16 - got);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return got == 16 ? 0 : -1;
}

/* the name the peer gave, quoted and printable, for the log: none when the
 * login failed on a name that is nobody's (it may be a password typed in
 * the wrong field; ppp_auth.c keeps it out of peer_name then) */
static void name_of(const srv_t *s, char out[PPP_NAME_MAX + 4])
{
    ppp_status_t ps;
    ppp_get_status(&s->dce.ppp, &ps);
    if (ps.peer_name[0]) snprintf(out, PPP_NAME_MAX + 4, "\"%s\" ", ps.peer_name);
    else out[0] = 0;
}

/* The verdict, by the service the server gives with an accept. RFC 2865 5.6:
 * a service we do not have is treated as a reject. A login has PPP, Framed
 * (2), or no Service-Type at all; the check of a number before the answer
 * may repeat our Call Check (10). */
static int verdict_of(const radius_result_t *r, int port, int check)
{
    char w[12], t[32];
    if (r->verdict != RADIUS_ACCEPT || r->service == 0 || r->service == 2 || (check && r->service == 10))
        return r->verdict;
    if (r->service < 0) snprintf(t, sizeof t, "an unknown Service-Type");
    else snprintf(t, sizeof t, "Service-Type %d", r->service);
    logf_(CFG_LOG_WARN, "%sRADIUS: an Access-Accept with %s: this server gives Framed (2) only,"
          " so it is taken as a reject", who(port, w), t);
    return RADIUS_REJECT;
}

/* The name Port-Limit counts by: an EAP identity may be anonymous, so there
 * it is the accept's. */
static const uint8_t *limit_name(int port, size_t *n)
{
    int eap = P[port].method == PPP_AUTH_EAP;
    *n = eap ? P[port].ulen : P[port].llen;
    return eap ? P[port].user : P[port].login;
}

/* What an accept says of the call, checked before the login counts: whether
 * this server can give it. A log line says what it cannot. */
static int can_give(const radius_result_t *r, int port)
{
    const srv_t *s = P[port].s;
    char w[12], a[16], b[16];
    uint32_t calls = 1, ours = s->cfg.ppp_peer;
    size_t n, m;
    const uint8_t *name = limit_name(port, &n), *other;
    int i;

    if (r->malformed) {
        /* RFC 2865 section 5 */
        logf_(CFG_LOG_WARN, "%sRADIUS: an Access-Accept with attribute %d of a wrong length: taken as a reject",
              who(port, w), r->malformed);
        return 0;
    }
    for (i = 0; i < CFG_PORTS; i++)
        if (i != port && P[i].s && P[i].s->in_call && P[i].remote && (other = limit_name(i, &m), m == n) &&
            memcmp(other, name, n) == 0) {
            calls++;
            /* a link that joins the user's other line has the address of that connection */
            if (r->has_ports && r->ports > 1 && ppp_same_client(&s->dce.ppp, &P[i].s->dce.ppp)) ours = P[i].s->cfg.ppp_peer;
        }
    /* 255.255.255.255 lets the user choose, 255.255.255.254 the server (RFC 2865 5.8) */
    if (r->has_ip && r->ip < 0xFFFFFFFEu && r->ip != ours) {
        logf_(CFG_LOG_WARN, "%sRADIUS: an Access-Accept with Framed-IP-Address %s: this port's client gets %s,"
              " so it is taken as a reject", who(port, w), ip_str(r->ip, a), ip_str(ours, b));
        return 0;
    }
    if (r->has_ports && calls > r->ports) {
        logf_(CFG_LOG_WARN, "%sRADIUS: this would be call %u of the user, and Port-Limit is %u:"
              " taken as a reject", who(port, w), (unsigned)calls, (unsigned)r->ports);
        return 0;
    }
    return 1;
}

/* the login has been accepted by the RADIUS server: its limits, and what the accounting needs */
static void take_accept(const radius_result_t *r, int port)
{
    char w[12];
    P[port].remote = 1;
    if (r->ulen) { memcpy(P[port].user, r->user, r->ulen); P[port].ulen = r->ulen; }
    memcpy(P[port].cls, r->cls, r->clen); P[port].clen = r->clen;
    P[port].interim_s = r->interim_s;
    if (r->class_lost && acct_on)
        logf_(CFG_LOG_WARN, "%sRADIUS: more than %d octets of Class: the accounting records carry only part of it",
              who(port, w), RADIUS_CLASS_MAX);
    if (!r->session_s && !r->idle_s) return;
    tel_limits(&P[port].s->tel, r->session_s, r->idle_s);
    logf_(CFG_LOG_INFO, "%sRADIUS: limits of this call: session %u s, idle %u s (0: none)", who(port, w),
          (unsigned)r->session_s, (unsigned)r->idle_s);
}

/* the server's verdict (or none) on port owner's login */
static void on_answer(void *ctx, int owner, const radius_result_t *r)
{
    char w[12], name[PPP_NAME_MAX + 4];
    uint32_t serial;
    srv_t *s;
    int verdict, eap;
    ppp_login_keys_t k;
    const char *more = "";
    (void)ctx;
    if (owner >= CFG_PORTS && owner < 2*CFG_PORTS) {
        owner -= CFG_PORTS;
        s = P[owner].s;
        P[owner].checking = 0;
        if (!s || !s->tel.hold_answer || s->tel.state != TEL_CONNECTING) return;
        if (verdict_of(r, owner, 1) != RADIUS_ACCEPT || r->bad_tunnel) s->tel.will_busy = 1;
        else if (r->lns) {
            s->cfg.lns = r->lns;
            if (r->password[0]) memcpy(s->cfg.tunnel_secret, r->password, sizeof r->password);
            s->tunnel_call = 1;
        }
        s->tel.hold_answer = 0;
        logf_(CFG_LOG_INFO, "%sRADIUS call check: %s", who(owner, w),
              s->tel.will_busy ? "busy" : s->tunnel_call ? "L2TP" : "local PPP");
        return;
    }
    if (owner < 0 || owner >= CFG_PORTS || !P[owner].s) return;
    s = P[owner].s;
    serial = P[owner].serial;
    P[owner].serial = 0;
    if (!serial || srv_login_pending(s) != serial) {
        /* the caller went, or logged in again, while the server thought */
        logf_(CFG_LOG_DEBUG, "%sRADIUS: an answer for a login that is over", who(owner, w));
        return;
    }
    verdict = verdict_of(r, owner, 0);
    eap = P[owner].method == PPP_AUTH_EAP;
    if (verdict == RADIUS_CHALLENGE) {
        if (srv_login_challenge(s, serial, r->eap, r->eap_n, r->session_s) == 0) {
            memcpy(eap_mem[owner].state, r->state, r->state_n); eap_mem[owner].state_n = r->state_n;
            return;
        }
        logf_(CFG_LOG_WARN, "%sRADIUS: an Access-Challenge without an EAP request that this client can take:"
              " taken as a reject", who(owner, w));
        verdict = RADIUS_REJECT;
    }
    if (eap && verdict == RADIUS_ACCEPT && r->ulen) {
        memcpy(P[owner].user, r->user, r->ulen); P[owner].ulen = r->ulen;
    }
    if (s->radius_route && verdict == RADIUS_ACCEPT && (r->lns || r->bad_tunnel)) {
        if (r->bad_tunnel) { srv_hangup(s); return; }
        s->cfg.lns = r->lns;
        if (r->password[0]) memcpy(s->cfg.tunnel_secret, r->password, sizeof r->password);
        s->forward_login = 1;
        return;
    }
    if (verdict == RADIUS_ACCEPT && !can_give(r, owner)) verdict = RADIUS_REJECT;
    if (r->no_success)
        logf_(CFG_LOG_WARN, "%sRADIUS: an Access-Accept for MS-CHAPv2 without MS-CHAP2-Success:"
              " taken as a reject (the caller would refuse our answer)", who(owner, w));
    if (verdict == RADIUS_ACCEPT) s->rad_links = r->has_ports && r->ports > 1 ? 2 : 1;
    k = r->keys;
    k.user = r->user; k.ulen = r->ulen;
    /* an accept refused here: its EAP Success is not for the client */
    if (r->verdict == RADIUS_ACCEPT && verdict != RADIUS_ACCEPT) k.eap_code = 0;
    srv_login_done(s, serial, verdict, &k);
    ppp_wipe(&k, sizeof k);
    if (srv_login_how(s) == ST_LOGIN_RADIUS_OK) take_accept(r, owner);
    name_of(s, name);
    if (verdict == RADIUS_ACCEPT) {
        int ms = eap || P[owner].method == PPP_AUTH_MSCHAPV1 || P[owner].method == PPP_AUTH_MSCHAPV2;
        if (r->keys.mppe_required)
            more = r->keys.has_keys ? "; the server requires encryption for this user"
                 : "; the server requires encryption for this user, and this login gives no keys for it: refused";
        else if (ms && !r->keys.has_keys)
            more = "; the server sent no MPPE keys: no encryption for this call";
    }
    logf_(CFG_LOG_INFO, "%slogin %s(%s): %s%s", who(owner, w), name, method_name(P[owner].method),
          status_login_text(srv_login_how(s)), more);
    if (r->verdict == RADIUS_NO_ANSWER)
        logf_(CFG_LOG_WARN, "%sRADIUS: no answer from the server after %d tries", who(owner, w), r->tries);
}

/* ---- accounting ---- */

/* Acct-Terminate-Cause of the call that is over (RFC 2866 5.10) */
static int cause_of(const srv_t *s)
{
    const dce_status_t *d = &s->ds;
    if (s->operator_ended) return RADIUS_CAUSE_ADMIN_RESET;
    switch (s->tel.end) {
    case TEL_END_LIMIT: return RADIUS_CAUSE_SESSION;
    case TEL_END_IDLE:  return RADIUS_CAUSE_IDLE;
    case TEL_END_DROP:  return RADIUS_CAUSE_LOST_CARRIER;
    default: break;
    }
    switch (d->ppp_end) {
    case PPP_END_PEER_TERMINATED: return RADIUS_CAUSE_USER_REQUEST;
    case PPP_END_KEEPALIVE:       return RADIUS_CAUSE_LOST_SERVICE;
    case PPP_END_IPCP_FAILED: case PPP_END_ENCRYPT_REQUIRED: case PPP_END_MPPE_LOST: case PPP_END_NEGOTIATION:
        return RADIUS_CAUSE_UNAVAILABLE;
    default: break;
    }
    if (s->tel.end == TEL_END_CALLER) return RADIUS_CAUSE_LOST_CARRIER;
    switch (d->end_reason) {
    case DCE_END_V42_RELEASED: case DCE_END_CLEARDOWN: return RADIUS_CAUSE_USER_REQUEST;
    case DCE_END_CARRIER_LOST: case DCE_END_RETRAIN_FAILED: return RADIUS_CAUSE_LOST_CARRIER;
    case DCE_END_LOCAL: return RADIUS_CAUSE_NAS_REQUEST;
    default: return RADIUS_CAUSE_PORT_ERROR;
    }
}

static void account(int port, int status, int cause)
{
    const srv_t *s = P[port].s;
    const status_t *st = &s->status;
    radius_record_t q;
    char w[12];

    memset(&q, 0, sizeof q);
    q.status = status; q.cause = cause; q.id = P[port].id;
    q.user = P[port].user; q.ulen = P[port].ulen; q.remote = P[port].remote;
    q.nas_ip = nas_ip; q.nas_port = (unsigned)port + 1u; q.called = s->tel.dialed;
    q.client_ip = P[port].client_ip;
    q.cls = P[port].cls; q.clen = P[port].clen;
    q.time = s->clock;
    q.seconds = s->call_s - P[port].from_s;
    q.in_octets = st->rx_octets - P[port].in_octets; q.out_octets = st->tx_octets - P[port].out_octets;
    if (P[port].multi[0]) {
        /* what this link carried, with its framing */
        ppp_status_t ps;
        ppp_get_status(&s->dce.ppp, &ps);
        q.in_octets = ps.rx_octets - P[port].link_in; q.out_octets = ps.tx_octets - P[port].link_out;
        q.multi = P[port].multi; q.links = P[port].links;
    }
    q.in_packets = st->rx_packets - P[port].in_packets; q.out_packets = st->tx_packets - P[port].out_packets;
    if (radius_acct_send(&A, P[port].session, &q, loop_ms) < 0)
        logf_(CFG_LOG_WARN, "%sRADIUS accounting: the record of session %s cannot be sent", who(port, w), P[port].id);
    else
        logf_(CFG_LOG_DEBUG, "%sRADIUS accounting: %s of session %s", who(port, w),
              status == RADIUS_START ? "start" : status == RADIUS_STOP ? "stop" : "interim record", P[port].id);
}

/* what became of a record */
static void on_record(void *ctx, uint32_t session, int status, int answered, int tries)
{
    (void)ctx;
    if (answered || status == RADIUS_INTERIM) return;
    logf_(CFG_LOG_WARN, "RADIUS accounting: the %s of session %s%08X is lost: %s after %d tries",
          status == RADIUS_START ? "start" : "stop", boot_id, (unsigned)session,
          tries ? "no answer from the server" : "too many records waiting,", tries);
}

static void session_begin(int port)
{
    srv_t *s = P[port].s;
    ppp_status_t ps;
    uint8_t r[16];
    int i;

    /* what the server core says of the IP can be a second old */
    ppp_get_status(&s->dce.ppp, &ps);
    if (!ps.ip_up) return;
    P[port].ip_seen = 1;
    if (!acct_on || s->webtv || srv_login_how(s) == ST_LOGIN_NONE) return;
    if (!boot_id[0]) {
        if (random16(r) < 0) {
            logf_(CFG_LOG_WARN, "RADIUS accounting: no random numbers for a session name: this call is not accounted");
            return;
        }
        for (i = 0; i < 8; i++) snprintf(boot_id + 2 * i, 3, "%02X", r[i]);
    }
    if (!P[port].ulen) {                /* a login that only the local list saw */
        P[port].ulen = strlen(ps.peer_name);
        memcpy(P[port].user, ps.peer_name, P[port].ulen);
    }
    P[port].session = ++sessions;
    snprintf(P[port].id, sizeof P[port].id, "%s%08X", boot_id, (unsigned)P[port].session);
    P[port].from_s = s->call_s;
    P[port].next_s = 0;
    P[port].client_ip = ps.peer_ip;
    P[port].multi[0] = 0;
    if (ps.multilink) {
        if (ps.links > 1 && P[!port].session) {
            memcpy(P[port].multi, P[!port].multi, sizeof P[port].multi);
            P[port].links = ++P[!port].links;
        } else {
            memcpy(P[port].multi, P[port].id, sizeof P[port].multi);
            P[port].links = 1;
        }
    }
    account(port, RADIUS_START, 0);
}

/* the seconds between two interim records, 0 = none. RFC 2869 2.1: an
 * interval set here goes before the accept's; 5.16: at least 60 s */
static uint32_t interim_every(int port)
{
    if (was.radius_acct_every) return (uint32_t)was.radius_acct_every * 60u;
    return P[port].interim_s && P[port].interim_s < 60 ? 60 : P[port].interim_s;
}

static void session_poll(int port)
{
    srv_t *s = P[port].s;
    uint32_t every, t;

    if (!s->in_call) {
        if (P[port].session) account(port, RADIUS_STOP, cause_of(s));
        P[port].session = 0; P[port].ip_seen = 0;
        P[port].remote = 0; P[port].ulen = P[port].llen = P[port].clen = 0;
        return;
    }
    if (!P[port].ip_seen && srv_ip_up(s)) session_begin(port);
    if (!P[port].session) return;
    every = interim_every(port);
    t = s->call_s - P[port].from_s;
    if (!every || t < P[port].next_s + every || radius_acct_waiting(&A, P[port].session)) return;
    P[port].next_s = t;
    account(port, RADIUS_INTERIM, 0);
}

/* when session_poll() has something to do */
static void session_wait(int port, wake_t *w)
{
    const srv_t *s = P[port].s;
    uint32_t every, t;

    if (!s) return;
    if (!s->in_call) {
        if (P[port].session || P[port].ip_seen || P[port].remote || P[port].ulen) wake_in(w, 0);
        return;
    }
    if (!P[port].ip_seen && srv_ip_up(s)) wake_in(w, 0);
    every = interim_every(port);
    /* an interim record waits for the answer to the record before it */
    if (!P[port].session || !every || radius_acct_waiting(&A, P[port].session)) return;
    t = s->call_s - P[port].from_s - P[port].next_s;
    t = t < every ? every - t : 0;
    wake_in(w, (t < 86400u ? t : 86400u) * 1000u);
}

/* a port's PPP hands over a login (srv_login_fn) */
static int on_login(void *ctx, srv_t *s, const ppp_login_t *l)
{
    radius_req_t q;
    uint8_t ra[16];
    char w[12];
    int port = (int)(intptr_t)ctx;
    if (port < 0 || port >= CFG_PORTS) return PPP_CHECK_LOCAL;
    if (l->round == 0) {        /* a login begins; the later rounds are EAP's */
        if (P[port].session) {
            /* the client began its link anew in the same call: whoever logs in now has a session of their own */
            account(port, RADIUS_STOP, RADIUS_CAUSE_USER_REQUEST);
            P[port].session = 0;
            loop_changed = 1;       /* the record's answer is waited for */
        }
        P[port].ip_seen = 0;
        P[port].remote = 0; P[port].clen = 0; P[port].interim_s = 0;
        P[port].method = l->method;
        P[port].llen = l->ulen <= sizeof P[port].login ? l->ulen : 0;
        P[port].ulen = l->method == PPP_AUTH_EAP ? l->ulen : P[port].llen;
        memcpy(P[port].login, l->user, P[port].llen);
        memcpy(P[port].user, l->user, P[port].ulen);
        P[port].in_octets = s->status.rx_octets; P[port].out_octets = s->status.tx_octets;
        P[port].in_packets = s->status.rx_packets; P[port].out_packets = s->status.tx_packets;
        P[port].link_in = s->dce.ppp.rx_octets; P[port].link_out = s->dce.ppp.tx_octets;
        if (eap_mem) eap_mem[port].state_n = 0;
    }
    if (!on) return PPP_CHECK_LOCAL;
    /* what was dialled goes as Called-Station-Id */
    q.login = l; q.nas_ip = nas_ip; q.nas_port = (unsigned)port + 1u; q.called = s->tel.dialed;
    q.state = NULL; q.state_n = 0; q.room = NULL;
    if (l->method == PPP_AUTH_EAP && eap_mem) {
        q.state = eap_mem[port].state; q.state_n = eap_mem[port].state_n; q.room = eap_mem[port].req;
    }
    if (random16(ra) < 0) {
        logf_(CFG_LOG_WARN, "%sRADIUS: no random numbers for the request: %s", who(port, w), without(l->method));
        return PPP_CHECK_LOCAL;
    }
    if (radius_ask(&R, port, &q, ra, loop_ms) < 0) {
        logf_(CFG_LOG_WARN, "%sRADIUS: this %s login cannot be sent (no socket, or too long): %s",
              who(port, w), method_name(l->method), without(l->method));
        return PPP_CHECK_LOCAL;
    }
    loop_changed = 1;           /* its answer is waited for */
    P[port].serial = l->serial;
    if (l->round) logf_(CFG_LOG_DEBUG, "%sRADIUS: EAP packet %u of the login sent", who(port, w), l->round + 1);
    else logf_(CFG_LOG_DEBUG, "%sRADIUS: %s login sent", who(port, w), method_name(l->method));
    return PPP_CHECK_PENDING;
}

static void init_once(void)
{
    if (inited) return;
    inited = 1;
    radius_init(&R, on_answer, NULL);
}

void radsvc_attach(srv_t *s, int port)
{
    init_once();
    if (port < 0 || port >= CFG_PORTS) return;
    P[port].s = s;
    srv_set_login_check(s, on_login, (void *)(intptr_t)port);
    srv_set_eap(s, eap_mem ? &eap_mem[port].ppp : NULL);
}

static int calls(void)
{
    int i, n = 0;
    for (i = 0; i < CFG_PORTS; i++) n += P[i].s && P[i].s->in_call;
    return n;
}

/* Takes the memory for EAP, before any login needs it. */
static void eap_take(void)
{
    int i;
    void *m;
    if (eap_mem) return;
    m = mmap(NULL, CFG_PORTS * sizeof *eap_mem, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (m == MAP_FAILED) {
        logf_(CFG_LOG_WARN, "RADIUS: not enough free memory for EAP logins: they are refused");
        return;
    }
    eap_mem = m;
    for (i = 0; i < CFG_PORTS; i++) if (P[i].s) srv_set_eap(P[i].s, &eap_mem[i].ppp);
}

/* Gives the memory for EAP back once no call is in progress. No request is in
 * flight then: radius_close has ended them. */
static void eap_give_back(void)
{
    int i;
    if (!eap_mem || calls()) return;
    for (i = 0; i < CFG_PORTS; i++) if (P[i].s) srv_set_eap(P[i].s, NULL);
    ppp_wipe(eap_mem, CFG_PORTS * sizeof *eap_mem);
    (void)munmap(eap_mem, CFG_PORTS * sizeof *eap_mem);
    eap_mem = NULL;
}

/* accounting as c has it, RADIUS being on; NULL = off */
static void apply_acct(const cfg_t *c)
{
    char a[16];
    int i, same = acct_on && c && A.addr == c->radius_addr && A.port == c->radius_acct_port &&
                  A.slen == strlen(c->radius_secret) && memcmp(A.secret, c->radius_secret, A.slen) == 0;
    /* the stop of a call that has just ended: before these settings are in force */
    for (i = 0; i < CFG_PORTS; i++) if (P[i].s && acct_on) session_poll(i);
    if (acct_on && !same) radius_acct_flush(&A, loop_ms);
    if (!c || !c->radius_acct) {
        if (acct_on) logf_(CFG_LOG_INFO, "RADIUS accounting off");
        if (acct_used) radius_acct_close(&A);
        for (i = 0; i < CFG_PORTS; i++) P[i].session = 0;
        acct_on = 0;
        return;
    }
    if (!acct_used) radius_acct_init(&A, on_record, NULL);
    acct_used = 1;
    if (radius_acct_set(&A, c->radius_addr, (uint16_t)c->radius_acct_port, (const uint8_t *)c->radius_secret,
                        strlen(c->radius_secret), (uint32_t)c->radius_timeout * 1000u) < 0) {
        logf_(CFG_LOG_WARN, "RADIUS accounting: no socket for %s:%d (%s): calls are not accounted",
              ip_str(c->radius_addr, a), c->radius_acct_port, strerror(errno));
        apply_acct(NULL);
        return;
    }
    if (!same)
        logf_(CFG_LOG_INFO, "RADIUS accounting: each call goes to %s:%d", ip_str(c->radius_addr, a), c->radius_acct_port);
    acct_on = 1;
}

void radsvc_apply(const cfg_t *c)
{
    char a[16];
    int want = c->radius_on && c->radius_addr && c->radius_secret[0];
    int same = want == on && c->radius_addr == was.radius_addr && c->radius_port == was.radius_port
               && strcmp(c->radius_secret, was.radius_secret) == 0
               && c->radius_timeout == was.radius_timeout && c->radius_tries == was.radius_tries
               && c->radius_require_ma == was.radius_require_ma;
    init_once();
    if (!want) {
        if (on) logf_(CFG_LOG_INFO, "RADIUS off: the local list alone decides the logins");
        radius_close(&R);
        apply_acct(NULL);
        on = 0;
        memset(&was, 0, sizeof was);
        return;
    }
    if (radius_set(&R, c->radius_addr, (uint16_t)c->radius_port, (const uint8_t *)c->radius_secret,
                   strlen(c->radius_secret), (uint32_t)c->radius_timeout * 1000u, c->radius_tries,
                   c->radius_require_ma) < 0) {
        logf_(CFG_LOG_WARN, "RADIUS: no socket for %s:%d (%s): the local list decides the logins",
              ip_str(c->radius_addr, a), c->radius_port, strerror(errno));
        apply_acct(NULL);
        on = 0;
        memset(&was, 0, sizeof was);
        return;
    }
    if (!same && !c->radius_require_ma)
        logf_(CFG_LOG_WARN, "RADIUS: answers without a Message-Authenticator are taken (require_message_authenticator"
              " = off): a forged one can let a caller in (BlastRADIUS, CVE-2024-3596)");
    if (!same)
        logf_(CFG_LOG_INFO, "RADIUS: each login goes to %s:%d first (%d s, %d tries); a reject or no"
              " answer leaves it to the local list, but for an EAP login", ip_str(c->radius_addr, a), c->radius_port,
              c->radius_timeout, c->radius_tries);
    on = 1;
    eap_take();
    was = *c;
    apply_acct(c);
}

void radsvc_set_nas(uint32_t lan_addr) { nas_ip = lan_addr; }

static int call_check(int i) { return P[i].s && P[i].s->tel.hold_answer && P[i].s->tel.state == TEL_CONNECTING; }

void radsvc_wait(wake_t *w)
{
    int i;
    for (i = 0; i < CFG_PORTS; i++) {
        if (call_check(i) != P[i].checking) wake_in(w, 0);
        session_wait(i, w);
    }
    if (eap_mem && !on && !calls()) wake_in(w, 0);
    if (inited) radius_wait(&R, w);
    if (acct_on) radius_acct_wait(&A, w);
}

void radsvc_poll(uint32_t now_ms)
{
    int i;
    for (i = 0; i < CFG_PORTS; i++) {
        srv_t *s = P[i].s;
        int owner = CFG_PORTS+i;
        if (!s) continue;
        session_poll(i);
        if (!call_check(i)) {
            if (P[i].checking) radius_cancel(&R, owner);
            P[i].checking = 0;
        } else if (!P[i].checking) {
            uint8_t ra[16];
            ppp_login_t l = {0};
            radius_req_t q = { &l, nas_ip, (unsigned)i+1, s->tel.dialed, NULL, 0, NULL };
            l.method = RADIUS_CALL_CHECK;
            l.user = (const uint8_t *)s->tel.dialed; l.ulen = strlen(s->tel.dialed);
            l.value = (const uint8_t *)"";
            if (!on || !R.require_ma || random16(ra) < 0 || radius_ask(&R, owner, &q, ra, now_ms) < 0) {
                s->tel.hold_answer = 0; s->tel.will_busy = 1;
            } else P[i].checking = 1;
        }
    }
    if (!on) eap_give_back();
    if (inited) radius_poll(&R, now_ms);
    if (acct_on) radius_acct_poll(&A, now_ms);
}

void radsvc_stop(void)
{
    int i;
    if (inited) {
        /* the calls end with the program: their stops go out, and nobody is left to wait for the answers */
        for (i = 0; i < CFG_PORTS; i++) {
            if (P[i].session) account(i, RADIUS_STOP, P[i].s->in_call ? RADIUS_CAUSE_ADMIN_REBOOT : cause_of(P[i].s));
            P[i].session = 0;
        }
        if (acct_on) { radius_acct_flush(&A, loop_ms); radius_acct_close(&A); }
        radius_close(&R);
    }
    boot_id[0] = 0; sessions = 0;
    on = acct_on = 0;
    if (rnd_fd >= 0) close(rnd_fd);
    rnd_fd = -1;
}
