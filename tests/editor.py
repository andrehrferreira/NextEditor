"""What the tests share: they start the editor hidden, play steps in it and read its state.

Build first (zig build). NEXTEDITOR_PROGRAM names another build. Everything that a test writes stays in zig-out/tests.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import threading
import time
import unittest

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "python"))
import nexteditor  # noqa: E402 - it is found through the line above

PROGRAM = Path(os.environ.get("NEXTEDITOR_PROGRAM", ROOT / "zig-out/bin" / ("nexteditor.exe" if os.name == "nt" else "nexteditor")))
FOLDERS = ROOT / "zig-out/tests"
# The hook runs the tests inside of git push, whose GIT_DIR and GIT_SSH_COMMAND lead to the repository and the key of the person.
for name in [each for each in os.environ if each.startswith("GIT_")]:
    del os.environ[name]
os.environ.pop("NEXTEDITOR_SESSION", None)  # of the Claude Code that runs the tests, whose window is no test's
os.environ["GIT_CEILING_DIRECTORIES"] = str(FOLDERS)  # the folder of a test is not in the repository around it
# Nothing here reaches the person: no window, no accounts, no GitHub, and no rulebook in the folders of the tests.
HIDDEN = ["--hidden", "--scale", "1", "--size", "1600x1000", "--github", "off", "--set", "rulebook.install=Never"]
# For what only Windows has, or what the editor does not have on Linux yet: docs/linux.md lists it.
on_windows = unittest.skipUnless(os.name == "nt", "only on Windows")
LONGEST_WORDS = 6000  # of the state in the message of a test that failed
LOST = ("nothing on the window", "never saw", "unknown step", "there is no key", "command not available", "the click did not reach")


def remove(folder):
    """Git writes files that cannot be changed, which Windows does not delete before they can. A program that the editor
    started, such as git, holds its folder or file for a moment after the editor closed."""
    def allow(delete, path, _):
        os.chmod(path, stat.S_IWRITE)
        delete(path)

    def is_gone():
        target = Path(f"\\\\?\\{os.path.abspath(str(folder))}") if os.name == "nt" and not str(folder).startswith("\\\\") else folder
        try:
            target.unlink() if target.is_file() else shutil.rmtree(target, onexc=allow)
        except FileNotFoundError:
            pass
        except PermissionError:
            return False
        return True

    if folder.exists():
        wait_until(is_gone, 10, f"{folder} is still in use")


def command(*steps, folder=None, extra=()):
    line = [str(PROGRAM), *([str(folder)] if folder else ["--empty"]), *HIDDEN, *extra]
    for step in steps:
        line += ["--step", step]
    return line


def read_states(printed):
    """What the steps printed, without a line that was cut off in the middle, and the errors in it."""
    states = [json.loads(line) for line in printed.split("\n") if line.startswith("{") and line.endswith("}")]  # splitlines also cuts inside of a text
    return states, [state["error"] for state in states if state.get("error", "").startswith(LOST)]


def run_beside(line, seconds, beside):
    """As subprocess.run, and "beside" gets the process of the editor meanwhile, to do from outside what no step does."""
    with subprocess.Popen(line, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8") as process:
        threading.Thread(target=beside, args=(process,), daemon=True).start()
        try:
            printed, problems = process.communicate(timeout=seconds)
        except subprocess.TimeoutExpired as late:
            process.kill()
            late.stdout, _ = process.communicate()
            raise
    return subprocess.CompletedProcess(line, process.returncode, printed, problems)


def play(*steps, folder=None, extra=(), seconds=90, beside=None):
    """Runs the steps and returns what each step "state" and "names" printed."""
    line = command("wait 20", *steps, folder=folder, extra=extra)
    try:
        done = run_beside(line, seconds, beside) if beside else subprocess.run(line, capture_output=True, encoding="utf-8", timeout=seconds, check=False)
    except subprocess.TimeoutExpired as late:
        printed = late.stdout or ""  # bytes on some systems, although a text was asked for
        states, lost = read_states(printed.decode("utf-8", "replace") if isinstance(printed, bytes) else printed)
        raise AssertionError(f"The editor did not end in {seconds} seconds. Errors: {'; '.join(lost) or 'none'}\nThe last that it said: {states[-1] if states else 'nothing'}"[:LONGEST_WORDS]) from None
    if done.returncode:
        raise AssertionError(f"The editor ended with code {done.returncode}: {done.stdout}{done.stderr}")
    states, lost = read_states(done.stdout)
    if lost:
        raise AssertionError("; ".join(lost) + f"\nThe last that it said: {states[-1]}"[-LONGEST_WORDS:])
    return states


class FolderTest(unittest.TestCase):
    """Each test gets an empty folder of its own, with the store of the editor beside it."""

    def setUp(self):
        short = hashlib.sha1(f"{type(self).__name__}-{self._testMethodName}".encode()).hexdigest()[:10]
        self.place = FOLDERS / f"t-{short}"
        remove(self.place)
        self.folder, self.store = self.place / "folder", self.place / "store"
        self.folder.mkdir(parents=True)
        self.addCleanup(remove, self.place)

    def write(self, name, text):
        file = self.folder / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8", newline="\n")
        return file

    def play(self, *steps, extra=(), **options):
        return play(*steps, folder=self.folder, extra=extra, **options)

    def play_remembering(self, *steps, extra=(), **options):
        """The same, with an editor that keeps its settings and its session."""
        return self.play(*steps, extra=["--settings", str(self.store), *extra], **options)

    def start(self, *extra, remembers=True):
        """An editor that stays open, to talk to through the module nexteditor. It closes with the test."""
        store = ["--settings", str(self.store)] if remembers else []
        process = subprocess.Popen(command(folder=self.folder, extra=[*store, *extra]), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return connect(process.pid, self)


def connect(process, test, seconds=30):
    """Waits until the editor of this process takes connections."""
    wait_until(lambda: process in nexteditor.processes(), seconds, f"the editor {process} never opened")
    editor = nexteditor.connect(process=process, client="Test")
    test.addCleanup(editor.disconnect)
    return editor


def wait_until(done, seconds=30, problem="it never came"):
    give_up = time.monotonic() + seconds
    while not (result := done()):
        if time.monotonic() > give_up:
            raise AssertionError(problem)
        time.sleep(0.05)
    return result
