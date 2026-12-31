"""Every check, in the order in which it is cheapest to fail: build, lint, rules, tests.

    python scripts/gate.py            before a push, as the hook does
    python scripts/gate.py --commit   before a commit: the build, the lint and the tests that only read the code

The build goes to zig-out/gate, so that an editor that runs from zig-out/bin does not hold its files. It waits for the build or the test
that runs in this folder, and goes before the others that wait.
"""
from contextlib import nullcontext
import os
import subprocess
import sys
import time

from tools import ROOT, TEST_TURN, find_zig, turn

PLACE = "zig-out/gate"


def step(name, *command, **variables):
    start = time.monotonic()
    code = subprocess.run(command, cwd=ROOT, env={**os.environ, **variables}).returncode
    print(f"{'ok' if not code else 'FAILED':7}{name}, {time.monotonic() - start:.0f} s", flush=True)
    if code:
        sys.exit(code)


def main():
    python = sys.executable
    step("build", find_zig(), "build", "-j8", "--prefix", PLACE, "--summary", "failures")
    step("lint", python, "-B", "scripts/lint.py")
    step("rules", python, "-B", "-m", "unittest", "test_look", "test_workbench.DeclarationTest", PYTHONPATH="tests")
    if "--commit" not in sys.argv:
        step("tests", python, "-B", "scripts/test.py", "--again", NEXTEDITOR_PROGRAM=str(ROOT / PLACE / "bin" / ("nexteditor.exe" if os.name == "nt" else "nexteditor")))


if __name__ == "__main__":
    # Somebody waits for the commit or the push. Only a push runs tests, and nobody else's run beside them.
    with nullcontext() if "--commit" in sys.argv else turn(is_first=True, place=TEST_TURN), turn(is_first=True):
        main()
