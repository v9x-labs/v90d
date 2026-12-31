/* The second core's vectors and start code, at 0 for it: MMU and both
 * caches on, then core_main (core.c). It sees main memory only through the
 * page table its driver made. */
#include "xchg.h"
	.arch	armv5te
	.arm
	.section .core_start, "ax"
	.globl	core_start
core_start:
	b	reset
	b	ex1
	b	ex2
	b	ex3
	b	ex4
	b	ex5
	b	ex6
	b	ex7
	.macro	exc n
ex\n:	mov	r13, #\n
	b	fault
	.endm
	exc 1
	exc 2
	exc 3
	exc 4
	exc 5
	exc 6
	exc 7
fault:	mov	r11, #XCHG_BASE
	str	lr, [r11, #XH_FAULT]
	mrs	r12, spsr
	str	r12, [r11, #XH_FAULT + 4]
	mrc	p15, 0, r12, c5, c0, 0
	str	r12, [r11, #XH_FAULT + 8]
	mrc	p15, 0, r12, c6, c0, 0
	str	r12, [r11, #XH_FAULT + 12]
	ldr	r12, =MARK_FAULT
	add	r12, r12, r13
	str	r12, [r11, #XH_MARK]
1:	b	1b
reset:	ldr	r0, =0x00050078		/* MMU and caches off, vectors at 0 */
	mcr	p15, 0, r0, c1, c0, 0
	ldr	r0, =(CORE_DATA | 9)	/* data memory at CORE_DATA, on */
	mcr	p15, 0, r0, c9, c1, 0
	mov	r0, #0
	mcr	p15, 0, r0, c7, c7, 0	/* caches invalid */
	mcr	p15, 0, r0, c8, c7, 0	/* translation buffer invalid */
	mcr	p15, 0, r0, c7, c10, 4	/* write buffer empty */
	mov	r10, #XCHG_BASE
	ldr	r1, [r10, #XH_TTB]
	mcr	p15, 0, r1, c2, c0, 0
	mov	r1, #1			/* domain 0: permissions are checked */
	mcr	p15, 0, r1, c3, c0, 0
	ldr	r1, =0x0005127F		/* MMU, alignment check, both caches, R bit: pages without permission bits are read only */
	mcr	p15, 0, r1, c1, c0, 0
	nop
	nop
	nop
	ldr	sp, [r10, #XH_STACK]
	ldr	r1, =MARK_RUNNING
	str	r1, [r10, #XH_MARK]
	ldr	r1, =core_main		/* at its linked address */
	mov	lr, pc
	bx	r1
	ldr	r1, =core_clean
	mov	lr, pc
	bx	r1
	mov	r10, #XCHG_BASE
	ldr	r1, =MARK_STOPPED
	str	r1, [r10, #XH_MARK]
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	.globl	core_halt
core_halt:	b	core_halt
	.ltorg
	.globl	core_forget
core_forget:
	mov	r0, #0
	mcr	p15, 0, r0, c8, c7, 0
	nop
	nop
	bx	lr
	.globl	core_clean
core_clean:
	mrc	p15, 0, r15, c7, c14, 3
	bne	core_clean
	mov	r0, #0
	mcr	p15, 0, r0, c7, c10, 4
	bx	lr
	.section .note.GNU-stack,"",%progbits
