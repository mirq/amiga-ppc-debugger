"""One gdb (machine interface) attached to the wosdbg agent.

Targets:
    tcp:HOST:PORT              the agent's TCP port (ENV:WOSDBG tcp)
    sshtcp:USER@GW:HOST[:PORT] the same, through an ssh host (Amiga behind a TF Pi)
    serial:/dev/ttyUSB0[:BAUD] a serial cable (ENV:WOSDBG serial or raw)
    rawtcp:HOST:PORT           a serial port served over TCP (an emulator's)
    tfpi:USER@HOST             TF Pi's serial channel over ssh (ENV:WOSDBG raw)
    pipe:COMMAND               any command whose stdin/stdout is the byte stream
The serial-like ones go through proxy.py, which resynchronises the line.
"""

import queue
import re
import shlex
import subprocess
import sys
import threading
import time
from pathlib import Path

from . import config
from .elfsyms import Elf

_RESULT = re.compile(r"^(\d*)\^(done|running|connected|error|exit)(.*)$")


class GdbError(Exception):
    pass


def _unquote(text):
    """The contents of an MI C string ("..." with backslash escapes)."""
    if len(text) >= 2 and text[0] == '"' and text[-1] == '"':
        text = text[1:-1]
    out, index = [], 0
    simple = {"n": "\n", "t": "\t", '"': '"', "\\": "\\", "r": "\r", "e": "\x1b"}
    while index < len(text):
        char = text[index]
        if char == "\\" and index + 1 < len(text):
            index += 1
            if text[index] in simple:
                out.append(simple[text[index]])
            elif text[index].isdigit():
                out.append(chr(int(text[index:index + 3], 8)))
                index += 2
            else:
                out.append(text[index])
        else:
            out.append(char)
        index += 1
    return "".join(out)


def _fields(text):
    """key="value" pairs at the top level of an MI record (enough for *stopped)."""
    return {key: _unquote(value) for key, value in re.findall(r'([\w-]+)=("(?:[^"\\]|\\.)*")', text)}


def target_command(target):
    """gdb commands that connect to a target string."""
    kind, _, rest = target.partition(":")
    if kind == "tcp":
        host, _, port = rest.rpartition(":")
        if not host:
            host, port = rest, str(config.DEFAULT_PORT)
        return [f"target remote {host}:{port}"]
    if kind in ("serial", "rawtcp", "tfpi"):
        proxy = Path(__file__).with_name("proxy.py")
        # A lost packet is resent after remotetimeout: keep that short on lines that lose bytes.
        return ["set remotetimeout 10",
                f"target remote | {shlex.quote(sys.executable)} {shlex.quote(str(proxy))} {shlex.quote(target)}"]
    if kind == "sshtcp":
        # USER@GATEWAY:HOST:PORT - the agent's TCP port, reached through an ssh host
        # (an Amiga whose network runs through the TF Pi: sshtcp:pi@tfpi:192.168.2.2:2159).
        gateway, _, rest = rest.partition(":")
        host, _, port = rest.rpartition(":")
        if not host:
            host, port = rest, str(config.DEFAULT_PORT)
        if not gateway or not host:
            raise GdbError("sshtcp target: sshtcp:USER@GATEWAY:AMIGA_IP[:PORT]")
        return [f"target remote | ssh -o BatchMode=yes -W {shlex.quote(host + ':' + port)} {shlex.quote(gateway)}"]
    if kind == "pipe":
        return [f"target remote | {rest}"]
    raise GdbError(f"unknown target '{target}': use tcp:HOST:PORT, sshtcp:USER@GATEWAY:HOST[:PORT], serial:DEVICE[:BAUD], rawtcp:HOST:PORT, tfpi:USER@HOST or pipe:COMMAND")


class Session:
    """One gdb. arch "ppc": a WarpOS program with the wosdbg agent; "m68k": a
    68k program with the dbg68k agent. Each has its own gdb process, so one
    of each can be open at the same time."""

    def __init__(self, arch="ppc"):
        self.arch = arch
        self.process = None
        self.lines = queue.Queue()
        self.token = 0
        self.elf = None
        self.symbols = None
        self.bases = {}
        self.target = None
        self.running = False
        self.last_stop = None
        self.lock = threading.RLock()

    # ---- process ---------------------------------------------------------------

    def alive(self):
        return self.process is not None and self.process.poll() is None

    def start(self):
        self.close()
        self.process = subprocess.Popen(
            [config.m68k_gdb() if self.arch == "m68k" else config.gdb(), "-nx", "-q", "-i=mi3"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True, bufsize=1, errors="replace",
        )
        self.lines = queue.Queue()
        threading.Thread(target=self._pump, args=(self.process, self.lines), daemon=True).start()
        self._drain(0.3)
        commands = ["set pagination off", "set confirm off", "set width 0", "set remotetimeout 60",
                    "set print pretty on"]
        if self.arch == "ppc":
            commands += ["set architecture powerpc:common", "set endian big"]
        for command in commands:
            self.console(command)

    @staticmethod
    def _pump(process, lines):
        for line in process.stdout:
            lines.put(line.rstrip("\n"))
        lines.put(None)

    def close(self):
        if self.process is not None:
            try:
                if self.process.poll() is None:
                    self.process.kill()
                self.process.wait(timeout=5)
            except Exception:
                pass
        self.process = None
        self.running = False
        self.target = None

    def _drain(self, seconds):
        deadline = time.time() + seconds
        while time.time() < deadline:
            try:
                self.lines.get(timeout=max(0.01, deadline - time.time()))
            except queue.Empty:
                return

    # ---- commands --------------------------------------------------------------

    def _note_async(self, line):
        if line.startswith("*stopped"):
            self.running = False
            self.last_stop = _fields(line)
            frame = re.search(r"frame=\{(.*?)\}(?:,|$)", line)
            if frame:
                self.last_stop.update({f"frame.{k}": v for k, v in _fields(frame.group(1)).items()})
        elif line.startswith("*running"):
            self.running = True

    def console(self, command, timeout=60):
        """Runs a gdb CLI command; returns its console output. Raises GdbError."""
        with self.lock:
            if not self.alive():
                raise GdbError(f"no {self.arch} debug session: call debug_connect or debug_launch_emu first"
                               + (" (with cpu=m68k)" if self.arch == "m68k" else ""))
            if self.running:
                raise GdbError(f"the {self.arch} program is running: this works only while it is stopped. "
                               "Call debug_wait for it to reach a breakpoint (if it waits for the other "
                               "program, continue that one)")
            self.token += 1
            token = str(self.token)
            escaped = command.replace("\\", "\\\\").replace('"', '\\"')
            self.process.stdin.write(f'{token}-interpreter-exec console "{escaped}"\n')
            self.process.stdin.flush()
            out, log = [], []
            deadline = time.time() + timeout
            while True:
                try:
                    line = self.lines.get(timeout=max(0.05, deadline - time.time()))
                except queue.Empty:
                    raise GdbError(f"gdb did not answer '{command}' within {timeout} s") from None
                if line is None:
                    raise GdbError("gdb exited")
                if line.startswith("~"):
                    out.append(_unquote(line[1:]))
                elif line.startswith("&"):
                    log.append(_unquote(line[1:]))
                elif line.startswith("@"):
                    out.append(_unquote(line[1:]))
                elif line.startswith("*") or line.startswith("="):
                    self._note_async(line)
                else:
                    match = _RESULT.match(line)
                    if match and match.group(1) == token:
                        if match.group(2) == "error":
                            raise GdbError(_fields(match.group(3)).get("msg", "gdb error"))
                        if match.group(2) == "running":
                            self.running = True
                        return "".join(out)

    def wait_stop(self, timeout):
        """Waits for the program to stop. Returns the stop record or None on timeout."""
        deadline = time.time() + timeout
        while self.running:
            try:
                line = self.lines.get(timeout=max(0.05, deadline - time.time()))
            except queue.Empty:
                return None
            if line is None:
                raise GdbError("gdb exited")
            if line.startswith("*"):
                self._note_async(line)
            if time.time() >= deadline and self.running:
                return None
        return self.last_stop

    # ---- the agent -------------------------------------------------------------

    def connect(self, target, elf_path, timeout=60):
        self.start()
        deadline = time.time() + timeout
        if self.arch == "m68k" and target.startswith("tcp:") and target.count(":") == 1:
            target += f":{config.M68K_DEFAULT_PORT}"
        if self.arch == "m68k" and elf_path:
            # The executable goes in before the connection: on connecting gdb asks the
            # agent where the hunks were loaded (qOffsets) and relocates this file.
            if not Path(elf_path).is_file():
                raise GdbError(f"no such file: {elf_path}")
            self.console(f"file {shlex.quote(str(elf_path))}", timeout=120)
        commands = target_command(target)
        for command in commands[:-1]:
            self.console(command)
        while True:
            try:
                self.console(commands[-1], timeout=max(5, min(90, deadline - time.time())))
                break
            except GdbError as error:
                # The agent may not be listening yet (the program is still loading).
                if time.time() >= deadline:
                    self.close()
                    raise GdbError(f"cannot reach the agent at {target}: {error}") from None
                time.sleep(1.0)
        self.target = target
        self.running = False
        info = {"target": target, "cpu": self.arch}
        if self.arch == "m68k":
            text = self.console("monitor offsets")
            offsets = {key: int(value, 16) for key, value in re.findall(r"(\w+)=([0-9a-f]{8})", text)}
            if "text" not in offsets:
                raise GdbError(f"no dbg68k agent answers there (is it the PowerPC program's port?): {text!r}")
            self.elf = None
            self.symbols = str(elf_path) if elf_path else None
            info["symbols"] = self.symbols
            info["hunk_bases"] = {key: f"{value:#010x}" for key, value in offsets.items()}
            if not offsets["text"]:
                info["warning"] = ("the agent could not find the program's hunks: symbols are not relocated "
                                   "(was the program started from a Shell or Workbench?)")
        elif elf_path:
            info.update(self.load_symbols(elf_path))
        return info

    def load_symbols(self, elf_path):
        text = self.console("monitor anchors")
        anchors = {key: int(value, 16) for key, value in re.findall(r"(\w+)=([0-9a-f]{8})", text)}
        if "text" not in anchors:
            raise GdbError(f"the agent did not report its section anchors (is it the 68k program's port? "
                           f"then pass cpu=m68k): {text!r}")
        self.elf = Elf(elf_path)
        self.symbols = str(elf_path)
        self.bases = self.elf.bases(anchors)
        sections = " ".join(f"-s {section} {base:#x}" for section, base in self.bases.items())
        try:
            self.console("symbol-file")
        except GdbError:
            pass
        self.console(f"add-symbol-file {shlex.quote(str(elf_path))} {sections}", timeout=120)
        return {"symbols": str(elf_path), "section_bases": {s: f"{b:#010x}" for s, b in self.bases.items()}}

    def where(self):
        """Where the program is stopped: frame line, signal, a few source lines."""
        out = {}
        if self.last_stop:
            for key in ("reason", "signal-name", "signal-meaning", "bkptno", "exit-code"):
                if key in self.last_stop:
                    out[key.replace("-", "_")] = self.last_stop[key]
        try:
            out["frame"] = self.console("frame").strip()
        except GdbError as error:
            out["frame"] = f"(no frame: {error})"
        return out

    def resume(self, command, timeout):
        self.last_stop = None
        self.console(command, timeout=30)
        if not self.running:
            # Some commands (finish) report the stop before the result.
            return dict(self.where(), state="stopped")
        return self.wait(timeout)

    def wait(self, timeout):
        """Waits for a running program: where it stopped, that it exited, or that it still runs."""
        if not self.running:
            return dict(self.where(), state="stopped")
        stop = self.wait_stop(timeout)
        if stop is None:
            return {"state": "running", "note": f"still running after {timeout} s: call debug_wait"}
        if stop.get("reason", "").startswith("exited"):
            code = stop.get("exit-code", "0")
            self.close()
            return {"state": "exited", "exit_code": code}
        return dict(self.where(), state="stopped")
