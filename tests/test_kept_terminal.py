"""Checks that what runs in a terminal goes on in a keeper when the window restarts or falls (docs/specs/nexthost.md, Keepers).

Build first (zig build), then in this folder: python -m unittest test_kept_terminal
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import time

from editor import FolderTest, command, connect, on_windows, wait_until
from test_ceiling import is_running
from test_update import UNSIZED, InstalledTest

# Says its number, counts up to 40 for some seconds, and stays.
WORK = """
import os, sys, time
print("process", os.getpid(), flush=True)
for number in range(1, 41):
    print(f"line {number}.", flush=True)
    time.sleep(float(sys.argv[1]))
print("work is over", flush=True)
time.sleep(600)
"""
# Draws the whole screen again only when it has another size or somebody touches a key, as an editor of text does.
WHOLE = """
import os, shutil, time
print("\\x1b[?1049h", end="", flush=True)
drawn = None
while True:
    size = shutil.get_terminal_size()
    if size != drawn:
        drawn = size
        print(f"\\x1b[2J\\x1b[Hprocess {os.getpid()}\\r\\ndrawn at {size[0]}", end="", flush=True)
    time.sleep(0.05)
"""
LINES = [f"line {number}." for number in range(1, 41)]


@on_windows  # Linux has no keeper yet
class KeptTest(FolderTest):
    def setUp(self):
        super().setUp()
        # The keepers end with this one, so none is left over from a test that fails.
        self.owner = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE)
        self.addCleanup(self.end_owner)
        self.write("work.py", WORK)
        self.write("whole.py", WHOLE)

    def end_owner(self):
        self.owner.kill()
        self.owner.wait()
        self.owner.stdin.close()

    def options(self, *more, keeps="true"):
        return ["--settings", str(self.store), "--set", "terminal.shell=Command Prompt", "--set", f"keep.programs={keeps}", "--host", " ".join((f"--owner {self.owner.pid}", *more))]

    def saved(self):
        """The terminals in the file of the session."""
        try:
            return json.loads(next((self.store / "sessions").glob("*.json")).read_text(encoding="utf-8")).get("terminals") or {}
        except (StopIteration, PermissionError):
            return {}

    def typed(self, line):
        return "run terminal.new", "until >", f"type {line}", "key enter"

    def python(self, line):
        return self.typed(f'"{sys.executable}" {line}')

    def window(self, *steps, options=()):
        """A window that stays until something ends it, and what it said after the steps."""
        window = subprocess.Popen(command("wait 20", *steps, "state", 'until "never":true', folder=self.folder, extra=self.options(*options)), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8")
        self.addCleanup(window.stdout.close)
        self.addCleanup(self.end, window)
        state = json.loads(window.stdout.readline())
        self.assertNotIn("error", state)
        return window, state

    def end(self, window):
        window.kill()
        window.wait()

    def begin(self, line, *then, options=()):
        """The same with a program in its terminal, when the file names its keeper. Gives the process of the program too."""
        window, state = self.window(*self.python(line), "until drawn at" if "whole" in line else "until line 1.", *then, options=options)
        wait_until(lambda: self.saved().get("born") and ("whole" in line or "process" in json.dumps(self.saved())), 20, "the window did not save its terminal")
        return window, self.process_in(state)

    def process_in(self, state):
        return int(state["shell"].split("process ")[1].split()[0])

    def ends(self, process):
        wait_until(lambda: not is_running(process), 20, "the program went on")

    def lines(self, state):
        return [line for line in state["shell"].splitlines() if line.startswith("line ")]

    def look(self, *steps, options=(), keeps="true"):
        """What the next window has, with the panel open as before. The person closes it then."""
        return self.play(*steps, "state", extra=self.options(*options, keeps=keeps))[-1]


class KeptTerminalTest(KeptTest):
    def test_a_command_goes_on_when_the_window_falls_and_ends_with_the_next(self):
        window, process = self.begin("work.py 0.15", "until line 3.")
        self.end(window)
        time.sleep(1)
        self.assertTrue(is_running(process))
        back = self.look("until work is over", "wait 60")
        self.assertEqual((self.lines(back), self.process_in(back), back["shell"].count("process "), back["shellNotice"], back["shellProblem"]), (LINES, process, 1, "", ""))
        self.ends(process)  # the person closed the window
        after = self.look("until >")
        self.assertEqual((after["shellNotice"], "work is over" in after["shell"]), ("", True))

    def test_a_program_of_the_whole_screen_is_drawn_again(self):
        window, process = self.begin("whole.py")
        self.end(window)
        back = self.look("until drawn at", "wait 60")
        self.assertEqual((self.process_in(back), back["shell"].count("drawn at"), f"drawn at {back['shellColumns']}" in back["shell"]), (process, 1, True))

    def test_the_person_closes_the_terminal(self):
        window, process = self.begin("work.py 0")
        self.end(window)
        self.look("until work is over", "run terminal.kill", "wait 10")
        self.ends(process)

    def test_a_second_window_leaves_it_to_the_first(self):
        first, process = self.begin("work.py 0", "until work is over")
        second = self.look("until >", "wait 90")
        self.assertEqual((second["shellNotice"], is_running(process)), ("", True))
        self.end(first)
        self.assertEqual(self.process_in(self.look("until work is over")), process, "the second window wrote the file, and lost the program of the first")
        self.ends(process)

    def test_a_terminal_that_was_alone_for_too_long(self):
        window, process = self.begin("work.py 0", "until work is over", options=("--idle 1",))
        self.end(window)
        self.ends(process)
        after = self.look("until >")
        self.assertIn("No window was open for too long", after["shellNotice"])
        self.assertIn("work is over", after["shell"])

    def test_a_keeper_that_fell(self):
        window, process = self.begin("work.py 0", "until work is over")
        self.end(window)
        self.end_owner()
        self.ends(process)
        self.owner = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE)
        after = self.look("until >")
        self.assertIn("What ran here ended with the program that kept it", after["shellNotice"])
        self.assertIn("work is over", after["shell"])

    def test_a_program_that_the_keeper_refuses_has_a_terminal_without_one(self):
        # The Command Prompt is in this folder, and a keeper starts no program out of the folder of its project.
        windows = str(Path(os.environ["SYSTEMROOT"]).resolve()).replace("\\", "/")  # with its letters as they are on the disk
        self.look(*self.typed("cd /d %SystemRoot%"), f'until "shellFolder":"{windows}"')
        window, state = self.window("until because nothing keeps it", "run terminal.clear", "wait 5", "type echo said", "key enter", r"until \nsaid")
        self.assertEqual((state["shellFolder"], state["shellNotice"], state["shellProblem"]), (windows, "", ""))
        time.sleep(1.5)
        self.assertNotIn("born", self.saved())
        self.end(window)

    def test_without_the_setting_there_is_no_keeper(self):
        state = self.look(*self.typed("echo said"), r"until \nsaid", "wait 80", keeps="false")
        self.assertIn("said", state["shell"])
        self.assertFalse(list(self.store.glob("host/*/nexthost.exe")))
        self.assertNotIn("born", self.saved())


class KeptRestartTest(InstalledTest, KeptTest):
    """The editor restarts by itself, in a place of its own, and the updater opens it again."""

    def test_a_command_goes_on_through_a_restart_and_a_new_build(self):
        self.newer_build()
        steps = [part for step in ("wait 20", *self.python("work.py 0.4"), "wait 1000000") for part in ("--step", step)]
        process = subprocess.Popen([str(self.current / "nexteditor.exe"), str(self.folder), *UNSIZED, *self.options(), *steps], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editor = connect(process.pid, self)
        said = lambda: "\n".join(line for each in self.saved().get("list", []) for line in each["lines"])  # noqa: E731
        wait_until(lambda: "line 2." in said() and "newBuild" in editor.status(), 30, "the program did not begin")
        work, keeper = int(said().split("process ")[1].split()[0]), self.saved()["list"][0]["keeper"]
        editor.command("app.restart")
        again = self.opened_again([editor])
        self.assertNotIn("work is over", said(), "the program was over before the restart, so this shows nothing")
        wait_until(lambda: "work is over" in said(), 40, "the program did not go on")
        self.assertEqual(([line for line in said().splitlines() if line.startswith("line ")], self.saved()["list"][0]["keeper"], is_running(work)), (LINES, keeper, True))
        again.call("close")
        self.ends(work)
