"""The MCP tools: status, crash reports, the emulator, the debugger."""

import os
import time
from pathlib import Path

from . import config, crash, emu, gdbmi
from .elfsyms import ElfError

INSTRUCTIONS = """wosdbg: source-level debugger and crash analyser for WarpOS (Amiga PowerPC) programs.

BUILD - making a program debuggable (once per project; wos_build_info returns these lines with the
real paths filled in, and says whether libwosdbg.a is built):
  1. Source: #include "wosdbg.h" and call wosdbg_init(WOSDBG_MODE_AUTO); as the first statement of
     main(). C and C++ both work. Optional: wosdbg_break(); wherever a fixed breakpoint is wanted.
  2. Compile every file with -g and the agent's include dir; -O1 gives readable stepping and locals,
     -O2 still gives correct backtraces and lines but many "<optimized out>" values.
  3. Link <repo>/guest/build/libwosdbg.a before the runtime libraries.
  4. Do NOT strip the link output: keep the *.debug.elf. The .wos exe is made from a copy without
     DWARF, so the exe stays small; only the host needs the debug ELF.
  With a Makefile.warpos from the amiga-wos-build skill no edit is needed:
     make -f Makefile.warpos OPT_FLAGS="-O1 -g" EXTRA_CFLAGS="-I<repo>/guest/wosdbg" \
          EXTRA_CXXFLAGS="-I<repo>/guest/wosdbg" WOS_EXTRA_LIBS="<repo>/guest/build/libwosdbg.a <project's own libs>"
     -> bin/NAME.wos (run this) and build/warpos/NAME.debug.elf (pass this as "elf").
  Changing flags rebuilds everything. A release build simply omits these variables; if the call to
  wosdbg_init() stays in, wrap it in #ifdef or keep linking the library.
Every tool that takes "elf" wants the *.debug.elf from the SAME link as the exe that ran (stale ELF =
wrong lines). Start with wos_status if anything is unclear.

MODE. The program reads ENV:WOSDBG on the Amiga when it starts (setenv WOSDBG <value>):
  unset / log       crash -> report in T:wosdbg-crash.txt (or the file in ENV:WOSDBG_LOG), then exit
  tcp[:port]        stop inside wosdbg_init() and wait for the debugger on TCP (default port 2159)
  serial[:baud]     the same over serial.device (default 115200)
  raw               the same over exec raw serial I/O (kprintf line; TF Pi's serial channel)
  tcplate/seriallate/rawlate   run normally, wait for the debugger only on a crash or wosdbg_break()
  off               agent disabled

WORKFLOW A - where does it crash (no debugger, one run):
  1. Run the program with WOSDBG unset (emulator: emu_run with env {"WOSDBG": "log",
     "WOSDBG_LOG": "Dev:wosdbg/crash.txt"}).
  2. crash_symbolicate {elf, emu_file: "crash.txt"} (or report_path / report_text).
  3. Read exception + fault_address, then pc.source and disassembly, then backtrace.

WORKFLOW B - live debugging in the emulator:
  1. emu_start
  2. debug_launch_emu {exe, elf, args}      -> stopped inside wosdbg_init()
  3. debug_break {location: "file.c:120"}   (or a function name; repeat as needed)
  4. debug_continue                          -> state "stopped" at the breakpoint or at a crash
  5. debug_backtrace, debug_locals, debug_print, debug_step ... as often as needed
  6. debug_kill (end the program) or debug_detach (let it run on)

WORKFLOW C - live debugging on real hardware:
  1. Copy the exe to the Amiga and start it there with WOSDBG set (a Shell, DevBench, or tfpi-mcp:
     amiga_run "setenv WOSDBG tcp", then amiga_start the program with mode=shell).
  2. debug_connect {target, elf}. Prefer TCP, it is fast (under a second per step):
       tcp:AMIGA_IP:2159                 Amiga reachable directly                    (WOSDBG=tcp)
       sshtcp:USER@PI_HOST:AMIGA_IP      Amiga's network goes through a TF Pi         (WOSDBG=tcp);
                                         its address is in ShowNetStatus (often 192.168.2.2)
       tfpi:USER@PI_HOST                 no network on the Amiga needed               (WOSDBG=raw);
                                         slow: tens of seconds per step, keep sessions short
       serial:/dev/ttyUSB0:115200        null-modem cable                   (WOSDBG=serial or raw)
  3. Continue as in B from step 3.
  4. Always end with debug_kill or let the program exit (debug_continue until state=exited): a program
     left waiting for the debugger stays on the Amiga until it is rebooted.

MEMORY. The agent only reads and writes the system's RAM (exec's memory list; on CyberStorm/Blizzard
PPC also chip memory and the ROM). Other addresses return an error rather than being touched, because
on real hardware such a read can hang the machine. On PCI PowerPC cards (Sonnet etc.) a wild pointer
in the PROGRAM often does not fault either: it reads garbage or hangs, so a missing crash report does
not mean the pointer was valid.

READING RESULTS. Run-control tools (debug_continue, debug_step, debug_wait) return "state":
  stopped  - "frame" says where; "reason"/"signal_name" say why (breakpoint-hit, end-stepping-range,
             SIGSEGV = bad memory access, SIGILL = illegal instruction, SIGBUS = alignment/machine check)
  running  - nothing stopped it within the timeout: call debug_wait
  exited   - the program ended; the session is closed
After a SIGSEGV/SIGILL/SIGBUS stop, inspect and then debug_kill: the program cannot usefully go on.

LIMITS. A running program cannot be paused on demand: it stops only at a breakpoint, a crash or
exit, so set breakpoints while it is stopped. Software breakpoints only, no watchpoints. Only the
task that called wosdbg_init() is debugged. Only PowerPC code is visible, not 68k library code.
One debug session at a time. Tools fail with {"error": "..."}; the text says what to fix."""


class ToolError(Exception):
    pass


class Tools:
    def __init__(self):
        self.session = gdbmi.Session()
        self.shell_open = False

    # ---- status ------------------------------------------------------------------

    def wos_status(self):
        out = {"toolchain": {}, "session": {}}
        for name in ("gcc", "nm", "addr2line", "objdump", "readelf"):
            out["toolchain"][name] = os.path.exists(config.tool(name))
        try:
            out["gdb"] = config.gdb()
        except FileNotFoundError as error:
            out["gdb"] = str(error)
        try:
            out["emulator"] = emu.status()
        except Exception as error:
            out["emulator"] = f"unknown: {error}"
        out["emulator_share"] = f"{config.EMU_SHARE / config.EMU_DRAWER} = {config.EMU_VOLUME}{config.EMU_DRAWER}"
        session = self.session
        out["session"] = {
            "connected": session.alive() and session.target is not None,
            "target": session.target,
            "state": "running" if session.running else "stopped" if session.alive() and session.target else "none",
            "symbols": session.elf.path if session.elf else None,
        }
        return out

    def wos_build_info(self):
        guest = config.ROOT / "guest"
        include, library = guest / "wosdbg", guest / "build" / "libwosdbg.a"
        return {
            "library": str(library),
            "library_built": library.exists(),
            "build_library": f"make -C {guest}" + ("" if library.exists() else "   <- run this first"),
            "include_dir": str(include),
            "source": ['#include "wosdbg.h"', "wosdbg_init(WOSDBG_MODE_AUTO);   /* first statement of main() */",
                       "wosdbg_break();                   /* optional: a breakpoint compiled in */"],
            "compile_flags": f"-g -O1 -I{include}",
            "link": f"{library} before the runtime libraries; keep the unstripped link output (*.debug.elf)",
            "makefile_warpos": (f'make -f Makefile.warpos OPT_FLAGS="-O1 -g" EXTRA_CFLAGS="-I{include}" '
                                f'EXTRA_CXXFLAGS="-I{include}" WOS_EXTRA_LIBS="{library}"'),
            "makefile_warpos_note": "WOS_EXTRA_LIBS on the command line replaces the makefile's own value: "
                                    "append the project's libraries (-lz ...) after libwosdbg.a.",
            "outputs": {"exe": "bin/NAME.wos", "elf": "build/warpos/NAME.debug.elf (pass as 'elf' to the tools)"},
        }

    # ---- crash reports -----------------------------------------------------------

    def crash_symbolicate(self, elf, report_path=None, report_text=None, emu_file=None):
        if emu_file:
            report_text = emu.read_output(emu_file)
        elif report_path:
            report_text = Path(report_path).read_text(errors="replace")
        if not report_text:
            raise ToolError("give report_path, report_text or emu_file")
        return crash.symbolicate(report_text, elf)

    # ---- emulator ----------------------------------------------------------------

    def emu_start(self, config_path=None, restart=False):
        if restart and emu.status() == "running":
            emu.stop()
            self.shell_open = False
        result = emu.start(config_path)
        if result == "started":
            self.shell_open = False
        return {"emulator": result, "config": str(config_path or config.EMU_CONFIG)}

    def emu_stop(self):
        self.session.close()
        self.shell_open = False
        return {"emulator": emu.stop()}

    def emu_screenshot(self, path=None):
        return {"path": emu.screenshot(path), "note": "read the PNG to look at the screen"}

    def _shell(self, new=False):
        if emu.status() != "running":
            raise ToolError("the emulator is not running: call emu_start")
        if new or not self.shell_open:
            emu.shell()
            self.shell_open = True

    def emu_type(self, text, new_shell=False):
        self._shell(new_shell)
        emu.type_line(text)
        return {"typed": text}

    def emu_keys(self, actions):
        emu.keys(*[str(a) for a in actions])
        return {"sent": actions}

    def emu_deploy(self, path, name=None):
        return {"amiga_path": emu.deploy(path, name)}

    def emu_run(self, command, output="run.out", wait_for=None, timeout=20, env=None, new_shell=False):
        """Types a command into the Shell with its output sent to a file in the shared drawer."""
        self._shell(new_shell)
        (emu.drawer() / output).unlink(missing_ok=True)
        for key, value in (env or {}).items():
            emu.type_line(f"setenv {key} {value}" if value != "" else f"unsetenv {key}")
            time.sleep(0.5)
        emu.type_line(f"{command} >{output}")
        text = emu.read_output(output, wait_for, float(timeout))
        if wait_for is None:
            time.sleep(min(float(timeout), 3))
            text = emu.read_output(output)
        return {"output": text[-8000:], "matched": (wait_for in text) if wait_for else None}

    def emu_read_file(self, name, wait_for=None, timeout=0):
        return {"text": emu.read_output(name, wait_for, float(timeout))[-16000:]}

    # ---- debugger ----------------------------------------------------------------

    def debug_launch_emu(self, exe, elf, args="", port=config.DEFAULT_PORT, timeout=60):
        """Deploys exe, starts it in the emulator waiting for gdb on a TCP port, and connects."""
        self._shell()
        amiga_path = emu.deploy(exe)
        name = Path(exe).name
        emu.type_line(f"setenv WOSDBG tcp:{port}")
        time.sleep(0.5)
        emu.type_line(f"run >{name}.out {name} {args}".rstrip())
        info = self.session.connect(f"tcp:127.0.0.1:{port}", elf, float(timeout))
        info["program"] = amiga_path
        info["output_file"] = f"{name}.out (emu_read_file)"
        info.update(self.session.where())
        return info

    def debug_connect(self, target, elf=None, timeout=60):
        info = self.session.connect(target, elf, float(timeout))
        info.update(self.session.where())
        return info

    def debug_break(self, location, condition=None, temporary=False):
        command = ("tbreak " if temporary else "break ") + location
        if condition:
            command += f" if {condition}"
        return {"result": self.session.console(command).strip()}

    def debug_delete(self, number=None):
        self.session.console(f"delete {number}" if number is not None else "delete")
        return {"breakpoints": self.session.console("info breakpoints").strip()}

    def debug_breakpoints(self):
        return {"breakpoints": self.session.console("info breakpoints").strip()}

    def debug_continue(self, timeout=30):
        return self.session.resume("continue", float(timeout))

    def debug_wait(self, timeout=30):
        if not self.session.running:
            return dict(self.session.where(), state="stopped")
        stop = self.session.wait_stop(float(timeout))
        if stop is None:
            return {"state": "running"}
        return dict(self.session.where(), state="stopped")

    def debug_step(self, kind="next", count=1, timeout=60):
        if kind not in ("step", "next", "stepi", "nexti", "finish", "until"):
            raise ToolError("kind: step, next, stepi, nexti, finish or until")
        command = kind if kind in ("finish", "until") or int(count) == 1 else f"{kind} {int(count)}"
        return self.session.resume(command, float(timeout))

    def debug_backtrace(self, limit=20, full=False):
        return {"backtrace": self.session.console(f"backtrace {'full ' if full else ''}{int(limit)}", 120).strip()}

    def debug_locals(self, frame=None):
        if frame is not None:
            self.session.console(f"frame {int(frame)}")
        return {
            "frame": self.session.console("frame").strip(),
            "args": self.session.console("info args").strip(),
            "locals": self.session.console("info locals").strip(),
        }

    def debug_print(self, expression):
        return {"value": self.session.console(f"print {expression}").strip()}

    def debug_registers(self, names=None):
        return {"registers": self.session.console("info registers " + " ".join(names or [])).strip()}

    def debug_memory(self, address, count=64, unit="x", size="w"):
        return {"memory": self.session.console(f"x/{int(count)}{unit}{size} {address}", 120).strip()}

    def debug_disassemble(self, location=None, count=12):
        if location:
            text = self.session.console(f"x/{int(count)}i {location}", 120)
        else:
            text = self.session.console(f"x/{int(count)}i $pc - 16", 120)
        return {"disassembly": text.strip()}

    def debug_source(self, location=None):
        return {"source": self.session.console(f"list {location}" if location else "list").strip()}

    def debug_gdb(self, command, timeout=60):
        return {"output": self.session.console(command, float(timeout)).strip()}

    def debug_kill(self):
        try:
            self.session.console("kill", 15)
        except gdbmi.GdbError:
            pass
        self.session.close()
        return {"state": "killed"}

    def debug_detach(self):
        try:
            self.session.console("detach", 15)
        finally:
            self.session.close()
        return {"state": "detached", "note": "the program runs on; it waits for a debugger again if it stops"}

    def close(self):
        self.session.close()


def _s(description, properties=None, required=()):
    return {"description": description,
            "schema": {"type": "object", "properties": properties or {}, "required": list(required)}}


def _p(kind, description, **extra):
    return dict({"type": kind, "description": description}, **extra)


ELF = _p("string", "Host path of the program's *.debug.elf (unstripped link output, same build as the exe).")
TIMEOUT_RUN = _p("number", "Seconds to wait for the program to stop before returning state=running (default 30).")

SPECS = {
    "wos_status": _s(
        "Check the setup before anything else: cross toolchain tools found, which gdb is used, whether the "
        "emulator runs, the host directory shared with the emulator, and the debug session (connected, "
        "target, running/stopped, loaded symbols). No arguments."),

    "wos_build_info": _s(
        "How to build a WarpOS program so it can be debugged: the exact include directory, library path, "
        "source lines to add, compiler flags and the ready-to-run make command for a Makefile.warpos, with "
        "this installation's paths; also whether libwosdbg.a is built yet. Call it before the first debug "
        "build of a project. No arguments."),

    "crash_symbolicate": _s(
        "Post-mortem analysis. Turns a WOSDBG-CRASH report (written by the program when it crashes with "
        "ENV:WOSDBG unset or 'log') into: exception name, fault_address and read/write, pc and lr as "
        "function + file:line, all registers, section load addresses, a backtrace (frame 'lr' is the real "
        "caller when frame 0 is a leaf function) and disassembly around the pc. Needs no debug session. "
        "Give exactly one of report_path, report_text, emu_file.",
        {"elf": ELF,
         "report_path": _p("string", "Host path of a file containing the report."),
         "report_text": _p("string", "The report text itself (from 'WOSDBG-CRASH' to 'WOSDBG-END')."),
         "emu_file": _p("string", "File name in the emulator's shared drawer, e.g. 'crash.txt' when "
                                  "WOSDBG_LOG was Dev:wosdbg/crash.txt.")},
        ["elf"]),

    "emu_start": _s(
        "Start Amiberry (CyberStorm PPC, WarpOS) in its own nested X display and wait until Workbench is up "
        "(about 40 s). Returns 'already running' if it is. Call before any other emu_* tool or debug_launch_emu.",
        {"config_path": _p("string", "Another .uae config (default tools/emu/wos-xephyr.uae; "
                                     "wos-xephyr-serial.uae exposes the serial port on TCP 1236)."),
         "restart": _p("boolean", "Stop a running emulator first: a clean machine, e.g. after a hung program.")}),
    "emu_stop": _s("Stop the emulator started by emu_start and close the debug session. No arguments."),
    "emu_screenshot": _s(
        "Save a PNG of the emulator display and return its path; read the file to see the screen "
        "(requesters, WarpOS exception windows, what a program drew).",
        {"path": _p("string", "Where to save it (default: a new file under /tmp/wosdbg-mcp).")}),
    "emu_type": _s(
        "Type one line plus Return into the emulator's Shell. The first call opens a Shell in the shared "
        "drawer (Dev:wosdbg). Output is not captured: use emu_run when you need it.",
        {"text": _p("string", "The line, e.g. 'setenv WOSDBG tcp' or 'run >NIL: prog.wos'."),
         "new_shell": _p("boolean", "Open a fresh Shell first (when the current one is busy with a program).")},
        ["text"]),
    "emu_keys": _s(
        "Low-level keyboard and mouse input for the emulator, for GUIs. A flat list of xin.py actions: "
        "'type' TEXT, 'key' KEYSYM (Return, Escape, F1, Up ...), 'chord' MOD KEY, 'move' DX DY (relative; "
        "home the pointer with move -1500 -1500 first), 'click', 'down', 'up', 'sleep' SECONDS.",
        {"actions": _p("array", "E.g. [\"move\",\"-1500\",\"-1500\",\"move\",\"300\",\"200\",\"click\"].",
                       items={"type": "string"})},
        ["actions"]),
    "emu_deploy": _s(
        "Copy a host file into the emulator's shared drawer; returns its Amiga path (Dev:wosdbg/NAME). "
        "debug_launch_emu deploys the exe itself; use this for data files or for emu_run.",
        {"path": _p("string", "Host file to copy."),
         "name": _p("string", "Name on the Amiga side (default: the file's own name).")},
        ["path"]),
    "emu_run": _s(
        "Run a Shell command in the emulator and return what it printed. The command's output is "
        "redirected to a file in the shared drawer and read back. Use it to run a program without the "
        "debugger (e.g. to produce a crash report). The Shell stays busy until the command ends.",
        {"command": _p("string", "Command line without redirection, e.g. 'crashtest.wos wild'."),
         "output": _p("string", "Output file name in the shared drawer (default run.out)."),
         "wait_for": _p("string", "Return as soon as the output contains this text (e.g. 'WOSDBG-END')."),
         "timeout": _p("number", "Seconds to wait for wait_for (default 20). Without wait_for: up to 3 s."),
         "env": _p("object", "ENV variables to set first; \"\" unsets. E.g. {\"WOSDBG\": \"log\", "
                             "\"WOSDBG_LOG\": \"Dev:wosdbg/crash.txt\"}."),
         "new_shell": _p("boolean", "Open a fresh Shell first.")},
        ["command"]),
    "emu_read_file": _s(
        "Read a text file from the emulator's shared drawer (program output, logs, a crash report); "
        "returns the last 16000 characters.",
        {"name": _p("string", "File name in the shared drawer, e.g. 'prog.wos.out'."),
         "wait_for": _p("string", "Wait until the file contains this text."),
         "timeout": _p("number", "Seconds to wait for wait_for (default 0).")},
        ["name"]),

    "debug_launch_emu": _s(
        "Start a debug session in the emulator in one step: copies the exe to the shared drawer, sets "
        "ENV:WOSDBG=tcp:PORT, starts the program in the background, connects gdb and loads symbols. "
        "Returns with the program STOPPED inside wosdbg_init(), before the rest of main(): set breakpoints "
        "now, then debug_continue. The program's output goes to NAME.out (read with emu_read_file). "
        "Needs emu_start first.",
        {"exe": _p("string", "Host path of the WarpOS executable (.wos)."),
         "elf": ELF,
         "args": _p("string", "Command-line arguments for the program."),
         "port": _p("number", "TCP port (default 2159); change it if a previous program still holds it."),
         "timeout": _p("number", "Seconds to wait for the program to load and listen (default 60).")},
        ["exe", "elf"]),
    "debug_connect": _s(
        "Attach to a program that is already waiting for the debugger (started with ENV:WOSDBG tcp, serial "
        "or raw, or crashed in a *late mode) and load symbols. Use it for real hardware, or to re-attach "
        "after debug_detach. Returns where the program is stopped. Replaces any existing session.",
        {"target": _p("string", "Where the agent is: 'tcp:HOST:PORT' (WOSDBG=tcp, default port 2159); "
                                "'sshtcp:USER@GATEWAY:AMIGA_IP[:PORT]' (the same through an ssh host, for an Amiga "
                                "whose network runs through a TF Pi, e.g. sshtcp:pi@tfpi.local:192.168.2.2); "
                                "'serial:/dev/ttyUSB0:115200' (cable; WOSDBG=serial or raw); "
                                "'rawtcp:HOST:PORT' (a serial port served over TCP, e.g. Amiberry's 1236); "
                                "'tfpi:USER@HOST' (TF Pi's serial channel over ssh; WOSDBG=raw; works without "
                                "any network on the Amiga but is slow: tens of seconds per step); "
                                "'pipe:COMMAND' (any command whose stdin/stdout is the link)."),
         "elf": ELF,
         "timeout": _p("number", "Seconds to keep trying while the program is still loading (default 60).")},
        ["target"]),
    "debug_break": _s(
        "Set a breakpoint. Only while the program is stopped. Returns gdb's confirmation with the "
        "breakpoint number, address and file:line.",
        {"location": _p("string", "A function ('leaf'), a source line ('game.c:120') or an address ('*0x0827f2a8')."),
         "condition": _p("string", "C expression; stop only when it is true, e.g. 'ulDepth == 0'."),
         "temporary": _p("boolean", "Delete the breakpoint after its first hit.")},
        ["location"]),
    "debug_delete": _s("Delete a breakpoint; returns the remaining ones.",
                       {"number": _p("number", "Breakpoint number from debug_break/debug_breakpoints. Omit to delete all.")}),
    "debug_breakpoints": _s("List all breakpoints with number, location and hit count. No arguments."),
    "debug_continue": _s(
        "Resume the program and wait for the next stop. Returns state 'stopped' with frame, reason and "
        "signal_name (breakpoint, or a crash such as SIGSEGV), 'running' if nothing stopped it within the "
        "timeout (then call debug_wait), or 'exited' with exit_code.",
        {"timeout": TIMEOUT_RUN}),
    "debug_wait": _s(
        "Wait for a program that is still running (after state=running) to stop. Same result as debug_continue.",
        {"timeout": TIMEOUT_RUN}),
    "debug_step": _s(
        "Execute a small piece of the program and stop again; returns the new frame and source line.",
        {"kind": _p("string", "'next' = one source line, stepping over calls (default); 'step' = one line, "
                              "entering calls; 'finish' = run until the current function returns (shows the "
                              "return value); 'until' = run past a loop; 'stepi'/'nexti' = one machine instruction.",
                    enum=["step", "next", "stepi", "nexti", "finish", "until"]),
         "count": _p("number", "Repeat count for step/next/stepi/nexti (default 1)."),
         "timeout": _p("number", "Seconds to wait for the stop (default 60).")}),
    "debug_backtrace": _s(
        "The call stack of the stopped program: one line per frame with function, arguments and file:line. "
        "The first thing to ask after any stop.",
        {"limit": _p("number", "Innermost frames to show (default 20)."),
         "full": _p("boolean", "Also list every frame's local variables.")}),
    "debug_locals": _s(
        "Arguments and local variables of one stack frame, with values. Selecting a frame also makes it "
        "the context for debug_print and debug_source.",
        {"frame": _p("number", "Frame number from debug_backtrace (0 = innermost). Omit for the selected frame.")}),
    "debug_print": _s(
        "Evaluate a C expression in the selected frame and return its value. Structs are printed field by field.",
        {"expression": _p("string", "E.g. 'ulCount', '*psItem', 'psItem->pValue', 'pArray[3]', 'pArray[0]@8' "
                                    "(8 elements), '$r3', '$pc', '(char *)pName', 'sizeof(struct Item)'. "
                                    "Assignments work too: 'ulCount = 5'.")},
        ["expression"]),
    "debug_registers": _s(
        "PowerPC registers of the stopped program: r0-r31, f0-f31, pc, msr, cr, lr, ctr, xer, fpscr.",
        {"names": _p("array", "Only these, e.g. [\"pc\", \"lr\", \"r1\", \"r3\"]. Omit for all.",
                     items={"type": "string"})}),
    "debug_memory": _s(
        "Dump memory of the stopped program. Unreadable addresses give an error instead of a crash.",
        {"address": _p("string", "Address or expression: '0x08264ecc', '&sItem', '$r1', 'pBuffer'."),
         "count": _p("number", "How many units (default 64)."),
         "unit": _p("string", "Format: x hex (default), d decimal, c char, s string, i instruction."),
         "size": _p("string", "Unit size: b byte, h 16 bit, w 32 bit (default).")},
        ["address"]),
    "debug_disassemble": _s(
        "Disassemble machine code. Without location: from 4 instructions before the pc ('=>' marks the pc).",
        {"location": _p("string", "Function name, '*0xADDRESS' or expression such as '$lr'."),
         "count": _p("number", "Number of instructions (default 12).")}),
    "debug_source": _s(
        "Show source lines. Without location: around the current line of the selected frame.",
        {"location": _p("string", "'file.c:120', a function name, or 'file.c:100,140' for a range.")}),
    "debug_gdb": _s(
        "Run any other gdb command and return its output: 'info frame', 'ptype struct Item', 'up', 'down', "
        "'x/s pName', 'set var x = 1', 'tbreak', 'info line', 'monitor anchors'. Use the dedicated tools "
        "for continue/step so the session state stays right. Watchpoints are not supported.",
        {"command": _p("string", "The gdb command line."),
         "timeout": _p("number", "Seconds to wait for gdb (default 60).")},
        ["command"]),
    "debug_kill": _s("End the debugged program (it leaves through exit(), so its cleanup runs) and close "
                     "the session. The normal way to finish, and the only sensible step after a crash stop."),
    "debug_detach": _s("Remove all breakpoints, let the program run on without the debugger and close the "
                       "session. If it stops later (crash, wosdbg_break) it waits for debug_connect again."),
}

ERRORS = (ToolError, gdbmi.GdbError, emu.EmuError, crash.CrashError, ElfError, OSError, ValueError)
