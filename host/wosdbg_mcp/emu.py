"""Amiberry (CyberStorm PPC, WarpOS) in a nested Xephyr display.

Drives tools/emu/run.sh and xin.py. Files reach the Amiga through the host
directory the emulator mounts as Dev:. Only the instance started from here is
ever stopped.
"""

import shutil
import subprocess
import time
from pathlib import Path

from . import config


class EmuError(Exception):
    pass


def _run(*args, timeout=120):
    script = config.EMU_DIR / "run.sh"
    done = subprocess.run([str(script), *args], capture_output=True, text=True, timeout=timeout)
    if done.returncode != 0:
        raise EmuError((done.stderr or done.stdout).strip() or f"run.sh {args[0]} failed")
    return done.stdout.strip()


def status():
    return _run("status")


def start(config_path=None, wait=True):
    if status() == "running":
        return "already running"
    _run("start", str(config_path or config.EMU_CONFIG))
    if wait:
        time.sleep(config.EMU_BOOT_SECONDS)
    return "started"


def stop():
    _run("stop")
    for _ in range(40):
        if status() != "running":
            break
        time.sleep(0.5)
    else:
        raise EmuError("the emulator did not stop")
    time.sleep(1)
    return "stopped"


def screenshot(path=None):
    config.SCRATCH.mkdir(parents=True, exist_ok=True)
    path = Path(path) if path else config.SCRATCH / f"screen-{int(time.time())}.png"
    _run("shot", str(path))
    return str(path)


def shell():
    """Opens a new Shell on Workbench and changes to the shared drawer."""
    _run("shell")
    type_line(f"cd {config.EMU_VOLUME}{config.EMU_DRAWER}")
    time.sleep(1)


def type_line(text):
    _run("type", text)


def keys(*args):
    script = config.EMU_DIR / "xin.py"
    done = subprocess.run(["python3", str(script), *args], capture_output=True, text=True, timeout=120)
    if done.returncode != 0:
        raise EmuError(done.stderr.strip())


def drawer():
    path = config.EMU_SHARE / config.EMU_DRAWER
    path.mkdir(parents=True, exist_ok=True)
    return path


def deploy(source, name=None):
    """Copies a host file into the shared drawer; returns its Amiga path."""
    source = Path(source)
    if not source.is_file():
        raise EmuError(f"no such file: {source}")
    target = drawer() / (name or source.name)
    shutil.copy2(source, target)
    return f"{config.EMU_VOLUME}{config.EMU_DRAWER}/{target.name}"


def read_output(name, wait_for=None, timeout=0):
    """Text of a file in the shared drawer, optionally waiting for a substring."""
    path = drawer() / name
    deadline = time.time() + timeout
    while True:
        text = path.read_text(errors="replace") if path.exists() else ""
        if wait_for is None or wait_for in text or time.time() >= deadline:
            return text
        time.sleep(0.5)


def fetch(amiga_path, timeout=15):
    """Text of a file anywhere on the Amiga: a Shell 'copy' brings it to the shared drawer.

    Programs under test write to T: (RAM) and not to the shared drawer: a PowerPC
    program writing straight into the host directory now and then stalls the emulator.
    The Shell must be free (programs started with 'run' leave it free)."""
    name = "fetch-" + "".join(c if c.isalnum() or c in "._-" else "_" for c in amiga_path.split(":")[-1].split("/")[-1])
    target = drawer() / name
    target.unlink(missing_ok=True)
    type_line(f"copy {amiga_path} {config.EMU_VOLUME}{config.EMU_DRAWER}/{name}")
    deadline = time.time() + timeout
    size = -1
    while time.time() < deadline:
        time.sleep(0.4)
        if target.exists():
            now = target.stat().st_size
            if now == size:
                return target.read_text(errors="replace")
            size = now
    return target.read_text(errors="replace") if target.exists() else ""
