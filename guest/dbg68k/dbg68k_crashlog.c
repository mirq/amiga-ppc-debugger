/* dbg68k crash report: the stop hook when no debugger is used. Writes a
 * line-oriented report the host can symbolicate (crash_symbolicate) to the
 * file named by ENV:DBG68K_LOG, or "T:dbg68k-crash.txt", and to the
 * program's output, then ends the program.
 */
#include "dbg68k_int.h"

#define LVO_OPEN -30
#define LVO_CLOSE -36
#define LVO_WRITE -48
#define LVO_OUTPUT -60
#define LVO_GETVAR -906
#define MODE_NEWFILE_ 1006
#define CRASH_TEXT_SIZE 6144
#define CRASH_STACK_LONGS 160
#define CRASH_CODE_WORDS 24

static char s_pText[CRASH_TEXT_SIZE];

static char *putReg(char *p, const char *szName, ULONG ulValue)
{
	p = dbg68k_put(p, szName);
	p = dbg68k_put(p, "=");
	return dbg68k_put_hex(p, ulValue, 8);
}

/**
 * Puts the report of the current stop into s_pText.
 * @return Its length.
 */
static ULONG buildReport(struct Dbg68kRegs *psRegs)
{
	char *p = s_pText;
	char pName[4];
	ULONG i, ulAt, ulLong;
	UWORD uwWord;

	p = dbg68k_put(p, "DBG68K-CRASH 1\nvector=");
	p = dbg68k_put_dec(p, g_ulDbg68kVector);
	p = dbg68k_put(p, " name=");
	p = dbg68k_put(p, dbg68k_vector_name(g_ulDbg68kVector));
	p = dbg68k_put(p, "\n");
	p = putReg(p, "pc", psRegs->ulPc);
	p = putReg(p, " sr", psRegs->ulSr);
	p = putReg(p, " fault", dbg68k_fault_addr());
	p = putReg(p, " format", g_uwDbg68kFormat);
	p = dbg68k_put(p, "\n");
	pName[2] = 0;
	for(i = 0; i < 16; ++i) {
		pName[0] = i < 8 ? 'd' : 'a';
		pName[1] = (char)('0' + (i & 7));
		p = putReg(p, pName, i < 8 ? psRegs->pD[i] : psRegs->pA[i - 8]);
		p = dbg68k_put(p, (i & 3) == 3 ? "\n" : " ");
	}
	p = putReg(p, "offsets text", g_ulDbg68kTextBase);
	p = putReg(p, " data", g_ulDbg68kDataBase);
	p = putReg(p, " bss", g_ulDbg68kBssBase);
	p = dbg68k_put(p, "\n");
	for(i = 0; i < g_ulDbg68kSegCount; ++i) {
		p = putReg(p, "seg base", g_pDbg68kSegs[i].ulBase);
		p = putReg(p, " size", g_pDbg68kSegs[i].ulSize);
		p = dbg68k_put(p, "\n");
	}
	ulAt = (psRegs->ulPc & ~1UL) - CRASH_CODE_WORDS;
	p = dbg68k_put_hex(dbg68k_put(p, "code "), ulAt, 8);
	for(i = 0; i < CRASH_CODE_WORDS; ++i) {
		if(dbg68k_read_mem(ulAt + 2 * i, (UBYTE *)&uwWord, 2) != 2) {
			break;
		}
		p = dbg68k_put_hex(dbg68k_put(p, " "), uwWord, 4);
	}
	ulAt = psRegs->pA[7] & ~1UL;
	p = dbg68k_put_hex(dbg68k_put(p, "\nstack "), ulAt, 8);
	for(i = 0; i < CRASH_STACK_LONGS; ++i) {
		if(dbg68k_read_mem(ulAt + 4 * i, (UBYTE *)&ulLong, 4) != 4) {
			break;
		}
		p = dbg68k_put_hex(dbg68k_put(p, " "), ulLong, 8);
	}
	p = dbg68k_put(p, "\nDBG68K-END\n");
	return (ULONG)(p - s_pText);
}

LONG dbg68k_crashlog_hook(struct Dbg68kRegs *psRegs)
{
	char pName[128];
	ULONG ulLen = buildReport(psRegs);
	LONG lGot;
	ULONG ulFile;

	if(!g_pDbg68kDos) {
		return DBG68K_KILL;
	}
	lGot = (LONG)dbg68k_call(
		g_pDbg68kDos, LVO_GETVAR, 0, (ULONG)"DBG68K_LOG", (ULONG)pName,
		sizeof(pName) - 1, 0, 0, 0, 0
	);
	if(lGot <= 0) {
		dbg68k_put(pName, "T:dbg68k-crash.txt");
	}
	else {
		pName[lGot] = 0;
	}
	ulFile = dbg68k_call(
		g_pDbg68kDos, LVO_OPEN, 0, (ULONG)pName, MODE_NEWFILE_, 0, 0, 0, 0, 0
	);
	if(ulFile) {
		dbg68k_call(
			g_pDbg68kDos, LVO_WRITE, 0, ulFile, (ULONG)s_pText, ulLen,
			0, 0, 0, 0
		);
		dbg68k_call(g_pDbg68kDos, LVO_CLOSE, 0, ulFile, 0, 0, 0, 0, 0, 0);
	}
	ulFile = dbg68k_call(g_pDbg68kDos, LVO_OUTPUT, 0, 0, 0, 0, 0, 0, 0, 0);
	if(ulFile) {
		dbg68k_call(
			g_pDbg68kDos, LVO_WRITE, 0, ulFile, (ULONG)s_pText, ulLen,
			0, 0, 0, 0
		);
	}
	return DBG68K_KILL;
}
