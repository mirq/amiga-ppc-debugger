/* wosdbg: the pieces that cannot be C.
 *
 * wosdbg_park_entry   where the exception handler sends a stopped task: user
 *                     mode, r1 = the agent's stack. Calls wosdbg_stop_c() and
 *                     then traps at wosdbg_resume_trap; the handler recognises
 *                     that address and puts the saved (edited) context back.
 * wosdbg_peek8/poke8  one byte each. A fault between wosdbg_access_start and
 *                     wosdbg_access_end is redirected by the handler to
 *                     wosdbg_access_fail, which returns 0.
 */
	.text
	.align	2

	.globl	wosdbg_park_entry
	.type	wosdbg_park_entry,@function
wosdbg_park_entry:
	li	0,0
	stwu	1,-32(1)
	stw	0,0(1)			/* end of the back chain */
	bl	wosdbg_stop_c
	.globl	wosdbg_resume_trap
wosdbg_resume_trap:
	trap
	b	wosdbg_resume_trap
	.size	wosdbg_park_entry,.-wosdbg_park_entry

	.globl	wosdbg_access_start
wosdbg_access_start:
	.globl	wosdbg_peek8
	.type	wosdbg_peek8,@function
wosdbg_peek8:				/* r3 = address, r4 = UBYTE *out */
	lbz	5,0(3)
	stb	5,0(4)
	li	3,1
	blr
	.globl	wosdbg_poke8
	.type	wosdbg_poke8,@function
wosdbg_poke8:				/* r3 = address, r4 = value */
	stb	4,0(3)
	li	3,1
	blr
	.globl	wosdbg_access_end
wosdbg_access_end:
	.globl	wosdbg_access_fail
wosdbg_access_fail:
	li	3,0
	blr

	.globl	wosdbg_flush_code
	.type	wosdbg_flush_code,@function
wosdbg_flush_code:			/* r3 = address, r4 = length */
	add	4,3,4
	rlwinm	3,3,0,0,26		/* cache lines of 32 bytes */
1:	dcbst	0,3
	sync
	icbi	0,3
	addi	3,3,32
	cmplw	3,4
	blt	1b
	sync
	isync
	blr
