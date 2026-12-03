"""Paths and defaults, each overridable with a WOSDBG_* environment variable."""

import os
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def _env(name, default):
    return os.environ.get("WOSDBG_" + name, default)


TOOLCHAIN_BIN = Path(_env("TOOLCHAIN_BIN", "/home/mirek/ppc-amigaos-gcc/native-build/root-cross/bin"))
CROSS = _env("CROSS", str(TOOLCHAIN_BIN / "ppc-amigaos-"))
EMU_DIR = Path(_env("EMU_DIR", str(ROOT / "tools" / "emu")))
EMU_CONFIG = Path(_env("EMU_CONFIG", str(EMU_DIR / "wos-xephyr.uae")))
# The host directory the emulator mounts as Dev:, and the drawer used in it.
EMU_SHARE = Path(_env("EMU_SHARE", str(Path.home() / "Amiberry" / "share" / "Dev")))
EMU_DRAWER = _env("EMU_DRAWER", "wosdbg")
EMU_VOLUME = _env("EMU_VOLUME", "Dev:")
EMU_BOOT_SECONDS = float(_env("EMU_BOOT_SECONDS", "38"))
SCRATCH = Path(_env("SCRATCH", "/tmp/wosdbg-mcp"))
DEFAULT_PORT = 2159
M68K_DEFAULT_PORT = 2160
M68K_PREFIX = _env("M68K_PREFIX", "/opt/amiga/bin/m68k-amigaos-")


def tool(name):
    """Full path of a cross binutils tool (nm, addr2line, objdump, readelf)."""
    return CROSS + name


def gdb():
    """A gdb that knows PowerPC: WOSDBG_GDB, the local copy, or the system's."""
    candidates = [
        os.environ.get("WOSDBG_GDB"),
        str(ROOT / "tools" / "gdb" / "root" / "usr" / "bin" / "gdb-multiarch"),
        shutil.which("gdb-multiarch"),
        shutil.which("powerpc-linux-gnu-gdb"),
    ]
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return candidate
    raise FileNotFoundError(
        "no PowerPC-capable gdb: run tools/setup-gdb.sh, install gdb-multiarch, or set WOSDBG_GDB"
    )


def m68k_tool(name):
    """Full path of a 68k binutils tool (addr2line, objcopy, nm)."""
    return M68K_PREFIX + name


def m68k_gdb():
    """The gdb for 68k hunk executables (it reads their STABS): WOSDBG_M68K_GDB or m68k-amigaos-gdb."""
    candidate = os.environ.get("WOSDBG_M68K_GDB") or M68K_PREFIX + "gdb"
    if Path(candidate).exists():
        return candidate
    raise FileNotFoundError(f"no 68k gdb at {candidate}: install m68k-amigaos-gdb (bebbo's amiga-gcc) or set WOSDBG_M68K_GDB")
