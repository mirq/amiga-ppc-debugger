| dbg68k: the pieces that cannot be C. GNU as, registers with %.
|
| dbg68k_trap    the task's tc_TrapCode. Supervisor mode; (sp) = vector
|                number (long), then the CPU's exception frame. It saves the
|                registers, drops the frame and returns to dbg68k_park in
|                user mode, on a stack of the agent.
| dbg68k_park    calls dbg68k_stop_c(), then executes ILLEGAL at
|                dbg68k_resume: dbg68k_trap recognises that address and puts
|                the saved (edited) registers back.
| dbg68k_peek8/poke8  one byte each. An exception between
|                dbg68k_access_start and dbg68k_access_end returns to
|                dbg68k_access_fail, which returns 0.
| dbg68k_lvo     calls a library vector with registers from an array.
	.text
	.even

| Removes the vector long and the exception frame under the return address.
| Clobbers d0/d1/a0/a1.
dropframe:
	move.l	(%sp)+,%a1
	move.w	10(%sp),%d0
	lsr.w	#8,%d0
	lsr.w	#4,%d0
	and.w	#15,%d0
	moveq	#0,%d1
	lea	framesizes(%pc),%a0
	move.b	(%a0,%d0.w),%d1
	addq.l	#4,%sp
	add.l	%d1,%sp
	jmp	(%a1)
framesizes:	| by frame format 0..15
	.byte	8,8,12,12,16,8,8,60,58,20,32,92,8,8,8,8
	.even

	.globl	dbg68k_trap
dbg68k_trap:
	tst.b	dbg68k_instop
	bne	instop
	movem.l	%d0-%d7/%a0-%a6,dbg68k_regs
	move.l	%usp,%a0
	move.l	%a0,dbg68k_regs+60
	move.l	(%sp),dbg68k_vector
	moveq	#0,%d0
	move.w	4(%sp),%d0
	move.l	%d0,dbg68k_regs+64
	move.l	6(%sp),dbg68k_regs+68
	move.w	10(%sp),dbg68k_format
	move.l	12(%sp),dbg68k_extra
	move.l	16(%sp),dbg68k_extra+4
	move.l	20(%sp),dbg68k_extra+8
	st	dbg68k_instop
	bsr	dropframe
	| Park below the task's own stack pointer when there is room, so the
	| stack bounds in the Task stay true; else on the agent's stack.
	move.l	dbg68k_regs+60,%a0
	lea	-256(%a0),%a0
	cmp.l	dbg68k_stacklimit,%a0
	bcs.s	1f
	cmp.l	dbg68k_stackupper,%a0
	bls.s	2f
1:	move.l	dbg68k_ownstack,%a0
2:	move.l	%a0,%d0
	and.w	#0xfffc,%d0
	move.l	%d0,%a0
	move.l	%a0,%usp
	clr.w	-(%sp)			| frame format 0
	move.l	#dbg68k_park,-(%sp)
	clr.w	-(%sp)			| SR: user mode
	rte

instop:
	cmp.l	#dbg68k_resume,6(%sp)
	beq.s	resume
	cmp.l	#dbg68k_access_start,6(%sp)
	bcs.s	chain
	cmp.l	#dbg68k_access_end,6(%sp)
	bhi.s	chain
	| The agent touched memory that is not there.
	bsr	dropframe
	clr.w	-(%sp)
	move.l	#dbg68k_access_fail,-(%sp)
	clr.w	-(%sp)
	rte
chain:	| An exception in the agent itself: leave it to the system.
	move.l	dbg68k_oldtrap,-(%sp)
	rts
resume:
	bsr	dropframe
	move.l	dbg68k_regs+60,%a0
	move.l	%a0,%usp
	clr.w	-(%sp)
	move.l	dbg68k_regs+68,-(%sp)
	move.w	dbg68k_regs+66,-(%sp)	| SR (low word of the saved long)
	sf	dbg68k_instop
	movem.l	dbg68k_regs,%d0-%d7/%a0-%a6
	rte

dbg68k_park:
	jsr	dbg68k_stop_c
	.globl	dbg68k_resume
dbg68k_resume:
	illegal
	bra.s	dbg68k_resume

	.globl	dbg68k_peek8
	.globl	dbg68k_poke8
dbg68k_access_start:
dbg68k_peek8:				| (address, UBYTE *out)
	move.l	4(%sp),%a0
	move.l	8(%sp),%a1
	move.b	(%a0),(%a1)
	moveq	#1,%d0
	rts
dbg68k_poke8:				| (address, value)
	move.l	4(%sp),%a0
	move.l	8(%sp),%d0
	move.b	%d0,(%a0)
	moveq	#1,%d0
dbg68k_access_end:
	rts
dbg68k_access_fail:
	moveq	#0,%d0
	rts

	.globl	dbg68k_lvo
dbg68k_lvo:				| (base, offset, ULONG regs[8]: d0-d4, a0-a2)
	movem.l	%d2-%d7/%a2-%a6,-(%sp)
	move.l	48(%sp),%a6
	move.l	52(%sp),%d7
	move.l	56(%sp),%a5
	movem.l	(%a5),%d0-%d4/%a0-%a2
	jsr	0(%a6,%d7.l)
	movem.l	(%sp)+,%d2-%d7/%a2-%a6
	rts
