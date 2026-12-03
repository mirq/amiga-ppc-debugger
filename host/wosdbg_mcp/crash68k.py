"""Reads a DBG68K-CRASH report (dbg68k_crashlog.c) and puts names on it.

The symbols come from the unstripped hunk executable (m68k-amigaos-gcc -g).
A 68k frame has no fixed layout, so the call chain is found by scanning the
stack for return addresses: values that point into the program's code just
after a call instruction.
"""

import re
import subprocess
import tempfile
from pathlib import Path

from . import config


class Crash68kError(Exception):
    pass


def _run(args):
    try:
        done = subprocess.run(args, capture_output=True, text=True, timeout=120)
    except FileNotFoundError as error:
        raise Crash68kError(f"missing tool {args[0]}: set WOSDBG_M68K_PREFIX") from error
    if done.returncode != 0:
        raise Crash68kError(f"{args[0]} failed: {done.stderr.strip()}")
    return done.stdout


def parse(text):
    start = text.rfind("DBG68K-CRASH")
    if start < 0:
        raise Crash68kError("no DBG68K-CRASH report in the text")
    body = text[start:]
    end = body.find("DBG68K-END")
    report = {"registers": {}, "segments": [], "offsets": {}, "truncated": end < 0}
    if end >= 0:
        body = body[:end]
    for line in body.splitlines():
        if line.startswith("vector="):
            match = re.match(r"vector=(\d+) name=(.*)", line)
            report["exception"] = {"vector": int(match.group(1)), "name": match.group(2)}
        elif line.startswith("offsets "):
            report["offsets"] = {k: int(v, 16) for k, v in re.findall(r"(\w+)=([0-9a-f]{8})", line)}
        elif line.startswith("seg "):
            pair = dict(re.findall(r"(\w+)=([0-9a-f]{8})", line))
            report["segments"].append({"base": int(pair["base"], 16), "size": int(pair["size"], 16)})
        elif line.startswith("code ") or line.startswith("stack "):
            words = line.split()
            report[words[0]] = {"address": int(words[1], 16), "words": [int(w, 16) for w in words[2:]]}
        else:
            for key, value in re.findall(r"(\w+)=([0-9a-f]{8})\b", line):
                report["registers"][key] = int(value, 16)
    if "pc" not in report["registers"]:
        raise Crash68kError("the report has no registers")
    return report


def _text_bytes(exe):
    with tempfile.TemporaryDirectory() as directory:
        out = Path(directory) / "text.bin"
        _run([config.m68k_tool("objcopy"), "-O", "binary", "-j", ".text", str(exe), str(out)])
        return out.read_bytes()


def _is_return_address(code, offset):
    """Does a call instruction end at this code offset?"""
    def word(at):
        return int.from_bytes(code[at:at + 2], "big") if 0 <= at <= len(code) - 2 else -1
    if offset & 1 or offset < 2 or offset > len(code):
        return False
    w2, w4, w6 = word(offset - 2), word(offset - 4), word(offset - 6)
    return (w6 in (0x4EB9, 0x61FF)                      # jsr abs.l, bsr.l
            or w4 in (0x4EBA, 0x4EB8, 0x6100)           # jsr d16(pc), jsr abs.w, bsr.w
            or (w4 & 0xFFF8) == 0x4EA8                  # jsr d16(An)
            or (w2 & 0xFFF8) == 0x4E90                  # jsr (An)
            or ((w2 & 0xFF00) == 0x6100 and (w2 & 0xFF) not in (0, 0xFF)))  # bsr.s


def _lines(exe, offsets):
    if not offsets:
        return {}
    out = _run([config.m68k_tool("addr2line"), "-e", str(exe), "-f", "-i", "-a"] + [hex(o) for o in offsets])
    result, current = {}, None
    rows = out.splitlines()
    index = 0
    while index < len(rows):
        if rows[index].startswith("0x"):
            current = result.setdefault(int(rows[index], 16), [])
            index += 1
        elif current is not None and index + 1 < len(rows):
            function = rows[index][1:] if rows[index].startswith("_") else rows[index]
            if not rows[index + 1].startswith("??"):
                current.append(f"{function} at {rows[index + 1]}")
            elif function != "??":
                current.append(function)
            index += 2
        else:
            index += 1
    return result


def symbolicate(text, exe):
    """The report with the pc and the probable call chain resolved against the executable."""
    report = parse(text)
    regs = report["registers"]
    text_base = report["offsets"].get("text", 0)
    out = {
        "cpu": "m68k",
        "exception": report.get("exception"),
        "registers": {key: f"{value:#010x}" for key, value in regs.items()},
        "hunk_bases": {key: f"{value:#010x}" for key, value in report["offsets"].items()},
        "truncated": report["truncated"],
    }
    if report.get("exception", {}).get("vector") in (2, 3):
        out["fault_address"] = f"{regs.get('fault', 0):#010x}"
    if not text_base:
        out["note"] = "the agent did not find the program's hunks: addresses cannot be resolved"
        return out
    code = _text_bytes(exe)

    def offset_of(address):
        return address - text_base if text_base <= address < text_base + len(code) else None

    stack = report.get("stack", {"address": 0, "words": []})
    callers = []
    for index, value in enumerate(stack["words"]):
        offset = offset_of(value)
        if offset is not None and _is_return_address(code, offset):
            callers.append((stack["address"] + 4 * index, value, offset))
    pc_offset = offset_of(regs["pc"])
    wanted = ([pc_offset] if pc_offset is not None else []) + [offset - 2 for _, _, offset in callers]
    lines = _lines(exe, wanted)

    pc = {"address": f"{regs['pc']:#010x}"}
    if pc_offset is None:
        pc["where"] = "outside the program's code (OS, a library, or a wild jump)"
    else:
        pc["offset"] = f"{pc_offset:#x}"
        pc["source"] = lines.get(pc_offset) or ["(no line information: was it built with -g?)"]
    out["pc"] = pc
    out["backtrace"] = [dict(pc, frame=0)]
    for number, (where, value, offset) in enumerate(callers, 1):
        out["backtrace"].append({"frame": number, "address": f"{value:#010x}", "stack_slot": f"{where:#010x}",
                                 "source": lines.get(offset - 2) or ["?"]})
    out["backtrace_note"] = ("frames 1.. are return addresses found on the stack (each follows a call instruction); "
                             "a stale one left by an earlier call can appear among them")
    return out
