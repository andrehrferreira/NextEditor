"""Every check, in the order in which it is cheapest to fail: build, lint, tests.

    python scripts/gate.py            before a push, as the hook does
    python scripts/gate.py --commit   before a commit: the build and the lint

The build goes to zig-out/gate, so that an editor that runs from zig-out/bin does not hold its files. A second run in this folder waits
for the first, and so do scripts/test.py and scripts/tidy.py.
"""
import os
import subprocess
import sys
import time

from tools import ROOT, find_zig, turn

PLACE = "zig-out/gate"


def step(name, *command, **variables):
    start = time.monotonic()
    code = subprocess.run(command, cwd=ROOT, env={**os.environ, **variables}).returncode
    print(f"{'ok' if not code else 'FAILED':7}{name}, {time.monotonic() - start:.0f} s", flush=True)
    if code:
        sys.exit(code)


def main():
    python = sys.executable
    step("build", find_zig(), "build", "-j4", "--prefix", PLACE, "--summary", "failures")
    step("lint", python, "-B", "scripts/lint.py")
    if "--commit" not in sys.argv:
        step("tests", python, "-B", "scripts/test.py", NEXTEDITOR_PROGRAM=str(ROOT / PLACE / "bin" / ("nexteditor.exe" if os.name == "nt" else "nexteditor")))


if __name__ == "__main__":
    with turn():
        main()
