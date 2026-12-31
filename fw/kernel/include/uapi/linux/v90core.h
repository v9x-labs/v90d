/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * /dev/v90core: the second processor core of the DVF99 for the modems of
 * the dial-up daemon. One program has it open at a time; closing it stops
 * the core. The program that opens it carries the core's program in itself
 * (core/image.lds) and hands over pages of its own memory.
 */
#ifndef _UAPI_LINUX_V90CORE_H
#define _UAPI_LINUX_V90CORE_H
#include <linux/ioctl.h>
#include <linux/types.h>

#define V90CORE_NOW	20		/* XB_NOW in core/xchg.h */

/* V90CORE_OPEN: the core held in reset, its page table with the pages of
 * cold (read only). Then its instruction memory, V90CORE_LOAD, in pieces as
 * small as the caller's time asks for, and V90CORE_RUN. */
struct v90core_open {
	__u32 cold, cold_len;
};
struct v90core_load {
	__u32 from, at, len;
};

/* pages of the caller the core may read and write, until the core is
 * stopped. The caller leaves them alone while the core has the line in them. */
struct v90core_mem {
	__u32 at, len;
};

/* a command to the program (XC_* in core/xchg.h) and its result. XC_CALL
 * returns at once; what the function returned and wrote is had by
 * V90CORE_REPORT, which gives EAGAIN until the core is through with it. */
struct v90core_cmd {
	__u32 cmd, line, arg[4];
	__u32 page, pages;		/* array of addresses of pages for the data memory */
	__u32 result;
};
struct v90core_report {
	__u32 to, len;
	__u32 result;
};

/* one look at a line: the streams both ways, and how far it is */
struct v90core_xfer {
	__u32 line;
	__u32 up, up_max, up_n;		/* messages from the core (XM_*) */
	__u32 down, down_n, down_done;	/* messages to it; octets of them taken, whole messages */
	__u32 hangup, close, ip_ms;	/* as in struct xchg_line */
	__u32 now[V90CORE_NOW];		/* the call as of the last answer */
	__u32 blocks, answers, late, stuck;
	__u32 mark, attached;
	__u32 dead;			/* the core stopped answering and the line was taken from it */
	__u32 down_used;		/* octets of messages the core has not taken */
	__u32 copy_lost;		/* records the port's reader was too late for */
};

/* on: the samples of port `line` (0, 1) go through the core from its next
 * block on, and a read of the port gives the hook, 80 samples and the 80
 * codewords sent for them (241 octets); nothing is to be written. The
 * line's receive format must be linear. off: ends that behind the last
 * block given to the core, and what it left is read first. A change of the
 * hook ends it at once (attached is 0 then); it may be put on again. */
struct v90core_port {
	__u32 line, on;
};

struct v90core_state {
	__u32 mark, fault[4], beat, done, asked, stack_left;
	__u32 answers[2], longest[2], work[2];	/* times in steps of the timer */
	__u32 irq_longest, irq_work, irqs;	/* what the line's interrupt spends here */
	__u32 steps_ms;				/* the timer's steps in a millisecond */
};

#define V90CORE_OPEN	_IOW('9', 1, struct v90core_open)
#define V90CORE_MEM	_IOW('9', 2, struct v90core_mem)
#define V90CORE_CMD	_IOWR('9', 3, struct v90core_cmd)
#define V90CORE_XFER	_IOWR('9', 4, struct v90core_xfer)
#define V90CORE_STATE	_IOR('9', 5, struct v90core_state)
#define V90CORE_STOP	_IO('9', 6)
#define V90CORE_LOAD	_IOW('9', 7, struct v90core_load)
#define V90CORE_RUN	_IO('9', 8)
#define V90CORE_PORT	_IOW('9', 9, struct v90core_port)
#define V90CORE_REPORT	_IOWR('9', 10, struct v90core_report)
#endif
