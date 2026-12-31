/* The exchange area between the two processor cores of the DVF99: the
 * second core's block has 64 KB of RAM that both reach at 0x08200000,
 * uncached. Read by the core's program (core.c), its Linux driver
 * (fw/kernel/drivers/misc/v90line/v90core.c) and the daemon.
 *
 * Every word has one writer. All accesses are whole words. A counter is
 * written after what it counts, and counters run on freely (their
 * difference is what lies in between), so no lock is needed. */
#ifndef V90D_CORE_XCHG_H
#define V90D_CORE_XCHG_H
#ifdef __KERNEL__
#include <linux/types.h>
#elif !defined(__ASSEMBLER__)
#include <stdint.h>
#endif

#define XCHG_BASE	0x08200000	/* for both cores */
#define XCHG_SIZE	0x10000
#define XCHG_REPORT	0x2000		/* what a called function wrote */
#define CORE_REPORT_MAX	3072		/* octets of a report */
#define XCHG_L1		0x4000		/* first-level page table, 16 KB */
#define XCHG_L2		0x8000		/* second-level tables, 1 KB each */
#define XCHG_L2_MAX	16
#define XCHG_LINE(k)	(0xC000 + (k) * 0x2000)
#define XCHG_LINES	2

/* offsets in the head, for the start code */
#define XH_MARK		0x00
#define XH_STACK	0x04
#define XH_TTB		0x08
#define XH_FAULT	0x10

/* the core's own memories, as its program sees them */
#define CORE_HOT	0x01000000	/* the instruction memory at its second address */
#define CORE_HOT_MAX	0x44000
#define CORE_DATA	0x00100000	/* data memory, 128 KB */
#define CORE_SLOTS	29		/* 4 KB pages of it that take the most used pages of main memory */
#define CORE_COLD	0x01100000	/* the program's second part: constants and what seldom runs, in main memory */
#define CORE_TABLES	7		/* its first pages: the tables read all the time (image.lds) */
#define CORE_VARS	0x0011D000	/* the program's variables, the stack above them */
#define CORE_STACK	0x00120000

#define MARK_RUNNING	0x56394F4B
#define MARK_STOPPED	0x56395354
#define MARK_FAULT	0x56394630	/* plus the number of the exception */

#define XB_BLOCK	80		/* samples in a block, 10 ms */
#define XB_SLOTS	8		/* blocks in each direction */
#define XB_NOW		20		/* words of dce_now_t kept with each answer */
#define X_UP		2048		/* octets of the stream to the daemon */
#define X_DOWN		2048		/* octets of the stream from the daemon */
#define X_PAGES		64		/* pages a command can name */

#ifndef __ASSEMBLER__
enum { XC_NONE = 0, XC_TAKE, XC_GIVE, XC_CALL, XC_STOP };

struct xchg_head {
	/* written by the core */
	uint32_t mark;
	/* written by the driver before the start */
	uint32_t stack, ttb;
	uint32_t steps_ms;		/* the timer's steps in a millisecond: a sixteenth of the bus clock */
	/* written by the core: return address, status, fault status, fault address */
	uint32_t fault[4];
	uint32_t beat;			/* goes on every millisecond or so while the program runs */
	uint32_t done;			/* the last command carried out */
	uint32_t result;		/* what it returned */
	uint32_t stack_left;		/* octets of the stack never used, looked at once a second */
	/* written by the driver */
	uint32_t asked;			/* commands so far */
	uint32_t cmd, line;
	uint32_t arg[4];		/* TAKE: state, number of pages, where its struct xchg_line lies,
					 * 1: the samples are the codec's (line_lin_sample);
					 * CALL: function, object, octets of its report */
	uint32_t page[X_PAGES];		/* TAKE: pages that go to the data memory, the most used first */
};

struct xchg_answer {
	uint32_t tx[XB_BLOCK / 4];	/* codewords */
	uint32_t now[XB_NOW];		/* the call as it is after this block */
};

struct xchg_line {
	/* written by the driver */
	uint32_t rx_w;			/* blocks received */
	uint32_t up_r;			/* octets of the up stream taken */
	uint32_t down_w;		/* octets of the down stream put in */
	uint32_t hangup;		/* not 0: dce_line_hangup */
	uint32_t close;			/* dce_close_t, dce_end_t in the high half; written after the octets before it */
	uint32_t ip_ms;			/* dce_line_ip_up's time, 0 not yet */
	uint32_t spare0[2];
	/* written by the core */
	uint32_t tx_w;			/* blocks answered: answer n is the answer to block n */
	uint32_t up_w, down_r;		/* both once a block, up_w before tx_w */
	uint32_t longest;		/* longest block so far, steps of the timer */
	uint32_t work;			/* time of all blocks, steps of the timer, runs over */
	uint32_t spare1[3];
	uint32_t rx[XB_SLOTS][XB_BLOCK / 2];	/* 16-bit samples, two in a word */
	struct xchg_answer answer[XB_SLOTS];
	uint32_t up[X_UP / 4], down[X_DOWN / 4];
};

/* What the streams carry: a word with kind (low half) and octets that
 * follow (high half), a word with a time, then the octets, filled up to a
 * whole word. */
enum {
	/* up */
	XM_OCTETS = 1,			/* also down: for the line, not before call_ms = time */
	XM_LINK,			/* dce_link_t in time */
	XM_TICKS			/* milliseconds of the call in time, retrains left out */
};
#define XM_HEAD		8

typedef char xchg_head_fits[sizeof(struct xchg_head) <= XCHG_REPORT ? 1 : -1];
typedef char xchg_line_fits[sizeof(struct xchg_line) <= XCHG_LINE(1) - XCHG_LINE(0) ? 1 : -1];

static inline uint32_t xm_size(uint32_t octets) { return XM_HEAD + ((octets + 3) & ~3u); }
#endif
#endif
