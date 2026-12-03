/* dbg68k transport: a byte stream to the debugger over TCP
 * (bsdsocket.library, opened in the program's own task). */
#include "dbg68k_int.h"

#define IO_BUF_SIZE 1024
#define LVO_OPENLIBRARY -552
#define LVO_CLOSELIBRARY -414
#define LVO_SOCKET -30
#define LVO_BIND -36
#define LVO_LISTEN -42
#define LVO_ACCEPT -48
#define LVO_SEND -66
#define LVO_RECV -78
#define LVO_SETSOCKOPT -90
#define LVO_CLOSESOCKET -120

struct SockAddrIn {
	UBYTE ubLen;
	UBYTE ubFamily;
	UWORD uwPort;
	ULONG ulAddr;
	UBYTE pZero[8];
};

static APTR s_pSockBase;
static LONG s_lListen = -1;
static LONG s_lConn = -1;
static UBYTE s_pRx[IO_BUF_SIZE];
static ULONG s_ulRxLen, s_ulRxPos;

static LONG sock(
	LONG lOffset, ULONG ulD0, ULONG ulD1, ULONG ulD2, ULONG ulD3,
	ULONG ulA0, ULONG ulA1
)
{
	return (LONG)dbg68k_call(
		s_pSockBase, lOffset, ulD0, ulD1, ulD2, ulD3, 0, ulA0, ulA1, 0
	);
}

LONG dbg68k_io_open(ULONG ulPort)
{
	struct SockAddrIn sAddr;
	LONG lOne = 1;
	ULONG i;

	s_ulRxLen = s_ulRxPos = 0;
	s_pSockBase = (APTR)dbg68k_call(
		g_pDbg68kExec, LVO_OPENLIBRARY, 3, 0, 0, 0, 0, 0,
		(ULONG)"bsdsocket.library", 0
	);
	if(!s_pSockBase) {
		return 0;
	}
	s_lListen = sock(LVO_SOCKET, 2, 1, 0, 0, 0, 0);
	if(s_lListen >= 0) {
		/* SOL_SOCKET, SO_REUSEADDR */
		sock(LVO_SETSOCKOPT, s_lListen, 0xFFFF, 0x0004, 4, (ULONG)&lOne, 0);
		for(i = 0; i < sizeof(sAddr); ++i) {
			((UBYTE *)&sAddr)[i] = 0;
		}
		sAddr.ubLen = sizeof(sAddr);
		sAddr.ubFamily = 2;
		sAddr.uwPort = (UWORD)ulPort;
		if(
			sock(
				LVO_BIND, s_lListen, sizeof(sAddr), 0, 0, (ULONG)&sAddr, 0
			) >= 0 && sock(LVO_LISTEN, s_lListen, 1, 0, 0, 0, 0) >= 0
		) {
			return 1;
		}
	}
	dbg68k_io_close();
	return 0;
}

LONG dbg68k_io_connected(void)
{
	return s_lConn >= 0;
}

LONG dbg68k_io_wait_client(void)
{
	struct SockAddrIn sAddr;
	LONG lLen = sizeof(sAddr);
	LONG lOne = 1;

	if(s_lConn >= 0) {
		return 1;
	}
	if(s_lListen < 0) {
		return 0;
	}
	s_ulRxLen = s_ulRxPos = 0;
	s_lConn = sock(LVO_ACCEPT, s_lListen, 0, 0, 0, (ULONG)&sAddr, (ULONG)&lLen);
	if(s_lConn < 0) {
		return 0;
	}
	/* IPPROTO_TCP, TCP_NODELAY */
	sock(LVO_SETSOCKOPT, s_lConn, 6, 1, 4, (ULONG)&lOne, 0);
	return 1;
}

void dbg68k_io_drop_client(void)
{
	if(s_lConn >= 0) {
		sock(LVO_CLOSESOCKET, s_lConn, 0, 0, 0, 0, 0);
		s_lConn = -1;
	}
	s_ulRxLen = s_ulRxPos = 0;
}

LONG dbg68k_io_getc(void)
{
	LONG lGot;

	if(s_ulRxPos < s_ulRxLen) {
		return s_pRx[s_ulRxPos++];
	}
	s_ulRxLen = s_ulRxPos = 0;
	if(s_lConn < 0) {
		return -1;
	}
	lGot = sock(LVO_RECV, s_lConn, IO_BUF_SIZE, 0, 0, (ULONG)s_pRx, 0);
	if(lGot <= 0) {
		dbg68k_io_drop_client();
		return -1;
	}
	s_ulRxLen = (ULONG)lGot;
	return s_pRx[s_ulRxPos++];
}

LONG dbg68k_io_write(const UBYTE *pData, ULONG ulLen)
{
	while(ulLen) {
		LONG lSent;

		if(s_lConn < 0) {
			return 0;
		}
		lSent = sock(LVO_SEND, s_lConn, ulLen, 0, 0, (ULONG)pData, 0);
		if(lSent <= 0) {
			dbg68k_io_drop_client();
			return 0;
		}
		pData += lSent;
		ulLen -= (ULONG)lSent;
	}
	return 1;
}

void dbg68k_io_close(void)
{
	dbg68k_io_drop_client();
	if(s_lListen >= 0) {
		sock(LVO_CLOSESOCKET, s_lListen, 0, 0, 0, 0, 0);
		s_lListen = -1;
	}
	if(s_pSockBase) {
		dbg68k_call(
			g_pDbg68kExec, LVO_CLOSELIBRARY, 0, 0, 0, 0, 0, 0,
			(ULONG)s_pSockBase, 0
		);
		s_pSockBase = 0;
	}
}
