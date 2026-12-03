/* dbg68k GDB remote serial protocol stub: speaks to m68k-amigaos-gdb (or
 * any m68k gdb) with "target remote".
 *
 * Registers (gdb's m68k layout): 0-7 d0-d7, 8-15 a0-a7, 16 sr, 17 pc,
 * 18-25 fp0-fp7 (12 bytes each), 26-28 FPU control. The FPU registers are
 * reported as unavailable.
 *
 * qOffsets answers with the addresses of the program's code, data and BSS
 * hunks: gdb relocates the executable given with "file" by them. "monitor
 * segments" lists every hunk (base,size), for symbol files with another
 * layout.
 */
#include "dbg68k_int.h"

#define RSP_PKT_SIZE 2048
#define RSP_MAX_BREAKS 64
#define RSP_CPU_REGS 18
#define RSP_FPU_HEX ((8 * 12 + 12) * 2)

struct Break {
	ULONG ulAddr;
	UWORD uwSaved;
	UWORD uwUsed;
};

static char s_pIn[RSP_PKT_SIZE + 8];
static char s_pOut[RSP_PKT_SIZE + 8];
static UBYTE s_pFrame[RSP_PKT_SIZE + 8];
static UBYTE s_pMem[RSP_PKT_SIZE / 2];
static struct Break s_pBreaks[RSP_MAX_BREAKS];
static ULONG s_ulNoAck;
static ULONG s_ulRunning;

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
		pDst = dbg68k_put_hex(pDst, *pSrc++, 2);
	}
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
 * Receives one packet into s_pIn (0-terminated).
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
			c = dbg68k_io_getc();
			if(c < 0) {
				return 0;
			}
		} while(c != '$');
		for(;;) {
			c = dbg68k_io_getc();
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
		lHi = dbg68k_io_getc();
		lLo = dbg68k_io_getc();
		if(lHi < 0 || lLo < 0) {
			return 0;
		}
		if(s_ulNoAck) {
			return 1;
		}
		if((hexVal((char)lHi) << 4 | hexVal((char)lLo)) == ubSum) {
			dbg68k_io_write((const UBYTE *)"+", 1);
			return 1;
		}
		dbg68k_io_write((const UBYTE *)"-", 1);
	}
}

/**
 * Sends s_pOut as one packet and waits for its acknowledgement.
 * @return 1 when sent, 0 when the link is gone.
 */
static LONG putPacket(void)
{
	ULONG ulLen = dbg68k_strlen(s_pOut);
	UBYTE ubSum = 0;
	ULONG i;
	LONG c;

	s_pFrame[0] = '$';
	for(i = 0; i < ulLen; ++i) {
		s_pFrame[1 + i] = (UBYTE)s_pOut[i];
		ubSum += (UBYTE)s_pOut[i];
	}
	s_pFrame[1 + ulLen] = '#';
	dbg68k_put_hex((char *)&s_pFrame[2 + ulLen], ubSum, 2);
	for(;;) {
		if(!dbg68k_io_write(s_pFrame, ulLen + 4)) {
			return 0;
		}
		if(s_ulNoAck) {
			return 1;
		}
		do {
			c = dbg68k_io_getc();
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
	dbg68k_put(s_pOut, szText);
}

static void stopReply(void)
{
	ULONG ulSig;

	switch(dbg68k_stop_kind()) {
		case DBG68K_STOP_TRAP:
		case DBG68K_STOP_TRACE: ulSig = 5; break;
		case DBG68K_STOP_SEGV: ulSig = 11; break;
		case DBG68K_STOP_BUS: ulSig = 10; break;
		case DBG68K_STOP_FPE: ulSig = 8; break;
		default: ulSig = 4; break;
	}
	dbg68k_put(
		dbg68k_put_hex(dbg68k_put(s_pOut, "T"), ulSig, 2), "thread:1;"
	);
}

static void clearBreaks(void)
{
	ULONG i;

	for(i = 0; i < RSP_MAX_BREAKS; ++i) {
		if(s_pBreaks[i].uwUsed) {
			dbg68k_write_mem(
				s_pBreaks[i].ulAddr, (UBYTE *)&s_pBreaks[i].uwSaved, 2
			);
			s_pBreaks[i].uwUsed = 0;
		}
	}
}

static LONG setBreak(ULONG ulAddr)
{
	UWORD uwInsn = DBG68K_BREAK_INSN;
	ULONG i, ulFree = RSP_MAX_BREAKS;

	for(i = 0; i < RSP_MAX_BREAKS; ++i) {
		if(s_pBreaks[i].uwUsed && s_pBreaks[i].ulAddr == ulAddr) {
			return 1;
		}
		if(!s_pBreaks[i].uwUsed && ulFree == RSP_MAX_BREAKS) {
			ulFree = i;
		}
	}
	if(ulFree == RSP_MAX_BREAKS || (ulAddr & 1)) {
		return 0;
	}
	if(dbg68k_read_mem(ulAddr, (UBYTE *)&s_pBreaks[ulFree].uwSaved, 2) != 2) {
		return 0;
	}
	if(dbg68k_write_mem(ulAddr, (UBYTE *)&uwInsn, 2) != 2) {
		return 0;
	}
	s_pBreaks[ulFree].ulAddr = ulAddr;
	s_pBreaks[ulFree].uwUsed = 1;
	return 1;
}

static void clearBreak(ULONG ulAddr)
{
	ULONG i;

	for(i = 0; i < RSP_MAX_BREAKS; ++i) {
		if(s_pBreaks[i].uwUsed && s_pBreaks[i].ulAddr == ulAddr) {
			dbg68k_write_mem(ulAddr, (UBYTE *)&s_pBreaks[i].uwSaved, 2);
			s_pBreaks[i].uwUsed = 0;
		}
	}
}

static char *segmentsText(char *pDst)
{
	ULONG i;

	for(i = 0; i < g_ulDbg68kSegCount; ++i) {
		pDst = dbg68k_put_hex(pDst, g_pDbg68kSegs[i].ulBase, 8);
		pDst = dbg68k_put(pDst, ",");
		pDst = dbg68k_put_hex(pDst, g_pDbg68kSegs[i].ulSize, 8);
		pDst = dbg68k_put(pDst, ";");
	}
	return pDst;
}

static void handleQuery(void)
{
	char *pDst = s_pOut;

	if(dbg68k_starts(s_pIn, "qSupported")) {
		pDst = dbg68k_put(pDst, "PacketSize=");
		pDst = dbg68k_put_hex(pDst, RSP_PKT_SIZE - 16, 3);
		dbg68k_put(pDst, ";QStartNoAckMode+");
	}
	else if(dbg68k_equal(s_pIn, "qAttached")) {
		reply("1");
	}
	else if(dbg68k_equal(s_pIn, "qC")) {
		reply("QC1");
	}
	else if(dbg68k_equal(s_pIn, "qfThreadInfo")) {
		reply("m1");
	}
	else if(dbg68k_equal(s_pIn, "qsThreadInfo")) {
		reply("l");
	}
	else if(dbg68k_starts(s_pIn, "qSymbol")) {
		reply("OK");
	}
	else if(dbg68k_equal(s_pIn, "qOffsets")) {
		if(g_ulDbg68kSegCount) {
			pDst = dbg68k_put(pDst, "Text=");
			pDst = dbg68k_put_hex(pDst, g_ulDbg68kTextBase, 8);
			pDst = dbg68k_put(pDst, ";Data=");
			pDst = dbg68k_put_hex(pDst, g_ulDbg68kDataBase, 8);
			pDst = dbg68k_put(pDst, ";Bss=");
			dbg68k_put_hex(pDst, g_ulDbg68kBssBase, 8);
		}
	}
	else if(dbg68k_starts(s_pIn, "qRcmd,")) {
		char pCmd[32];
		char pText[DBG68K_MAX_SEGS * 18 + 80];
		ULONG ulLen = getHexBytes(s_pIn + 6, (UBYTE *)pCmd, sizeof(pCmd) - 1);

		pCmd[ulLen] = 0;
		if(dbg68k_starts(pCmd, "segments")) {
			pDst = segmentsText(pText);
		}
		else if(dbg68k_starts(pCmd, "offsets")) {
			pDst = dbg68k_put(pText, "text=");
			pDst = dbg68k_put_hex(pDst, g_ulDbg68kTextBase, 8);
			pDst = dbg68k_put(pDst, ";data=");
			pDst = dbg68k_put_hex(pDst, g_ulDbg68kDataBase, 8);
			pDst = dbg68k_put(pDst, ";bss=");
			pDst = dbg68k_put_hex(pDst, g_ulDbg68kBssBase, 8);
		}
		else {
			pDst = dbg68k_put(
				pText, "dbg68k monitor commands: segments, offsets"
			);
		}
		dbg68k_put(pDst, "\n");
		putHexBytes(s_pOut, (const UBYTE *)pText, dbg68k_strlen(pText));
	}
	else {
		reply("");
	}
}

/**
 * Serves the debugger until it resumes the task.
 * @param psRegs The stopped task's registers.
 * @return DBG68K_CONTINUE, DBG68K_STEP, DBG68K_KILL, or -1: link lost.
 */
static LONG serve(struct Dbg68kRegs *psRegs)
{
	for(;;) {
		const char *pArg = s_pIn + 1;
		ULONG ulAddr, ulLen, ulNum, ulDone, i;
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
				pDst = putHexBytes(s_pOut, (UBYTE *)psRegs, RSP_CPU_REGS * 4);
				for(i = 0; i < RSP_FPU_HEX; ++i) {
					*pDst++ = 'x';
				}
				*pDst = 0;
				break;
			case 'G':
				getHexBytes(pArg, (UBYTE *)psRegs, RSP_CPU_REGS * 4);
				reply("OK");
				break;
			case 'p':
				ulNum = getHexNum(&pArg);
				if(ulNum < RSP_CPU_REGS) {
					putHexBytes(s_pOut, (UBYTE *)psRegs + ulNum * 4, 4);
				}
				else if(ulNum < 26) {
					reply("xxxxxxxxxxxxxxxxxxxxxxxx");
				}
				else if(ulNum < 29) {
					reply("xxxxxxxx");
				}
				else {
					reply("E01");
				}
				break;
			case 'P':
				ulNum = getHexNum(&pArg);
				if(
					ulNum < RSP_CPU_REGS && *pArg == '=' && getHexBytes(
						pArg + 1, (UBYTE *)psRegs + ulNum * 4, 4
					) == 4
				) {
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
				ulDone = dbg68k_read_mem(ulAddr, s_pMem, ulLen);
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
				if(
					*pArg != ':' || ulLen > sizeof(s_pMem) ||
					getHexBytes(pArg + 1, s_pMem, ulLen) != ulLen
				) {
					reply("E01");
				}
				else if(dbg68k_write_mem(ulAddr, s_pMem, ulLen) == ulLen) {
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
				if(s_pIn[0] == 'z') {
					clearBreak(ulAddr);
					reply("OK");
				}
				else {
					reply(setBreak(ulAddr) ? "OK" : "E14");
				}
				break;
			case 'c':
			case 's':
				if(hexVal(*pArg) >= 0) {
					psRegs->ulPc = getHexNum(&pArg);
				}
				s_ulRunning = 1;
				return s_pIn[0] == 's' ? DBG68K_STEP : DBG68K_CONTINUE;
			case 'H':
			case 'T':
				reply("OK");
				break;
			case 'D':
				reply("OK");
				putPacket();
				clearBreaks();
				dbg68k_io_drop_client();
				s_ulNoAck = 0;
				s_ulRunning = 0;
				return DBG68K_CONTINUE;
			case 'k':
				clearBreaks();
				return DBG68K_KILL;
			case 'Q':
				if(dbg68k_equal(s_pIn, "QStartNoAckMode")) {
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
				if(dbg68k_starts(s_pIn, "vKill")) {
					reply("OK");
					putPacket();
					clearBreaks();
					return DBG68K_KILL;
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

LONG dbg68k_rsp_hook(struct Dbg68kRegs *psRegs)
{
	for(;;) {
		LONG lAction;

		if(!dbg68k_io_connected()) {
			/* Nobody there (yet, or any more): the task stays stopped
			 * until a debugger connects. */
			s_ulNoAck = 0;
			s_ulRunning = 0;
			clearBreaks();
			if(!dbg68k_io_wait_client()) {
				return dbg68k_crashlog_hook(psRegs);
			}
		}
		if(s_ulRunning) {
			s_ulRunning = 0;
			stopReply();
			if(!putPacket()) {
				continue;
			}
		}
		lAction = serve(psRegs);
		if(lAction >= 0) {
			return lAction;
		}
		dbg68k_io_drop_client();
	}
}

void dbg68k_rsp_close(void)
{
	if(dbg68k_io_connected() && s_ulRunning) {
		/* The program ends while the debugger waits for it. */
		clearBreaks();
		reply("W00");
		putPacket();
		s_ulRunning = 0;
	}
	dbg68k_io_close();
}
