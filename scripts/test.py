"""Runs the tests in parallel, one process for each class:

    python scripts/test.py                    all of them
    python scripts/test.py session update     only tests/test_session.py and tests/test_update.py

Build first (zig build). NEXTEDITOR_PROGRAM names another build. A second run in this folder waits for the first.
"""
import ast
from concurrent.futures import ThreadPoolExecutor, as_completed
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import os
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

from tools import turn

TESTS = Path(__file__).resolve().parent.parent / "tests"
LONGEST = 300  # seconds for one class
AT_ONCE = max(2, min(4, (os.cpu_count() or 4) // 2))


def classes(names):
    """The classes with tests of these files, such as test_session.SessionTest."""
    files = [TESTS / f"test_{name}.py" for name in names] or sorted(TESTS.glob("test_*.py"))
    for file in files:
        for item in ast.parse(file.read_text(encoding="utf-8")).body:
            if isinstance(item, ast.ClassDef) and any(isinstance(each, ast.FunctionDef) and each.name.startswith("test_") for each in item.body):
                yield f"{file.stem}.{item.name}"


@contextmanager
def family(process):
    """Gives what ends this process with everything that it started, such as a hidden editor and its ssh. A job of Windows knows
    them exactly, also those whose parent ended before."""
    if os.name != "nt":
        yield lambda: os.killpg(process.pid, signal.SIGKILL)  # the process leads a group of its own
        return
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    job = wintypes.HANDLE(kernel.CreateJobObjectW(None, None))
    try:
        if not kernel.AssignProcessToJobObject(job, wintypes.HANDLE(int(process._handle))):
            process.kill()
            raise ctypes.WinError(ctypes.get_last_error())
        yield lambda: kernel.TerminateJobObject(job, 1)
    finally:
        kernel.CloseHandle(job)


def run(name):
    start = time.monotonic()
    line = [sys.executable, "-X", "utf8", "-B", "-m", "unittest", name]
    with subprocess.Popen(line, cwd=TESTS, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8", errors="replace", start_new_session=os.name != "nt") as process, family(process) as end:
        try:
            said = "".join(process.communicate(timeout=LONGEST))
            code = process.returncode
        except subprocess.TimeoutExpired:
            end()
            code, said = 1, f"{name} did not end in {LONGEST} seconds\n{process.communicate()[1]}"
    return name, code, said, time.monotonic() - start


def main():
    failed, count, start = [], 0, time.monotonic()
    with ThreadPoolExecutor(AT_ONCE) as pool:
        for work in as_completed([pool.submit(run, name) for name in classes(sys.argv[1:])]):
            name, code, said, seconds = work.result()
            tests = int((re.search(r"Ran (\d+) test", said) or [0, 0])[1])
            skipped = re.search(r"skipped=(\d+)", said)
            count += tests
            print(f"{'FAILED' if code else 'ok':7}{name}: {tests} tests in {seconds:.0f} s{f', {skipped[1]} skipped' if skipped else ''}", flush=True)
            if code:
                failed.append(name)
                print(said, flush=True)
    print(f"{count} tests in {time.monotonic() - start:.0f} s, " + (f"failed: {', '.join(failed)}" if failed else "all passed"))
    return 1 if failed or not count else 0


if __name__ == "__main__":
    with turn():
        code = main()
    sys.exit(code)
