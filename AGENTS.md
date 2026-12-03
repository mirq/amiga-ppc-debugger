# AGENTS.md

amiga-ppc-debugger-mcp: a debug agent for WarpOS (Amiga PowerPC) programs
(`guest/`, C and a little assembly) and an MCP server that drives gdb,
symbolicates crash reports and controls Amiberry (`host/`, Python, standard
library only). Read `README.md` first.

## Layout

- `guest/wosdbg/`: the agent, built into `guest/build/libwosdbg.a`.
  - `wosdbg_core.c`: exception handler, park/resume cycle, safe memory access.
  - `wosdbg_asm.S`: park entry, resume trap, fault-protected peek/poke.
  - `wosdbg_rsp.c`: GDB remote protocol. `wosdbg_io.c`: TCP, serial.device
    and raw transports. `wosdbg_crashlog.c`: the crash report.
  - `wosdbg_raw68k.s` -> `wosdbg_raw68k.inc` (`make -C guest raw68k`): 68k
    code of the raw transport. Commit both.
- `guest/dbg68k/`: the 68k agent, built into `guest/build/m68k/libdbg68k.a`
  (`make -C guest m68k`, m68k-amigaos-gcc). `dbg68k_asm.S`: trap handler,
  park/resume, peek/poke, the library-call helper. `dbg68k_core.c`,
  `dbg68k_rsp.c`, `dbg68k_io.c` (TCP), `dbg68k_crashlog.c`.
- `guest/tests68k/`: `test68k.c`, `pair68k.c` (68k server for `pairppc.c`).
- `guest/tests/`: `spike.c` (self-test of the cycle), `crashtest.c` (the
  debug target of the e2e test), `iotest.c` (68k call throughput).
- `guest/warpos/`: toolchain file, linker script and elf2warpos from the
  `amiga-wos-build` skill. Don't edit them here; change the skill's templates.
- `host/wosdbg_mcp/`: `mcp.py` (JSON-RPC on stdio), `tools.py` (every tool
  and its schema), `gdbmi.py` (gdb session), `proxy.py` (serial-like links),
  `crash.py`, `elfsyms.py`, `emu.py`, `config.py` (`WOSDBG_*` variables).
- `tools/emu/`: Amiberry in Xephyr. `tools/setup-gdb.sh`.
- `docs/tf4060.md`: what was tested on the real A4000/TF4060 machine and how
  to repeat it. Update it when a hardware test is run again.
- `skills/amiga-ppc-debug/`: the skill; a copy is installed in
  `~/.claude/skills/`. Change both.

## Build and test

```sh
make -C guest
python3 host/tests/e2e_emu.py     # restarts the emulator; about 3 minutes
```

`host/tests/e2e_both.py` and `e2e_pair.py` cover the 68k agent and the two
sessions; run them after a change to `guest/dbg68k/`, `gdbmi.py` or the
`debug_*` tools.

There is no unit test framework. A change to the agent is done when the e2e
test passes. A change to the park/resume cycle also needs `spike.wos` to
print `SPIKE PASS` in the emulator.

## Rules for the agent code

- The exception handler (`wosdbg_exc_handler`) runs in supervisor mode with
  interrupts off: no OS calls, no library calls, no access that can fault.
- Resuming goes through the trap at `wosdbg_resume_trap`: the handler puts the
  saved context back. A single step is MSR[SE] in that context.
  `SetHardware(HW_TRACEON)` does not arm a step for a context resumed this
  way (tried).
- `ec_ExcID` in the context is an `EXCF_` mask, not a bit number.
- Every Run68K round trip is slow: milliseconds on hardware, more under
  emulation. Move whole buffers per call. Never write output character by
  character from a stop.
- Cache: flush (dcbf) every buffer and structure before a 68k call that reads
  or writes it (`flush()` in `wosdbg_io.c`).
- The stub must stay usable by a stock gdb. Extensions are `qWosdbg.*`
  queries and `monitor` commands only.
- Code style: the workspace's ACE style (tabs, Hungarian names, braces
  always, 80 columns, Doxygen on exported functions).

## Rules for the 68k agent

- No C library and no OS inline headers for calls: every OS call goes
  through `dbg68k_call()` with the vector offset, so the library links into
  libnix, clib2 and -nostdlib programs.
- `dbg68k_trap` runs in supervisor mode on the system stack: it only saves
  registers, replaces the exception frame and returns. Symbols shared with
  the assembly have explicit `__asm__("name")` names.
- The breakpoint instruction is ILLEGAL (0x4AFC); a single step is the T1
  bit in the resumed status register.
- gdb relocates the hunk executable from the agent's `qOffsets` answer.
  Keep `Text=;Data=;Bss=` in that form.

## Rules for the host code

- `Tools.sessions` holds one `gdbmi.Session` per CPU. Every `debug_*` tool
  takes `cpu` and must work for both.
- In the emulator, programs under test write to `T:`, never into the shared
  drawer (PowerPC programs stall there). Fetch with `emu.fetch()`.

- Standard library only. No third-party Python packages.
- Tools return JSON objects. Errors are `{"error": ...}` with `isError`.
- `tools/emu/run.sh stop` only kills an Amiberry started with a config from
  `tools/emu/`. Never kill other instances, never use `pkill -f`.
- The emulator boots the user's own system disk read-write. Don't write to
  the Amiga's system volumes; use `Dev:wosdbg`.
