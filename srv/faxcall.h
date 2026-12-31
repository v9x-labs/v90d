/* A call to the fax number ([fax] in config.h): libv90mfax answers it in
 * the modem's place, and its pages go to the store (faxstore.h).
 *
 * A page is confirmed to the sending machine only when all of it is in the
 * store. When the store has no room for one, the call is ended without
 * confirming that page; those before it stay. The same when it would be
 * more pages than a fax may have.
 *
 * One faxcall_t for each port, for one call at a time. Its fax machine
 * works in blocks of FAXCALL_BLOCK samples, one block behind the line.
 *
 * Without a store the pages go to somebody else (class2.h): setup then puts
 * the callbacks for them into the fax machine's settings.
 * Portable C99, no allocation. */
#ifndef V90D_FAXCALL_H
#define V90D_FAXCALL_H
#include <stddef.h>
#include <stdint.h>
#include "faxlog.h"

#define FAXCALL_BLOCK 80
#define FAXCALL_MAX_S 3600      /* the longest call, seconds */

typedef struct faxcall {
    faxstore_t *store;          /* NULL: setup says where the pages go */
    void      (*setup)(struct faxcall *c, v90mfax_cfg *cfg);        /* the call begins with these settings; cfg->user stays */
    void      (*event)(struct faxcall *c, const v90mfax_event *e);  /* with setup: each event, after the log has it */
    int         max_rate;       /* with setup: bit/s; faxcall_begin's may be lower */
    v90mfax_t  *fax;            /* v90mfax_size() octets of the owner's */
    int         port;           /* from 1 */
    int         running;
    int         max_pages;      /* of one fax */
    int         lost;           /* a page was not taken: FAX_CUT, no room, or FAX_OVER, one too many; else 0 */
    uint32_t    time;           /* UTC seconds of the answer, 0: not known */
    uint32_t    blocks;         /* of the call so far */
    fax_t      *f;              /* NULL until the first page begins */
    v90mfax_status st;          /* of the call, or of the last one */
    int         page;           /* the one to look at now, from 1; 0: none yet */
    uint32_t    view;           /* another number when that page begins anew, or another one does */
    uint32_t    octets;         /* what there is of it */
    uint32_t    kept;           /* the number of the fax the last call left in the store, 0: none */
    fax_t       last;           /* this call or the last one, also when it left no page: what faxlog_text
                                   shows of it. id 0; ->time, ->port, ->rec from its beginning on */
    faxlog_t    log;
    int         closing;        /* a page is over, and not answered yet */
    uint8_t     again;          /* fax_how_t's, of the page under way */
    fax_totals_t *totals;       /* the owner's, or NULL */
    int         n;
    int16_t     rx[FAXCALL_BLOCK], tx[FAXCALL_BLOCK];
} faxcall_t;

/* memory: v90mfax_size() octets, aligned as malloc's */
void faxcall_init(faxcall_t *c, faxstore_t *store, void *memory, int port);
/* the call is answered. id: our number for the sending machine; max_rate:
 * the fastest rate offered, bit/s; max_pages: 1..FAX_CALL_PAGES; tx_level:
 * RMS, 16-bit units; since: -1, or the caller's V.8 has been answered
 * (v90m_set_fax_answer) and so many samples of silence have been sent after
 * it. 0, or -1: the call cannot be had */
int  faxcall_begin(faxcall_t *c, const char *id, int max_rate, int max_pages, int tx_level, uint32_t time, int since);
/* a sample each way, 16-bit linear; 0: the call is over */
int  faxcall_tick(faxcall_t *c, int16_t rx, int16_t *tx);
/* end the call: the sending machine is told, which takes a few seconds */
void faxcall_stop(faxcall_t *c);
/* The page coming in, or between two the last one: its number in the call
 * from 1, its parameters and how many coded octets there are to look at.
 * With error correction that is more than the store has: the block being
 * collected too, up to its first missing frame. 0: no page yet. While
 * c->view stays the same the octets only grow. */
int  faxcall_live(const faxcall_t *c, v90mfax_page *p, uint32_t *octets);
/* those octets from `from` on: how many went into out[0..cap) */
size_t faxcall_live_read(const faxcall_t *c, size_t from, uint8_t *out, size_t cap);
/* the line is gone (nothing if the call is over already) */
void faxcall_gone(faxcall_t *c);
#endif
