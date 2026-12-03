---
name: amiga-ppc-debug
description: Debug WarpOS (Amiga PowerPC) programs, 68k AmigaOS programs, or both at once (a PPC program and the 68k program it talks to) with the wosdbg/dbg68k agents and the wosdbg MCP server - symbolicate a crash report to file:line, or run a live gdb session (breakpoints, stepping, backtrace, locals) against Amiberry or a real CyberStorm PPC / Blizzard PPC / Sonnet over TCP, a serial cable or TF Pi's serial channel. Use it whenever a WarpOS/PPC program crashes, hangs, shows a WarpOS exception requester, gives wrong results that need stepping through, when the user says "debug the wos build", "why does the PPC version crash", "get a backtrace", "attach gdb to the Amiga", "symbolicate this crash", "wosdbg", "debug the 68k side", "debug both programs", or pastes a WOSDBG-CRASH or DBG68K-CRASH report or a crash PC from a .wos program.
---

# Debugging WarpOS programs

The pieces live in `/home/mirek/amiga/amiga-ppc-debugger-mcp` (read its
`README.md` for the full reference):

- **libwosdbg** (`guest/`): linked into the program. It catches traps, steps
  and faults through a `powerpc.library` exception handler.
- **wosdbg MCP server** (`host/`): tools `wos_status`, `crash_symbolicate`,
  `emu_*`, `debug_*`. Without the MCP connection the same tools run from a
  shell: `cd host && python3 -m wosdbg_mcp call TOOL '{"arg": ...}'` (no
  session is kept between calls, so live debugging needs the MCP server).

## 1. Build the program so it can be debugged (once per project)

`wos_build_info` returns everything below with the real paths.

1. `make -C /home/mirek/amiga/amiga-ppc-debugger-mcp/guest` builds
   `guest/build/libwosdbg.a` (once).
2. In the program (C or C++): `#include "wosdbg.h"` and
   `wosdbg_init(WOSDBG_MODE_AUTO);` as the first statement of `main()`.
3. Build with debug info and the agent linked in. A `Makefile.warpos` from the
   `amiga-wos-build` skill needs no edit:

   ```sh
   W=/home/mirek/amiga/amiga-ppc-debugger-mcp/guest
   make -f Makefile.warpos OPT_FLAGS="-O1 -g" \
        EXTRA_CFLAGS="-I$W/wosdbg" EXTRA_CXXFLAGS="-I$W/wosdbg" \
        WOS_EXTRA_LIBS="$W/build/libwosdbg.a"
   ```

   `WOS_EXTRA_LIBS` given this way replaces the makefile's value: append the
   project's own libraries after `libwosdbg.a`. For another build system:
   `-g -I$W/wosdbg` on every compile, the library before the runtime
   libraries, and no stripping of the link output.
4. The outputs are `bin/NAME.wos` (the exe) and `build/warpos/NAME.debug.elf`.
   Every tool wants that ELF, and it must come from the same link as the exe
   that ran.

`-O1 -g` gives the most readable stepping; `-O2 -g` still gives backtraces
but many `<optimized out>` values. Linking the agent adds a few tens of KB to
the exe and costs nothing at run time until a stop.

## 2. Pick the mode: ENV:WOSDBG on the Amiga

| Goal | `setenv WOSDBG` | Then |
|---|---|---|
| Find where it crashes | unset or `log` | `crash_symbolicate` |
| Step through from the start | `tcp`, `serial` or `raw` | `debug_connect` |
| Run normally, debug only when it crashes | `tcplate`, `seriallate`, `rawlate` | `debug_connect` after the crash |

`setenv` lasts until reboot. `setenv WOSDBG_LOG Dev:wosdbg/crash.txt` moves
the report from `T:wosdbg-crash.txt` to somewhere the host can read.

## 3. Crash first: the report

Start here for any crash. It is one run with no debugger attached.

1. Run the program with `WOSDBG` unset. On a crash it writes the report and
   exits. The report starts with `WOSDBG-CRASH` and ends with `WOSDBG-END`.
2. `crash_symbolicate {elf, emu_file | report_path | report_text}`.
3. Read the result in this order:
   - `exception` and `fault_address`/`fault_access`: a data access near 0 is
     a NULL pointer plus a field offset; an instruction access is a call
     through a bad function pointer (look at `lr`, not `pc`).
   - `pc.source` and `disassembly`: the faulting instruction and its line.
     Match the base register of the load/store with `registers`.
   - `backtrace`: frame `lr` is the real caller when frame 0 is a leaf
     function. Frames after the first one "outside the program" are noise.
4. A wrong address in a file that looks unrelated usually means the ELF is
   not the one that ran. Rebuild, redeploy, crash again.

On a CyberStorm PPC, low memory is mapped: a NULL read does not fault, it
returns garbage, and the crash comes later. Check pointers at their source.

## 4. Live session

In the emulator (the server does deploy, run and connect):

```
emu_start
debug_launch_emu {exe: ".../bin/prog.wos", elf: ".../prog.debug.elf", args: "..."}
debug_break {location: "file.c:120"}        # or a function name
debug_continue {timeout: 60}
debug_backtrace / debug_locals / debug_print {expression: "*pThing"}
debug_step {kind: "next"}                   # step, next, finish, stepi
debug_kill                                  # or debug_detach
```

On real hardware, copy the exe to the Amiga, start it there with `WOSDBG`
set, then connect. With tfpi-mcp on the TF Pi:

```sh
scp bin/prog.wos USER@PI:a314shared/                       # PI0: on the Amiga
ssh USER@PI "tfpi-mcp call amiga_run '{\"command\": \"copy PI0:prog.wos Work:\"}'"
ssh USER@PI "tfpi-mcp call amiga_run '{\"command\": \"setenv WOSDBG tcp\"}'"
ssh USER@PI "tfpi-mcp call amiga_start '{\"command\": \"Work:prog.wos\", \"mode\": \"shell\"}'"
```

(Keep the single quotes inside the double quotes, or the remote shell eats
the JSON. Run binaries from `Work:`; `PI0:` is slow.)

```
debug_connect {target: "sshtcp:USER@PI:192.168.2.2", elf: ...}  # WOSDBG=tcp, Amiga behind the Pi
debug_connect {target: "tcp:AMIGA_IP:2159", elf: ...}           # WOSDBG=tcp, Amiga on the LAN
debug_connect {target: "tfpi:USER@PI", elf: ...}                # WOSDBG=raw, no Amiga network
debug_connect {target: "serial:/dev/ttyUSB0:115200", elf: ...}  # cable
```

Use TCP whenever the Amiga has a network: a step takes under a second. The
Amiga's address is in `ShowNetStatus`. The TF4060 machine is 192.168.100.68
on the LAN (`tcp:192.168.100.68:2159`); `sshtcp:` is for an Amiga behind the
Pi's NAT (192.168.2.2). `tfpi:` is the fallback when it has none:
it works, but connecting takes about 45 s and a step or backtrace 10 to 30 s,
so set one well-placed breakpoint and ask for little.

End every hardware session with `debug_kill`, or continue until
`state: exited`. A program left waiting for the debugger stays on the Amiga
until a reboot (`Reboot` in a Shell).

On the Prometheus/PCI PowerPC card a wild pointer does not fault: the store
succeeds or the machine hangs. No crash report there does not mean the
pointer was good. The agent itself refuses to read addresses outside the
system's RAM (`Cannot access memory at address ...` is that refusal).

Rules that save time:

- The first stop is inside `wosdbg_init()`. Set breakpoints there, then
  continue.
- A running program cannot be interrupted. If `debug_continue` returns
  `state: running`, use `debug_wait`; if it never stops, the breakpoint was
  not on the path. For a hang, build `wosdbg_break()` into the suspect loop,
  or bisect with breakpoints.
- `<optimized out>`: rebuild that file with `-O1 -g` (or `-O0`), or read the
  register from the disassembly (`debug_disassemble`, `debug_registers`).
- After a crash stop (`SIGSEGV`, `SIGILL`, `SIGBUS`) the program cannot
  usefully continue: inspect, then `debug_kill`.
- `debug_gdb` runs any other gdb command (`watch` is not supported;
  `finish`, `until`, `info frame`, `ptype`, `x/s` are).

## 5. A 68k program, or both sides at once

The 68k agent is `libdbg68k.a` (`make -C guest m68k`; `wos_build_info`
gives the lines under `m68k`):

- Source: `#include "dbg68k.h"`, `dbg68k_init(DBG68K_MODE_AUTO, exit);`
  first in `main()`, `dbg68k_exit();` before it ends.
- Build: `m68k-amigaos-gcc -g -O1 -fno-omit-frame-pointer
  -I.../guest/dbg68k`, link `-L.../guest/build/m68k -ldbg68k`, no `-s`.
  The unstripped executable is its own symbol file: pass it as `elf`.
- Mode: `ENV:DBG68K` = unset/`log` (report in `T:dbg68k-crash.txt`),
  `tcp[:port]` (default 2160), `tcplate`, `off`.
- Every `debug_*` tool takes `cpu: "m68k"`; without it the call goes to the
  PowerPC session.

A PowerPC program calling a 68k one (message port, library, shared data):

```
debug_launch_emu {exe: server68k, cpu: "m68k"}
debug_break {location: "handle_request", cpu: "m68k"}
debug_continue {cpu: "m68k", timeout: 2}     # "running" is right: it waits for work
debug_launch_emu {exe: client.wos, elf: client.debug.elf}
debug_break {location: "send_request"}
debug_continue {}                            # stopped before the call
debug_continue {timeout: 3}                  # "running": blocked on the 68k side
debug_wait {cpu: "m68k"}                     # stopped in handle_request: inspect the request
debug_continue {cpu: "m68k", timeout: 2}     # answer goes back
debug_wait {}                                # the PowerPC side stops at its next breakpoint
```

A side that is running cannot be changed: `debug_break` and friends answer
"the ... program is running". When a `debug_continue` returns `running`,
ask which side it waits for and continue that one. Start the server first,
so its port exists when the client looks for it. Memory one side allocates
is visible to the other's debugger at the same address (print the pointer on
one side, `debug_memory` it on the other).

In the emulator, have programs write to `T:`, not `Dev:wosdbg`; read with
`emu_read_file {name: "T:prog.out"}`.

## 6. New board or new powerpc.library: run the spike

Before trusting the agent on hardware it has not run on, copy
`guest/build/spike.wos` there and run it. `SPIKE PASS` means the handler
can stop, edit, single-step and resume a task. `SPIKE FAIL` or a WarpOS
exception requester means that library handles `SetExcHandler` contexts
differently: stop and report the printed lines; do not debug with it.

## Troubleshooting

| Symptom | Cause / fix |
|---|---|
| Hardware: every tool times out after one bad session | The program is still on the Amiga, stuck or waiting: reboot it, then start again |
| `the agent did not report its section anchors (is it the 68k program's port?...` / `no dbg68k agent answers there` | `cpu` and port don't match: PowerPC is 2159 with cpu=ppc, 68k is 2160 with cpu=m68k |
| 68k: breakpoints land in the wrong place, `No symbol table` | The file given as `elf` is stripped or from another build; it must be the unstripped executable that runs |
| 68k backtrace stops after one or two frames | Built without `-fno-omit-frame-pointer` |
| `cannot reach the agent at tcp:...` | Program not started, `WOSDBG` not set in that Shell, no bsdsocket.library, or another program still holds port 2159 (`setenv WOSDBG tcp:2160`) |
| `the agent did not report its section anchors` | The program does not link libwosdbg, or something else answers on that port |
| `has no symbol wosdbg_anchor_...` | The ELF given is not a debug ELF of a program linked with libwosdbg |
| Backtrace is one frame, or lines are nonsense | Stale ELF: it must be from the same link as the exe |
| `the wosdbg agent does not answer on this link` (serial, tfpi) | Program not waiting in raw/serial mode; wrong baud; on TF Pi, a314d not running or firmware without the serial port |
| Emulator: program prints nothing for many seconds | The emulated serial port is attached and a guest program blocks on it: use `tools/emu/wos-xephyr.uae` (serial detached), or stop that program |
| Emulator: `emu_stop` takes 5 s | Amiberry ignores SIGTERM while the agent waits in accept; run.sh then kills it |
| WarpOS exception requester instead of a report | The fault was in a task the program created (no handler there), or inside the agent itself |
| No report file after a crash | `T:` not writable or the crash destroyed newlib's state; read stderr, or use `tcplate` and attach |
