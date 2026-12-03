/* pair68k: the 68k half of the two-CPU debug test. A server on the public
 * message port "wosdbg.pair": every message carries a request, the answer
 * is request * 2 + 1. A request of 0 ends it. The client is pairppc.wos.
 */
#include <stdio.h>
#include <stdlib.h>
#include <exec/ports.h>
#include <proto/exec.h>
#include "dbg68k.h"

struct PairMsg {
	struct Message sMsg;
	ULONG ulRequest;
	ULONG ulReply;
};

static ULONG s_ulServed;

__attribute__((noinline)) static ULONG handle_request(struct PairMsg *psMsg)
{
	ULONG ulReply = psMsg->ulRequest * 2 + 1;

	psMsg->ulReply = ulReply;
	++s_ulServed;
	return psMsg->ulRequest;
}

int main(void)
{
	struct MsgPort *psPort;
	struct PairMsg *psMsg;
	ULONG ulQuit = 0;

	if(!dbg68k_init(DBG68K_MODE_AUTO, exit)) {
		printf("pair68k: dbg68k_init failed\n");
		return 20;
	}
	psPort = CreateMsgPort();
	if(!psPort) {
		return 20;
	}
	psPort->mp_Node.ln_Name = "wosdbg.pair";
	psPort->mp_Node.ln_Pri = 0;
	AddPort(psPort);
	while(!ulQuit) {
		WaitPort(psPort);
		while((psMsg = (struct PairMsg *)GetMsg(psPort))) {
			if(!handle_request(psMsg)) {
				ulQuit = 1;
			}
			ReplyMsg(&psMsg->sMsg);
		}
	}
	RemPort(psPort);
	DeleteMsgPort(psPort);
	printf("pair68k: served %lu requests\n", (unsigned long)s_ulServed);
	dbg68k_exit();
	return 0;
}
