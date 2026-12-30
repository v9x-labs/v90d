/* What keeps a number on the Dialplan page from being reached: a shorter one
 * that connects first, or another entry that takes it. The answers come from
 * the rules of a call (srv_dial_of in srv.h), asked digit by digit.
 *
 * A single number is dialled as it is and with the long distance 1. For a
 * pattern all its numbers are gone through: at each position every digit is
 * tried, and of the beginnings that no single number continues, only one of
 * those which the same patterns match is followed. What comes after depends on
 * nothing else, so the others end alike.
 *
 * The marks are worked out once, when something they depend on has changed, and
 * kept; a page only reads them. The work is done in steps between which the
 * lines are served. It is counted: one for each question to the telephony
 * layer, twenty for the next digits of a pattern, and one for each 16 entries of
 * Netstalgia's list looked through. */
#ifndef V90D_DIALMARK_H
#define V90D_DIALMARK_H
#include "settings.h"
#include "srv.h"

#define DIALMARK_STEP 400       /* the work of one step */
typedef struct {
    const char *(*listed)(int i);   /* entry i of Netstalgia's list, NULL behind the last */
    unsigned    (*list_gen)(void);  /* another number whenever that list is another one */
    int         (*clock_set)(void); /* the time service answers from the next call on */
} dialmark_from_t;
void dialmark_init(const srv_t *ports, int n, const dialmark_from_t *f);
/* 1 = there is work for dialmark_step(): the marks for the settings c are not
 * all there */
int  dialmark_wanted(const cfg_t *c);
/* one step of it; 1 = more to do */
int  dialmark_step(const cfg_t *c);
/* a page for the settings c begins */
void dialmark_page(const cfg_t *c);
/* settings_marks_fn: the marks kept, SETTINGS_MARK_BEING for a row that has
 * none yet. A row of Netstalgia's list has the strongest one only. */
int  dialmark_row(const cfg_t *c, int row, int i, settings_mark_t m[SETTINGS_MARKS]);
#endif
