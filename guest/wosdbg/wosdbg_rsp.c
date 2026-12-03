/* wosdbg GDB remote serial protocol stub: the stop hook when a debugger is
 * used. Speaks to a stock PowerPC gdb ("target remote").
 *
 * Registers (gdb's default 32-bit PowerPC layout): 0-31 r0-r31, 32-63
 * f0-f31 (8 bytes each), 64 pc, 65 msr, 66 cr, 67 lr, 68 ctr, 69 xer,
 * 70 fpscr.
 *
 * Extras: qWosdbg.Sync:NONCE echoes the nonce (line resynchronisation);
 * "monitor anchors" (qRcmd) and qWosdbg.Anchors report the runtime
 * addresses of the section anchors, from which the host works out the
 * -s .text/.rodata/.data/.bss addresses for add-symbol-file.
 */
#include "wosdbg_int.h"
#include "wosdbg_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RSP_PKT_SIZE 4096
#define RSP_MAX_BREAKS 64
#define RSP_NUM_REGS 71

struct Break {
	ULONG ulAddr;
	ULONG ulSaved;
	ULONG ulUsed;
};

static char s_pIn[RSP_PKT_SIZE + 8];
static char s_pOut[RSP_PKT_SIZE + 8];
static UBYTE s_pFrame[RSP_PKT_SIZE + 8];
static UBYTE s_pMem[RSP_PKT_SIZE / 2];
static struct Break s_pBreaks[RSP_MAX_BREAKS];
static ULONG s_ulNoAck;
static ULONG s_ulRunning; /* a c/s was answered with nothing yet */
static ULONG s_ulInLen;

static const char s_pHex[] = "0123456789abcdef";

static LONG hexVal(char c)
{
	if(c >= '0' && c <= '9') { return c - '0'; }
	if(c >= 'a' && c <= 'f') { return c - 'a' + 10; }
	if(c >= 'A' && c <= 'F') { return c - 'A' + 10; }
	return -1;
}

static char *putHexBytes(char *pDst, const UBYTE *pSrc, ULONG ulLen)
{
	while(ulLen--) {
		*pDst++ = s_pHex[*pSrc >> 4];
		*pDst++ = s_pHex[*pSrc++ & 15];
	}
	*pDst = 0;
	return pDst;
}

static ULONG getHexBytes(const char *pSrc, UBYTE *pDst, ULONG ulMax)
{
	ULONG ulLen = 0;

	while(ulLen < ulMax && hexVal(pSrc[0]) >= 0 && hexVal(pSrc[1]) >= 0) {
		pDst[ulLen++] = (UBYTE)(hexVal(pSrc[0]) << 4 | hexVal(pSrc[1]));
		pSrc += 2;
	}
	return ulLen;
}

static ULONG getHexNum(const char **ppSrc)
{
	ULONG ulVal = 0;

	while(hexVal(**ppSrc) >= 0) {
		ulVal = ulVal << 4 | (ULONG)hexVal(**ppSrc);
		++*ppSrc;
	}
	return ulVal;
}

/**
 * Receives one packet into s_pIn (0-terminated, length in s_ulInLen).
 * @return 1 for a packet, 0 when the link is gone.
 */
static LONG getPacket(void)
{
	for(;;) {
		LONG c;
		ULONG ulLen = 0;
		UBYTE ubSum = 0;
		LONG lHi, lLo;

		do {
			c = wosdbg_io_getc();
			if(c < 0) {
				return 0;
			}
		} while(c != '$');
		for(;;) {
			c = wosdbg_io_getc();
			if(c < 0) {
				return 0;
			}
			if(c == '#') {
				break;
			}
			if(c == '$') {
				ulLen = 0;
				ubSum = 0;
				continue;
			}
			if(ulLen < RSP_PKT_SIZE) {
				s_pIn[ulLen++] = (char)c;
			}
			ubSum += (UBYTE)c;
		}
		s_pIn[ulLen] = 0;
		s_ulInLen = ulLen;
		lHi = wosdbg_io_getc();
		lLo = wosdbg_io_getc();
		if(lHi < 0 || lLo < 0) {
			return 0;
		}
		if(s_ulNoAck) {
			return 1;
		}
		if((hexVal((char)lHi) << 4 | hexVal((char)lLo)) == ubSum) {
			wosdbg_io_write((const UBYTE *)"+", 1);
			return 1;
		}
		wosdbg_io_write((const UBYTE *)"-", 1);
	}
}

/**
 * Sends s_pOut as one packet and waits for its acknowledgement.
 * @return 1 when sent, 0 when the link is gone.
 */
static LONG putPacket(void)
{
	ULONG ulLen = strlen(s_pOut);
	UBYTE ubSum = 0;
	ULONG i;
	LONG c;

	s_pFrame[0] = '$';
	for(i = 0; i < ulLen; ++i) {
		s_pFrame[1 + i] = (UBYTE)s_pOut[i];
		ubSum += (UBYTE)s_pOut[i];
	}
	s_pFrame[1 + ulLen] = '#';
	s_pFrame[2 + ulLen] = (UBYTE)s_pHex[ubSum >> 4];
	s_pFrame[3 + ulLen] = (UBYTE)s_pHex[ubSum & 15];
	for(;;) {
		if(!wosdbg_io_write(s_pFrame, ulLen + 4)) {
			return 0;
		}
		if(s_ulNoAck) {
			return 1;
		}
		do {
			c = wosdbg_io_getc();
			if(c < 0) {
				return 0;
			}
		} while(c != '+' && c != '-');
		if(c == '+') {
			return 1;
		}
	}
}

static void reply(const char *szText)
{
	strcpy(s_pOut, szText);
}

/** Where register ulNum lives in the context and how big it is. */
static UBYTE *regPtr(struct EXCContext *psCtx, ULONG ulNum, ULONG *pSize)
{
	*pSize = 4;
	if(ulNum < 32) { return (UBYTE *)&psCtx->ec_GPR[ulNum]; }
	if(ulNum < 64) { *pSize = 8; return (UBYTE *)&psCtx->ec_FPR[ulNum - 32]; }
	switch(ulNum) {
		case 64: return (UBYTE *)&psCtx->ec_UPC.ec_SRR0;
		case 65: return (UBYTE *)&psCtx->ec_SRR1;
		case 66: return (UBYTE *)&psCtx->ec_CR;
		case 67: return (UBYTE *)&psCtx->ec_LR;
		case 68: return (UBYTE *)&psCtx->ec_CTR;
		case 69: return (UBYTE *)&psCtx->ec_XER;
		case 70: return (UBYTE *)&psCtx->ec_FPSCR;
		default: return 0;
	}
}

static void stopReply(void)
{
	ULONG ulSig;

	switch(wosdbg_stop_kind()) {
		case WOSDBG_STOP_TRAP:
		case WOSDBG_STOP_TRACE: ulSig = 5; break;
		case WOSDBG_STOP_SEGV: ulSig = 11; break;
		case WOSDBG_STOP_BUS: ulSig = 10; break;
		case WOSDBG_STOP_ILL: ulSig = 4; break;
		case WOSDBG_STOP_FPE: ulSig = 8; break;
		default: ulSig = 6; break;
	}
	sprintf(s_pOut, "T%02lxthread:1;", ulSig);
}

static void clearBreaks(void)
{
	ULONG i;

	for(i = 0; i < RSP_MAX_BREAKS; ++i) {
		if(s_pBreaks[i].ulUsed) {
			wosdbg_write_mem(
				s_pBreaks[i].ulAddr, (UBYTE *)&s_pBreaks[i].ulSaved, 4
			);
			s_pBreaks[i].ulUsed = 0;
		}
	}
}

static LONG setBreak(ULONG ulAddr)
{
	ULONG ulTrap = WOSDBG_TRAP_INSN;
	ULONG i, ulFree = RSP_MAX_BREAKS;

	for(i = 0; i < RSP_MAX_BREAKS; ++i) {
		if(s_pBreaks[i].ulUsed && s_pBreaks[i].ulAddr == ulAddr) {
			return 1;
		}
		if(!s_pBreaks[i].ulUsed && ulFree == RSP_MAX_BREAKS) {
			ulFree = i;
		}
	}
	if(ulFree == RSP_MAX_BREAKS) {
		return 0;
	}
	if(wosdbg_read_mem(ulAddr, (UBYTE *)&s_pBreaks[ulFree].ulSaved, 4) != 4) {
		return 0;
	}
	if(wosdbg_write_mem(ulAddr, (UBYTE *)&ulTrap, 4) != 4) {
		return 0;
	}
	s_pBreaks[ulFree].ulAddr = ulAddr;
	s_pBreaks[ulFree].ulUsed = 1;
	return 1;
}

static LONG clearBreak(ULONG ulAddr)
{
	ULONG i;

	for(i = 0; i < RSP_MAX_BREAKS; ++i) {
		if(s_pBreaks[i].ulUsed && s_pBreaks[i].ulAddr == ulAddr) {
			wosdbg_write_mem(ulAddr, (UBYTE *)&s_pBreaks[i].ulSaved, 4);
			s_pBreaks[i].ulUsed = 0;
			return 1;
		}
	}
	return 1;
}

static void anchorsText(char *pDst)
{
	struct WosDbgAnchors sAnchors;

	wosdbg_get_anchors(&sAnchors);
	sprintf(
		pDst, "text=%08lx;rodata=%08lx;data=%08lx;bss=%08lx",
		sAnchors.ulText, sAnchors.ulRodata, sAnchors.ulData, sAnchors.ulBss
	);
}

static void handleQuery(void)
{
	if(!strncmp(s_pIn, "qSupported", 10)) {
		/* No-ack only where the link itself is reliable. */
		sprintf(
			s_pOut, "PacketSize=%x%s", RSP_PKT_SIZE - 16,
			g_sWosDbg.lMode == WOSDBG_MODE_TCP ? ";QStartNoAckMode+" : ""
		);
	}
	else if(!strcmp(s_pIn, "qAttached")) {
		reply("1");
	}
	else if(!strcmp(s_pIn, "qC")) {
		reply("QC1");
	}
	else if(!strcmp(s_pIn, "qfThreadInfo")) {
		reply("m1");
	}
	else if(!strcmp(s_pIn, "qsThreadInfo")) {
		reply("l");
	}
	else if(!strncmp(s_pIn, "qSymbol", 7)) {
		reply("OK");
	}
	else if(!strcmp(s_pIn, "qWosdbg.Anchors")) {
		anchorsText(s_pOut);
	}
	else if(!strncmp(s_pIn, "qWosdbg.Sync:", 13)) {
		/* The host's proxy sends this with a nonce to find the end of
		 * whatever an earlier session left on a serial line. */
		sprintf(s_pOut, "WosdbgSync:%.32s", s_pIn + 13);
	}
	else if(!strncmp(s_pIn, "qRcmd,", 6)) {
		char pCmd[64];
		char pText[160];
		ULONG ulLen = getHexBytes(s_pIn + 6, (UBYTE *)pCmd, sizeof(pCmd) - 1);

		pCmd[ulLen] = 0;
		if(!strncmp(pCmd, "anchors", 7)) {
			anchorsText(pText);
			strcat(pText, "\n");
		}
		else {
			strcpy(pText, "wosdbg monitor commands: anchors\n");
		}
		putHexBytes(s_pOut, (const UBYTE *)pText, strlen(pText));
	}
	else {
		reply("");
	}
}

/**
 * Serves the debugger until it resumes the task.
 * @param psCtx The stopped task's registers.
 * @return WOSDBG_CONTINUE, WOSDBG_STEP or WOSDBG_KILL.
 */
static LONG serve(struct EXCContext *psCtx)
{
	for(;;) {
		const char *pArg = s_pIn + 1;
		ULONG ulAddr, ulLen, ulNum, ulSize, ulDone;
		UBYTE *pReg;
		char *pDst;

		if(!getPacket()) {
			return -1;
		}
		s_pOut[0] = 0;
		switch(s_pIn[0]) {
			case '?':
				stopReply();
				break;
			case 'g':
				pDst = s_pOut;
				for(ulNum = 0; ulNum < RSP_NUM_REGS; ++ulNum) {
					pReg = regPtr(psCtx, ulNum, &ulSize);
					pDst = putHexBytes(pDst, pReg, ulSize);
				}
				break;
			case 'G':
				for(ulNum = 0; ulNum < RSP_NUM_REGS; ++ulNum) {
					pReg = regPtr(psCtx, ulNum, &ulSize);
					if(getHexBytes(pArg, pReg, ulSize) != ulSize) {
						break;
					}
					pArg += ulSize * 2;
				}
				reply("OK");
				break;
			case 'p':
				ulNum = getHexNum(&pArg);
				pReg = regPtr(psCtx, ulNum, &ulSize);
				if(pReg) {
					putHexBytes(s_pOut, pReg, ulSize);
				}
				else {
					reply("E01");
				}
				break;
			case 'P':
				ulNum = getHexNum(&pArg);
				pReg = regPtr(psCtx, ulNum, &ulSize);
				if(pReg && *pArg == '=' &&
					getHexBytes(pArg + 1, pReg, ulSize) == ulSize) {
					reply("OK");
				}
				else {
					reply("E01");
				}
				break;
			case 'm':
				ulAddr = getHexNum(&pArg);
				ulLen = *pArg == ',' ? (++pArg, getHexNum(&pArg)) : 0;
				if(ulLen > sizeof(s_pMem)) {
					ulLen = sizeof(s_pMem);
				}
				ulDone = wosdbg_read_mem(ulAddr, s_pMem, ulLen);
				if(ulDone || !ulLen) {
					putHexBytes(s_pOut, s_pMem, ulDone);
				}
				else {
					reply("E14");
				}
				break;
			case 'M':
				ulAddr = getHexNum(&pArg);
				ulLen = *pArg == ',' ? (++pArg, getHexNum(&pArg)) : 0;
				if(*pArg != ':' || ulLen > sizeof(s_pMem) ||
					getHexBytes(pArg + 1, s_pMem, ulLen) != ulLen) {
					reply("E01");
				}
				else if(wosdbg_write_mem(ulAddr, s_pMem, ulLen) == ulLen) {
					reply("OK");
				}
				else {
					reply("E14");
				}
				break;
			case 'Z':
			case 'z':
				if(s_pIn[1] != '0') {
					break; /* only software breakpoints */
				}
				pArg = s_pIn + 3;
				ulAddr = getHexNum(&pArg);
				reply(
					(s_pIn[0] == 'Z' ? setBreak(ulAddr) : clearBreak(ulAddr))
						? "OK" : "E14"
				);
				break;
			case 'c':
			case 's':
				if(hexVal(*pArg) >= 0) {
					psCtx->ec_UPC.ec_SRR0 = getHexNum(&pArg);
				}
				s_ulRunning = 1;
				return s_pIn[0] == 's' ? WOSDBG_STEP : WOSDBG_CONTINUE;
			case 'H':
			case 'T':
				reply("OK");
				break;
			case 'D':
				reply("OK");
				putPacket();
				clearBreaks();
				wosdbg_io_drop_client();
				s_ulNoAck = 0;
				s_ulRunning = 0;
				return WOSDBG_CONTINUE;
			case 'k':
				clearBreaks();
				return WOSDBG_KILL;
			case 'Q':
				if(!strcmp(s_pIn, "QStartNoAckMode")) {
					reply("OK");
					putPacket();
					s_ulNoAck = 1;
					continue;
				}
				break;
			case 'q':
				handleQuery();
				break;
			case 'v':
				if(!strncmp(s_pIn, "vKill", 5)) {
					reply("OK");
					putPacket();
					clearBreaks();
					return WOSDBG_KILL;
				}
				break;
			default:
				break;
		}
		if(!putPacket()) {
			return -1;
		}
	}
}

LONG wosdbg_rsp_hook(struct EXCContext *psCtx)
{
	for(;;) {
		LONG lAction;

		if(!wosdbg_io_connected()) {
			/* Nobody there (yet, or any more): the task stays stopped
			 * until a debugger connects. */
			s_ulNoAck = 0;
			s_ulRunning = 0;
			clearBreaks();
			if(!wosdbg_io_wait_client()) {
				return wosdbg_crashlog_hook(psCtx);
			}
		}
		if(s_ulRunning) {
			s_ulRunning = 0;
			stopReply();
			if(!putPacket()) {
				continue;
			}
		}
		lAction = serve(psCtx);
		if(lAction >= 0) {
			return lAction;
		}
		wosdbg_io_drop_client();
	}
}

LONG wosdbg_rsp_open(LONG lMode, ULONG ulArg)
{
	return wosdbg_io_open(lMode, ulArg);
}

void wosdbg_rsp_close(void)
{
	if(wosdbg_io_connected() && s_ulRunning) {
		/* The program ends while the debugger waits for it. */
		clearBreaks();
		reply("W00");
		putPacket();
		s_ulRunning = 0;
	}
	wosdbg_io_close();
}
