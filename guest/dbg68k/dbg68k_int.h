/**
 * @file dbg68k_int.h
 * Internals shared by the dbg68k sources.
 */
#ifndef _DBG68K_DBG68K_INT_H_
#define _DBG68K_DBG68K_INT_H_

#include "dbg68k.h"

#define DBG68K_BREAK_INSN 0x4AFCU /* ILLEGAL */
#define DBG68K_STACK_SIZE 16384UL
#define DBG68K_DEFAULT_PORT 2160UL
#define DBG68K_MAX_SEGS 16

enum {
	DBG68K_CONTINUE = 0,
	DBG68K_STEP = 1,
	DBG68K_KILL = 2
};

/** Why the task stopped, in debugger terms. */
enum {
	DBG68K_STOP_TRAP = 0,
	DBG68K_STOP_TRACE,
	DBG68K_STOP_SEGV,
	DBG68K_STOP_BUS,
	DBG68K_STOP_ILL,
	DBG68K_STOP_FPE
};

/** Registers in the order of gdb's m68k "g" packet. */
struct Dbg68kRegs {
	ULONG pD[8];
	ULONG pA[8];
	ULONG ulSr;
	ULONG ulPc;
};

struct Dbg68kSeg {
	ULONG ulBase;
	ULONG ulSize;
};

/* Shared with dbg68k_asm.S under these exact names. */
extern struct Dbg68kRegs g_sDbg68kRegs __asm__("dbg68k_regs");
extern volatile UBYTE g_ubDbg68kInStop __asm__("dbg68k_instop");
extern ULONG g_ulDbg68kVector __asm__("dbg68k_vector");
extern UWORD g_uwDbg68kFormat __asm__("dbg68k_format");
extern ULONG g_pDbg68kExtra[3] __asm__("dbg68k_extra");
extern ULONG g_ulDbg68kOldTrap __asm__("dbg68k_oldtrap");
extern ULONG g_ulDbg68kStackLimit __asm__("dbg68k_stacklimit");
extern ULONG g_ulDbg68kStackUpper __asm__("dbg68k_stackupper");
extern ULONG g_ulDbg68kOwnStack __asm__("dbg68k_ownstack");

/* dbg68k_asm.S */
void dbg68k_trap(void) __asm__("dbg68k_trap");
void dbg68k_resume(void) __asm__("dbg68k_resume");
ULONG dbg68k_peek8(ULONG ulAddr, UBYTE *pOut) __asm__("dbg68k_peek8");
ULONG dbg68k_poke8(ULONG ulAddr, ULONG ulValue) __asm__("dbg68k_poke8");
ULONG dbg68k_lvo(APTR pBase, LONG lOffset, const ULONG *pRegs)
	__asm__("dbg68k_lvo");
void dbg68k_stop_c(void) __asm__("dbg68k_stop_c");

/* dbg68k_core.c */
extern APTR g_pDbg68kExec;
extern APTR g_pDbg68kDos;
extern LONG g_lDbg68kMode;
extern struct Dbg68kSeg g_pDbg68kSegs[DBG68K_MAX_SEGS];
extern ULONG g_ulDbg68kSegCount;
extern ULONG g_ulDbg68kTextBase, g_ulDbg68kDataBase, g_ulDbg68kBssBase;

/** Calls a library function: d0-d4, a0-a2 as given, a6 = base. */
ULONG dbg68k_call(
	APTR pBase, LONG lOffset, ULONG ulD0, ULONG ulD1, ULONG ulD2, ULONG ulD3,
	ULONG ulD4, ULONG ulA0, ULONG ulA1, ULONG ulA2
);
ULONG dbg68k_read_mem(ULONG ulAddr, UBYTE *pDst, ULONG ulLen);
ULONG dbg68k_write_mem(ULONG ulAddr, const UBYTE *pSrc, ULONG ulLen);
LONG dbg68k_stop_kind(void);
ULONG dbg68k_fault_addr(void);
const char *dbg68k_vector_name(ULONG ulVector);

/* Small string helpers: the agent uses no C library. */
ULONG dbg68k_strlen(const char *sz);
LONG dbg68k_starts(const char *sz, const char *szPrefix);
LONG dbg68k_equal(const char *szA, const char *szB);
char *dbg68k_put(char *pDst, const char *sz);
char *dbg68k_put_hex(char *pDst, ULONG ulValue, ULONG ulDigits);
char *dbg68k_put_dec(char *pDst, ULONG ulValue);
ULONG dbg68k_parse_dec(const char *sz);

/* dbg68k_io.c */
LONG dbg68k_io_open(ULONG ulPort);
void dbg68k_io_close(void);
LONG dbg68k_io_connected(void);
LONG dbg68k_io_wait_client(void);
void dbg68k_io_drop_client(void);
LONG dbg68k_io_getc(void);
LONG dbg68k_io_write(const UBYTE *pData, ULONG ulLen);

/* dbg68k_rsp.c, dbg68k_crashlog.c: stop hooks */
LONG dbg68k_rsp_hook(struct Dbg68kRegs *psRegs);
void dbg68k_rsp_close(void);
LONG dbg68k_crashlog_hook(struct Dbg68kRegs *psRegs);

#endif // _DBG68K_DBG68K_INT_H_
