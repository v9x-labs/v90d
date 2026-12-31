/* Fax commands of a modem on a serial port: service class 2.0 of ITU-T
 * T.32, receiving. The computer gives the commands and gets the pages, coded
 * as they came over the line; the T.30 protocol is the server's. Numbers in
 * these commands are hexadecimal (T.32, 6.1.5.2).
 *
 * +FCLASS=2.0 turns it on, for one call: the class is 0 again after the call
 * and after ATZ, ATH and DTR off. ATA then answers as a fax machine, or with
 * +FAA=1 as a modem that finds out whether a fax machine calls. +FDR gets a
 * page, and the next +FDR sends the sender the answer to it that +FPS then
 * has. The sender waits some 9 s for that.
 *
 * Settings with one value here: +FLP, +FSP (no polling), +FIE (no operator),
 * +FRY, +FEA, +FFC (nothing is converted), +FMS, +FBU, and +FPP (no packets:
 * TCP loses nothing). +FCC and +FIS take the values of T.32's Table 21
 * without error correction; the page length (LN) and the row time (ST) are
 * taken and have no effect: any length is offered, and no row time is asked
 * for.
 *
 * Part of dialout.h's modem. Portable C99, no allocation. */
#ifndef V90D_CLASS2_H
#define V90D_CLASS2_H
#include <stddef.h>
#include <stdint.h>
#include "faxcall.h"

struct dialout;

/* where a setting's values are in class2_t.v */
enum {
    C2_CC = 0, C2_IS = 9, C2_CS = 18,   /* +FCC, +FIS, +FCS: VR,BR,WD,LN,DF,EC,BF,ST,JP */
    C2_NR = 27, C2_AP = 31, C2_CR = 34, C2_PS, C2_CQ, C2_RQ = 38, C2_AA = 40, C2_CT, C2_BO, C2_ND, C2_IT, C2_LO = 46, C2_HS,
    C2_ZERO, C2_VALUES = C2_ZERO + 4
};
typedef struct {
    struct class2_run *run;     /* the owner's memory for a call; NULL: +FCLASS is 0 */
    uint8_t v[C2_VALUES];
    char    id[2][21];          /* +FLI, +FPI */
} class2_t;

/* octets that +FCLASS=2.0 needs (dialout_line_t.memory) */
size_t class2_memory(void);
/* the settings as T.32's Appendix I has them (+FIP) */
void class2_defaults(class2_t *c);
/* +F<name>, *p behind the name: 0, or -1: an error; 1: the result comes later */
int  class2_command(struct dialout *d, const char *name, const char **p);
/* +FCLASS=0 */
void class2_off(struct dialout *d);

/* ---- a call, with +FCLASS=2.0 ---- */
/* it is about to be answered: its fax machine, for srv_host_fax */
faxcall_t *class2_begin(struct dialout *d);
/* 1: the fax machine has the line; with +FAA=1 a modem has it before */
int  class2_has_line(const struct dialout *d);
/* an octet from the computer: 1, or 0: it is for the command line */
int  class2_octet(struct dialout *d, uint8_t c);
/* the call is to end: ATH, DTR off, a key while answering */
void class2_stop(struct dialout *d);
/* every 10 ms; up: 0 once the call has ended. 1: all is said but the last OK */
int  class2_block(struct dialout *d, int up);
#endif
