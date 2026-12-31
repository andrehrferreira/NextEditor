"""Measures NextEditor beside VS Code on this computer: how long until the window is there and until it is drawn, the memory, and the
work of the processor while nobody touches it.

    zig build release -Dtarget=x86_64-windows-gnu
    python scripts/compare_vscode.py

Close other programs first and do not touch the computer: the windows are real and in front of all others, for about 12 minutes. A
computer that is busy is refused, because the numbers would be false. At the end it prints a table for the docs, and
zig-out/compare/result.json has each round.

Both open the same folder of 2,000 small files with one of them in a tab, in turn, with settings of their own and without extensions
or accounts. The first round of each does not count, because it writes the settings and fills the memory of Windows for files.
"""
import argparse
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import time

from tools import ROOT, TEST_TURN, turn

PLACE = ROOT / "zig-out/compare"
FILES, IN_ONE = 2000, 50
WIDE, HIGH = 160, 100  # of the small picture in which two moments of a window are compared
SAME = 0.02  # the part of the picture that may still change, because the cursor blinks
CALM = 5  # percent of the processors that others may use
OPENS_IN, LOOKS, RESTS = 60, 10, 20  # seconds
SUSPENDED, CLOSE, TOPMOST, ONLY_IN_FRONT = 0x4, 0x10, -1, 0x1 | 0x2 | 0x10
WHAT = {"window": "Until the window is there, ms", "drawn": "Until it is drawn, ms", "memory": "Memory that only it uses, MB", "reserved": "Memory that it reserved, MB", "processes": "Processes",
        "processor": "One processor while nobody touches it, %"}

if os.name == "nt":
    kernel, user, gdi, ntdll = (ctypes.WinDLL(name, use_last_error=True) for name in ("kernel32", "user32", "gdi32", "ntdll"))
    for call in (kernel.CreateJobObjectW, kernel.OpenProcess, user.GetDC, gdi.CreateCompatibleDC, gdi.CreateCompatibleBitmap, gdi.SelectObject):
        call.restype = ctypes.c_void_p
    VISIT = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)


class Memory(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD), ("others", ctypes.c_size_t * 8), ("reserved", ctypes.c_size_t), ("own", ctypes.c_size_t), ("shared", ctypes.c_uint64)]


class Members(ctypes.Structure):
    _fields_ = [("assigned", wintypes.DWORD), ("count", wintypes.DWORD), ("ids", ctypes.c_size_t * 1024)]


class Work(ctypes.Structure):
    _fields_ = [("user", ctypes.c_int64), ("kernel", ctypes.c_int64), ("period", ctypes.c_int64 * 2), ("counts", wintypes.DWORD * 4)]


class Bitmap(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("width", wintypes.LONG), ("height", wintypes.LONG), ("planes", wintypes.WORD), ("bits", wintypes.WORD), ("rest", wintypes.DWORD * 6)]


def check(done):
    if not done:
        raise ctypes.WinError(ctypes.get_last_error())
    return done


@contextmanager
def opened(process):
    """The handle of a process, or None when it ended meanwhile."""
    handle = kernel.OpenProcess(0x1000 | 0x1, False, process)  # what Windows says of it, and to end it
    try:
        yield ctypes.c_void_p(handle) if handle else None
    finally:
        if handle:
            kernel.CloseHandle(ctypes.c_void_p(handle))


def times(call, *before):
    """The numbers of GetProcessTimes or GetSystemTimes, in seconds."""
    parts = [ctypes.c_uint64() for _ in range(4 if before else 3)]
    check(call(*before, *map(ctypes.byref, parts)))
    return [part.value / 1e7 for part in parts]


def use_of_all(seconds):
    """Percent of all processors that everything on this computer used."""
    idle, *work = times(kernel.GetSystemTimes)
    time.sleep(seconds)
    idle_then, *work_then = times(kernel.GetSystemTimes)
    return 100 * (1 - (idle_then - idle) / (sum(work_then) - sum(work)))  # the time of the kernel has the idle one in it


class Family:
    """A program with everything that it started. A job of Windows knows them exactly. The host of NextEditor leaves the job, and is found
    by its place in the settings of this run."""

    def __init__(self, line, store):
        self.store = str(store).lower()
        self.job = ctypes.c_void_p(check(kernel.CreateJobObjectW(None, None)))
        self.process = subprocess.Popen(line, creationflags=SUSPENDED, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        handle = wintypes.HANDLE(int(self.process._handle))
        check(kernel.AssignProcessToJobObject(self.job, handle))
        self.start = time.perf_counter()
        ntdll.NtResumeProcess(handle)

    def ask(self, kind, answer):
        check(kernel.QueryInformationJobObject(self.job, kind, ctypes.byref(answer), ctypes.sizeof(answer), None))
        return answer

    def inside(self):
        members = self.ask(3, Members())
        return set(members.ids[:members.count])

    def outside(self):
        ids, size = (wintypes.DWORD * 8192)(), wintypes.DWORD()
        check(kernel.K32EnumProcesses(ids, ctypes.sizeof(ids), ctypes.byref(size)))
        found = set()
        for process in ids[:size.value // 4]:
            with opened(process) as handle:
                name, length = ctypes.create_unicode_buffer(1024), wintypes.DWORD(1024)
                if handle and kernel.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(length)) and name.value.lower().startswith(self.store):
                    found.add(process)
        return found - self.inside()

    def window(self, is_shown=True):
        found, own = [], self.inside()

        def visit(window, _):
            process, place = wintypes.DWORD(), wintypes.RECT()
            user.GetWindowThreadProcessId(wintypes.HWND(window), ctypes.byref(process))
            if process.value in own and (user.IsWindowVisible(wintypes.HWND(window)) or not is_shown):
                user.GetWindowRect(wintypes.HWND(window), ctypes.byref(place))
                if place.right - place.left > 400 and place.bottom - place.top > 300:
                    found.append(window)
            return True

        user.EnumWindows(VISIT(visit), 0)
        return found[0] if found else None

    def memory(self):
        """What Task Manager shows as memory, what is reserved, and the number of processes."""
        own = reserved = count = 0
        for process in self.inside() | self.outside():
            with opened(process) as handle:
                memory = Memory(size=ctypes.sizeof(Memory))
                if handle:
                    check(kernel.K32GetProcessMemoryInfo(handle, ctypes.byref(memory), memory.size))
                    own, reserved, count = own + memory.own, reserved + memory.reserved, count + 1
        return own, reserved, count

    def seconds(self):
        """Of one processor, since the start."""
        work = self.ask(1, Work())
        total = (work.user + work.kernel) / 1e7
        for process in self.outside():
            with opened(process) as handle:
                total += sum(times(kernel.GetProcessTimes, handle)[2:]) if handle else 0
        return total

    def end(self):
        if window := self.window():
            user.PostMessageW(wintypes.HWND(window), CLOSE, 0, 0)
        give_up = time.monotonic() + 10
        while self.inside() and time.monotonic() < give_up:
            time.sleep(0.1)
        kernel.TerminateJobObject(self.job, 1)
        for process in self.outside():
            with opened(process) as handle:
                if handle:
                    kernel.TerminateProcess(handle, 1)
        self.process.wait()
        kernel.CloseHandle(self.job)


def pictures(window, start, seconds):
    """Small pictures of the place of the window on the screen, each with the milliseconds since the start."""
    place, screen = wintypes.RECT(), ctypes.c_void_p(user.GetDC(None))
    memory = ctypes.c_void_p(gdi.CreateCompatibleDC(screen))
    small = ctypes.c_void_p(gdi.CreateCompatibleBitmap(screen, WIDE, HIGH))
    before = ctypes.c_void_p(gdi.SelectObject(memory, small))
    gdi.SetStretchBltMode(memory, 4)  # each point is the average of those that it stands for
    form, taken = Bitmap(ctypes.sizeof(Bitmap), WIDE, -HIGH, 1, 32), []
    try:
        end = time.perf_counter() + seconds
        while time.perf_counter() < end:
            check(user.GetWindowRect(wintypes.HWND(window), ctypes.byref(place)))
            at, points = time.perf_counter(), (ctypes.c_uint32 * (WIDE * HIGH))()
            check(gdi.StretchBlt(memory, 0, 0, WIDE, HIGH, screen, place.left, place.top, place.right - place.left, place.bottom - place.top, 0xCC0020))
            check(gdi.GetDIBits(memory, small, 0, HIGH, points, ctypes.byref(form), 0))
            taken.append((1000 * (at - start), points))
            time.sleep(0.005)
    finally:
        gdi.SelectObject(memory, before)
        gdi.DeleteObject(small)
        gdi.DeleteDC(memory)
        user.ReleaseDC(None, screen)
    return taken


def drawn_at(taken):
    """The first moment after which the picture stays as it is at the end."""
    last = list(taken[-1][1])
    at = taken[-1][0]
    for moment, points in reversed(taken):
        if sum(one != other for one, other in zip(points, last, strict=True)) > SAME * len(last):
            break
        at = moment
    if at > taken[-1][0] - 1000:
        raise SystemExit("The window still changed at the end, so nobody can say when it was drawn. Is something in front of it?")
    return at


def measure(line, store):
    family = Family(line, store)
    try:
        while not (window := family.window()):
            if time.perf_counter() - family.start > OPENS_IN:
                raise SystemExit(f"{line[0]} showed no window in {OPENS_IN} seconds")
            time.sleep(0.002)
        shown = 1000 * (time.perf_counter() - family.start)
        user.SetWindowPos(wintypes.HWND(window), wintypes.HWND(TOPMOST), 0, 0, 0, 0, ONLY_IN_FRONT)
        drawn = drawn_at(pictures(window, family.start, LOOKS))
        time.sleep(RESTS)
        own, reserved, count = family.memory()
        before, start = family.seconds(), time.perf_counter()
        time.sleep(RESTS)
        used = 100 * (family.seconds() - before) / (time.perf_counter() - start)
        return {"window": shown, "drawn": drawn, "memory": own / 2**20, "reserved": reserved / 2**20, "processes": count, "processor": used}
    finally:
        family.end()


def make_folder():
    """The same files each time, so that another computer can measure the same."""
    folder = PLACE / "folder"
    for number in range(FILES):
        file = folder / f"part_{number // IN_ONE:02}/file_{number:04}.cpp"
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text("".join(f"int value_{line}(int number) {{ return number * {line} + {number}; }}\n" for line in range(60)), encoding="utf-8", newline="\n")
    return folder, folder / "part_00/file_0000.cpp"


def editors(program, code):
    """The name of each with its version, how it starts, and its settings, which are new."""
    for name in ("next", "code"):
        if (PLACE / name).exists():
            shutil.rmtree(PLACE / name)
    folder, file = make_folder()
    ours, theirs = PLACE / "next", PLACE / "code"
    (ours / "nobody").mkdir(parents=True)
    (theirs / "User").mkdir(parents=True)
    (theirs / "User/settings.json").write_text(json.dumps({"workbench.startupEditor": "none", "security.workspace.trust.enabled": False, "telemetry.telemetryLevel": "off", "update.mode": "none",
                                                           "extensions.autoUpdate": False, "chat.disableAIFeatures": True}), encoding="utf-8")
    version = re.search(r'\.version = "([\d.]+)"', (ROOT / "build.zig.zon").read_text(encoding="utf-8"))[1]
    said = subprocess.run([str(code.parent / "bin/code.cmd"), "--version"], capture_output=True, encoding="utf-8", check=True).stdout.split()[0]
    return {f"NextEditor {version}": ([str(program), str(folder), str(file), "--settings", str(ours), "--accounts", str(ours / "nobody"), "--claude", "off", "--github", "off", "--size", "1200x800",
                                       "--set", "rulebook.install=Never"], ours),
            f"VS Code {said}": ([str(code), "--user-data-dir", str(theirs), "--extensions-dir", str(theirs / "extensions"), "--new-window", str(folder), str(file)], theirs)}


def table(rounds):
    """The middle of the rounds, and the smallest and largest behind it."""
    def cell(values):
        digits = 1 if max(values) < 10 and any(value % 1 for value in values) else 0
        return f"**{statistics.median(values):,.{digits}f}** ({min(values):,.{digits}f} to {max(values):,.{digits}f})"

    lines = [f"| | {' | '.join(rounds)} |", f"|---|{'---|' * len(rounds)}"]
    return "\n".join(lines + [f"| {words} | {' | '.join(cell([each[key] for each in every]) for every in rounds.values())} |" for key, words in WHAT.items()])


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--program", type=Path, default=ROOT / "zig-out/release/app/current/nexteditor.exe", help="NextEditor, of a release build")
    parser.add_argument("--code", type=Path, help="Code.exe, when it is not the one of the command code")
    parser.add_argument("--rounds", type=int, default=5, help="those that count")
    options = parser.parse_args()
    if os.name != "nt":
        sys.exit("Only for Windows")
    if not options.program.is_file():
        sys.exit(f"{options.program} is not there. Build it first: zig build release -Dtarget=x86_64-windows-gnu")
    command = shutil.which("code")
    code = options.code or (Path(command).resolve().parent.parent / "Code.exe" if command else None)
    if not code or not code.is_file():
        sys.exit("VS Code was not found. Give its place with --code")
    user.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))  # the places of the windows in real points
    with turn(place=TEST_TURN), turn():
        both = editors(options.program.resolve(), code)
        rounds = {name: [] for name in both}
        for number in range(options.rounds + 1):
            for name, (line, store) in both.items():
                if (use := use_of_all(5)) > CALM:
                    sys.exit(f"Other programs use {use:.0f}% of the processors, and more than {CALM}% makes the numbers false. Close them and start again")
                got = measure(line, store)
                print(f"{'does not count' if not number else f'round {number}'}: {name}: {', '.join(f'{key} {value:.1f}' for key, value in got.items())}", flush=True)
                if number:
                    rounds[name].append(got)
    computer = f"{os.cpu_count()} processors, Windows {'.'.join(map(str, sys.getwindowsversion()[:3]))}"
    (PLACE / "result.json").write_text(json.dumps({"day": time.strftime("%Y-%m-%d"), "computer": computer, "rounds": rounds}, indent=1), encoding="utf-8")
    print(f"\n{time.strftime('%Y-%m-%d')}, {computer}, {options.rounds} rounds\n\n{table(rounds)}")


if __name__ == "__main__":
    main()
