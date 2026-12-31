/* The second processor core of the DVF99: starting and stopping it, its
 * page table, commands to its program (core/core.c), and the samples and
 * octets that pass through the exchange area (core/xchg.h).
 *
 * The core's block has an instruction memory (main side C2_ITCM, reachable
 * only while the core is held in reset with its clock on), a data memory the
 * main side never sees, and the shared RAM of the exchange area. Three bits
 * of the clock unit belong to it: core, bus (the shared RAM) and trace. An
 * access to one of these memories without its clock hangs the bus.
 *
 * Builds in the kernel and on the host. The caller gives c2_gate, c2_reset
 * and c2_wait, and serialises: c2_tick runs in the line's interrupt, all
 * other functions either while no line is attached or under the same lock. */
#ifndef V90D_FW_CORE2_H
#define V90D_FW_CORE2_H
#include "pump.h"
#include "xchg.h"

#define C2_ITCM		0x08000000	/* the main side's address of the core's 0 */

/* bits in the clock unit's first gate and reset words */
#define C2_CORE		1
#define C2_BUS		23
#define C2_TRACE	31

/* the caller's: a gate on or off, a reset asserted or not, a wait of at least us */
void c2_gate(unsigned int nr, int on);
void c2_reset(unsigned int nr, int assert);
void c2_wait(unsigned int us);
uint32_t c2_ms(void);			/* a clock, milliseconds */

/* a block received and the answer to it, as the port's reader gets them */
#define C2_RECORD	(3 * XB_BLOCK)
#define C2_COPIES	100
#define C2_DEAD		250
#define C2_STILL	25		/* ms without a heartbeat; the longest round seen took 17 */

struct c2_line {
	pump_t *pump;			/* the line's samples; NULL: not attached */
	int stop;			/* no new block: detached when the last answer is in */
	uint32_t rx_w, tx_r;		/* blocks given, answers taken */
	uint32_t stuck;			/* calls of c2_tick with a block held back, the core being XB_SLOTS behind */
	uint32_t since;			/* the same, since its last answer */
	int dead;			/* no answer for C2_DEAD of them: dropped */
	uint32_t up_r, down_w;
	uint8_t *copy;			/* C2_COPIES records of C2_RECORD octets, what the port's reader gets; NULL: none */
	uint32_t copy_r;		/* records read; those up to tx_r are whole */
	uint32_t copy_lost;		/* overwritten unread */
	volatile struct xchg_line *x;
	uint32_t x_at;			/* its address for the core */
};

struct c2 {
	volatile uint32_t *itcm, *ram;	/* C2_ITCM and XCHG_BASE as mapped here */
	uint32_t steps_ms;		/* the timer's steps in a millisecond, for the core */
	uint32_t asked;
	uint32_t beat, still;		/* the last heartbeat seen, calls of c2_beat since */
	unsigned int tables;		/* second-level tables in use */
	uint32_t mb[XCHG_L2_MAX];	/* the megabyte each is for */
	struct c2_line line[XCHG_LINES];
};

/* The core held, its memories open, the exchange area empty. */
void c2_open(struct c2 *c);
/* n words of the program at octet offset at; 0, or -1: not there when read back */
int  c2_load(struct c2 *c, uint32_t at, const uint32_t *w, unsigned int n);
/* One page of 4 KB of main memory, cached for the core. 0, or -1: no table left, or an address the core needs itself */
int  c2_map(struct c2 *c, uint32_t va, uint32_t phys, int writable);
/* where line k's part of the exchange area lies: here, and for the core */
void c2_ring(struct c2 *c, int k, volatile struct xchg_line *x, uint32_t at);
void c2_run(struct c2 *c);
uint32_t c2_mark(const struct c2 *c);	/* MARK_*, 0: not started yet */
void c2_stop(struct c2 *c);		/* everything off and in reset */
void c2_beat(struct c2 *c);		/* every millisecond while the core runs */
int  c2_stopped(const struct c2 *c);	/* 1: an exception, or no heartbeat for C2_STILL: no use to wait for it */

/* A command, one at a time, and its result: waits for the core, at most
 * limit_ms for the command before it and this one, and no longer than until
 * c2_stopped. XC_CALL is only handed
 * over, and refused while another command is under way: c2_done tells when
 * the core is through with it. 0, or -1: refused, or no answer. */
int  c2_command(struct c2 *c, uint32_t cmd, uint32_t line, const uint32_t arg[4], const uint32_t *page, unsigned int pages,
		uint32_t limit_ms, uint32_t *result);
int  c2_done(const struct c2 *c, uint32_t *result);	/* 1: no command is under way, the last one's result */

/* The line's samples go through the core from the next whole block on. The
 * core has taken the line (XC_TAKE) before. */
void c2_attach(struct c2 *c, int k, pump_t *pump);
void c2_detach(struct c2 *c, int k);	/* done when line[k].pump is NULL */
/* The line is taken from the core at once. Blocks without an answer get
 * silence; the core's answers to them are passed over, so the line may be
 * attached again. */
void c2_drop(struct c2 *c, int k);
/* the next record of an attached line, or one it left; 0: none */
int  c2_record(struct c2 *c, int k, uint8_t rec[C2_RECORD]);
int  c2_record_ready(const struct c2 *c, int k);
void c2_tick(struct c2 *c, int k);

/* the call as of the last answered block; returns the blocks answered. After c2_up, so that it is no older than those messages. */
uint32_t c2_now(const struct c2 *c, int k, uint32_t now[XB_NOW]);
uint32_t c2_down_used(const struct c2 *c, int k);	/* octets of the down stream the core has not taken */
/* the streams: whole messages, XM_HEAD octets and what follows them */
unsigned int c2_up(struct c2 *c, int k, uint32_t *w, unsigned int max);		/* octets taken */
int c2_down(struct c2 *c, int k, uint32_t time, const uint8_t *b, unsigned int n);	/* 0, or -1: no room now */
#endif
