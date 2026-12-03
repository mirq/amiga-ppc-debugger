/**
 * @file wosdbg.h
 * In-process debug agent for WarpOS (PowerPC) programs.
 *
 * Link libwosdbg.a into the program and call wosdbg_init() early in main().
 * The agent installs a powerpc.library exception handler for the calling
 * task. When the task traps, single-steps or faults, the handler saves the
 * full register context and moves the task onto the agent's own stack, in
 * user mode, where it serves the debugger (GDB remote protocol over TCP,
 * serial.device or exec's raw serial I/O) or writes a crash report.
 */
#ifndef _WOSDBG_WOSDBG_H_
#define _WOSDBG_WOSDBG_H_

#include <exec/types.h>
#include <powerpc/powerpc.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What the stop hook wants the task to do next. */
enum {
	WOSDBG_CONTINUE = 0, /**< Run on from the (possibly changed) context. */
	WOSDBG_STEP = 1,     /**< Execute one instruction, then stop again. */
	WOSDBG_KILL = 2      /**< Leave the program through exit(). */
};

/** Transport selection for wosdbg_init(). */
enum {
	WOSDBG_MODE_AUTO = 0,   /**< Read ENV:WOSDBG (see README); default: log. */
	WOSDBG_MODE_CRASHLOG,   /**< No debugger: write a crash report and exit. */
	WOSDBG_MODE_TCP,        /**< GDB remote protocol, listen on a TCP port. */
	WOSDBG_MODE_SERIAL,     /**< GDB remote protocol over serial.device. */
	WOSDBG_MODE_HOOK,       /**< Call the hook from wosdbg_set_hook(). */
	WOSDBG_MODE_RAW         /**< GDB remote protocol over exec's raw serial
	                             I/O (TF Pi's serial, the kprintf line). */
};

/**
 * Called on the agent's stack, in user mode, in the stopped task's context.
 * @param psCtx Saved registers of the stopped task; changes are applied on
 *              resume.
 * @return One of WOSDBG_CONTINUE, WOSDBG_STEP, WOSDBG_KILL.
 */
typedef LONG (*tWosDbgHook)(struct EXCContext *psCtx);

/**
 * Installs the exception handler for the calling task.
 * @param lMode One of WOSDBG_MODE_*.
 * @return 1 on success, 0 on failure.
 */
LONG wosdbg_init(LONG lMode);

/** Removes the exception handler and closes the transport. */
void wosdbg_exit(void);

/** Sets the hook used by WOSDBG_MODE_HOOK. */
void wosdbg_set_hook(tWosDbgHook cbHook);

/** A breakpoint compiled into the program. */
#define wosdbg_break() __asm__ __volatile__("trap")

/**
 * Reads memory without faulting. Only the system's RAM (exec's memory
 * list) is touched, plus chip memory and the Kickstart ROM on cards that
 * share the Amiga's address space; other addresses count as inaccessible.
 * @return Number of bytes read before the first inaccessible one.
 */
ULONG wosdbg_read_mem(ULONG ulAddr, UBYTE *pDst, ULONG ulLen);

/**
 * Writes memory without faulting and flushes the caches for it.
 * @return Number of bytes written before the first inaccessible one.
 */
ULONG wosdbg_write_mem(ULONG ulAddr, const UBYTE *pSrc, ULONG ulLen);

/**
 * The memory ranges wosdbg_read_mem() and wosdbg_write_mem() accept.
 * @return 1 and the bounds of range ulIndex, or 0 past the last one.
 */
ULONG wosdbg_get_range(ULONG ulIndex, ULONG *pLower, ULONG *pUpper);

/** Name of an exception from its EXCF_* mask (or bit number). */
const char *wosdbg_exc_name(ULONG ulExcId);

#ifdef __cplusplus
}
#endif

#endif // _WOSDBG_WOSDBG_H_
