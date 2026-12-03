/* pairppc: the PowerPC half of the two-CPU debug test. Sends requests to
 * the 68k server pair68k (message port "wosdbg.pair") and prints the
 * answers; the last request, 0, ends the server.
 */
#include <stdio.h>
#include <string.h>
#include <exec/ports.h>
#include <powerpc/powerpc_protos.h>
#include <proto/exec.h>
#include "wosdbg.h"
#include "wos_platform.h"

/* The 68k's struct Message plus the payload, laid out as the 68k sees it
 * (the SDK's structures are not packed for the PowerPC). */
struct PairMsg {
	ULONG ulSucc;
	ULONG ulPred;
	UBYTE ubType;
	BYTE bPri;
	ULONG ulName;
	ULONG ulReplyPort;
	UWORD uwLength;
	ULONG ulRequest;
	ULONG ulReply;
} __attribute__((packed));

static struct PairMsg s_sMsg __attribute__((aligned(32)));
ULONG g_ulLastReply;

__attribute__((noinline)) static ULONG send_request(
	struct MsgPort *psServer, struct MsgPort *psReply, ULONG ulValue
)
{
	memset(&s_sMsg, 0, sizeof(s_sMsg));
	s_sMsg.ubType = 5; /* NT_MESSAGE */
	s_sMsg.ulReplyPort = (ULONG)psReply;
	s_sMsg.uwLength = sizeof(s_sMsg);
	s_sMsg.ulRequest = ulValue;
	wos_cache_flush(&s_sMsg, sizeof(s_sMsg));
	PutMsg(psServer, (struct Message *)&s_sMsg);
	WaitPort(psReply);
	GetMsg(psReply);
	wos_cache_flush(&s_sMsg, sizeof(s_sMsg));
	g_ulLastReply = s_sMsg.ulReply;
	return g_ulLastReply;
}

int main(void)
{
	static const ULONG s_pValues[] = {5, 9, 0};
	struct MsgPort *psReply, *psServer = 0;
	ULONG i;

	if(!wosdbg_init(WOSDBG_MODE_AUTO)) {
		printf("pairppc: wosdbg_init failed\n");
		return 20;
	}
	psReply = CreateMsgPort();
	for(i = 0; i < 300 && !psServer; ++i) {
		psServer = FindPort("wosdbg.pair");
		if(!psServer) {
			wos_delay_us(100000);
		}
	}
	if(!psReply || !psServer) {
		printf("pairppc: no server port\n");
		return 10;
	}
	for(i = 0; i < 3; ++i) {
		ULONG ulReply = send_request(psServer, psReply, s_pValues[i]);
		printf("pairppc: %lu -> %lu\n", s_pValues[i], ulReply);
	}
	DeleteMsgPort(psReply);
	return 0;
}
