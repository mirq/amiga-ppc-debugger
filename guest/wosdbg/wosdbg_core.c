/* wosdbg core: the exception handler, the park/resume cycle and safe memory
 * access. See wosdbg.h.
 *
 * The cycle:
 *   1. The task takes an exception. wosdbg_exc_handler() (supervisor mode, no
 *      OS calls allowed) copies the context to g_sWosDbg.sCtx and rewrites
 *      the live context so the task continues at wosdbg_park_entry on the
 *      agent's stack.
 *   2. wosdbg_stop_c() runs there as ordinary task code and calls the hook
 *      (GDB stub, crash logger or the user's).
 *   3. To resume, wosdbg_park_entry executes a trap at wosdbg_resume_trap.
 *      The handler sees that address and copies the saved context back, with
 *      MSR[SE] set for a single step.
 */
#include "wosdbg_int.h"
#include <stdlib.h>
#include <string.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <powerpc/powerpc_protos.h>
#include <proto/exec.h>

struct WosDbgState g_sWosDbg;

static UBYTE s_pStack[WOSDBG_STACK_SIZE] __attribute__((aligned(16)));

/* One object in each section the host needs a load address for. */
extern void _start(void);
const ULONG wosdbg_anchor_rodata
	__attribute__((section(".rodata"), used)) = 0x57444247UL;
ULONG wosdbg_anchor_data __attribute__((section(".data"), used)) = 1;
ULONG wosdbg_anchor_bss __attribute__((section(".bss"), used));

void wosdbg_get_anchors(struct WosDbgAnchors *psOut)
{
	psOut->ulText = (ULONG)&_start;
	psOut->ulRodata = (ULONG)&wosdbg_anchor_rodata;
	psOut->ulData = (ULONG)&wosdbg_anchor_data;
	psOut->ulBss = (ULONG)&wosdbg_anchor_bss;
}

/**
 * The exception handler. Supervisor mode, interrupts off: no OS calls, no
 * library calls, nothing that can fault.
 * @param psCtx The live context (EXCF_LARGECONTEXT); edits are applied.
 * @return EXCRETURN_ABORT when the exception is ours, else EXCRETURN_NORMAL.
 */
static ULONG wosdbg_exc_handler(struct EXCContext *psCtx)
{
	struct WosDbgState *psS = &g_sWosDbg;
	ULONG ulPc = psCtx->ec_UPC.ec_SRR0;
	ULONG *pSrc, *pDst;
	ULONG i;

	if(psS->ulInStop) {
		if(ulPc == (ULONG)&wosdbg_resume_trap) {
			/* Resume: the saved context goes back. */
			ULONG ulId = psCtx->ec_ExcID;
			pSrc = (ULONG *)&psS->sCtx;
			pDst = (ULONG *)psCtx;
			for(i = 0; i < sizeof(struct EXCContext) / 4; ++i) {
				pDst[i] = pSrc[i];
			}
			psCtx->ec_ExcID = ulId;
			psCtx->ec_SRR1 &= 0x0000FFFFUL;
			psCtx->ec_SRR1 &= ~(WOSDBG_MSR_SE | WOSDBG_MSR_BE);
			if(psS->ulStep) {
				psCtx->ec_SRR1 |= WOSDBG_MSR_SE;
			}
			psS->ulInStop = 0;
			return EXCRETURN_ABORT;
		}
		if(
			ulPc >= (ULONG)&wosdbg_access_start &&
			ulPc < (ULONG)&wosdbg_access_end
		) {
			/* The agent touched memory that is not there. */
			psCtx->ec_UPC.ec_SRR0 = (ULONG)&wosdbg_access_fail;
			return EXCRETURN_ABORT;
		}
		/* A fault in the agent itself: leave it to WarpOS. */
		return EXCRETURN_NORMAL;
	}

	pSrc = (ULONG *)psCtx;
	pDst = (ULONG *)&psS->sCtx;
	for(i = 0; i < sizeof(struct EXCContext) / 4; ++i) {
		pDst[i] = pSrc[i];
	}
	psS->ulRawExcId = psCtx->ec_ExcID;
	psS->ulRawSrr1 = psCtx->ec_SRR1;
	psS->sCtx.ec_SRR1 &= ~(WOSDBG_MSR_SE | WOSDBG_MSR_BE);
	psS->ulInStop = 1;
	++psS->ulStops;

	psCtx->ec_SRR1 &= 0x0000FFFFUL;
	psCtx->ec_SRR1 &= ~(WOSDBG_MSR_SE | WOSDBG_MSR_BE);
	psCtx->ec_UPC.ec_SRR0 = (ULONG)&wosdbg_park_entry;
	psCtx->ec_GPR[1] = (ULONG)&s_pStack[WOSDBG_STACK_SIZE - 64];
	return EXCRETURN_ABORT;
}

/** Bit number (EXCB_*) of the current stop; ec_ExcID holds an EXCF_ mask. */
ULONG wosdbg_stop_exc_bit(void)
{
	ULONG ulId = g_sWosDbg.ulRawExcId;
	ULONG ulBit = 0;

	if(!ulId) {
		return 0;
	}
	while(!(ulId & 1)) {
		ulId >>= 1;
		++ulBit;
	}
	return ulBit;
}

const char *wosdbg_exc_name(ULONG ulBit)
{
	switch(ulBit) {
		case 2: return "machine check";
		case 3: return "data access";
		case 4: return "instruction access";
		case 5: return "interrupt";
		case 6: return "alignment";
		case 7: return "program";
		case 8: return "FPU unavailable";
		case 13: return "trace";
		case 15: return "performance monitor";
		case 19: return "instruction breakpoint";
		default: return "unknown";
	}
}

LONG wosdbg_stop_kind(void)
{
	switch(wosdbg_stop_exc_bit()) {
		case 7:
			/* SRR1: 0x20000 trap, 0x40000 privileged, 0x80000 illegal,
			 * 0x100000 floating point enabled exception. */
			if(g_sWosDbg.ulRawSrr1 & 0x00020000UL) {
				return WOSDBG_STOP_TRAP;
			}
			if(g_sWosDbg.ulRawSrr1 & 0x00100000UL) {
				return WOSDBG_STOP_FPE;
			}
			return WOSDBG_STOP_ILL;
		case 13: return WOSDBG_STOP_TRACE;
		case 19: return WOSDBG_STOP_TRAP;
		case 3:
		case 4: return WOSDBG_STOP_SEGV;
		case 2:
		case 6: return WOSDBG_STOP_BUS;
		case 8: return WOSDBG_STOP_FPE;
		default: return WOSDBG_STOP_OTHER;
	}
}

/* Memory the debugger may touch: the system's RAM and, where the PowerPC
 * shares the Amiga's address space, chip memory and the Kickstart ROM.
 * A read anywhere else does not always fault. On a PCI PowerPC card it can
 * hang the machine or hit a device register, and gdb reads wild addresses
 * on its own (unwinding past main). So everything else is refused. */
#define WOSDBG_MAX_RANGES 24

static struct {
	ULONG ulLower;
	ULONG ulUpper;
} s_pRanges[WOSDBG_MAX_RANGES];
static ULONG s_ulRangeCount;

static void addRange(ULONG ulLower, ULONG ulUpper)
{
	if(s_ulRangeCount < WOSDBG_MAX_RANGES && ulLower < ulUpper) {
		s_pRanges[s_ulRangeCount].ulLower = ulLower;
		s_pRanges[s_ulRangeCount].ulUpper = ulUpper;
		++s_ulRangeCount;
	}
}

/* exec structures by offset: they are laid out for the 68k (2-byte
 * alignment), and how the SDK's headers pack them for the PowerPC is not
 * something to depend on here. */
#define EXEC_MEMLIST 322 /* ExecBase.MemList.lh_Head */
#define MH_SUCC 0
#define MH_ATTRIBUTES 14
#define MH_LOWER 20
#define MH_UPPER 24
#define WOSDBG_MEMF_PPC 0x2000UL

static ULONG get32(ULONG ulAddr)
{
	const UBYTE *p = (const UBYTE *)ulAddr;

	return (ULONG)p[0] << 24 | (ULONG)p[1] << 16 | (ULONG)p[2] << 8 | p[3];
}

/** Collects the ranges from exec's memory list. Task context only. */
static void findRanges(void)
{
	/* Not *(4): on a PCI PowerPC card the PPC's address 4 is its own
	 * memory, not the Amiga's. The startup code got SysBase from the 68k. */
	ULONG ulFirst = get32((ULONG)SysBase + EXEC_MEMLIST);
	ULONG ulHeader, ulGuard;
	ULONG ulChipTop = 0;
	ULONG ulOwnMemory = 0;

	/* A card with memory of its own (MEMF_PPC: Sonnet and other PCI cards)
	 * does not share the Amiga's low addresses: a read of address 0 never
	 * comes back there. Only 32-bit RAM is touched on such a card. A
	 * CyberStorm PPC or Blizzard PPC sees everything the 68k sees. */
	ulHeader = ulFirst;
	for(ulGuard = 0; ulGuard < WOSDBG_MAX_RANGES; ++ulGuard) {
		if(!get32(ulHeader + MH_SUCC)) {
			break;
		}
		if((get32(ulHeader + MH_ATTRIBUTES) >> 16) & WOSDBG_MEMF_PPC) {
			ulOwnMemory = 1;
		}
		ulHeader = get32(ulHeader + MH_SUCC);
	}

	s_ulRangeCount = 0;
	ulHeader = ulFirst;
	for(ulGuard = 0; ulGuard < WOSDBG_MAX_RANGES; ++ulGuard) {
		ULONG ulSucc = get32(ulHeader + MH_SUCC);
		ULONG ulAttributes = get32(ulHeader + MH_ATTRIBUTES) >> 16;
		ULONG ulLower = get32(ulHeader + MH_LOWER);
		ULONG ulUpper = get32(ulHeader + MH_UPPER);

		if(!ulSucc) {
			break;
		}
		if(ulAttributes & MEMF_CHIP) {
			if(ulUpper > ulChipTop) {
				ulChipTop = ulUpper;
			}
		}
		else if(!ulOwnMemory || ulLower >= 0x01000000UL) {
			/* The header and what the system keeps below it are RAM too. */
			addRange(ulLower & ~0xFFFFUL, ulUpper);
		}
		ulHeader = ulSucc;
	}
	if(!ulOwnMemory) {
		addRange(0, ulChipTop);
		addRange(0x00F80000UL, 0x01000000UL);
	}
}

ULONG wosdbg_get_range(ULONG ulIndex, ULONG *pLower, ULONG *pUpper)
{
	if(ulIndex >= s_ulRangeCount) {
		return 0;
	}
	*pLower = s_pRanges[ulIndex].ulLower;
	*pUpper = s_pRanges[ulIndex].ulUpper;
	return 1;
}

static ULONG rangeLeft(ULONG ulAddr)
{
	ULONG i;

	for(i = 0; i < s_ulRangeCount; ++i) {
		if(ulAddr >= s_pRanges[i].ulLower && ulAddr < s_pRanges[i].ulUpper) {
			return s_pRanges[i].ulUpper - ulAddr;
		}
	}
	return 0;
}

ULONG wosdbg_read_mem(ULONG ulAddr, UBYTE *pDst, ULONG ulLen)
{
	ULONG i;
	ULONG ulLeft = rangeLeft(ulAddr);

	if(ulLen > ulLeft) {
		ulLen = ulLeft;
	}
	for(i = 0; i < ulLen; ++i) {
		if(!wosdbg_peek8(ulAddr + i, &pDst[i])) {
			break;
		}
	}
	return i;
}

ULONG wosdbg_write_mem(ULONG ulAddr, const UBYTE *pSrc, ULONG ulLen)
{
	ULONG i;
	ULONG ulLeft = rangeLeft(ulAddr);

	if(ulLen > ulLeft) {
		ulLen = ulLeft;
	}
	for(i = 0; i < ulLen; ++i) {
		if(!wosdbg_poke8(ulAddr + i, pSrc[i])) {
			break;
		}
	}
	if(i) {
		wosdbg_flush_code(ulAddr, i);
	}
	return i;
}

/**
 * The stopped task's life on the agent's stack. Returns to
 * wosdbg_park_entry, which traps to resume.
 */
void wosdbg_stop_c(void)
{
	struct WosDbgState *psS = &g_sWosDbg;
	tWosDbgHook cbHook = psS->cbHook;
	LONG lAction;
	ULONG ulInsn;

	for(;;) {
		lAction = cbHook ? cbHook(&psS->sCtx) : WOSDBG_KILL;
		if(lAction == WOSDBG_KILL) {
			exit(20);
		}
		/* A trap compiled into the program (wosdbg_break) is stepped over
		 * here; a debugger's own breakpoint has been taken out by now. */
		ulInsn = 0;
		if(
			wosdbg_read_mem(
				psS->sCtx.ec_UPC.ec_SRR0, (UBYTE *)&ulInsn, 4
			) == 4 && ulInsn == WOSDBG_TRAP_INSN
		) {
			psS->sCtx.ec_UPC.ec_SRR0 += 4;
			if(lAction == WOSDBG_STEP) {
				/* That was the step. */
				psS->ulRawExcId = EXCF_TRACE;
				continue;
			}
		}
		break;
	}
	psS->ulStep = (lAction == WOSDBG_STEP);
}

void wosdbg_set_hook(tWosDbgHook cbHook)
{
	g_sWosDbg.cbHook = cbHook;
}

static ULONG s_ulWaitAtStart = 1;

static LONG isRspMode(LONG lMode)
{
	return lMode == WOSDBG_MODE_TCP || lMode == WOSDBG_MODE_SERIAL ||
		lMode == WOSDBG_MODE_RAW;
}

/**
 * Reads ENV:WOSDBG: "tcp[:port]", "serial[:baud]" or "raw" stop at start
 * and wait for the debugger; with "late" appended ("tcplate:2159",
 * "rawlate") the program runs on and waits for it only when it stops;
 * "log" writes a crash report; "off".
 */
static LONG envMode(ULONG *pArg)
{
	const char *szEnv = getenv("WOSDBG");
	const char *szColon;

	*pArg = 0;
	s_ulWaitAtStart = 1;
	if(!szEnv || !szEnv[0]) {
		return WOSDBG_MODE_CRASHLOG;
	}
	if(strstr(szEnv, "late")) {
		s_ulWaitAtStart = 0;
	}
	szColon = strchr(szEnv, ':');
	if(szColon) {
		*pArg = strtoul(szColon + 1, 0, 10);
	}
	if(!strncmp(szEnv, "tcp", 3)) {
		return WOSDBG_MODE_TCP;
	}
	if(!strncmp(szEnv, "serial", 6)) {
		return WOSDBG_MODE_SERIAL;
	}
	if(!strncmp(szEnv, "raw", 3)) {
		return WOSDBG_MODE_RAW;
	}
	if(!strncmp(szEnv, "off", 3)) {
		return -1;
	}
	return WOSDBG_MODE_CRASHLOG;
}

LONG wosdbg_init(LONG lMode)
{
	struct WosDbgState *psS = &g_sWosDbg;
	struct TagItem pTags[8];
	ULONG ulArg = 0;

	if(psS->pExcHandle) {
		return 1;
	}
	if(lMode == WOSDBG_MODE_AUTO) {
		lMode = envMode(&ulArg);
		if(lMode < 0) {
			return 1;
		}
	}
	psS->lMode = lMode;
	findRanges();
	switch(lMode) {
		case WOSDBG_MODE_TCP:
		case WOSDBG_MODE_SERIAL:
		case WOSDBG_MODE_RAW:
			if(!wosdbg_rsp_open(lMode, ulArg)) {
				return 0;
			}
			psS->cbHook = wosdbg_rsp_hook;
			break;
		case WOSDBG_MODE_CRASHLOG:
			psS->cbHook = wosdbg_crashlog_hook;
			break;
		default:
			break;
	}

	psS->pTask = (APTR)FindTaskPPC(0);
	pTags[0].ti_Tag = EXCATTR_CODE;
	pTags[0].ti_Data = (ULONG)wosdbg_exc_handler;
	pTags[1].ti_Tag = EXCATTR_DATA;
	pTags[1].ti_Data = (ULONG)psS;
	pTags[2].ti_Tag = EXCATTR_TASK;
	pTags[2].ti_Data = (ULONG)psS->pTask;
	pTags[3].ti_Tag = EXCATTR_EXCID;
	pTags[3].ti_Data = EXCF_MCHECK | EXCF_DACCESS | EXCF_IACCESS |
		EXCF_ALIGN | EXCF_PROGRAM | EXCF_TRACE | EXCF_IABR;
	pTags[4].ti_Tag = EXCATTR_FLAGS;
	pTags[4].ti_Data = EXCF_LOCAL | EXCF_LARGECONTEXT;
	pTags[5].ti_Tag = EXCATTR_NAME;
	pTags[5].ti_Data = (ULONG)"wosdbg";
	pTags[6].ti_Tag = EXCATTR_PRI;
	pTags[6].ti_Data = 100;
	pTags[7].ti_Tag = TAG_DONE;
	pTags[7].ti_Data = 0;
	psS->pExcHandle = SetExcHandler(pTags);
	if(!psS->pExcHandle) {
		if(isRspMode(lMode)) {
			wosdbg_rsp_close();
		}
		return 0;
	}
	atexit(wosdbg_exit);
	if(
		(isRspMode(lMode)) &&
		s_ulWaitAtStart
	) {
		/* Stop here so the debugger can set its breakpoints. */
		wosdbg_break();
	}
	return 1;
}

void wosdbg_exit(void)
{
	struct WosDbgState *psS = &g_sWosDbg;

	if(psS->pExcHandle) {
		RemExcHandler(psS->pExcHandle);
		psS->pExcHandle = 0;
	}
	if(isRspMode(psS->lMode)) {
		wosdbg_rsp_close();
	}
}
