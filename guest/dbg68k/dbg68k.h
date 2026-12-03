/**
 * @file dbg68k.h
 * In-process debug agent for 68k AmigaOS programs: the 68k counterpart of
 * wosdbg, so a 68k program and a WarpOS program can be debugged side by
 * side.
 *
 * Link libdbg68k.a and call dbg68k_init() early in main(). The agent hooks
 * the task's tc_TrapCode. On a breakpoint, a single step or a CPU exception
 * it saves the registers and moves the task, in user mode, onto a stack of
 * the agent, where it serves gdb (GDB remote protocol over TCP) or writes a
 * crash report. It needs a 68020 or better and uses no C library.
 */
#ifndef _DBG68K_DBG68K_H_
#define _DBG68K_DBG68K_H_

#include <exec/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The agent is built with arguments on the stack: say so to a program
 * compiled with -mregparm. */
#if defined(__stdargs)
#define DBG68K_API __stdargs
#else
#define DBG68K_API
#endif

/** Mode selection for dbg68k_init(). */
enum {
	DBG68K_MODE_AUTO = 0,  /**< Read ENV:DBG68K (see README); default: log. */
	DBG68K_MODE_CRASHLOG,  /**< No debugger: write a crash report and exit. */
	DBG68K_MODE_TCP        /**< GDB remote protocol, listen on a TCP port. */
};

/** How the agent ends the program (debugger "kill", or after a crash). */
typedef DBG68K_API void (*tDbg68kExit)(int lCode);

/**
 * Installs the trap handler for the calling task.
 * @param lMode One of DBG68K_MODE_*.
 * @param cbExit What ends the program: pass exit (libnix, clib2, newlib)
 *               or a cleanup function of your own that does not return.
 *               With 0 a killed or crashed program waits forever.
 * @return 1 on success, 0 on failure.
 */
DBG68K_API LONG dbg68k_init(LONG lMode, tDbg68kExit cbExit);

/**
 * Removes the trap handler and closes the connection. Call it before the
 * program ends (or register it with atexit()).
 */
DBG68K_API void dbg68k_exit(void);

/** A breakpoint compiled into the program. */
#define dbg68k_break() __asm__ __volatile__("illegal")

#ifdef __cplusplus
}
#endif

#endif // _DBG68K_DBG68K_H_
