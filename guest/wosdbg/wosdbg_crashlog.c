/* wosdbg crash logger: the stop hook when no debugger is attached. Writes a
 * line-oriented report the host can symbolicate (wosdbg_symbolicate) to
 * ENV:WOSDBG_LOG's file or "T:wosdbg-crash.txt", and to stderr, then ends
 * the program.
 */
#include "wosdbg_int.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define CRASH_STACK_WORDS 96
#define CRASH_CODE_WORDS 16
#define CRASH_MAX_FRAMES 48

#define CRASH_TEXT_SIZE 8192

/* The report is put together in memory and written with one call: every
 * write is a 68k round trip. */
static char s_pText[CRASH_TEXT_SIZE];
static ULONG s_ulTextLen;

static void emit(const char *szFormat, ...)
{
	va_list sArgs;
	LONG lLen;

	if(s_ulTextLen >= CRASH_TEXT_SIZE - 1) {
		return;
	}
	va_start(sArgs, szFormat);
	lLen = vsnprintf(
		&s_pText[s_ulTextLen], CRASH_TEXT_SIZE - s_ulTextLen, szFormat, sArgs
	);
	va_end(sArgs);
	if(lLen > 0) {
		s_ulTextLen += (ULONG)lLen;
		if(s_ulTextLen > CRASH_TEXT_SIZE - 1) {
			s_ulTextLen = CRASH_TEXT_SIZE - 1;
		}
	}
}

static ULONG readWord(ULONG ulAddr, ULONG *pOut)
{
	return wosdbg_read_mem(ulAddr, (UBYTE *)pOut, 4) == 4;
}

/**
 * Puts the report of the current stop into s_pText.
 * @param psCtx The stopped task's registers.
 */
static void buildReport(struct EXCContext *psCtx)
{
	struct WosDbgAnchors sAnchors;
	ULONG ulBit = wosdbg_stop_exc_bit();
	ULONG ulSp, ulWord, ulLr, i;

	s_ulTextLen = 0;
	wosdbg_get_anchors(&sAnchors);
	emit("WOSDBG-CRASH 1\n");
	emit("exception=%lu name=%s rawid=%08lx\n", ulBit,
		wosdbg_exc_name(ulBit), g_sWosDbg.ulRawExcId
	);
	emit("pc=%08lx lr=%08lx ctr=%08lx msr=%08lx srr1=%08lx\n",
		psCtx->ec_UPC.ec_SRR0, psCtx->ec_LR, psCtx->ec_CTR,
		psCtx->ec_SRR1, g_sWosDbg.ulRawSrr1
	);
	emit("dar=%08lx dsisr=%08lx cr=%08lx xer=%08lx fpscr=%08lx\n",
		psCtx->ec_DAR, psCtx->ec_DSISR, psCtx->ec_CR, psCtx->ec_XER,
		psCtx->ec_FPSCR
	);
	for(i = 0; i < 32; i += 4) {
		emit("r%lu=%08lx r%lu=%08lx r%lu=%08lx r%lu=%08lx\n",
			i, psCtx->ec_GPR[i], i + 1, psCtx->ec_GPR[i + 1],
			i + 2, psCtx->ec_GPR[i + 2], i + 3, psCtx->ec_GPR[i + 3]
		);
	}
	emit("anchor text=%08lx rodata=%08lx data=%08lx bss=%08lx\n",
		sAnchors.ulText, sAnchors.ulRodata, sAnchors.ulData, sAnchors.ulBss
	);

	/* The back chain: 0(sp) = caller's sp, 4(caller's sp) = return address. */
	ulSp = psCtx->ec_GPR[1];
	for(i = 0; i < CRASH_MAX_FRAMES; ++i) {
		ULONG ulNext;
		if(!readWord(ulSp, &ulNext) || !ulNext || ulNext <= ulSp) {
			break;
		}
		if(!readWord(ulNext + 4, &ulLr)) {
			break;
		}
		emit("frame sp=%08lx ret=%08lx\n", ulNext, ulLr);
		ulSp = ulNext;
	}

	emit("code %08lx", psCtx->ec_UPC.ec_SRR0 - 4 * CRASH_CODE_WORDS / 2);
	for(i = 0; i < CRASH_CODE_WORDS; ++i) {
		ULONG ulAt = psCtx->ec_UPC.ec_SRR0 - 4 * CRASH_CODE_WORDS / 2 + 4 * i;
		if(readWord(ulAt, &ulWord)) {
			emit(" %08lx", ulWord);
		}
		else {
			emit(" ????????");
		}
	}
	emit("\nstack %08lx", psCtx->ec_GPR[1]);
	for(i = 0; i < CRASH_STACK_WORDS; ++i) {
		if(!readWord(psCtx->ec_GPR[1] + 4 * i, &ulWord)) {
			break;
		}
		emit(" %08lx", ulWord);
	}
	emit("\nWOSDBG-END\n");
}

LONG wosdbg_crashlog_hook(struct EXCContext *psCtx)
{
	const char *szName = getenv("WOSDBG_LOG");
	FILE *pFile;

	if(!szName || !szName[0]) {
		szName = "T:wosdbg-crash.txt";
	}
	buildReport(psCtx);
	pFile = fopen(szName, "w");
	if(pFile) {
		fwrite(s_pText, 1, s_ulTextLen, pFile);
		fclose(pFile);
	}
	fwrite(s_pText, 1, s_ulTextLen, stderr);
	fflush(stderr);
	return WOSDBG_KILL;
}
