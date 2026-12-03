/**
 * @file wosdbg_io.h
 * Byte-stream transports of the debug agent (TCP, serial.device).
 */
#ifndef _WOSDBG_WOSDBG_IO_H_
#define _WOSDBG_WOSDBG_IO_H_

#include "wosdbg.h"

#define WOSDBG_DEFAULT_PORT 2159UL
#define WOSDBG_DEFAULT_BAUD 115200UL

/**
 * Opens the transport: a listening socket, or the serial device.
 * @param lMode WOSDBG_MODE_TCP or WOSDBG_MODE_SERIAL.
 * @param ulArg TCP port or baud rate; 0 for the default.
 * @return 1 on success, 0 on failure (everything is closed again).
 */
LONG wosdbg_io_open(LONG lMode, ULONG ulArg);

/** Closes the transport. */
void wosdbg_io_close(void);

/** @return 1 when a debugger is connected (serial: always, once open). */
LONG wosdbg_io_connected(void);

/** Blocks until a debugger connects. @return 1 when connected. */
LONG wosdbg_io_wait_client(void);

/** Closes the connection to the debugger, keeps listening. */
void wosdbg_io_drop_client(void);

/** Blocks for one byte. @return The byte, or -1 when the link is gone. */
LONG wosdbg_io_getc(void);

/** Sends all bytes. @return 1 on success, 0 when the link is gone. */
LONG wosdbg_io_write(const UBYTE *pData, ULONG ulLen);

#endif // _WOSDBG_WOSDBG_IO_H_
