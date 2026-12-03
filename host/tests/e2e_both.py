"""A 68k and a PowerPC program debugged side by side in Amiberry:
python3 tests/e2e_both.py [--keep]

Starts test68k (dbg68k agent, port 2160) and crashtest (wosdbg agent, port
2159) waiting for their debuggers, sets a breakpoint in each, and drives the
two sessions in turn through the MCP server. Needs guest/build (make -C
guest) and about two minutes.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from e2e_emu import BUILD, Client, expect  # noqa: E402


def main():
    exe68k = str(BUILD / "m68k" / "test68k.exe")
    ppc_exe, ppc_elf = str(BUILD / "crashtest.wos"), str(BUILD / "crashtest.debug.elf")
    client = Client()
    client.call("emu_start", restart=True)

    # 0. the 68k crash report
    client.call("emu_deploy", path=exe68k)
    client.call("emu_run", command="test68k.exe ill", output="t68.out", wait_for="DBG68K-END", timeout=40,
                env={"DBG68K": "log", "DBG68K_LOG": ""})
    report = client.call("crash_symbolicate", elf=exe68k, emu_file="T:dbg68k-crash.txt")
    expect(report["exception"]["name"] == "illegal instruction", "68k crash report: illegal instruction")
    expect(any("test68k.c" in line and line.startswith("main") for line in report["pc"]["source"]),
           "68k crash pc resolves to main in test68k.c")

    # 1. both programs stopped at their start
    stop = client.call("debug_launch_emu", exe=exe68k, args="div", cpu="m68k", timeout=60)
    expect("dbg68k_init" in stop["frame"], "68k: stopped in dbg68k_init")
    stop = client.call("debug_launch_emu", exe=ppc_exe, elf=ppc_elf, args="wild", timeout=60)
    expect("wosdbg_init" in stop["frame"], "ppc: stopped in wosdbg_init")
    status = client.call("wos_status")["sessions"]
    expect(status["ppc"]["state"] == "stopped" and status["m68k"]["state"] == "stopped", "both sessions are open")

    # 2. a breakpoint in each, taken in turn
    client.call("debug_break", location="leaf", cpu="m68k")
    client.call("debug_break", location="leaf")
    stop = client.call("debug_continue", cpu="m68k", timeout=60)
    expect(stop["state"] == "stopped" and "test68k.c" in stop["frame"], "68k: breakpoint in leaf")
    stop = client.call("debug_continue", timeout=60)
    expect(stop["state"] == "stopped" and "crashtest.c" in stop["frame"], "ppc: breakpoint in leaf")
    trace = client.call("debug_backtrace", cpu="m68k")["backtrace"]
    expect(trace.count("middle") >= 4 and "main" in trace and "test68k.c" in trace, "68k: backtrace to main")
    trace = client.call("debug_backtrace")["backtrace"]
    expect(trace.count("middle") >= 4 and "crashtest.c" in trace, "ppc: backtrace to main")
    expect("ulId = 42" in client.call("debug_print", expression="*psItem", cpu="m68k")["value"], "68k: print *psItem")
    expect("= 0" in client.call("debug_print", expression="g_ulDivisor", cpu="m68k")["value"], "68k: a global")
    expect("0xdeadbeec" in client.call("debug_print", expression="psItem->pValue")["value"], "ppc: print")
    stop = client.call("debug_step", kind="next", cpu="m68k")
    expect(stop["state"] == "stopped" and "leaf" in stop["frame"], "68k: next")
    expect("pc" in client.call("debug_registers", names=["pc", "sp", "d0"], cpu="m68k")["registers"], "68k: registers")

    # 3. each crashes in its own way
    stop = client.call("debug_continue", cpu="m68k", timeout=60)
    expect(stop.get("signal_name") == "SIGFPE" and "leaf" in stop["frame"], "68k: division by zero stops with SIGFPE")
    stop = client.call("debug_continue", timeout=60)
    expect(stop.get("signal_name") == "SIGSEGV" and "leaf" in stop["frame"], "ppc: wild store stops with SIGSEGV")
    client.call("debug_kill", cpu="m68k")
    client.call("debug_kill")
    if "--keep" not in sys.argv:
        client.call("emu_stop")
    print("E2E BOTH PASS")


if __name__ == "__main__":
    main()
