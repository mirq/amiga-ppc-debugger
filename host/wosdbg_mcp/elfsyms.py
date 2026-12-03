"""What the host knows about a program's debug ELF.

The WarpOS link is relocatable (ET_REL): every section starts at 0 and is
loaded as its own hunk, anywhere. The agent reports the runtime address of
one anchor symbol per section; with the anchor's offset from nm that gives
each section's load address.
"""

import bisect
import re
import subprocess

from . import config

# anchor name in the agent's report -> (ELF symbol, section)
ANCHORS = {
    "text": ("_start", ".text"),
    "rodata": ("wosdbg_anchor_rodata", ".rodata"),
    "data": ("wosdbg_anchor_data", ".data"),
    "bss": ("wosdbg_anchor_bss", ".bss"),
}


class ElfError(Exception):
    pass


def _run(args):
    try:
        done = subprocess.run(args, capture_output=True, text=True, timeout=120)
    except FileNotFoundError as error:
        raise ElfError(f"missing tool {args[0]}: set WOSDBG_TOOLCHAIN_BIN") from error
    if done.returncode != 0:
        raise ElfError(f"{args[0]} failed: {done.stderr.strip()}")
    return done.stdout


class Elf:
    def __init__(self, path):
        self.path = str(path)
        self.sizes = {}
        for line in _run([config.tool("readelf"), "-S", "--wide", self.path]).splitlines():
            match = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+[0-9a-f]+\s+[0-9a-f]+\s+([0-9a-f]+)", line)
            if match:
                self.sizes[match.group(1)] = int(match.group(2), 16)
        self.symbols = {}
        self.text = []
        for line in _run([config.tool("nm"), "--defined-only", self.path]).splitlines():
            parts = line.split()
            if len(parts) == 3:
                self.symbols[parts[2]] = int(parts[0], 16)
                if parts[1] in "Tt":
                    self.text.append((int(parts[0], 16), parts[2]))
        self.text.sort()

    def bases(self, anchors):
        """Section load addresses from the agent's anchors ({"text": addr, ...})."""
        out = {}
        for name, address in anchors.items():
            if name not in ANCHORS:
                continue
            symbol, section = ANCHORS[name]
            if symbol not in self.symbols:
                raise ElfError(f"{self.path} has no symbol {symbol}: was it linked with libwosdbg.a?")
            out[section] = address - self.symbols[symbol]
        if ".text" not in out:
            raise ElfError("no text anchor")
        return out

    def section_of(self, address, bases):
        for section, base in bases.items():
            if base <= address < base + self.sizes.get(section, 0):
                return section, address - base
        return None, None

    def function_at(self, offset):
        """(name, offset into it) of the .text symbol covering a .text offset."""
        index = bisect.bisect_right(self.text, (offset, "\xff")) - 1
        if index < 0:
            return None, None
        return self.text[index][1], offset - self.text[index][0]

    def lines(self, offsets):
        """Source positions for .text offsets: [[(function, file:line), ...]] with inlined frames."""
        if not offsets:
            return []
        args = [config.tool("addr2line"), "-e", self.path, "-j", ".text", "-f", "-C", "-i", "-a"]
        out = _run(args + [hex(o) for o in offsets])
        result, current = [], None
        rows = out.splitlines()
        index = 0
        while index < len(rows):
            if rows[index].startswith("0x"):
                current = []
                result.append(current)
                index += 1
            elif current is not None and index + 1 < len(rows):
                current.append((rows[index], rows[index + 1]))
                index += 2
            else:
                index += 1
        return result

    def disassemble(self, start, stop):
        """objdump of a .text offset range, with source lines."""
        args = [config.tool("objdump"), "-d", "-l", "-j", ".text", "-C",
                f"--start-address={start:#x}", f"--stop-address={stop:#x}", self.path]
        text = _run(args)
        marker = text.find("Disassembly of section")
        return text[marker:] if marker >= 0 else text
