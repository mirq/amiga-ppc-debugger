/* WarpOS helpers every port needs (from civctp2's os/amiga/amiga_os.h,
 * amiga_clock.c and amiga_input.c, via the amiga-wos-build skill).
 * Include after the OS headers. PowerPC side only. */
#ifndef WOS_PLATFORM_H
#define WOS_PLATFORM_H

#include <exec/types.h>
#include <powerpc/powerpc.h>
#include <powerpc/powerpc_protos.h>
#include <proto/exec.h>
#include <stdint.h>

/* The 68k does not snoop the PPC's data cache: memory the 68k side (an OS
 * call, AHI, a driver) reads after the PPC wrote it is written back line by
 * line first, and memory the 68k wrote is flushed before the PPC reads it. */
static inline void wos_cache_flush(const void *addr, unsigned long len)
{
	unsigned long a   = (unsigned long)addr & ~31UL;
	unsigned long end = ((unsigned long)addr + len + 31) & ~31UL;
	for (; a < end; a += 32)
		__asm__ __volatile__ ("dcbf 0,%0" : : "r" (a) : "memory");
	__asm__ __volatile__ ("sync" ::: "memory");
}

/* Read memory the OS owns (an IntuiMessage, input.device's data) through a
 * 68k CopyMem into our own buffer: the PPC's view of it may be stale. */
static inline void wos_copy_from_68k(const void *src, void *dst, unsigned long len)
{
	wos_cache_flush(dst, len);
	CopyMem((APTR)src, dst, len);
	wos_cache_flush(dst, len);
}

/* The clock: GetSysTimePPC never leaves the PPC (no 68k context switch). */
static inline uint64_t wos_time_us(void)
{
	struct timeval tv;
	GetSysTimePPC(&tv);
	return (uint64_t)tv.tv_secs * 1000000u + tv.tv_micro;
}

/* A short wait on the PPC side (WaitTime: no 68k call). */
static inline void wos_delay_us(unsigned long us)
{
	WaitTime(0, us);
}

#endif
