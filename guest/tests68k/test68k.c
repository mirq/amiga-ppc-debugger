/* test68k: a 68k program that goes wrong on request, to exercise dbg68k.
 *   test68k [ok|ill|div|odd|break]
 * With ENV:DBG68K unset it writes a crash report (T:dbg68k-crash.txt, or
 * ENV:DBG68K_LOG); with "tcp[:port]" it waits for gdb (default port 2160).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <exec/types.h>
#include "dbg68k.h"

struct Item {
	ULONG ulId;
	ULONG *pValue;
};

static ULONG s_ulCounter;
ULONG g_ulDivisor = 1;

__attribute__((noinline)) static ULONG leaf(struct Item *psItem, ULONG ulAdd)
{
	ULONG ulSum = psItem->ulId + ulAdd;

	*psItem->pValue = ulSum / g_ulDivisor; /* traps when g_ulDivisor is 0 */
	++s_ulCounter;
	return ulSum;
}

__attribute__((noinline))
static ULONG middle(struct Item *psItem, ULONG ulDepth)
{
	ULONG ulLocal = ulDepth * 3;

	if(ulDepth) {
		return middle(psItem, ulDepth - 1) + ulLocal;
	}
	return leaf(psItem, ulLocal + 7);
}

int main(int argc, char **argv)
{
	const char *szWhat = argc > 1 ? argv[1] : "ok";
	struct Item sItem;
	ULONG ulStore = 0;
	ULONG ulResult;

	if(!dbg68k_init(DBG68K_MODE_AUTO, exit)) {
		printf("test68k: dbg68k_init failed\n");
		return 20;
	}
	sItem.ulId = 42;
	sItem.pValue = &ulStore;
	printf("test68k: %s\n", szWhat);
	fflush(stdout);

	if(!strcmp(szWhat, "div")) {
		g_ulDivisor = 0;
	}
	else if(!strcmp(szWhat, "odd")) {
		sItem.pValue = (ULONG *)0xDEADBEEFUL; /* odd: fine on a 68020+ */
	}
	else if(!strcmp(szWhat, "ill")) {
		__asm__ __volatile__(".word 0x4afa"); /* BGND: illegal on a 680x0 */
	}
	else if(!strcmp(szWhat, "break")) {
		dbg68k_break();
	}
	ulResult = middle(&sItem, 3);
	printf(
		"test68k: result %lu, counter %lu\n", (unsigned long)ulResult,
		(unsigned long)s_ulCounter
	);
	dbg68k_exit();
	return 0;
}
