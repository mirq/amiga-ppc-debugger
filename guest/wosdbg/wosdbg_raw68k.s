| wosdbg: the 68k side of the "raw" transport (exec RawPutChar /
| RawMayGetChar: Paula's serial port without serial.device, the channel
| kprintf uses; on a TF4060 the firmware's fake serial port to the TF Pi).
| Called through Run68K with PP_Code = the routine, a0 = buffer, d0 = length.
| Assembled into wosdbg_raw68k.inc by "make raw68k"; position independent.
|
| +0  put: sends d0 bytes from a0.
| +32 get: reads up to d0 bytes to a0, returns the count in d0. Waits for
|     the first byte for d1 polls, then reads on until d2 polls pass
|     without one: Paula holds a single byte, so a packet is taken in one go.
        .text
put:    movem.l d2/a2/a6,-(sp)
        move.l  4.w,a6
        move.l  a0,a2
        move.l  d0,d2
1:      subq.l  #1,d2
        bmi.s   2f
        moveq   #0,d0
        move.b  (a2)+,d0
        jsr     -516(a6)                | RawPutChar
        bra.s   1b
2:      movem.l (sp)+,d2/a2/a6
        rts
        .balign 32
get:    movem.l d2-d6/a2/a6,-(sp)
        move.l  4.w,a6
        move.l  a0,a2
        move.l  d0,d3                   | room
        move.l  d1,d4                   | polls to wait for the first byte
        move.l  d2,d5                   | polls to wait for the next byte
        moveq   #0,d6                   | count
        move.l  d4,d2
3:      cmp.l   d3,d6
        bge.s   5f
        jsr     -510(a6)                | RawMayGetChar
        tst.l   d0
        bmi.s   4f
        move.b  d0,(a2)+
        addq.l  #1,d6
        move.l  d5,d2
        bra.s   3b
4:      subq.l  #1,d2
        bgt.s   3b
5:      move.l  d6,d0
        movem.l (sp)+,d2-d6/a2/a6
        rts
