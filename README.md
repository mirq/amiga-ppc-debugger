# amiga-ppc-debugger-mcp

Source-level debugging and crash analysis for WarpOS (Amiga PowerPC)
programs, on an emulator and on real hardware, for AI agents (MCP) and for
people (plain gdb).

Three parts:

- `guest/` — **libwosdbg**, a small agent linked into the program. It installs
  a `powerpc.library` exception handler. On a trap, a single step or a fault
  it either writes a crash report or serves a debugger with the GDB remote
  protocol over TCP, `serial.device` or exec's raw serial I/O.
- `host/` — **wosdbg-mcp**, an MCP server (Python, standard library only). It
  drives gdb, symbolicates crash reports and controls Amiberry.
- `skills/amiga-ppc-debug/` — the workflow for agents.

## Requirements

- The WarpOS cross toolchain of the `amiga-wos-build` skill
  (`ppc-amigaos-gcc` + the MOS2WOS SDK).
- A gdb that knows PowerPC: `tools/setup-gdb.sh` unpacks Ubuntu's
  `gdb-multiarch` into `tools/gdb/root` without root. Or install
  `gdb-multiarch`, or set `WOSDBG_GDB`.
- Emulator work: Amiberry with the QEMU PPC plugin, Xephyr, `python3-xlib`,
  ImageMagick's `import`.

## Build

```sh
make -C guest            # build/libwosdbg.a, spike.wos, crashtest.wos, iotest.wos
make -C guest CPU=604e
```

## Build a program so it can be debugged

1. In the source (C or C++):

   ```c
   #include "wosdbg.h"

   int main(int argc, char **argv)
   {
   	wosdbg_init(WOSDBG_MODE_AUTO);	/* first statement; reads ENV:WOSDBG */
   	...
   }
   ```

   `wosdbg_break();` anywhere is a breakpoint compiled in.

2. Compile every file with `-g` and `-I<repo>/guest/wosdbg`. `-O1` gives
   readable stepping and locals. `-O2` still gives correct backtraces and
   lines, but many values show as `<optimized out>`.
3. Link `<repo>/guest/build/libwosdbg.a` before the runtime libraries.
4. Don't strip the link output. Keep the `*.debug.elf`: the host tools need
   it, and it must come from the same link as the exe that runs. The `.wos`
   exe is converted from a copy without DWARF, so it stays small.

With a `Makefile.warpos` from the `amiga-wos-build` skill no edit is needed:

```sh
W=/path/to/amiga-ppc-debugger-mcp/guest
make -f Makefile.warpos OPT_FLAGS="-O1 -g" \
     EXTRA_CFLAGS="-I$W/wosdbg" EXTRA_CXXFLAGS="-I$W/wosdbg" \
     WOS_EXTRA_LIBS="$W/build/libwosdbg.a"
```

This gives `bin/NAME.wos` (run it on the Amiga) and
`build/warpos/NAME.debug.elf` (give it to the tools as `elf`). Changing the
flags rebuilds every object. `WOS_EXTRA_LIBS` on the command line replaces
the makefile's own value, so append the project's libraries (`-lz` ...)
after `libwosdbg.a`. The `wos_build_info` tool prints these lines with the
real paths.

A release build leaves the variables out. Then either keep linking the
library or put the `wosdbg_init()` call under an `#ifdef`.

`ENV:WOSDBG` on the Amiga picks the mode:

| Value | What happens |
|---|---|
| unset, `log` | A crash writes a report to `T:wosdbg-crash.txt` (or the file named by `ENV:WOSDBG_LOG`) and to stderr, then the program exits. |
| `tcp[:port]` | Stops inside `wosdbg_init()` and waits for gdb on a TCP port (default 2159). Needs bsdsocket.library. |
| `serial[:baud]` | The same over `serial.device` unit 0 (default 115200). |
| `raw` | The same over exec `RawPutChar`/`RawMayGetChar`: Paula's port with no device driver, the line kprintf uses. On a TF4060 this is the firmware's serial channel to the TF Pi. |
| `tcplate`, `seriallate`, `rawlate` | Runs normally and waits for gdb only when it stops (crash or `wosdbg_break()`). |
| `off` | Nothing is installed. |

`wosdbg_break()` is a breakpoint compiled into the program.

## The MCP server

```json
{"mcpServers": {"wosdbg": {"command": "python3", "args": ["-m", "wosdbg_mcp"],
  "env": {"PYTHONPATH": "/path/to/amiga-ppc-debugger-mcp/host"}}}}
```

From a shell: `cd host && python3 -m wosdbg_mcp tools`, and
`python3 -m wosdbg_mcp call wos_status`.

| Group | Tools |
|---|---|
| Status, build | `wos_status`, `wos_build_info` |
| Crash reports | `crash_symbolicate` |
| Emulator | `emu_start`, `emu_stop`, `emu_screenshot`, `emu_type`, `emu_keys`, `emu_deploy`, `emu_run`, `emu_read_file` |
| Debugger | `debug_launch_emu`, `debug_connect`, `debug_break`, `debug_delete`, `debug_breakpoints`, `debug_continue`, `debug_wait`, `debug_step`, `debug_backtrace`, `debug_locals`, `debug_print`, `debug_registers`, `debug_memory`, `debug_disassemble`, `debug_source`, `debug_gdb`, `debug_kill`, `debug_detach` |

`debug_connect` targets:

| Target | Link | Amiga side |
|---|---|---|
| `tcp:HOST:PORT` | the agent's TCP port | `WOSDBG=tcp` |
| `serial:/dev/ttyUSB0[:BAUD]` | a null-modem cable | `WOSDBG=serial` or `raw` |
| `rawtcp:HOST:PORT` | a serial port served over TCP (Amiberry's `serial_port=TCP://...`) | `WOSDBG=serial` or `raw` |
| `tfpi:USER@HOST` | TF Pi's serial channel (a314d's `serial.log` and `tty`), over ssh | `WOSDBG=raw` |
| `pipe:COMMAND` | any command whose stdin/stdout is the byte stream | |

The serial-like targets go through `wosdbg_mcp/proxy.py`. It resynchronises
the line before gdb talks, because a serial line keeps what an earlier
session sent.

### Plain gdb

```
(gdb) set architecture powerpc:common
(gdb) target remote 127.0.0.1:2159
(gdb) monitor anchors
text=0827eec0;rodata=08264248;data=08264ecc;bss=082aa470
```

The program is a relocatable link, so every section is loaded somewhere
else on each run. Each anchor is the runtime address of one symbol
(`_start`, `wosdbg_anchor_rodata`, `wosdbg_anchor_data`,
`wosdbg_anchor_bss`). Subtract the symbol's value from `nm` to get the
section's address, then
`add-symbol-file prog.debug.elf -s .text T -s .rodata R -s .data D -s .bss B`.
`debug_connect` does this.

## Emulator

`tools/emu/run.sh start|stop|status|shot|shell|type|reboot` runs Amiberry
(CyberStorm PPC, WarpOS) in a nested Xephyr display (`:7`), so its input
never touches the desktop. Files reach the Amiga through the host directory
mounted as `Dev:` (`~/Amiberry/share/Dev/wosdbg` = `Dev:wosdbg`).

- `wos-xephyr.uae`: the default. Serial port detached.
- `wos-xephyr-serial.uae`: serial on TCP 1236, for the `serial`/`raw`
  transports. If the boot disk autostarts a program that owns the serial port
  (amiga-bridge), stop it first (`status`, `break N C`): with nobody reading
  the port it starves 68k tasks, and PPC programs stall for seconds.

`python3 host/tests/e2e_emu.py` checks the whole chain against the emulator
(about three minutes).

## Tested, and not yet

Tested under Amiberry 8.4.2 (QEMU PPC plugin, CyberStorm PPC, WarpOS):
crash reports, TCP and raw-serial debugging, breakpoints, stepping,
backtraces, locals.

Known problem: under Amiberry a PPC program now and then stalls in a 68k
call (also programs without the agent, most often during file output to the
shared host directory). The e2e test then fails with a timeout; of its last
eight runs six passed. Restart the emulator (`emu_start {restart: true}`) and
run again.

Not tested yet:

- Any real board. The agent depends on `SetExcHandler` with
  `EXCF_LARGECONTEXT` passing context changes back (pc, r1, MSR[SE]). The
  original powerpc.library does that under emulation; SonnetAmiga's
  library may differ. Run `spike.wos` first: its last line is `SPIKE PASS`
  or `SPIKE FAIL`.
- `tfpi:` (needs a TF Pi) and `serial:` with a real cable.
- The `serial.device` transport.

## Limits

- A running program cannot be interrupted from gdb. Set breakpoints while it
  is stopped, or build `wosdbg_break()` in.
- One task. Tasks the program creates don't have the handler.
- Software breakpoints only. No watchpoints.
- Only PowerPC code is seen. A stop never lands inside a 68k call.
- A machine that hangs with interrupts off, or whose system structures are
  destroyed, cannot be debugged from inside. Under emulation, take a save
  state.
- The agent runs in the program's task and uses its file and socket calls.
  If the crash destroyed newlib's or dos.library's state, the crash report
  itself can fail.
