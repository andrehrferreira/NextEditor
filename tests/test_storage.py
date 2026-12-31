"""Checks where the programs that the editor starts put temporary files and caches (docs/specs/storage.md). Everything stays in
zig-out/tests.

Build first (zig build), then: python -m unittest test_storage.py
"""
import ctypes
import json
import os
from pathlib import Path
import shlex
import shutil
import string
import subprocess
import sys
import unittest
from unittest import mock

from editor import FOLDERS, ROOT, FolderTest
from test_agent import CLAUDE, OPEN, say
from test_kept_terminal import KeptTest
from test_reports import link_to
from test_rulebook import build
from test_terminal import PLAIN

ACP = ROOT / "tests/fake_acp.py"
TEMPORARY = ("TEMP", "TMP", "TMPDIR")
NPM = "NPM_CONFIG_CACHE" if os.name == "nt" else "npm_config_cache"  # Python has the names of Windows in large letters
SHARED = {"ZIG_GLOBAL_CACHE_DIR": "zig", "PIP_CACHE_DIR": "pip", NPM: "npm"}
CACHES = ("PYTHONPYCACHEPREFIX", *SHARED)
GIVEN = "NEXTEDITOR_STORAGE"
ALL = (*TEMPORARY, *CACHES, GIVEN)
PYTHON = "python" if os.name == "nt" else shlex.quote(sys.executable)
# Writes the variables that it got into a file, and goes on as another script when one is named.
TELL = """
import json, os, runpy, sys
place = os.path.dirname(os.path.abspath(__file__))
name, script = {name!r} or sys.argv[1], {script!r}
with open(os.path.join(place, name + ".part"), "w", encoding="utf-8") as file:
    json.dump(dict(os.environ), file)
os.replace(os.path.join(place, name + ".part"), os.path.join(place, name + ".json"))
print("told", flush=True) if not script else None
if script:
    sys.path.insert(0, os.path.dirname(script))
    runpy.run_path(script, run_name="__main__")
"""


def missing_drive():
    """A drive that this computer does not have. Never one of the person that is only away now. Linux has a place where nobody makes a folder."""
    if os.name != "nt":
        return "/proc/none"
    there = ctypes.windll.kernel32.GetLogicalDrives()
    return next(f"{letter}:/" for i, letter in reversed(list(enumerate(string.ascii_uppercase))) if not there >> i & 1 and letter not in "ABCGLW")


class StorageTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.temporary, self.builds, self.home = self.place / "temporary", self.place / "builds", self.place / "home"
        self.home.mkdir()
        self.usual = str(Path(os.environ["LOCALAPPDATA"]) / "Temp") if os.name == "nt" else None  # Linux sets none
        # As on a computer where nobody chose anything, also when the editor of the person started this test.
        patched = mock.patch.dict(os.environ)
        patched.start()
        self.addCleanup(patched.stop)
        for name in ALL:
            os.environ.pop(name, None)
        if self.usual:
            os.environ.update(TEMP=self.usual, TMP=self.usual)
        self.write("notes.txt", "one\n")
        self.write("tell.py", TELL.format(name="", script=""))

    def settle(self, temporary=None, builds=None):
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"storage.temp-folder": (temporary or self.temporary).as_posix(), "storage.build-folder": (builds or self.builds).as_posix()}), encoding="utf-8")

    def told(self, name):
        """The variables that the program got."""
        file = self.folder / f"{name}.json"
        self.assertTrue(file.is_file(), f"{name} never ran")
        return json.loads(file.read_text(encoding="utf-8"))

    def as_agent(self, script):
        """The invented agent, which first tells what it got."""
        return self.write("agent.py", TELL.format(name="agent", script=str(script)))

    def terminal(self, *before, name="terminal", extra=()):
        self.play_remembering(*before, "run terminal.new", "until >", f"type {PYTHON} tell.py {name}", "key enter", r"until \ntold", extra=(*PLAIN, *extra))
        return self.told(name)

    def log(self):
        """What the log says about the storage."""
        lines = [line for file in (self.store / "reports/logs").iterdir() for line in file.read_text(encoding="utf-8").splitlines()]
        self.assertTrue(lines, "there is no log")
        return [line for line in lines if "Storage" in line]

    def own(self, above):
        """The folder of the project in the one of the settings."""
        found = list(above.glob("folder-*"))
        self.assertEqual(len(found), 1, list(above.iterdir()))
        return found[0]

    def assert_place(self, told, folder):
        self.assertEqual(os.path.normcase(os.path.normpath(told)), os.path.normcase(folder))
        self.assertTrue(folder.is_dir())
        self.assertEqual(list(folder.glob(".next-*")), [], "the look if it can be written left something")

    def assert_given(self, told):
        for name in TEMPORARY:
            self.assert_place(told[name], self.own(self.temporary) / "temp")
        self.assert_given_caches(told)

    def assert_given_caches(self, told):
        self.assert_place(told["PYTHONPYCACHEPREFIX"], self.own(self.builds) / "python")
        for name, folder in SHARED.items():
            self.assert_place(told[name], self.builds / "shared" / folder)

    def assert_untouched(self, told):
        """As without the feature: what the editor itself got, and nothing more."""
        self.assertEqual({name: told[name] for name in ALL if name in told}, {name: os.environ[name] for name in ALL if name in os.environ})


class ProgramsTest(StorageTest):
    """Each kind of program that the editor starts."""

    def test_terminal(self):
        self.settle()
        self.assert_given(self.terminal())
        self.assertEqual(self.log(), [])

    def test_agent_of_claude(self):
        self.settle()
        (self.home / ".claude").mkdir()
        (self.home / ".claude/fake.json").write_text('{"in": true, "email": "someone@example.com"}', encoding="utf-8")
        self.play_remembering(*OPEN, *say("hello"), "wait 5", 'until "agentAnswering":false', extra=["--claude", str(self.as_agent(CLAUDE)), "--accounts", str(self.home)])
        self.assert_given(self.told("agent"))

    def test_agent_of_acp(self):
        self.settle()
        self.play_remembering(*OPEN, 'click "Yes, I trust it"', "wait 5", *say("hello"), "wait 5", 'until "agentAnswering":false', extra=["--acp", str(self.as_agent(ACP)), "--accounts", str(self.home)])
        self.assert_given(self.told("agent"))

    def test_command(self):
        """Git of the editor makes a commit, and its hook starts a program."""
        self.settle()
        for arguments in (("init", "--quiet"), ("config", "user.name", "Test"), ("config", "user.email", "test@example.com"), ("add", "--all")):
            subprocess.run(["git", *arguments], cwd=self.folder, check=True)
        self.write(".git/hooks/pre-commit", f'#!/bin/sh\nexec "{Path(sys.executable).as_posix()}" tell.py git\n').chmod(0o755)  # as Linux wants it
        self.play_remembering("run side.changes", "see side/Staged Changes (2)", 'click "side/##message"', "type First", 'click "side/Commit"', 'until "changes":1')  # what the hook wrote
        told = self.told("git")
        for name in TEMPORARY[:2]:  # Git Bash writes the third one in its own way
            self.assert_place(told[name], self.own(self.temporary) / "temp")
        self.assert_given_caches(told)


class KeptStorageTest(KeptTest, StorageTest):
    def test_terminal_in_a_keeper(self):
        self.settle()
        self.play_remembering(*self.typed("python tell.py kept"), r"until \ntold", extra=self.options()[2:])
        self.assert_given(self.told("kept"))


class ChoiceTest(StorageTest):
    """When the folders of the settings are used, and when not."""

    def test_empty_settings_change_nothing(self):
        self.assert_untouched(self.terminal())
        self.assertEqual(self.log(), [])
        self.assertFalse(self.temporary.exists() or self.builds.exists())

    def test_one_setting_alone(self):
        self.store.mkdir()
        (self.store / "settings.json").write_text(json.dumps({"storage.build-folder": self.builds.as_posix()}), encoding="utf-8")
        told = self.terminal()
        self.assert_given_caches(told)
        self.assertEqual([told.get(name) for name in TEMPORARY], [self.usual, self.usual, None])

    def test_folder_of_the_project_does_not_decide(self):
        self.write(".nexteditor/settings.json", json.dumps({"storage.temp-folder": self.temporary.as_posix(), "storage.build-folder": self.builds.as_posix()}))
        self.assert_untouched(self.terminal())

    def test_what_the_person_set_wins(self):
        self.settle()
        mine = self.place / "mine"
        mine.mkdir()
        os.environ.update(TEMP=str(mine), PIP_CACHE_DIR=str(mine))
        told = self.terminal()
        self.assertEqual([told.get(name) for name in (*TEMPORARY, "PIP_CACHE_DIR")], [str(mine), self.usual, None, str(mine)])
        self.assert_place(told["ZIG_GLOBAL_CACHE_DIR"], self.builds / "shared/zig")
        self.assertFalse(self.temporary.exists() or (self.builds / "shared/pip").exists())

    def test_missing_drive_leaves_all_as_it_was(self):
        away = Path(missing_drive()) / "NextCache"
        self.settle(away, away)
        self.assert_untouched(self.terminal())
        self.assertEqual(len(self.log()), 1, self.log())
        self.assertIn(away.as_posix(), self.log()[0])

    def test_one_missing_drive_does_not_take_the_other_folder_away(self):
        self.settle(builds=Path(missing_drive()) / "NextCache")
        told = self.terminal()
        self.assert_place(told["TEMP"], self.own(self.temporary) / "temp")
        self.assertFalse(set(CACHES) & set(told))
        self.assertEqual(len(self.log()), 1, self.log())

    def test_folder_and_drive_that_go_away_while_the_editor_is_open(self):
        """The drive is a letter that leads to a folder of this test, and on Linux a link."""
        disk = self.place / "disk"
        disk.mkdir()
        if os.name == "nt":
            drive = missing_drive()[:2]
            subprocess.run(["subst", drive, str(disk)], check=True)
            self.addCleanup(subprocess.run, ["subst", drive, "/d"], check=False, capture_output=True)
            clean, take = f"rd /s /q {drive}\\NextCache", f"subst {drive} /d"
        else:
            drive = str(self.place / "drive")
            link_to(disk, Path(drive))
            clean, take = f"rm -r {drive}/NextCache", f"rm {drive} && touch {drive}"
        self.settle(Path(f"{drive}/NextCache"), Path(f"{drive}/NextCache"))
        told = r"until \ntold" if os.name == "nt" else r"until \ntold\n>"  # what is typed before the prompt is there shows twice
        ask = lambda name: ("run terminal.new", "until >", f"type {PYTHON} tell.py {name}", "key enter", told)  # noqa: E731 - used in one line
        self.play_remembering(*ask("first"), f"type {clean} && echo cleaned", "key enter", r"until \ncleaned", *ask("cleaned"),
                              f"type {take} && echo gone", "key enter", r"until \ngone", *ask("gone"), extra=PLAIN)
        first = self.told("first")
        self.assertEqual({first[name][:len(drive)] for name in (*TEMPORARY, *CACHES)}, {drive})
        self.assertEqual([self.told("cleaned")[name] for name in ALL], [first[name] for name in ALL])
        self.assertTrue((disk / Path(first["TEMP"]).relative_to(f"{drive}/")).is_dir(), "the folder was not made again")
        self.assert_untouched(self.told("gone"))
        self.assertEqual(len(self.log()), 1, self.log())

    def test_editor_that_another_one_started(self):
        """It has the variables of the other project, and they are no choice of the person."""
        self.settle()
        outer = self.terminal()
        for name in ALL:
            os.environ[name] = outer[name]
        first, self.folder = self.own(self.temporary), self.place / "second"
        self.write("tell.py", TELL.format(name="", script=""))
        told = self.terminal()
        second = next(each for each in self.temporary.iterdir() if each != first)
        self.assertTrue(second.name.startswith("second-"))
        for name in TEMPORARY:
            self.assert_place(told[name], second / "temp")
        self.assert_place(told["PYTHONPYCACHEPREFIX"], self.builds / second.name / "python")
        self.assertEqual(sorted(told[GIVEN].split(";")), sorted(outer[GIVEN].split(";")))

    def test_setting_that_is_typed_counts_for_the_next_terminal(self):
        told = self.terminal("run tools.settings", "wait 5", 'click "center/##search"', "type storage.temp", "wait 5", 'click "center/##value"', f"type {self.temporary.as_posix()}", "key enter", "wait 30")
        self.assert_place(told["TEMP"], self.own(self.temporary) / "temp")
        self.assertEqual([each.name for each in self.place.glob("t*")], ["temporary"], "a folder was made for a path that was not whole yet")


class PatienceTest(unittest.TestCase):
    """A disk that sleeps, which no test can have: only process.cpp is built here, and not the editor."""

    def test_disk_that_does_not_answer_holds_one_program_for_3_seconds(self):
        place = FOLDERS / f"storage-probe-{os.getpid()}"
        shutil.rmtree(place, ignore_errors=True)
        place.mkdir(parents=True)
        self.addCleanup(shutil.rmtree, place, ignore_errors=True)
        build(place / "probe.exe", ["tests/storage_probe.cpp", *(f"src/platform/{name}.cpp" for name in ("process", "places", "files"))], libraries=["-luser32", "-lshell32", "-lole32", "-ladvapi32"])
        said = json.loads(subprocess.run([place / "probe.exe"], capture_output=True, encoding="utf-8", timeout=60, check=True).stdout)
        self.assertAlmostEqual(said["first"], 3, delta=0.7)
        self.assertLess(said["second"], 0.5)  # the wait is one for all
        self.assertEqual({name: said[name] for name in ("early", "late", "new", "old")}, {"early": 0, "late": 1, "new": 1, "old": 0})


if __name__ == "__main__":
    unittest.main()
