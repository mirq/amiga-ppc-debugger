/* crashtest: a program that goes wrong on request, to exercise wosdbg.
 *   crashtest [null|wild|trap|ill|loop|ok]
 * With ENV:WOSDBG unset it writes a crash report (T:wosdbg-crash.txt, or
 * ENV:WOSDBG_LOG); with "tcp[:port]" or "serial[:baud]" it waits for gdb.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wosdbg.h"

struct Item {
	ULONG ulId;
	ULONG *pValue;
};

static ULONG s_ulCounter;

__attribute__((noinline)) static ULONG leaf(struct Item *psItem, ULONG ulAdd)
{
	ULONG ulSum = psItem->ulId + ulAdd;

	*psItem->pValue = ulSum; /* faults when pValue is wild */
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

__attribute__((noinline)) static void spin(ULONG ulRounds)
{
	ULONG i;

	for(i = 0; i < ulRounds; ++i) {
		s_ulCounter += i ^ (s_ulCounter >> 3);
	}
}

int main(int argc, char **argv)
{
	const char *szWhat = argc > 1 ? argv[1] : "wild";
	struct Item sItem;
	ULONG ulStore = 0;

	if(!wosdbg_init(WOSDBG_MODE_AUTO)) {
		printf("crashtest: wosdbg_init failed\n");
		return 20;
	}
	sItem.ulId = 42;
	sItem.pValue = &ulStore;
	printf("crashtest: %s\n", szWhat);
	fflush(stdout);

	if(!strcmp(szWhat, "wild")) {
		sItem.pValue = (ULONG *)0xDEADBEECUL;
	}
	else if(!strcmp(szWhat, "null")) {
		sItem.pValue = 0;
	}
	else if(!strcmp(szWhat, "trap")) {
		wosdbg_break();
	}
	else if(!strcmp(szWhat, "ill")) {
		__asm__ __volatile__(".long 0x00000000");
	}
	else if(!strcmp(szWhat, "loop")) {
		spin(200000000UL);
	}
	spin(1000);
	printf(
		"crashtest: result %lu, counter %lu\n", middle(&sItem, 3), s_ulCounter
	);
	return 0;
}
