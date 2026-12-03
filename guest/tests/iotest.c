/* iotest: many small 68k calls (unbuffered stderr), outside or inside a stop.
 *   iotest plain N | calls N | nil N | park N | fault N
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "wosdbg.h"

static ULONG s_ulCount;

static void chatter(const char *szTag)
{
	ULONG i;

	for(i = 0; i < s_ulCount; ++i) {
		fprintf(stderr, "%s %lu\n", szTag, i);
	}
}

static LONG hook(struct EXCContext *psCtx)
{
	chatter("park");
	if(psCtx->ec_DAR == 0xDEADBEECUL && psCtx->ec_ExcID == EXCF_DACCESS) {
		psCtx->ec_UPC.ec_SRR0 += 4;
	}
	return WOSDBG_CONTINUE;
}

int main(int argc, char **argv)
{
	const char *szWhat = argc > 1 ? argv[1] : "plain";

	s_ulCount = argc > 2 ? strtoul(argv[2], 0, 10) : 1000;
	if(!strcmp(szWhat, "calls")) {
		/* Run68K with no I/O behind it. */
		ULONG i;
		volatile APTR pTask = 0;

		for(i = 0; i < s_ulCount; ++i) {
			pTask = FindTask(0);
			if(i % 500 == 0) {
				printf("calls %lu\n", i);
				fflush(stdout);
			}
		}
		(void)pTask;
	}
	else if(!strcmp(szWhat, "nil")) {
		/* dos.library packets, no file system or console. */
		BPTR pFile = Open("NIL:", MODE_NEWFILE);
		ULONG i;

		for(i = 0; i < s_ulCount; ++i) {
			Write(pFile, "x", 1);
		}
		Close(pFile);
	}
	else if(!strcmp(szWhat, "plain")) {
		chatter("plain");
	}
	else {
		wosdbg_set_hook(hook);
		if(!wosdbg_init(WOSDBG_MODE_HOOK)) {
			return 20;
		}
		if(!strcmp(szWhat, "park")) {
			wosdbg_break();
		}
		else {
			*(volatile ULONG *)0xDEADBEECUL = 1;
		}
	}
	fprintf(stderr, "IOTEST DONE\n");
	return 0;
}
