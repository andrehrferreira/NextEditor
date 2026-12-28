"""What the scripts share: the programs that they use, and the turn of the ones that need the whole computer."""
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import sys
import time

ROOT = Path(__file__).resolve().parent.parent
TOOLS = ROOT / ".tools/lint"
ZIG = "0.15.2"
TURN, HAS_TURN = ROOT / "zig-out/turn.txt", "NEXTEDITOR_HAS_TURN"
FAR = 1 << 30  # the part of the file that is held, after its text, so that who waits can read who has it

# What a script prints of other programs can have letters that a file or a pipe in the code page of Windows does not take.
for stream in (sys.stdout, sys.stderr):
    stream.reconfigure(errors="backslashreplace")


def find_zig():
    """The variable ZIG, the one of PATH, or the one that WinGet installed, on Linux the one that scripts/install_linux.sh took."""
    if found := os.environ.get("ZIG") or shutil.which("zig"):
        return found
    if os.name != "nt":
        if (own := ROOT / f".tools/zig-x86_64-linux-{ZIG}/zig").is_file():
            return str(own)
        sys.exit(f"Zig {ZIG} was not found. Put it in PATH, or run scripts/install_linux.sh, which takes it into .tools")
    packages = Path(os.environ.get("LOCALAPPDATA", ROOT)) / "Microsoft/WinGet/Packages"
    for found in packages.glob(f"zig.zig*/zig-*-{ZIG}/zig.exe"):
        return str(found)
    sys.exit(f"Zig {ZIG} was not found. Install it with: winget install zig.zig --version {ZIG}")


def tool(name):
    """A tool of scripts/requirements-lint.txt. The program itself, because the start of a Python wrapper costs more than its work."""
    for folder in (TOOLS, Path(sys.prefix)):
        for pattern in (f"**/data/bin/{name}*", f"Scripts/{name}.exe", f"bin/{name}"):
            for found in folder.glob(pattern):
                if found.is_file() and found.stem == name:
                    return str(found)
    if found := shutil.which(name):
        return found
    sys.exit(f"{name} was not found. Run: python scripts/setup.py")


def is_free(file):
    """Holds the file until this process ends, however it ends. False while another process has it."""
    try:
        if os.name == "nt":
            import msvcrt
            file.seek(FAR)
            msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        return False
    return True


@contextmanager
def turn():
    """One build, test run or look at the code at a time in this folder, so that several agents do not take the whole computer.
    What a script starts is in the turn of that script."""
    if os.environ.get(HAS_TURN):
        yield
        return
    TURN.parent.mkdir(exist_ok=True)
    with TURN.open("a+", encoding="utf-8") as file:
        said = None
        while not is_free(file):
            file.seek(0)
            if (who := file.read(200).strip()) != said:
                said = who
                print(f"waiting for {who or 'another script'}", flush=True)
            time.sleep(0.5)
        file.truncate(0)
        file.write(f"{' '.join([Path(sys.argv[0]).name, *sys.argv[1:]])[:150]}, process {os.getpid()}\n")
        file.flush()
        os.environ[HAS_TURN] = str(os.getpid())
        try:
            yield
        finally:
            del os.environ[HAS_TURN]
