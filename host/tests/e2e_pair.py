"""A PowerPC program calling a 68k program, debugged on both sides:
python3 tests/e2e_pair.py [--keep]

pair68k is a 68k server on a message port; pairppc.wos sends it requests.
With a breakpoint in the client's send_request() and one in the server's
handle_request(), the test follows one request across the two CPUs and
back. Needs guest/build (make -C guest) and about two minutes.
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from e2e_emu import BUILD, Client, expect  # noqa: E402


def main():
    server = str(BUILD / "m68k" / "pair68k.exe")
    client_exe, client_elf = str(BUILD / "pairppc.wos"), str(BUILD / "pairppc.debug.elf")
    mcp = Client()
    mcp.call("emu_start", restart=True)

    # The server: breakpoint where a request arrives, then let it wait for one.
    stop = mcp.call("debug_launch_emu", exe=server, cpu="m68k", timeout=60)
    expect("dbg68k_init" in stop["frame"], "68k server stopped at its start")
    mcp.call("debug_break", location="handle_request", cpu="m68k")
    state = mcp.call("debug_continue", cpu="m68k", timeout=3)
    expect(state["state"] == "running", "68k server runs and waits for requests")

    # The client: stop where it sends.
    stop = mcp.call("debug_launch_emu", exe=client_exe, elf=client_elf, timeout=90)
    expect("wosdbg_init" in stop["frame"], "ppc client stopped at its start")
    mcp.call("debug_break", location="send_request")
    stop = mcp.call("debug_continue", timeout=60)
    expect(stop["state"] == "stopped" and "send_request" in stop["frame"] and "ulValue=5" in stop["frame"],
           "ppc: about to send request 5")

    # Across: the client sends and blocks, the server stops with that request.
    state = mcp.call("debug_continue", timeout=4)
    expect(state["state"] == "running", "ppc: sent, waiting for the 68k side")
    stop = mcp.call("debug_wait", cpu="m68k", timeout=30)
    expect(stop["state"] == "stopped" and "handle_request" in stop["frame"], "68k: the request arrived")
    expect("= 5" in mcp.call("debug_print", expression="psMsg->ulRequest", cpu="m68k")["value"],
           "68k: sees request 5 from the PowerPC")
    mcp.call("debug_step", kind="finish", cpu="m68k")
    expect("= 1" in mcp.call("debug_print", expression="s_ulServed", cpu="m68k")["value"], "68k: handled it")

    mcp.call("debug_delete", cpu="m68k")

    # And back: the server answers, the client stops at its next send with the answer.
    state = mcp.call("debug_continue", cpu="m68k", timeout=3)
    expect(state["state"] == "running", "68k: replied, waiting again")
    stop = mcp.call("debug_wait", timeout=30)
    expect(stop["state"] == "stopped" and "ulValue=9" in stop["frame"], "ppc: got the answer, at the next request")
    expect("= 11" in mcp.call("debug_print", expression="g_ulLastReply")["value"], "ppc: the 68k's answer is 11")

    # Let both finish.
    refused = mcp.request("tools/call", {"name": "debug_break", "arguments": {"location": "main", "cpu": "m68k"}})
    expect(refused["isError"] and "running" in refused["content"][0]["text"],
           "68k: a breakpoint while it runs is refused with a clear error")
    mcp.call("debug_delete")
    state = mcp.call("debug_continue", timeout=60)
    expect(state["state"] == "exited", "ppc client ran to its end")
    state = mcp.call("debug_wait", cpu="m68k", timeout=30)
    expect(state["state"] == "exited", "68k server ended on the quit request")
    out = mcp.call("emu_read_file", name="T:pairppc.wos.out", wait_for="0 -> 1", timeout=10)["text"]
    expect("5 -> 11" in out and "9 -> 19" in out, "client output: 5 -> 11, 9 -> 19")
    if "--keep" not in sys.argv:
        mcp.call("emu_stop")
    print("E2E PAIR PASS")


if __name__ == "__main__":
    main()
