/**
 * @file wosdbg_int.h
 * Internals shared by the wosdbg sources.
 */
#ifndef _WOSDBG_WOSDBG_INT_H_
#define _WOSDBG_WOSDBG_INT_H_

#include "wosdbg.h"

#define WOSDBG_MSR_SE 0x00000400UL
#define WOSDBG_MSR_BE 0x00000200UL
#define WOSDBG_TRAP_INSN 0x7FE00008UL
#define WOSDBG_STACK_SIZE 65536UL

/** Why the task stopped, in debugger terms. */
enum {
	WOSDBG_STOP_TRAP = 0,  /**< trap instruction (breakpoint) */
	WOSDBG_STOP_TRACE,     /**< single step finished */
	WOSDBG_STOP_SEGV,      /**< data/instruction access */
	WOSDBG_STOP_BUS,       /**< machine check, alignment */
	WOSDBG_STOP_ILL,       /**< illegal or privileged instruction */
	WOSDBG_STOP_FPE,       /**< floating point */
	WOSDBG_STOP_OTHER
};

struct WosDbgState {
	struct EXCContext sCtx;   /**< registers of the stopped task */
	ULONG ulRawExcId;         /**< ec_ExcID as the handler saw it */
	ULONG ulRawSrr1;          /**< SRR1 with its exception status bits */
	volatile ULONG ulInStop;  /**< task is on the agent's stack */
	volatile ULONG ulStep;    /**< resume with a single step */
	ULONG ulStops;            /**< stops so far */
	LONG lMode;
	tWosDbgHook cbHook;
	APTR pExcHandle;
	APTR pTask;
};

extern struct WosDbgState g_sWosDbg;

/* wosdbg_asm.S */
void wosdbg_park_entry(void);
void wosdbg_resume_trap(void);
void wosdbg_access_start(void);
void wosdbg_access_end(void);
void wosdbg_access_fail(void);
ULONG wosdbg_peek8(ULONG ulAddr, UBYTE *pOut);
ULONG wosdbg_poke8(ULONG ulAddr, ULONG ulValue);
void wosdbg_flush_code(ULONG ulAddr, ULONG ulLen);

/** Bit number (EXCB_*) of the current stop. */
ULONG wosdbg_stop_exc_bit(void);

/** WOSDBG_STOP_* for the current stop. */
LONG wosdbg_stop_kind(void);

/** Runtime addresses of the section anchors, for the host's symbol files. */
struct WosDbgAnchors {
	ULONG ulText, ulRodata, ulData, ulBss;
};
void wosdbg_get_anchors(struct WosDbgAnchors *psOut);

/* wosdbg_crashlog.c */
LONG wosdbg_crashlog_hook(struct EXCContext *psCtx);

/* wosdbg_rsp.c */
LONG wosdbg_rsp_open(LONG lMode, ULONG ulArg);
void wosdbg_rsp_close(void);
LONG wosdbg_rsp_hook(struct EXCContext *psCtx);

#endif // _WOSDBG_WOSDBG_INT_H_
