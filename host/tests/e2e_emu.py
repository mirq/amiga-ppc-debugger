"""End-to-end check against Amiberry: python3 tests/e2e_emu.py [--keep]

Talks to the MCP server over stdio like a client would. Restarts the
emulator, takes a crash report from crashtest and symbolicates it, then
debugs crashtest over TCP: breakpoint, backtrace, locals, step, crash.
Needs guest/build (make -C guest) and about three minutes.
"""

import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BUILD = ROOT / "guest" / "build"


class Client:
    def __init__(self):
        self.process = subprocess.Popen([sys.executable, "-m", "wosdbg_mcp"], cwd=ROOT / "host",
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.number = 0
        self.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                    "clientInfo": {"name": "e2e", "version": "0"}})

    def request(self, method, params):
        self.number += 1
        self.process.stdin.write(json.dumps({"jsonrpc": "2.0", "id": self.number, "method": method,
                                             "params": params}) + "\n")
        self.process.stdin.flush()
        return json.loads(self.process.stdout.readline())["result"]

    def call(self, tool, **arguments):
        name = tool
        result = self.request("tools/call", {"name": name, "arguments": arguments})
        value = json.loads(result["content"][0]["text"])
        print(f"--- {name} {arguments}\n{json.dumps(value, indent=1)[:1800]}")
        if result["isError"]:
            raise SystemExit(f"FAIL: {name}: {value}")
        return value


def expect(condition, what):
    if not condition:
        raise SystemExit(f"FAIL: {what}")
    print(f"ok: {what}")


def main():
    elf = str(BUILD / "crashtest.debug.elf")
    exe = str(BUILD / "crashtest.wos")
    client = Client()
    expect(len(client.request("tools/list", {})["tools"]) > 20, "tools are listed")
    client.call("emu_start", restart=True)

    # 1. post-mortem
    client.call("emu_deploy", path=exe)
    client.call("emu_run", command="crashtest.wos wild", output="crash.out", wait_for="WOSDBG-END", timeout=40,
                env={"WOSDBG": "log", "WOSDBG_LOG": ""})
    report = client.call("crash_symbolicate", elf=elf, emu_file="T:wosdbg-crash.txt")
    expect(report["exception"]["name"] == "data access", "the crash is a data access exception")
    expect(report["fault_address"] == "0xdeadbeec", "fault address")
    expect(any("crashtest.c:22" in line for line in report["pc"].get("source", [])), "pc resolves to crashtest.c:22")
    names = [frame.get("function", "") for frame in report["backtrace"]]
    expect(names[0].startswith("leaf") and any(n.startswith("main") for n in names), "backtrace leaf .. main")

    # 2. live
    stop = client.call("debug_launch_emu", exe=exe, elf=elf, args="wild", timeout=60)
    expect("wosdbg_init" in stop["frame"], "stopped in wosdbg_init at start")
    client.call("debug_break", location="leaf")
    stop = client.call("debug_continue", timeout=60)
    expect(stop["state"] == "stopped" and "leaf" in stop["frame"], "breakpoint in leaf")
    trace = client.call("debug_backtrace")["backtrace"]
    expect(trace.count("middle") >= 4 and "main" in trace, "backtrace through middle x4 to main")
    expect("ulId = 42" in client.call("debug_print", expression="*psItem")["value"], "print *psItem")
    stop = client.call("debug_step", kind="next")
    expect(stop["state"] == "stopped", "next")
    stop = client.call("debug_continue", timeout=60)
    expect(stop.get("signal_name") == "SIGSEGV" and "leaf" in stop["frame"], "the wild store stops with SIGSEGV in leaf")
    expect("0xdeadbeec" in client.call("debug_print", expression="psItem->pValue")["value"], "the wild pointer")
    client.call("debug_kill")
    if "--keep" not in sys.argv:
        client.call("emu_stop")
    print("E2E PASS")


if __name__ == "__main__":
    main()
