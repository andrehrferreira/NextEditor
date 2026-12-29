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
NEW = 5  # seconds in which a ticket may not be held yet by the one that wrote it
FAR = 1 << 30  # the part of the file that is held, after its text, so that who waits can read who has it
CACHE = ROOT / ".zig-cache/h"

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


def forget_changed(start, root=ROOT, cache=CACHE):
    """Zig notes the text of a source after it compiled it. One that was saved while that ran is noted as new beside an object of the
    old text, and every later build takes that object: seen as crashes at random places, after a header had changed. So what was
    compiled since `start` from a source that changed since then is compiled again the next time. Returns those sources."""
    changed = [file for folder in ("src", "tests", "thirdparty") for file in (root / folder).rglob("*") if file.is_file() and file.stat().st_mtime >= start]
    names = {file.relative_to(root).as_posix().lower() for file in changed}
    found = set()
    for note in cache.glob("*.txt") if names else ():
        if note.stat().st_mtime < start:
            continue
        # Some are noted with their whole path, and some from the folder of the project.
        try:
            lines = note.read_text("utf-8", "replace").splitlines()
        except PermissionError:
            continue  # a build outside of the turn has it, and writes it again
        used = {line.split(" ", 5)[-1].strip().replace("\\", "/").lower().removeprefix(f"{root.as_posix().lower()}/") for line in lines}
        if used & names:
            found |= used & names
            note.unlink(missing_ok=True)
    return sorted(found)


def is_waiting(ticket):
    """If the one that wrote this ticket still waits. It holds the file, and Windows lets go of it when a process ends, however it ends."""
    try:
        with ticket.open("r+b") as file:
            if not is_free(file) or time.time() - int(ticket.name.split("-")[1]) / 1e9 < NEW:
                return True
        ticket.unlink()
    except FileNotFoundError:
        return False
    except PermissionError:
        return True
    return False


@contextmanager
def ticket_in(queue, is_first):
    """A place in the queue. Its name sorts by the time of arrival, after those that go first. Gives what tells how many are before it."""
    queue.mkdir(parents=True, exist_ok=True)
    mine = queue / f"{0 if is_first else 1}-{time.time_ns():020}-{os.getpid()}"
    with mine.open("w+b") as file:
        while not is_free(file):  # another one looks at it just now
            time.sleep(0.01)
        try:
            yield lambda: sum(each.name < mine.name and is_waiting(each) for each in sorted(queue.iterdir()))
        finally:
            file.close()
            for _ in range(50):
                try:
                    mine.unlink(missing_ok=True)
                    break
                except PermissionError:  # another one looks at it just now. If it stays, the next one that looks takes it away
                    time.sleep(0.01)


@contextmanager
def turn(is_first=False, place=TURN):
    """One build or test run at a time in this folder, so that several agents do not take the whole computer. In the order in which they
    came, with those that go first before the others. What a script starts is in the turn of that script."""
    if os.environ.get(HAS_TURN):
        yield
        return
    place.parent.mkdir(exist_ok=True)
    with place.open("a+", encoding="utf-8") as file:
        with ticket_in(place.with_suffix(""), is_first) as before:
            said = None
            while (count := before()) or not is_free(file):
                file.seek(0)
                if (now := (file.read(200).strip(), count)) != said:
                    said = now
                    print(f"waiting for {now[0] or 'another script'}{f', and {count} more before this one' if count else ''}", flush=True)
                time.sleep(0.5)
        file.truncate(0)
        file.write(f"{' '.join([Path(sys.argv[0]).name, *sys.argv[1:]])[:150]}, process {os.getpid()}\n")
        file.flush()
        os.environ[HAS_TURN] = str(os.getpid())
        start = time.time()
        try:
            yield
        finally:
            del os.environ[HAS_TURN]
            if changed := forget_changed(start) if place == TURN else []:
                print(f"saved while it was compiled, so build again before a test: {', '.join(changed)}", flush=True)
