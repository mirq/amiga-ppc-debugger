/* dbg68k core: installing the trap handler, the stop on the agent's stack,
 * safe memory access, the program's segments. See dbg68k.h and, for the
 * cycle, dbg68k_asm.S.
 *
 * No C library is used: OS calls go through dbg68k_call() with the library
 * vector offset, so the agent links into libnix, clib2 and -nostdlib
 * programs alike.
 */
#include "dbg68k_int.h"
#include <exec/execbase.h>
#include <exec/memory.h>
#include <exec/tasks.h>
#include <dos/dosextens.h>

#define LVO_OPENLIBRARY -552
#define LVO_CLOSELIBRARY -414
#define LVO_FINDTASK -294
#define LVO_WAIT -318
#define LVO_CACHECLEARE -642
#define LVO_GETVAR -906
#define MAX_RANGES 24

struct Dbg68kRegs g_sDbg68kRegs;
volatile UBYTE g_ubDbg68kInStop;
ULONG g_ulDbg68kVector;
UWORD g_uwDbg68kFormat;
ULONG g_pDbg68kExtra[3];
ULONG g_ulDbg68kOldTrap;
ULONG g_ulDbg68kStackLimit;
ULONG g_ulDbg68kStackUpper;
ULONG g_ulDbg68kOwnStack;

APTR g_pDbg68kExec;
APTR g_pDbg68kDos;
LONG g_lDbg68kMode;
struct Dbg68kSeg g_pDbg68kSegs[DBG68K_MAX_SEGS];
ULONG g_ulDbg68kSegCount;
ULONG g_ulDbg68kTextBase, g_ulDbg68kDataBase, g_ulDbg68kBssBase;

static UBYTE s_pStack[DBG68K_STACK_SIZE];
static struct Task *s_psTask;
static tDbg68kExit s_cbExit;
static ULONG s_ulInstalled;
static ULONG s_ulWaitAtStart;
static ULONG s_ulPort;
static struct {
	ULONG ulLower;
	ULONG ulUpper;
} s_pRanges[MAX_RANGES];
static ULONG s_ulRangeCount;

/* One object per section, to find which segment is which. */
static ULONG s_ulAnchorData = 0x44424736UL;
static ULONG s_ulAnchorBss;

ULONG dbg68k_call(
	APTR pBase, LONG lOffset, ULONG ulD0, ULONG ulD1, ULONG ulD2, ULONG ulD3,
	ULONG ulD4, ULONG ulA0, ULONG ulA1, ULONG ulA2
)
{
	ULONG pRegs[8];

	pRegs[0] = ulD0;
	pRegs[1] = ulD1;
	pRegs[2] = ulD2;
	pRegs[3] = ulD3;
	pRegs[4] = ulD4;
	pRegs[5] = ulA0;
	pRegs[6] = ulA1;
	pRegs[7] = ulA2;
	return dbg68k_lvo(pBase, lOffset, pRegs);
}

ULONG dbg68k_strlen(const char *sz)
{
	ULONG ulLen = 0;

	while(sz[ulLen]) {
		++ulLen;
	}
	return ulLen;
}

LONG dbg68k_starts(const char *sz, const char *szPrefix)
{
	while(*szPrefix) {
		if(*sz++ != *szPrefix++) {
			return 0;
		}
	}
	return 1;
}

LONG dbg68k_equal(const char *szA, const char *szB)
{
	return dbg68k_starts(szA, szB) &&
		dbg68k_strlen(szA) == dbg68k_strlen(szB);
}

char *dbg68k_put(char *pDst, const char *sz)
{
	while(*sz) {
		*pDst++ = *sz++;
	}
	*pDst = 0;
	return pDst;
}

char *dbg68k_put_hex(char *pDst, ULONG ulValue, ULONG ulDigits)
{
	while(ulDigits--) {
		*pDst++ = "0123456789abcdef"[(ulValue >> (ulDigits * 4)) & 15];
	}
	*pDst = 0;
	return pDst;
}

char *dbg68k_put_dec(char *pDst, ULONG ulValue)
{
	char pTmp[12];
	ULONG ulLen = 0;

	do {
		pTmp[ulLen++] = (char)('0' + ulValue % 10);
		ulValue /= 10;
	} while(ulValue);
	while(ulLen) {
		*pDst++ = pTmp[--ulLen];
	}
	*pDst = 0;
	return pDst;
}

ULONG dbg68k_parse_dec(const char *sz)
{
	ULONG ulValue = 0;

	while(*sz >= '0' && *sz <= '9') {
		ulValue = ulValue * 10 + (ULONG)(*sz++ - '0');
	}
	return ulValue;
}

/* ---- memory the debugger may touch ---------------------------------- */

static void addRange(ULONG ulLower, ULONG ulUpper)
{
	if(s_ulRangeCount < MAX_RANGES && ulLower < ulUpper) {
		s_pRanges[s_ulRangeCount].ulLower = ulLower;
		s_pRanges[s_ulRangeCount].ulUpper = ulUpper;
		++s_ulRangeCount;
	}
}

/**
 * Collects the system's RAM from exec's memory list, plus the ROM. A read
 * of an address that is not there does not fault on most Amigas (and can
 * hang on some), so everything else is refused.
 */
static void findRanges(void)
{
	struct ExecBase *psExec = (struct ExecBase *)g_pDbg68kExec;
	struct MemHeader *psHeader;

	s_ulRangeCount = 0;
	for(
		psHeader = (struct MemHeader *)psExec->MemList.lh_Head;
		psHeader->mh_Node.ln_Succ;
		psHeader = (struct MemHeader *)psHeader->mh_Node.ln_Succ
	) {
		/* The header and what the system keeps below it are RAM too. */
		addRange(
			(ULONG)psHeader->mh_Lower & ~0xFFFFUL, (ULONG)psHeader->mh_Upper
		);
	}
	addRange(0x00F80000UL, 0x01000000UL);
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

ULONG dbg68k_read_mem(ULONG ulAddr, UBYTE *pDst, ULONG ulLen)
{
	ULONG i;
	ULONG ulLeft = rangeLeft(ulAddr);

	if(ulLen > ulLeft) {
		ulLen = ulLeft;
	}
	for(i = 0; i < ulLen; ++i) {
		if(!dbg68k_peek8(ulAddr + i, &pDst[i])) {
			break;
		}
	}
	return i;
}

ULONG dbg68k_write_mem(ULONG ulAddr, const UBYTE *pSrc, ULONG ulLen)
{
	ULONG i;
	ULONG ulLeft = rangeLeft(ulAddr);

	if(ulLen > ulLeft) {
		ulLen = ulLeft;
	}
	for(i = 0; i < ulLen; ++i) {
		if(!dbg68k_poke8(ulAddr + i, pSrc[i])) {
			break;
		}
	}
	if(i) {
		/* CACRF_ClearI | CACRF_ClearD */
		dbg68k_call(
			g_pDbg68kExec, LVO_CACHECLEARE, i, 0x0808, 0, 0, 0, ulAddr, 0, 0
		);
	}
	return i;
}

/* ---- the program's segments ----------------------------------------- */

static ULONG segBaseOf(ULONG ulAddr)
{
	ULONG i;

	for(i = 0; i < g_ulDbg68kSegCount; ++i) {
		if(
			ulAddr >= g_pDbg68kSegs[i].ulBase &&
			ulAddr < g_pDbg68kSegs[i].ulBase + g_pDbg68kSegs[i].ulSize
		) {
			return g_pDbg68kSegs[i].ulBase;
		}
	}
	return 0;
}

static ULONG walkSegs(BPTR pSeg)
{
	g_ulDbg68kSegCount = 0;
	while(pSeg && g_ulDbg68kSegCount < DBG68K_MAX_SEGS) {
		ULONG *pHead = (ULONG *)((ULONG)pSeg << 2);

		g_pDbg68kSegs[g_ulDbg68kSegCount].ulBase = (ULONG)(pHead + 1);
		g_pDbg68kSegs[g_ulDbg68kSegCount].ulSize = pHead[-1] - 8;
		++g_ulDbg68kSegCount;
		pSeg = (BPTR)pHead[0];
	}
	return segBaseOf((ULONG)&dbg68k_init);
}

/**
 * Finds where the loader put the program: the hunks of its segment list,
 * and which of them hold this file's code, data and BSS. gdb gets these as
 * the answer to qOffsets and relocates the executable's symbols with them.
 */
static void findSegs(void)
{
	struct Process *psProc = (struct Process *)s_psTask;
	ULONG ulText = 0;

	if(s_psTask->tc_Node.ln_Type != NT_PROCESS) {
		return;
	}
	if(psProc->pr_CLI) {
		struct CommandLineInterface *psCli =
			(struct CommandLineInterface *)((ULONG)psProc->pr_CLI << 2);
		ulText = walkSegs(psCli->cli_Module);
	}
	if(!ulText && psProc->pr_SegList) {
		ULONG *pArray = (ULONG *)((ULONG)psProc->pr_SegList << 2);
		ULONG i;

		for(i = 1; i <= pArray[0] && i < 8 && !ulText; ++i) {
			ulText = walkSegs((BPTR)pArray[i]);
		}
	}
	if(!ulText) {
		g_ulDbg68kSegCount = 0;
		return;
	}
	g_ulDbg68kTextBase = ulText;
	g_ulDbg68kDataBase = segBaseOf((ULONG)&s_ulAnchorData);
	g_ulDbg68kBssBase = segBaseOf((ULONG)&s_ulAnchorBss);
}

/* ---- the stop -------------------------------------------------------- */

const char *dbg68k_vector_name(ULONG ulVector)
{
	switch(ulVector) {
		case 2: return "access fault";
		case 3: return "address error";
		case 4: return "illegal instruction";
		case 5: return "division by zero";
		case 6: return "CHK";
		case 7: return "TRAPV";
		case 8: return "privilege violation";
		case 9: return "trace";
		case 10: return "line A";
		case 11: return "line F";
		default: return ulVector >= 32 && ulVector < 48 ? "TRAP" : "other";
	}
}

LONG dbg68k_stop_kind(void)
{
	UWORD uwInsn = 0;

	switch(g_ulDbg68kVector) {
		case 2: return DBG68K_STOP_SEGV;
		case 3: return DBG68K_STOP_BUS;
		case 4:
			/* Our breakpoint, or dbg68k_break() in the program. */
			if(
				dbg68k_read_mem(g_sDbg68kRegs.ulPc, (UBYTE *)&uwInsn, 2) == 2
				&& uwInsn == DBG68K_BREAK_INSN
			) {
				return DBG68K_STOP_TRAP;
			}
			return DBG68K_STOP_ILL;
		case 5:
		case 6:
		case 7: return DBG68K_STOP_FPE;
		case 9: return DBG68K_STOP_TRACE;
		default:
			return g_ulDbg68kVector >= 32 && g_ulDbg68kVector < 48 ?
				DBG68K_STOP_TRAP : DBG68K_STOP_ILL;
	}
}

ULONG dbg68k_fault_addr(void)
{
	switch(g_uwDbg68kFormat >> 12) {
		case 2:
		case 3:
		case 4: return g_pDbg68kExtra[0]; /* 68060 access fault: the address */
		case 7: return g_pDbg68kExtra[2]; /* 68040 */
		case 10:
		case 11: return g_pDbg68kExtra[1]; /* 68020/68030 */
		default: return 0;
	}
}

/**
 * The stopped task's life on the agent's stack. Returns to dbg68k_park,
 * which executes the ILLEGAL at dbg68k_resume.
 */
void dbg68k_stop_c(void)
{
	struct Dbg68kRegs *psRegs = &g_sDbg68kRegs;
	LONG lAction;
	UWORD uwInsn;

	psRegs->ulSr &= 0x00FFUL; /* the condition codes; no trace */
	for(;;) {
		if(g_lDbg68kMode == DBG68K_MODE_TCP) {
			lAction = dbg68k_rsp_hook(psRegs);
		}
		else {
			lAction = dbg68k_crashlog_hook(psRegs);
		}
		if(lAction == DBG68K_KILL) {
			tDbg68kExit cbExit = s_cbExit;

			dbg68k_exit();
			g_ubDbg68kInStop = 0;
			if(cbExit) {
				cbExit(20);
			}
			for(;;) {
				dbg68k_call(g_pDbg68kExec, LVO_WAIT, 0, 0, 0, 0, 0, 0, 0, 0);
			}
		}
		/* An ILLEGAL compiled into the program (dbg68k_break) is stepped
		 * over here; a debugger's own breakpoint is taken out by now. */
		uwInsn = 0;
		if(
			dbg68k_read_mem(psRegs->ulPc, (UBYTE *)&uwInsn, 2) == 2 &&
			uwInsn == DBG68K_BREAK_INSN
		) {
			psRegs->ulPc += 2;
			if(lAction == DBG68K_STEP) {
				g_ulDbg68kVector = 9; /* that was the step */
				continue;
			}
		}
		break;
	}
	if(lAction == DBG68K_STEP) {
		psRegs->ulSr |= 0x8000UL; /* T1: trace the next instruction */
	}
}

/**
 * Reads ENV:DBG68K: "tcp[:port]" stops at start and waits for gdb;
 * "tcplate[:port]" runs on and waits only when the program stops; "log"
 * (and unset) writes a crash report; "off".
 */
static LONG envMode(void)
{
	char pValue[32];
	const char *sz = pValue;
	LONG lLen;

	s_ulWaitAtStart = 1;
	s_ulPort = DBG68K_DEFAULT_PORT;
	if(!g_pDbg68kDos) {
		return DBG68K_MODE_CRASHLOG;
	}
	lLen = (LONG)dbg68k_call(
		g_pDbg68kDos, LVO_GETVAR, 0, (ULONG)"DBG68K", (ULONG)pValue,
		sizeof(pValue) - 1, 0, 0, 0, 0
	);
	if(lLen <= 0) {
		return DBG68K_MODE_CRASHLOG;
	}
	pValue[lLen] = 0;
	if(dbg68k_starts(sz, "off")) {
		return -1;
	}
	if(!dbg68k_starts(sz, "tcp")) {
		return DBG68K_MODE_CRASHLOG;
	}
	sz += 3;
	if(dbg68k_starts(sz, "late")) {
		s_ulWaitAtStart = 0;
		sz += 4;
	}
	if(*sz == ':' && dbg68k_parse_dec(sz + 1)) {
		s_ulPort = dbg68k_parse_dec(sz + 1);
	}
	return DBG68K_MODE_TCP;
}

DBG68K_API LONG dbg68k_init(LONG lMode, tDbg68kExit cbExit)
{
	if(s_ulInstalled) {
		return 1;
	}
	g_pDbg68kExec = *(APTR *)4UL;
	if(!(((struct ExecBase *)g_pDbg68kExec)->AttnFlags & AFF_68020)) {
		return 0;
	}
	g_pDbg68kDos = (APTR)dbg68k_call(
		g_pDbg68kExec, LVO_OPENLIBRARY, 36, 0, 0, 0, 0, 0,
		(ULONG)"dos.library", 0
	);
	s_ulWaitAtStart = 1;
	s_ulPort = DBG68K_DEFAULT_PORT;
	if(lMode == DBG68K_MODE_AUTO) {
		lMode = envMode();
		if(lMode < 0) {
			return 1;
		}
	}
	g_lDbg68kMode = lMode;
	s_cbExit = cbExit;
	s_psTask = (struct Task *)dbg68k_call(
		g_pDbg68kExec, LVO_FINDTASK, 0, 0, 0, 0, 0, 0, 0, 0
	);
	findRanges();
	findSegs();
	if(lMode == DBG68K_MODE_TCP && !dbg68k_io_open(s_ulPort)) {
		return 0;
	}
	g_ulDbg68kStackLimit = (ULONG)s_psTask->tc_SPLower + 8192;
	g_ulDbg68kStackUpper = (ULONG)s_psTask->tc_SPUpper;
	g_ulDbg68kOwnStack = (ULONG)&s_pStack[DBG68K_STACK_SIZE - 16];
	g_ubDbg68kInStop = 0;
	g_ulDbg68kOldTrap = (ULONG)s_psTask->tc_TrapCode;
	s_psTask->tc_TrapCode = (APTR)dbg68k_trap;
	s_ulInstalled = 1;
	if(lMode == DBG68K_MODE_TCP && s_ulWaitAtStart) {
		/* Stop here so the debugger can set its breakpoints. */
		dbg68k_break();
	}
	return 1;
}

DBG68K_API void dbg68k_exit(void)
{
	if(!s_ulInstalled) {
		return;
	}
	s_ulInstalled = 0;
	s_psTask->tc_TrapCode = (APTR)g_ulDbg68kOldTrap;
	if(g_lDbg68kMode == DBG68K_MODE_TCP) {
		dbg68k_rsp_close();
	}
	if(g_pDbg68kDos) {
		dbg68k_call(
			g_pDbg68kExec, LVO_CLOSELIBRARY, 0, 0, 0, 0, 0, 0,
			(ULONG)g_pDbg68kDos, 0
		);
		g_pDbg68kDos = 0;
	}
}
