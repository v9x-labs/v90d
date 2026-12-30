/* v90d/cfg - the keys of the configuration file: one row per key that
 * says what it holds, for the loader (config.c: parser, validator and
 * writer) and the settings form (settings.c), which reads the fields that
 * mirror a key by its row. Internal header.
 *
 * A key of the file is a K_ number and a row of cfg_keys[], in config.c.
 * A key of a plain type (a number with its range, one of a list of names,
 * an address, a further switch) is read, checked and written by its row
 * alone; a key of type T_OWN has code of its own in set_own, check_own
 * and cfg_write, and C_OWN on another type means that only its check is
 * its own (check_own). */
#ifndef V90D_CFG_KEY_H
#define V90D_CFG_KEY_H

#include "config.h"

/* The keys, in the order cfg_validate checks them (validate walks the
 * table in runs of it), then the ones it never checks. Port 2's keys come
 * after all of these: the keys of [modem] and [line] again, numbered as
 * port 1's plus K2_OFF, with port 1's rows in cfg_keys[]. */
enum {
    K_LAN, K_ADDRESS, K_NETMASK, K_GATEWAY, K_PPP_LOCAL, K_PPP_PEER, K_PPP_PEER2, K_DNS1, K_DNS2,
    K_NAT, K_DNS_RELAY, K_IPV6, K_WINS1, K_WINS2,               /* [network] */
    K_AUTH, K_LOGINS, K_MRU, K_ECHO, K_MPPE, K_MPPE_BITS, K_DEFLATE, K_MPPC, K_GIVE_DNS, K_VJ, K_FIELDS, K_MSCHAP1LM,
    K_CALLBACK, K_CALLBACK_WAIT, K_CALLBACK_NUMBER, K_MULTILINK,    /* [ppp] */
    /* [modem] and [line]: what each port has of its own */
    K_MODS, K_MAXDOWN, K_MAXUP, K_TXLEVEL, K_V90LEVEL, K_V42, K_V42BIS, K_V92, K_X2, K_K56, K_BELL103, K_BELL212A, K_V23, K_MNP, K_HST, K_V8, K_EXACT, K_V34PRE,
    K_OPT, K_OPT_LAST = K_OPT + CFG_OPT_COUNT - 1,     /* the further switches, CFG_OPT_* */
    K_RINGS, K_LAW,
    K_NUMBER, K_TONES, K_BUSY, K_DROP, K_SESSION, K_IDLE, K_SERVICE, K_DCSERVER, K_DCPORT, K_DCPREFIX, K_DCHOST,
    K_DCNOW, K_DCLAN, K_DCUPNP, K_DCIWANGO, K_SATMATCH,
    K_STANDBYV, K_CADENCE, K_RINGHZ, K_CID, K_DTMFSTART, K_DTMFSTOP, K_CIDDATE, K_CIDCALLED, K_CIDTYPE, K_SERIAL, K_SERALLOW, K_SERNUMS,
    K_LISTEN, K_PORT, K_ADMINPW,                                /* [status] */
    K_LEVEL,                                                    /* [log] */
    K_USER,                                                     /* [ppp] */
    K_SVC_NETSTALGIA, K_SVC_MENU, K_SVC_WTV, K_PROFILE, K_LNS, K_REALM, K_TUNNEL, K_SVC,      /* [services] */
    K_DO_RAW, K_DO_RFC2217,                                     /* [dialout] */
    K_RAD_ON, K_RAD_SERVER, K_RAD_PORT, K_RAD_SECRET, K_RAD_TIMEOUT, K_RAD_TRIES, K_RAD_REQMA,   /* [radius] */
    K_RAD_ACCT, K_RAD_ACCTPORT, K_RAD_ACCTEVERY,
    K_DIAG_FULL, K_DIAG_AUTO, K_DIAG_URL, K_DIAG_HDR, K_DIAG_TOKEN,     /* [diag] */
    K_FAX_NUMBER, K_FAX_ID, K_FAX_MAX, K_FAX_URL, K_FAX_USER, K_FAX_SECRET,
    K_FAX_DELETE, K_FAX_KEEP, K_FAX_PAGES,                      /* [fax] */
    K_CALL_ON, K_CALL_NUM1, K_CALL_NUM2, K_CALL_RINGS, K_CALL_IDENT, K_CALL_FROM, K_CALL_NAME,      /* [calling] */
    K_TIME_ZONE, K_NTP, K_NTP_SERVER1, K_NTP_SERVER2, K_NTP_SERVE,      /* [system] */
    /* never checked */
    K_UPDATE_CHECK, K_ARCHIVE, K_ENCRYPTION, K_ENCRYPTION2, K_COMPRESSION,
    K_ROWS,                                                     /* the rows of cfg_keys[] */
    K_COUNT = K_ROWS + K_SERNUMS + 1 - K_MODS                   /* and port 2's keys */
};
#define K2_OFF (K_ROWS - K_MODS)

enum {
    T_INT,          /* an int in lo..hi */
    T_ENUM,         /* an int, the index of a name of cfg_enums[lo] */
    T_IP,           /* an IPv4 address (uint32_t): checked as a host's */
    T_IPNONE,       /* the same, or none (0) */
    T_OPT,          /* one of the further switches: its bit of opts */
    T_LIST,         /* an int, a bit for each name of cfg_enums[lo]; none is "none" */
    T_OWN,
    T_MASK = 7,
    C_OWN  = 8
};
typedef struct {
    const char    *name;
    unsigned char  sec;         /* its section: port 1's for the keys of a port */
    unsigned char  type;        /* T_*, and C_OWN */
    unsigned short off;         /* the field: offsetof(cfg_t, ...) */
    int            lo, hi;      /* T_INT: the range; T_ENUM, T_LIST: lo is the list */
} cfg_key_t;
extern const cfg_key_t cfg_keys[];          /* K_ROWS of them */

/* the value names of a T_ENUM or T_LIST key: the index is the stored value,
 * or the number of the bit; list
 * is how the messages give them */
typedef struct {
    const char *const *names;
    int count;
    const char *list;
} cfg_names_t;
extern const cfg_names_t cfg_enums[];

/* the name of key k's section (port 2's keys too: modem2, line2) */
const char *cfg_key_sec(int k);

#endif
