"""Reads a WOSDBG-CRASH report (wosdbg_crashlog.c) and puts names on it."""

import re

from .elfsyms import Elf


class CrashError(Exception):
    pass


def parse(text):
    start = text.rfind("WOSDBG-CRASH")
    if start < 0:
        raise CrashError("no WOSDBG-CRASH report in the text")
    body = text[start:]
    end = body.find("WOSDBG-END")
    truncated = end < 0
    if not truncated:
        body = body[:end]
    report = {"registers": {}, "frames": [], "anchors": {}, "truncated": truncated}
    for line in body.splitlines():
        if line.startswith("frame "):
            pair = dict(item.split("=") for item in line.split()[1:])
            report["frames"].append({"sp": int(pair["sp"], 16), "ret": int(pair["ret"], 16)})
        elif line.startswith("anchor "):
            report["anchors"] = {k: int(v, 16) for k, v in (item.split("=") for item in line.split()[1:])}
        elif line.startswith("code "):
            words = line.split()[1:]
            report["code"] = {"address": int(words[0], 16), "words": words[1:]}
        elif line.startswith("stack "):
            words = line.split()[1:]
            report["stack"] = {"address": int(words[0], 16), "words": words[1:]}
        elif line.startswith("exception="):
            match = re.match(r"exception=(\d+) name=(.*) rawid=([0-9a-f]+)", line)
            if match:
                report["exception"] = {"number": int(match.group(1)), "name": match.group(2)}
        else:
            for key, value in re.findall(r"(\w+)=([0-9a-f]{8})\b", line):
                report["registers"][key] = int(value, 16)
    if "pc" not in report["registers"]:
        raise CrashError("the report has no registers")
    return report


def _where(elf, bases, address, lines):
    section, offset = elf.section_of(address, bases)
    entry = {"address": f"{address:#010x}"}
    if section is None:
        entry["where"] = "outside the program (OS, another program or a wild address)"
        return entry
    entry["section"] = section
    entry["offset"] = f"{offset:#x}"
    if section == ".text":
        name, into = elf.function_at(offset)
        if name:
            entry["function"] = f"{name}+{into:#x}"
        found = [(function, position) for function, position in lines.get(offset) or []
                 if not position.startswith("??")]
        if found:
            # DWARF knows static functions too; nm only has the globals.
            entry["function"] = found[0][0]
            entry["source"] = [f"{function} at {position}" for function, position in found]
    return entry


def symbolicate(text, elf_path):
    """The report with every code address resolved against the debug ELF."""
    report = parse(text)
    elf = Elf(elf_path)
    bases = elf.bases(report["anchors"])
    regs = report["registers"]
    # A return address points after the call: look up the call itself.
    addresses = [regs["pc"], regs["lr"] - 4] + [frame["ret"] - 4 for frame in report["frames"]]
    offsets = []
    for address in addresses:
        section, offset = elf.section_of(address, bases)
        if section == ".text":
            offsets.append(offset)
    lines = dict(zip(offsets, elf.lines(offsets)))

    out = {
        "exception": report.get("exception"),
        "pc": _where(elf, bases, regs["pc"], lines),
        "lr": _where(elf, bases, regs["lr"] - 4, lines),
        "registers": {key: f"{value:#010x}" for key, value in regs.items()},
        "section_bases": {section: f"{base:#010x}" for section, base in bases.items()},
        "backtrace": [],
        "truncated": report["truncated"],
    }
    if report.get("exception", {}).get("number") in (3, 6):
        out["fault_address"] = f"{regs.get('dar', 0):#010x}"
        dsisr = regs.get("dsisr", 0)
        out["fault_access"] = "write" if dsisr & 0x02000000 else "read"
    out["backtrace"].append(dict(_where(elf, bases, regs["pc"], lines), frame=0))
    saved = report["frames"][0]["ret"] if report["frames"] else None
    if regs["lr"] != saved:
        # A leaf function keeps its return address in lr, not on the stack.
        entry = _where(elf, bases, regs["lr"] - 4, lines)
        entry["frame"] = "lr"
        entry["note"] = "caller of frame 0 if that is a leaf function (return address still in lr)"
        out["backtrace"].append(entry)
    for number, frame in enumerate(report["frames"], 1):
        entry = _where(elf, bases, frame["ret"] - 4, lines)
        entry["frame"] = number
        entry["sp"] = f"{frame['sp']:#010x}"
        out["backtrace"].append(entry)
        if "section" not in entry:
            break  # past the program's own frames
    section, offset = elf.section_of(regs["pc"], bases)
    if section == ".text":
        try:
            out["disassembly"] = elf.disassemble(max(0, offset - 24), offset + 12)
        except Exception as error:  # the listing is a convenience
            out["disassembly"] = f"(not available: {error})"
    return out
