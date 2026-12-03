/* wosdbg transports: a byte stream to the debugger over TCP
 * (bsdsocket.library), serial.device, or exec's raw serial I/O (RawPutChar /
 * RawMayGetChar: no device, no interrupts; what a TF4060's fake serial port
 * carries to the TF Pi). All are 68k code, called through Run68K from the
 * stopped task. A Run68K round trip is slow (milliseconds, a whole video
 * frame under emulation), so every transport moves whole buffers per call.
 *
 * Cache rule: the 68k and the PowerPC do not see each other's data caches.
 * Every buffer and structure handed to a 68k call is flushed (dcbf) first:
 * that writes the PPC's changes to memory and drops the PPC's copy, so what
 * the 68k wrote is read from memory afterwards.
 */
#include "wosdbg_io.h"
#include <string.h>
#include <exec/io.h>
#include <exec/memory.h>
#include <exec/ports.h>
#include <devices/serial.h>
#include <powerpc/powerpc_protos.h>
#include <proto/exec.h>

#define IO_BUF_SIZE 1024

/* bsdsocket.library vector offsets */
#define LVO_SOCKET -30
#define LVO_BIND -36
#define LVO_LISTEN -42
#define LVO_ACCEPT -48
#define LVO_SEND -66
#define LVO_RECV -78
#define LVO_SETSOCKOPT -90
#define LVO_CLOSESOCKET -120
#define LVO_WAITSELECT -126

struct SockAddrIn {
	UBYTE ubLen;
	UBYTE ubFamily;
	UWORD uwPort;
	ULONG ulAddr;
	UBYTE pZero[8];
};

static LONG s_lMode;
static struct Library *s_pSockBase;
static LONG s_lListen = -1;
static LONG s_lConn = -1;
static struct MsgPort *s_pSerPort;
static struct IOExtSer *s_pSerIo;
static LONG s_lSerOpen;

static UBYTE s_pRx[IO_BUF_SIZE] __attribute__((aligned(32)));
static UBYTE s_pTx[IO_BUF_SIZE] __attribute__((aligned(32)));
static ULONG s_ulRxLen, s_ulRxPos;
static struct SockAddrIn s_sAddr __attribute__((aligned(32)));
static LONG s_pOpt[8] __attribute__((aligned(32)));

static void flush(const void *pAddr, ULONG ulLen)
{
	ULONG ulAt = (ULONG)pAddr & ~31UL;
	ULONG ulEnd = ((ULONG)pAddr + ulLen + 31) & ~31UL;

	for(; ulAt < ulEnd; ulAt += 32) {
		__asm__ __volatile__("dcbf 0,%0" : : "r"(ulAt) : "memory");
	}
	__asm__ __volatile__("sync" : : : "memory");
}

/**
 * Calls a 68k library function.
 * @param pBase Library base (goes to a6).
 * @param lOffset Vector offset.
 * @param pRegs d0-d7, a0-a5 (14 values).
 * @return d0.
 */
static ULONG call68k(APTR pBase, LONG lOffset, const ULONG *pRegs)
{
	struct PPCArgs sArgs;
	ULONG i;

	memset(&sArgs, 0, sizeof(sArgs));
	sArgs.PP_Code = pBase;
	sArgs.PP_Offset = lOffset;
	for(i = 0; i < 14; ++i) {
		sArgs.PP_Regs[i] = pRegs[i];
	}
	sArgs.PP_Regs[PPREG_A6] = (ULONG)pBase;
	Run68K(&sArgs);
	return sArgs.PP_Regs[PPREG_D0];
}

static LONG sockCall(
	LONG lOffset, ULONG ulD0, ULONG ulD1, ULONG ulD2, ULONG ulD3,
	ULONG ulA0, ULONG ulA1
)
{
	ULONG pRegs[14];

	memset(pRegs, 0, sizeof(pRegs));
	pRegs[PPREG_D0] = ulD0;
	pRegs[PPREG_D1] = ulD1;
	pRegs[PPREG_D2] = ulD2;
	pRegs[PPREG_D3] = ulD3;
	pRegs[PPREG_A0] = ulA0;
	pRegs[PPREG_A1] = ulA1;
	return (LONG)call68k(s_pSockBase, lOffset, pRegs);
}

static LONG tcpOpen(ULONG ulPort)
{
	s_pSockBase = OpenLibrary("bsdsocket.library", 3);
	if(!s_pSockBase) {
		return 0;
	}
	s_lListen = sockCall(LVO_SOCKET, 2, 1, 0, 0, 0, 0);
	if(s_lListen < 0) {
		return 0;
	}
	s_pOpt[0] = 1;
	flush(s_pOpt, sizeof(s_pOpt));
	/* SOL_SOCKET, SO_REUSEADDR */
	sockCall(LVO_SETSOCKOPT, s_lListen, 0xFFFF, 0x0004, 4, (ULONG)s_pOpt, 0);
	memset(&s_sAddr, 0, sizeof(s_sAddr));
	s_sAddr.ubLen = sizeof(s_sAddr);
	s_sAddr.ubFamily = 2;
	s_sAddr.uwPort = (UWORD)ulPort;
	flush(&s_sAddr, sizeof(s_sAddr));
	if(
		sockCall(
			LVO_BIND, s_lListen, sizeof(s_sAddr), 0, 0, (ULONG)&s_sAddr, 0
		) < 0
	) {
		return 0;
	}
	return sockCall(LVO_LISTEN, s_lListen, 1, 0, 0, 0, 0) >= 0;
}

static LONG tcpAccept(void)
{
	s_pOpt[2] = sizeof(s_sAddr);
	flush(s_pOpt, sizeof(s_pOpt));
	flush(&s_sAddr, sizeof(s_sAddr));
	s_lConn = sockCall(
		LVO_ACCEPT, s_lListen, 0, 0, 0, (ULONG)&s_sAddr, (ULONG)&s_pOpt[2]
	);
	if(s_lConn < 0) {
		return 0;
	}
	s_pOpt[0] = 1;
	flush(s_pOpt, sizeof(s_pOpt));
	/* IPPROTO_TCP, TCP_NODELAY */
	sockCall(LVO_SETSOCKOPT, s_lConn, 6, 1, 4, (ULONG)s_pOpt, 0);
	return 1;
}

/* The 68k routines of the raw transport (wosdbg_raw68k.s). */
static const UBYTE s_pRaw68k[] __attribute__((aligned(32))) = {
#include "wosdbg_raw68k.inc"
};
#define RAW_PUT_OFFSET 0
#define RAW_GET_OFFSET 32
/* Polls without a byte: before the first one (then the PPC side asks
 * again; a byte that arrives in that gap is lost, the protocol resends),
 * and after the last one of a burst. */
#define RAW_FIRST_POLLS 1000000UL
#define RAW_NEXT_POLLS 4000UL

static ULONG rawCall(ULONG ulOffset, APTR pBuf, ULONG ulLen)
{
	ULONG pRegs[14];
	struct PPCArgs sArgs;
	ULONG i;

	memset(pRegs, 0, sizeof(pRegs));
	pRegs[PPREG_A0] = (ULONG)pBuf;
	pRegs[PPREG_D0] = ulLen;
	pRegs[PPREG_D1] = RAW_FIRST_POLLS;
	pRegs[PPREG_D2] = RAW_NEXT_POLLS;
	memset(&sArgs, 0, sizeof(sArgs));
	sArgs.PP_Code = (APTR)&s_pRaw68k[ulOffset];
	for(i = 0; i < 14; ++i) {
		sArgs.PP_Regs[i] = pRegs[i];
	}
	flush(pBuf, ulLen);
	Run68K(&sArgs);
	return sArgs.PP_Regs[PPREG_D0];
}

static LONG serDo(UWORD uwCommand, APTR pData, ULONG ulLen)
{
	ULONG pRegs[14];

	s_pSerIo->IOSer.io_Command = uwCommand;
	s_pSerIo->IOSer.io_Data = pData;
	s_pSerIo->IOSer.io_Length = ulLen;
	flush(s_pSerIo, sizeof(*s_pSerIo));
	if(pData) {
		flush(pData, ulLen);
	}
	memset(pRegs, 0, sizeof(pRegs));
	pRegs[PPREG_A1] = (ULONG)s_pSerIo;
	return (BYTE)call68k(SysBase, -456, pRegs); /* DoIO */
}

static LONG serOpen(ULONG ulBaud)
{
	s_pSerPort = CreateMsgPort();
	if(!s_pSerPort) {
		return 0;
	}
	s_pSerIo = (struct IOExtSer *)CreateIORequest(
		s_pSerPort, sizeof(struct IOExtSer)
	);
	if(!s_pSerIo) {
		return 0;
	}
	flush(s_pSerIo, sizeof(*s_pSerIo));
	s_pSerIo->io_SerFlags = SERF_XDISABLED | SERF_RAD_BOOGIE | SERF_SHARED;
	flush(s_pSerIo, sizeof(*s_pSerIo));
	if(OpenDevice("serial.device", 0, (struct IORequest *)s_pSerIo, 0)) {
		return 0;
	}
	s_lSerOpen = 1;
	flush(s_pSerIo, sizeof(*s_pSerIo));
	s_pSerIo->io_Baud = ulBaud;
	s_pSerIo->io_ReadLen = 8;
	s_pSerIo->io_WriteLen = 8;
	s_pSerIo->io_StopBits = 1;
	s_pSerIo->io_RBufLen = 16384;
	s_pSerIo->io_SerFlags = SERF_XDISABLED | SERF_RAD_BOOGIE | SERF_SHARED;
	return serDo(SDCMD_SETPARAMS, 0, 0) == 0;
}

LONG wosdbg_io_open(LONG lMode, ULONG ulArg)
{
	s_lMode = lMode;
	s_ulRxLen = s_ulRxPos = 0;
	if(lMode == WOSDBG_MODE_TCP) {
		if(tcpOpen(ulArg ? ulArg : WOSDBG_DEFAULT_PORT)) {
			return 1;
		}
	}
	else if(lMode == WOSDBG_MODE_RAW) {
		return 1;
	}
	else if(serOpen(ulArg ? ulArg : WOSDBG_DEFAULT_BAUD)) {
		return 1;
	}
	wosdbg_io_close();
	return 0;
}

LONG wosdbg_io_connected(void)
{
	if(s_lMode == WOSDBG_MODE_RAW) {
		return 1;
	}
	return s_lMode == WOSDBG_MODE_TCP ? s_lConn >= 0 : s_lSerOpen;
}

LONG wosdbg_io_wait_client(void)
{
	if(s_lMode != WOSDBG_MODE_TCP) {
		return wosdbg_io_connected();
	}
	if(s_lConn >= 0) {
		return 1;
	}
	s_ulRxLen = s_ulRxPos = 0;
	return tcpAccept();
}

void wosdbg_io_drop_client(void)
{
	if(s_lMode == WOSDBG_MODE_TCP && s_lConn >= 0) {
		sockCall(LVO_CLOSESOCKET, s_lConn, 0, 0, 0, 0, 0);
		s_lConn = -1;
	}
	s_ulRxLen = s_ulRxPos = 0;
}

LONG wosdbg_io_getc(void)
{
	LONG lGot;

	if(s_ulRxPos < s_ulRxLen) {
		return s_pRx[s_ulRxPos++];
	}
	s_ulRxLen = s_ulRxPos = 0;
	if(s_lMode == WOSDBG_MODE_TCP) {
		if(s_lConn < 0) {
			return -1;
		}
		flush(s_pRx, IO_BUF_SIZE);
		lGot = sockCall(LVO_RECV, s_lConn, IO_BUF_SIZE, 0, 0, (ULONG)s_pRx, 0);
		if(lGot <= 0) {
			wosdbg_io_drop_client();
			return -1;
		}
	}
	else if(s_lMode == WOSDBG_MODE_RAW) {
		for(;;) {
			lGot = (LONG)rawCall(RAW_GET_OFFSET, s_pRx, IO_BUF_SIZE);
			if(lGot > 0) {
				break;
			}
		}
	}
	else {
		ULONG ulWant = 1;

		if(!s_lSerOpen) {
			return -1;
		}
		/* What has arrived already, or wait for one byte. */
		if(serDo(SDCMD_QUERY, 0, 0) == 0 && s_pSerIo->IOSer.io_Actual > 1) {
			ulWant = s_pSerIo->IOSer.io_Actual;
			if(ulWant > IO_BUF_SIZE) {
				ulWant = IO_BUF_SIZE;
			}
		}
		if(serDo(CMD_READ, s_pRx, ulWant) != 0) {
			return -1;
		}
		lGot = (LONG)s_pSerIo->IOSer.io_Actual;
		if(lGot <= 0) {
			return -1;
		}
	}
	s_ulRxLen = (ULONG)lGot;
	return s_pRx[s_ulRxPos++];
}

LONG wosdbg_io_write(const UBYTE *pData, ULONG ulLen)
{
	while(ulLen) {
		ULONG ulChunk = ulLen > IO_BUF_SIZE ? IO_BUF_SIZE : ulLen;
		ULONG ulSent = 0;

		memcpy(s_pTx, pData, ulChunk);
		while(ulSent < ulChunk) {
			LONG lRes;

			if(s_lMode == WOSDBG_MODE_TCP) {
				if(s_lConn < 0) {
					return 0;
				}
				flush(s_pTx, IO_BUF_SIZE);
				lRes = sockCall(
					LVO_SEND, s_lConn, ulChunk - ulSent, 0, 0,
					(ULONG)&s_pTx[ulSent], 0
				);
				if(lRes <= 0) {
					wosdbg_io_drop_client();
					return 0;
				}
			}
			else if(s_lMode == WOSDBG_MODE_RAW) {
				rawCall(RAW_PUT_OFFSET, &s_pTx[ulSent], ulChunk - ulSent);
				lRes = (LONG)(ulChunk - ulSent);
			}
			else {
				if(
					!s_lSerOpen ||
					serDo(CMD_WRITE, &s_pTx[ulSent], ulChunk - ulSent) != 0
				) {
					return 0;
				}
				lRes = (LONG)(ulChunk - ulSent);
			}
			ulSent += (ULONG)lRes;
		}
		pData += ulChunk;
		ulLen -= ulChunk;
	}
	return 1;
}

void wosdbg_io_close(void)
{
	wosdbg_io_drop_client();
	if(s_lListen >= 0) {
		sockCall(LVO_CLOSESOCKET, s_lListen, 0, 0, 0, 0, 0);
		s_lListen = -1;
	}
	if(s_pSockBase) {
		CloseLibrary(s_pSockBase);
		s_pSockBase = 0;
	}
	if(s_lSerOpen) {
		CloseDevice((struct IORequest *)s_pSerIo);
		s_lSerOpen = 0;
	}
	if(s_pSerIo) {
		DeleteIORequest((struct IORequest *)s_pSerIo);
		s_pSerIo = 0;
	}
	if(s_pSerPort) {
		DeleteMsgPort(s_pSerPort);
		s_pSerPort = 0;
	}
}
