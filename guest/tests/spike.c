/* Spike: does the park/resume cycle work on this powerpc.library?
 * Prints what it sees; the last line is "SPIKE PASS" or "SPIKE FAIL".
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wosdbg.h"

static volatile ULONG s_ulStops;
static volatile ULONG s_ulSteps;
static volatile ULONG s_ulFaults;
static ULONG s_ulLastPc;
static ULONG s_ulBadPeek;
static ULONG s_ulStepDelta;

static LONG spikeHook(struct EXCContext *psCtx)
{
	ULONG ulPc = psCtx->ec_UPC.ec_SRR0;
	UBYTE ubByte;

	++s_ulStops;
	printf(
		"stop %lu: excid=%08lx pc=%08lx srr1=%08lx dar=%08lx r1=%08lx "
		"r3=%08lx lr=%08lx\n",
		s_ulStops, psCtx->ec_ExcID, ulPc, psCtx->ec_SRR1, psCtx->ec_DAR,
		psCtx->ec_GPR[1], psCtx->ec_GPR[3], psCtx->ec_LR
	);
	fflush(stdout);

	if(s_ulStops == 1) {
		/* The compiled-in trap: prove memory access and bad-address reads. */
		s_ulBadPeek = wosdbg_read_mem(0xDEADBEECUL, &ubByte, 1);
		printf("  peek bad address -> %lu (want 0)\n", s_ulBadPeek);
		psCtx->ec_GPR[20] = 0x12345678UL;
		s_ulLastPc = ulPc;
		return WOSDBG_STEP;
	}
	if(s_ulStops <= 4) {
		/* Three single steps. */
		++s_ulSteps;
		s_ulStepDelta += ulPc - s_ulLastPc;
		s_ulLastPc = ulPc;
		return s_ulStops < 4 ? WOSDBG_STEP : WOSDBG_CONTINUE;
	}
	/* The fault: skip the faulting store. */
	++s_ulFaults;
	psCtx->ec_UPC.ec_SRR0 = ulPc + 4;
	return WOSDBG_CONTINUE;
}

int main(int argc, char **argv)
{
	volatile ULONG *pBad = (volatile ULONG *)0xDEADBEECUL;
	ULONG ulSeen;
	int ok = 1;

	(void)argc;
	(void)argv;
	wosdbg_set_hook(spikeHook);
	if(!wosdbg_init(WOSDBG_MODE_HOOK)) {
		printf("wosdbg_init failed\nSPIKE FAIL\n");
		return 20;
	}
	{
		ULONG i, ulLower, ulUpper;

		for(i = 0; wosdbg_get_range(i, &ulLower, &ulUpper); ++i) {
			printf("range %lu: %08lx-%08lx\n", i, ulLower, ulUpper);
		}
		printf("main at %08lx\n", (ULONG)&main);
	}
	printf("handler installed; trapping\n");
	fflush(stdout);

	__asm__ __volatile__(
		"li 20,0; trap; nop; nop; nop; nop; mr %0,20" : "=r"(ulSeen) : : "r20"
	);
	printf("back from trap: r20=%08lx steps=%lu\n", ulSeen, s_ulSteps);
	fflush(stdout);

	*pBad = 1;
	printf("back from fault: faults=%lu\n", s_ulFaults);

	if(ulSeen != 0x12345678UL) {
		printf("FAIL: register edit lost\n");
		ok = 0;
	}
	if(s_ulSteps != 3) {
		printf("FAIL: steps=%lu, want 3\n", s_ulSteps);
		ok = 0;
	}
	if(s_ulStepDelta != 12) {
		printf("FAIL: step distance %lu, want 12\n", s_ulStepDelta);
		ok = 0;
	}
	if(s_ulBadPeek != 0) {
		printf("FAIL: bad peek did not fail\n");
		ok = 0;
	}
	if(s_ulFaults != 1) {
		printf("NOTE: faults=%lu (0 if the address is mapped)\n", s_ulFaults);
	}
	printf(ok ? "SPIKE PASS\n" : "SPIKE FAIL\n");
	return ok ? 0 : 10;
}
