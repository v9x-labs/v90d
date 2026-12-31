/* authentication, as the authenticator: PAP (RFC 1334), CHAP-MD5
 * (RFC 1994), MS-CHAP v1 (RFC 2433) and v2 (RFC 2759), SPAP, and the
 * hand-off of a login to check_cb. */
#include <string.h>
#include "ppp_int.h"

/* ---------------------------------------------------------------- */
/* authentication (we are the authenticator) */

static const char msg_ok[] = "Welcome";
static const char msg_bad[] = "Authentication failed";

static int lookup_secret(ppp_t *p, const uint8_t *user, size_t ulen,
                         uint8_t *secret, size_t max)
{
    size_t i;

    if (p->cfg.secret_cb) {
        int n = p->cfg.secret_cb(p->cfg.ctx, user, ulen, secret, max);
        return (n < 0 || (size_t)n > max) ? -1 : n;
    }
    for (i = 0; i < p->cfg.n_users; i++) {
        const ppp_user_t *u = &p->cfg.users[i];
        size_t sl;

        if (strlen(u->name) != ulen || memcmp(u->name, user, ulen) != 0)
            continue;
        sl = strlen(u->secret);
        if (sl > max)
            return -1;
        memcpy(secret, u->secret, sl);
        return (int)sl;
    }
    return -1;
}

/* compare without an early exit, so timing does not tell how many leading
 * octets matched */
static int same_bytes(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t diff = 0;

    while (n--)
        diff |= (uint8_t)(*a++ ^ *b++);
    return diff == 0;
}

static void chap_send_challenge(ppp_t *p)
{
    uint8_t v[17];
    const char *name = p->cfg.hostname;

    /* MS-CHAP v1's challenge is 8 octets (RFC 2433 section 5), the others' 16 */
    size_t cl = p->auth_proto == PPP_AUTH_MSCHAPV1 ? 8 : 16;

    v[0] = (uint8_t)cl;
    memcpy(v + 1, p->challenge, cl);
    tx_cp(p, PPP_PROTO_CHAP, CHAP_CHALLENGE, p->auth_id, v, 1 + cl,
          (const uint8_t *)name, strlen(name));
}

void auth_start(ppp_t *p)
{
    p->auth_timer = p->lcp.restart_ms;
    p->auth_tries = 1;
    if (is_chap(p->auth_proto)) {
        /* RFC 1994 4.1: a new identifier and an unpredictable value for
         * every new challenge (the 16-octet MS-CHAPv2 authenticator
         * challenge is sent the same way) */
        p->auth_id++;
        nonce(p, p->challenge, 16);
        chap_send_challenge(p);
    }
    /* PAP, SPAP: the peer speaks first (RFC 1334 2.2); we only wait */
}

void auth_tick(ppp_t *p, uint32_t ms)
{
    /* a login being checked elsewhere: the peer has answered, so no more
     * challenges, and the owner's check has a time of its own */
    if (p->phase != PPP_PHASE_AUTHENTICATE || p->auth_done || p->login_wait)
        return;
    while (ms >= p->auth_timer) {
        ms -= p->auth_timer;
        p->auth_timer = p->lcp.restart_ms;
        if (p->auth_tries >= p->lcp.max_configure) {
            request_close(p, p->spap_fails ? PPP_END_AUTH_FAILED : PPP_END_AUTH_TIMEOUT);
            return;
        }
        p->auth_tries++;
        if (is_chap(p->auth_proto))
            chap_send_challenge(p);   /* retransmission: same id and value */
    }
    p->auth_timer -= ms;
}

static void auth_reply(ppp_t *p, uint8_t id)
{
    const char *msg = p->auth_ok ? msg_ok : msg_bad;
    size_t ml = strlen(msg);

    if (p->auth_proto == PPP_AUTH_MSCHAPV2) {
        /* RFC 2759 section 5: Success carries "S=<auth response> M=<text>",
         * Failure "E=<error> R=<retry> V=<version>". We do not offer a retry. */
        if (p->auth_ok) {
            uint8_t m[42 + 10];
            memcpy(m, p->mschap2_resp, 42);
            memcpy(m + 42, " M=Welcome", 10);
            tx_cp(p, PPP_PROTO_CHAP, CHAP_SUCCESS, id, m, sizeof m, NULL, 0);
        } else {
            /* RFC 2759 section 6: "E=691 R=0 C=<32 hex> V=3 M=<text>". C is
             * the challenge for a retry; we allow none (R=0) but send a fresh
             * one, as the format has it, for clients that parse it. */
            static const char hx[] = "0123456789ABCDEF";
            char e[] = "E=691 R=0 C=00000000000000000000000000000000 V=3 M=Authentication failed";
            uint8_t c[16];
            int i;
            nonce(p, c, sizeof c);
            for (i = 0; i < 16; i++) {
                e[12 + 2 * i] = hx[c[i] >> 4];
                e[13 + 2 * i] = hx[c[i] & 15];
            }
            tx_cp(p, PPP_PROTO_CHAP, CHAP_FAILURE, id, (const uint8_t *)e, sizeof e - 1, NULL, 0);
        }
    } else if (p->auth_proto == PPP_AUTH_MSCHAPV1) {
        /* RFC 2433 section 5: Success carries any text; Failure
         * "E=<error> R=<retry>" (no retry offered) */
        static const char e[] = "E=691 R=0";
        if (p->auth_ok)
            tx_cp(p, PPP_PROTO_CHAP, CHAP_SUCCESS, id, (const uint8_t *)msg, ml, NULL, 0);
        else
            tx_cp(p, PPP_PROTO_CHAP, CHAP_FAILURE, id, (const uint8_t *)e, sizeof e - 1, NULL, 0);
    } else if (p->auth_proto == PPP_AUTH_CHAP) {
        tx_cp(p, PPP_PROTO_CHAP, p->auth_ok ? CHAP_SUCCESS : CHAP_FAILURE, id,
              (const uint8_t *)msg, ml, NULL, 0);
    } else if (p->auth_proto == PPP_AUTH_SPAP) {
        /* two octets follow the header: nothing with an Ack, the reason with
         * a Nak, 0 = wrong name or password */
        static const uint8_t none[2];
        tx_cp(p, PPP_PROTO_SPAP, p->auth_ok ? SPAP_ACK : SPAP_NAK, id, none, sizeof none, NULL, 0);
    } else {
        uint8_t l = (uint8_t)ml;
        tx_cp(p, PPP_PROTO_PAP, p->auth_ok ? PAP_ACK : PAP_NAK, id,
              &l, 1, (const uint8_t *)msg, ml);
    }
}

static void auth_finish(ppp_t *p, uint8_t id, int ok, int via,
                        const uint8_t *user, size_t ulen)
{
    size_t i;

    p->auth_done = 1;
    p->auth_ok = (uint8_t)(ok != 0);
    p->cnt.auth_via = (uint8_t)via;
    p->cnt.auth_result = ok ? 1 : 2;
    if (ok)
        p->cnt.auth_why = PPP_AUTH_WHY_NONE;
    auth_reply(p, id);
    /* the name it gave, for the log: on a failure only one that is a user
     * of ours (a name that is not may be a password in the wrong field) */
    if (!ok && p->cnt.auth_why == PPP_AUTH_WHY_USER)
        ulen = 0;
    if (ulen > PPP_NAME_MAX)
        ulen = PPP_NAME_MAX;
    if (user != p->login_user)
        memcpy(p->login_user, user, ulen);
    p->login_ulen = (uint8_t)ulen;
    for (i = 0; i < ulen; i++)       /* keep the name printable for logs */
        p->peer_name[i] = (user[i] >= 0x20 && user[i] < 0x7f) ? (char)user[i] : '?';
    p->peer_name[ulen] = 0;
    if (!ok && p->auth_proto == PPP_AUTH_SPAP && ++p->spap_fails < SPAP_TRIES) {
        /* the client asks its user again and sends a new request on this link */
        p->auth_done = 0;
        p->auth_tries = p->lcp.max_configure;
        p->auth_timer = SPAP_WAIT_MS;
        return;
    }
    if (!ok) {
        /* RFC 1334 2.2.1 / RFC 1994 4.2: after a failure, end the link */
        request_close(p, PPP_END_AUTH_FAILED);
        return;
    }
    network_start(p);
}

/* validate the common header; returns the data length or -1 */
static int cp_header(const uint8_t *pkt, size_t n)
{
    size_t len;

    if (n < 4)
        return -1;
    len = ((size_t)pkt[2] << 8) | pkt[3];
    if (len < 4 || len > n)
        return -1;
    return (int)(len - 4);
}

/* the user table's verdict on a PAP or SPAP login (or pap_cb's) */
static int pap_local(ppp_t *p, const uint8_t *user, size_t ul, const uint8_t *pass, size_t pl)
{
    uint8_t secret[PPP_SECRET_MAX];
    int sl, ok;

    if (p->cfg.pap_cb)
        return p->cfg.pap_cb(p->cfg.ctx, user, ul, pass, pl) != 0;
    sl = lookup_secret(p, user, ul, secret, sizeof secret);
    ok = sl >= 0 && (size_t)sl == pl && same_bytes(secret, pass, pl);
    p->cnt.auth_why = (uint8_t)(sl < 0 ? PPP_AUTH_WHY_USER : PPP_AUTH_WHY_SECRET);
    ppp_wipe(secret, sizeof secret);
    return ok;
}

/* the user table's verdict on a CHAP login of the method in force: the
 * Value d[0..vs) and the name *puser[0..*pul), which becomes the name the
 * hashes took (MS-CHAP's without a domain). On success the MS-CHAP answer
 * and MPPE keys are made ready. */
static int chap_local(ppp_t *p, const uint8_t *d, size_t vs, const uint8_t **puser, size_t *pul)
{
    const uint8_t *user = *puser;
    size_t ul = *pul;
    uint8_t secret[PPP_SECRET_MAX], want[24];
    int sl, ok = 0;

    sl = lookup_secret(p, user, ul, secret, sizeof secret);
    if (p->auth_proto == PPP_AUTH_MSCHAPV2) {
        /* RFC 2759 8.2: the challenge hash takes the user name without a
         * domain in front ("WORKGROUP\alice": alice), which is what Windows
         * sends when told to include its logon domain; the user is looked up
         * by that name too when the whole one is not a user of ours. */
        size_t k = ul;
        while (k > 0 && user[k - 1] != '\\') k--;
        if (k > 0) {
            if (sl < 0) sl = lookup_secret(p, user + k, ul - k, secret, sizeof secret);
            user += k; ul -= k;
        }
        /* RFC 2759: the 49-octet value is PeerChallenge[16], Reserved[8],
         * NT-Response[24], Flags[1]. Our challenge is the authenticator
         * challenge. Match the NT-Response, then build the authenticator
         * response and derive the MPPE master keys. */
        if (vs == 49) {
            const uint8_t *peer = d, *ntr = d + 24;
            /* an unknown user is hashed too (with an empty secret), so the
             * answer takes as long whether the name exists or not */
            ppp_mschap2_nt_response(p->challenge, peer, user, ul, secret, sl >= 0 ? (size_t)sl : 0, want);
            ok = sl >= 0 && same_bytes(want, ntr, 24);
            if (ok) {
                ppp_mschap2_auth_response(secret, (size_t)sl, ntr, peer, p->challenge,
                                          user, ul, p->mschap2_resp);
                ppp_mppe_master_keys(secret, (size_t)sl, ntr, 16, p->mppe_send, p->mppe_recv);
                /* RFC 3079 3.3: the short keys are the first 8 octets */
                memcpy(p->mppe_short_send, p->mppe_send, 8);
                memcpy(p->mppe_short_recv, p->mppe_recv, 8);
                p->mppe_have = 1;
                p->mppe_v1 = 0;
            }
        }
    } else if (p->auth_proto == PPP_AUTH_MSCHAPV1) {
        /* RFC 2433 section 5: the 49-octet value is LM-Response[24],
         * NT-Response[24], Flags[1]. Only the NT response (flag 1) is
         * taken: the LM one alone (flag 0) proves only the password
         * upper-cased and cut to 14 octets. The keys (RFC 3079 section 2)
         * are the same both ways: 16 octets from the NT hash's hash and the
         * challenge, 8 for the short ones from the LAN Manager hash (which
         * has no challenge in it: Microsoft's design, and all Windows 98
         * does for 40/56-bit MPPE). */
        size_t k = ul;
        while (k > 0 && user[k - 1] != '\\') k--;
        if (k > 0) {
            if (sl < 0) sl = lookup_secret(p, user + k, ul - k, secret, sizeof secret);
            user += k; ul -= k;
        }
        if (vs == 49) {
            const uint8_t *ntr = d + 24;
            int use_nt = d[48] & 1;
            uint8_t h[16];
            int nt_ok, lm_ok, lm_accept = 0;
            ppp_nt_password_hash(secret, sl >= 0 ? (size_t)sl : 0, h);
            ppp_mschap1_response(p->challenge, h, want);
            nt_ok = same_bytes(want, ntr, 24);
            ok = sl >= 0 && use_nt && nt_ok;
            if (!ok && sl >= 0) {
                /* why, for the log: the LAN Manager answer, which ignores
                 * letter case, tells a wrong password from one in the
                 * wrong case, and a refused LM-only answer from a wrong one */
                ppp_lm_password_hash(secret, (size_t)sl, h);
                ppp_mschap1_response(p->challenge, h, want);
                lm_ok = same_bytes(want, d, 24);
                if (lm_ok && !use_nt && p->cfg.mschap1_lm_ok) {
                    /* Windows 95 Dial-Up Networking sends the LM response
                     * only. Opt-in (cfg.mschap1_lm_ok): accept it on the
                     * right password. No NT hash is proven, so no MPPE keys
                     * are made (the mppe block below is skipped); a link that
                     * requires encryption still ends for want of them. */
                    lm_accept = 1;
                    p->cnt.auth_lm = 1;
                } else {
                    p->cnt.auth_why = (uint8_t)(!lm_ok ? PPP_AUTH_WHY_SECRET
                                                : use_nt ? PPP_AUTH_WHY_CASE : PPP_AUTH_WHY_LM_ONLY);
                }
            }
            ppp_wipe(h, sizeof h);
            if (ok) {
                ppp_mschap1_mppe_start(secret, (size_t)sl, p->challenge, 16, p->mppe_send);
                memcpy(p->mppe_recv, p->mppe_send, 16);
                ppp_mschap1_mppe_start(secret, (size_t)sl, p->challenge, 8, h);
                memcpy(p->mppe_short_send, h, 8);
                memcpy(p->mppe_short_recv, h, 8);
                ppp_wipe(h, sizeof h);
                p->mppe_have = 1;
                p->mppe_v1 = 1;
            }
            /* set after the mppe block so an LM-only accept carries no keys */
            if (lm_accept) ok = 1;
        }
    } else if (vs == 16) {
        /* RFC 1994 4.1: MD5 over identifier, secret, challenge value (an
         * unknown user with an empty secret, as above) */
        ppp_md5_t m;
        ppp_md5_init(&m);
        ppp_md5_update(&m, &p->auth_id, 1);
        ppp_md5_update(&m, secret, sl >= 0 ? (size_t)sl : 0);
        ppp_md5_update(&m, p->challenge, 16);
        ppp_md5_final(&m, want);
        ok = sl >= 0 && same_bytes(want, d, 16);
    }
    if (!ok && !p->cnt.auth_why)
        p->cnt.auth_why = (uint8_t)(sl < 0 ? PPP_AUTH_WHY_USER
                                    : (p->auth_proto == PPP_AUTH_CHAP ? vs != 16 : vs != 49)
                                    ? PPP_AUTH_WHY_FORMAT : PPP_AUTH_WHY_SECRET);
    ppp_wipe(secret, sizeof secret);
    ppp_wipe(want, sizeof want);
    *puser = user; *pul = ul;
    return ok;
}

/* Hand the login to check_cb. 1: it is waiting for ppp_auth_done now; 0:
 * check it here. A login that check_cb could not be given whole (a name
 * or a password longer than we keep, a CHAP Value of the wrong length) is
 * checked here, where it fails as it always did (so is an MS-CHAP v1
 * answer without the NT response). */
static int login_ask(ppp_t *p, uint8_t id, const uint8_t *user, size_t ul,
                     const uint8_t *val, size_t vl)
{
    ppp_login_t l;

    if (!p->cfg.check_cb || ul > PPP_NAME_MAX || vl > PPP_LOGIN_VAL_MAX)
        return 0;
    if (is_chap(p->auth_proto) && vl != (p->auth_proto == PPP_AUTH_CHAP ? 16u : 49u))
        return 0;
    /* an MS-CHAP v1 answer from the LAN Manager hash alone is refused here
     * (chap_local); it is not put to a server either, which might take it */
    if (p->auth_proto == PPP_AUTH_MSCHAPV1 && !(val[48] & 1))
        return 0;
    if (++p->login_serial == 0)
        p->login_serial = 1;
    memset(&l, 0, sizeof l);
    l.method = p->auth_proto;
    l.serial = p->login_serial;
    l.id = id;
    l.user = user; l.ulen = ul;
    l.value = val; l.vlen = vl;
    if (is_chap(p->auth_proto)) {
        l.challenge = p->challenge;
        l.clen = p->auth_proto == PPP_AUTH_MSCHAPV1 ? 8 : 16;
    }
    if (p->cfg.check_cb(p->cfg.ctx, &l) != PPP_CHECK_PENDING)
        return 0;
    /* kept for the answer, and for the user table should it come to that */
    p->login_wait = 1;
    p->login_id = id;
    p->login_ulen = (uint8_t)ul;
    memcpy(p->login_user, user, ul);
    p->login_vlen = (uint8_t)vl;
    memcpy(p->login_val, val, vl);
    return 1;
}

static void login_forget(ppp_t *p)
{
    p->login_wait = 0;
    ppp_wipe(p->login_val, sizeof p->login_val);
    p->login_vlen = 0;
}

uint32_t ppp_auth_pending(const ppp_t *p)
{
    return p->login_wait ? p->login_serial : 0;
}

void ppp_auth_done(ppp_t *p, uint32_t serial, int verdict, const ppp_login_keys_t *k)
{
    const uint8_t *user = p->login_user;
    size_t ul = p->login_ulen;
    int ok = 0;

    if (!p->login_wait || serial != p->login_serial || p->auth_done ||
        p->phase != PPP_PHASE_AUTHENTICATE)
        return;
    /* MS-CHAPv2's Success must carry the authenticator response, which only
     * the server that knows the password can make: without it the peer
     * would refuse the link, so the accept is no use */
    if (verdict == PPP_LOGIN_ACCEPT && p->auth_proto == PPP_AUTH_MSCHAPV2 && !(k && k->has_resp))
        verdict = PPP_LOGIN_REJECT;
    if (verdict == PPP_LOGIN_ACCEPT) {
        ok = 1;
        if (k) {
            p->login_mppe = k->mppe_required;
            p->login_lens = k->mppe_lens;
        }
        if (is_chap(p->auth_proto) && p->auth_proto != PPP_AUTH_CHAP) {
            /* the name without a domain, as the user table would log it */
            size_t n = ul;
            while (n > 0 && user[n - 1] != '\\') n--;
            user += n; ul -= n;
        }
        if (p->auth_proto == PPP_AUTH_MSCHAPV2) {
            memcpy(p->mschap2_resp, k->auth_resp, 42);
            if (k->has_keys) {
                memcpy(p->mppe_send, k->send, 16);
                memcpy(p->mppe_recv, k->recv, 16);
                memcpy(p->mppe_short_send, k->send, 8);
                memcpy(p->mppe_short_recv, k->recv, 8);
                p->mppe_have = 1;
                p->mppe_v1 = 0;
            }
        } else if (p->auth_proto == PPP_AUTH_MSCHAPV1 && k && k->has_keys) {
            /* RFC 3079 section 2, from the hashes the server sent */
            ppp_mschap1_mppe_start_hh(k->nt_key, p->challenge, p->mppe_send);
            memcpy(p->mppe_recv, p->mppe_send, 16);
            memcpy(p->mppe_short_send, k->lm_key, 8);
            memcpy(p->mppe_short_recv, k->lm_key, 8);
            p->mppe_have = 1;
            p->mppe_v1 = 1;
        }
    } else {
        verdict = verdict == PPP_LOGIN_NO_ANSWER ? PPP_LOGIN_NO_ANSWER : PPP_LOGIN_REJECT;
        if (p->auth_proto == PPP_AUTH_PAP || p->auth_proto == PPP_AUTH_SPAP)
            ok = pap_local(p, user, ul, p->login_val, p->login_vlen);
        else
            ok = chap_local(p, p->login_val, p->login_vlen, &user, &ul);
    }
    login_forget(p);
    auth_finish(p, p->login_id, ok, verdict, user, ul);
    run_pending(p);             /* a refusal ends the link now, as from ppp_input_bytes */
}

void pap_input(ppp_t *p, const uint8_t *pkt, size_t n)
{
    int dl = cp_header(pkt, n);
    const uint8_t *d = pkt + 4, *user, *pass;
    size_t ul, pl;

    if (dl < 0 || pkt[0] != PAP_REQUEST)
        return;
    if (p->auth_done) {
        /* our answer was probably lost: repeat it (RFC 1334 2.2.1) */
        auth_reply(p, pkt[1]);
        return;
    }
    if (p->login_wait) {
        /* the peer repeats itself while the check runs: the answer, when
         * it comes, goes to the latest identifier (RFC 1334 2.2.1 has a
         * new one in each request) */
        p->login_id = pkt[1];
        return;
    }
    if (dl < 1)
        return;
    ul = d[0];
    if ((size_t)dl < 1 + ul + 1)
        return;
    user = d + 1;
    pl = d[1 + ul];
    if ((size_t)dl < 2 + ul + pl)
        return;
    pass = d + 2 + ul;

    if (login_ask(p, pkt[1], user, ul, pass, pl))
        return;
    auth_finish(p, pkt[1], pap_local(p, user, ul, pass, pl), PPP_LOGIN_LOCAL, user, ul);
}

#define SPAP_TEXT 17            /* octets of the hidden password */

/* Recover the password of a request: a key of two octets, sent in clear, then
 * SPAP_TEXT octets, each hidden with one octet of a table of 31 that the key
 * moves along and one of a fixed table. The text is the password and a zero
 * octet, repeated to fill the field. Returns the password's length, or -1
 * when there is no zero or the repetition does not fit. */
static int spap_recover(const uint8_t *v, uint8_t *text)
{
    static const uint8_t a[31] = {
        0x99, 0x40, 0x17, 0x22, 0xda, 0xc9, 0x0a, 0xde, 0x08, 0xa9, 0xa4, 0x4d, 0x9d, 0x07, 0x6a, 0x02,
        0x47, 0x5e, 0x54, 0xde, 0xec, 0xae, 0xfb, 0x29, 0xf6, 0x7d, 0x8d, 0x8c, 0x66, 0xae, 0xba };
    static const uint8_t b[SPAP_TEXT] = {
        0xd2, 0x82, 0xde, 0xb6, 0x29, 0x1d, 0xdf, 0xd5, 0xc5, 0xdd, 0xac, 0xbf, 0x95, 0x97, 0xea, 0x92, 0xf5 };
    unsigned key = get16(v), i;
    int n = -1;

    for (i = 0; i < SPAP_TEXT; i++) {
        text[i] = (uint8_t)(v[2 + i] ^ a[(key + i) % sizeof a] ^ b[i]);
        if (n < 0 ? !text[i] : text[i] != text[i % (unsigned)(n + 1)]) {
            if (n >= 0)
                return -1;
            n = (int)i;
        }
    }
    return n;
}

/* SPAP: the client sends its name and hidden password in one request, with a
 * new identifier and a new key each time, and each request is answered. */
void spap_input(ppp_t *p, const uint8_t *pkt, size_t n)
{
    int dl = cp_header(pkt, n), pl = -1;
    const uint8_t *d = pkt + 4, *user = NULL, *pass = NULL;
    size_t at, len, ul = 0, vl = 0;
    uint8_t text[SPAP_TEXT];

    if (dl < 0)
        return;
    if (pkt[0] == SPAP_NEW_PASS) {
        static const uint8_t none[2];
        tx_cp(p, PPP_PROTO_SPAP, SPAP_NAK, pkt[1], none, sizeof none, NULL, 0);
        return;
    }
    if (pkt[0] != SPAP_REQUEST)
        return;
    if (p->auth_done) {
        auth_reply(p, pkt[1]);
        return;
    }
    if (p->login_wait) {
        p->login_id = pkt[1];   /* the answer goes to the latest request */
        return;
    }
    /* fields of type, length (these two octets counted) and value: 1 the name,
     * 2 the password; the others are not needed */
    for (at = 0; at < (size_t)dl; at += len) {
        len = (size_t)dl - at < 2 ? 0 : d[at + 1];
        if (len < 2 || len > (size_t)dl - at || (d[at] == 1 && user) || (d[at] == 2 && pass))
            break;
        if (d[at] == 1) { user = d + at + 2; ul = len - 2; }
        if (d[at] == 2) { pass = d + at + 2; vl = len - 2; }
    }
    /* an empty password is a field without a value */
    if (at == (size_t)dl && user && ul && ul <= PPP_NAME_MAX && pass)
        pl = !vl ? 0 : vl == 2 + SPAP_TEXT ? spap_recover(pass, text) : -1;
    if (pl < 0) {
        /* the name stays out of the log: an overlong one may hold more */
        p->cnt.auth_why = PPP_AUTH_WHY_FORMAT;
        auth_finish(p, pkt[1], 0, PPP_LOGIN_LOCAL, d, 0);
    } else if (!login_ask(p, pkt[1], user, ul, text, (size_t)pl)) {
        auth_finish(p, pkt[1], pap_local(p, user, ul, text, (size_t)pl), PPP_LOGIN_LOCAL, user, ul);
    }
    ppp_wipe(text, sizeof text);
}

void chap_input(ppp_t *p, const uint8_t *pkt, size_t n)
{
    int dl = cp_header(pkt, n);
    const uint8_t *d = pkt + 4, *user;
    size_t vs, ul;
    int ok;

    if (dl < 0 || pkt[0] != CHAP_RESPONSE)
        return;
    /* RFC 1994 4.1: the Response identifier must be the Challenge's */
    if (pkt[1] != p->auth_id)
        return;
    if (p->auth_done) {
        /* same answer for a repeated Response */
        auth_reply(p, pkt[1]);
        return;
    }
    if (p->login_wait)
        return;             /* a repeat while the check runs: answered once */
    if (dl < 1)
        return;
    vs = d[0];
    if ((size_t)dl < 1 + vs)
        return;
    user = d + 1 + vs;
    ul = (size_t)dl - 1 - vs;

    if (login_ask(p, pkt[1], user, ul, d + 1, vs))
        return;
    ok = chap_local(p, d + 1, vs, &user, &ul);
    auth_finish(p, pkt[1], ok, PPP_LOGIN_LOCAL, user, ul);
}

const char *ppp_auth_why_name(unsigned why)
{
    static const char *const n[] = {
        "", "no such user", "wrong password", "the password in another letter case",
        "a LAN Manager answer alone (refused; the password was right)", "a malformed answer" };
    return why < sizeof n / sizeof n[0] ? n[why] : "?";
}
