"""A clean byte stream to the agent over a serial-like link, for gdb.

    python3 -m wosdbg_mcp.proxy serial:/dev/ttyUSB0[:BAUD]
    python3 -m wosdbg_mcp.proxy rawtcp:HOST:PORT      a serial port served over TCP (an emulator's)
    python3 -m wosdbg_mcp.proxy tfpi:USER@HOST        TF Pi's serial channel, over ssh

gdb runs this as "target remote | ...". A serial line has no connections:
what an earlier session sent may still be queued, and its answers would be
taken for answers to the new session. So before any byte of gdb's goes out,
the proxy sends qWosdbg.Sync with a nonce until the agent echoes that
nonce, and throws away everything before the echo.

TF Pi: a314d appends what the Amiga writes with RawPutChar to serial.log and
feeds what is written to the pty "tty" to RawMayGetChar (TF4060 firmware
with the fake serial port). The remote half follows the log from its end.
"""

import os
import select
import shlex
import socket
import subprocess
import sys
import time

TFPI_REMOTE = r'''
import os, select, sys
base = next((d for d in ("/run/a314d", "/tmp/a314d") if os.path.exists(d + "/serial.log") or os.path.exists(d + "/tty")), None)
if base is None:
    sys.exit("no a314d serial log: a314d is not running, or the firmware has no fake serial port")
log_path = base + "/serial.log"
tty = os.open(base + "/tty", os.O_WRONLY | os.O_NOCTTY)
log = open(log_path, "rb")
log.seek(0, 2)
while True:
    ready, _, _ = select.select([0], [], [], 0.01)
    if ready:
        data = os.read(0, 4096)
        if not data:
            break
        os.write(tty, data)
    chunk = log.read()
    if chunk:
        os.write(1, chunk)
    else:
        try:
            if os.stat(log_path).st_size < log.tell():  # rotated to serial.log.1
                log.close()
                log = open(log_path, "rb")
        except OSError:
            pass
'''

BAUDS = (9600, 19200, 38400, 57600, 115200, 230400)


def open_link(target):
    """(read fd, write fd, cleanup) for a target string."""
    kind, _, rest = target.partition(":")
    if kind == "rawtcp":
        host, _, port = rest.rpartition(":")
        sock = socket.create_connection((host, int(port)), timeout=10)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.settimeout(None)
        return sock.fileno(), sock.fileno(), sock.close
    if kind == "serial":
        import termios
        device, _, baud = rest.partition(":")
        baud = int(baud or 115200)
        if baud not in BAUDS:
            sys.exit(f"baud rate {baud}: use one of {BAUDS}")
        fd = os.open(device, os.O_RDWR | os.O_NOCTTY)
        attrs = termios.tcgetattr(fd)
        speed = getattr(termios, f"B{baud}")
        attrs[0] = 0                                  # no input translation
        attrs[1] = 0                                  # no output translation
        attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] = 0                                  # raw
        attrs[4] = attrs[5] = speed
        attrs[6][termios.VMIN], attrs[6][termios.VTIME] = 1, 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        return fd, fd, lambda: os.close(fd)
    if kind == "tfpi":
        process = subprocess.Popen(["ssh", "-o", "BatchMode=yes", rest, "python3 -u -c " + shlex.quote(TFPI_REMOTE)],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        return process.stdout.fileno(), process.stdin.fileno(), process.kill
    sys.exit(f"unknown link '{target}'\n{__doc__}")


def packet(body):
    return b"$" + body + b"#" + f"{sum(body) & 255:02x}".encode()


class EchoFilter:
    """Removes the link's echo of what was sent.

    On a TF4060 the firmware keeps a Shell on the serial port. It cannot be
    closed, and it echoes every character typed at it, so each packet sent
    to the agent comes back in the log. The filter remembers what was sent
    and drops the same bytes, in order, from what comes back. A byte the
    agent sends that happens to equal the next expected echo byte is dropped
    in its place and the echo passes instead: the stream is the same.
    Expected bytes that never come back (the Shell's line is full) expire.
    """

    def __init__(self):
        self.pending = []           # [byte, time sent]

    def sent(self, data):
        now = time.time()
        self.pending.extend([byte, now] for byte in data)

    def received(self, data):
        now = time.time()
        while self.pending and now - self.pending[0][1] > 3.0:
            self.pending.pop(0)
        out = bytearray()
        for byte in data:
            if self.pending and self.pending[0][0] == byte:
                self.pending.pop(0)
            else:
                out.append(byte)
        return bytes(out)


def sync(read_fd, write_fd, timeout=60):
    """Sends the nonce query until the agent's answer comes back; drops all
    else. Returns None on failure, else whether the link echoes."""
    nonce = os.urandom(6).hex().encode()
    want = b"$WosdbgSync:" + nonce + b"#"
    deadline = time.time() + timeout
    seen = b""
    next_send = 0.0
    while time.time() < deadline:
        if time.time() >= next_send:
            os.write(write_fd, b"+" + packet(b"qWosdbg.Sync:" + nonce))
            next_send = time.time() + 2.0
        ready, _, _ = select.select([read_fd], [], [], 0.2)
        if not ready:
            continue
        data = os.read(read_fd, 4096)
        if not data:
            return None
        seen = (seen + data)[-4096:]
        at = seen.find(want)
        if at >= 0:
            # Take the checksum, acknowledge, and let the line go quiet:
            # repeats of the query may still be answered.
            os.write(write_fd, b"+")
            quiet = time.time() + 1.0
            while time.time() < quiet:
                if select.select([read_fd], [], [], 0.2)[0]:
                    if os.read(read_fd, 4096):
                        os.write(write_fd, b"+")
                        quiet = time.time() + 1.0
            return b"$qWosdbg.Sync:" + nonce in seen
    return None


def first_packet(data):
    """gdb resends its first packet while the sync runs: pass one copy only."""
    end = data.find(b"#")
    return data[:end + 3] if end >= 0 else data


def relay(read_fd, write_fd, echoes):
    echo = EchoFilter() if echoes else None

    def send(data):
        if echo:
            echo.sent(data)
        os.write(write_fd, data)

    if select.select([0], [], [], 0)[0]:
        send(first_packet(os.read(0, 65536)))
    while True:
        ready, _, _ = select.select([0, read_fd], [], [])
        if 0 in ready:
            data = os.read(0, 4096)
            if not data:
                return
            send(data)
        if read_fd in ready:
            data = os.read(read_fd, 4096)
            if not data:
                return
            if echo:
                data = echo.received(data)
            if data:
                os.write(1, data)


def main(argv):
    if len(argv) != 1:
        sys.exit(__doc__)
    read_fd, write_fd, cleanup = open_link(argv[0])
    try:
        echoes = sync(read_fd, write_fd)
        if echoes is None:
            sys.exit("the wosdbg agent does not answer on this link: is the program stopped and waiting (ENV:WOSDBG raw or serial)?")
        relay(read_fd, write_fd, echoes)
    finally:
        cleanup()


if __name__ == "__main__":
    main(sys.argv[1:])
