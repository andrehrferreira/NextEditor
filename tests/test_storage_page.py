"""Checks the page of Settings that shows the caches of a project and moves or cleans them (docs/specs/storage.md): what each button does,
that nothing goes without a yes, and that only the person says it. What moves and deletes has its own tests in test_storage_folders.py.
Only invented projects in zig-out/tests are touched.

Build first (zig build), then: python -m unittest test_storage_page.py
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import time
import unittest
from unittest import mock

from editor import (
    FOLDERS,
    ROOT,
    FolderTest,
    nexteditor,
    on_windows,
    play,
    remove,
    wait_until,
)
from test_rulebook import zig
from test_storage_folders import IGNORED, is_link

COUNTED = 'until "storageDone":true'
OPEN = ("run tools.settings", 'click "center/Storage"')
SEEN = (*OPEN, COUNTED)
MAY_ANSWER = 'until "storageMayAnswer":true'
IDLE = 'until "storageWorks":""'
# What tests/slow_git.cpp does, for Linux.
SLOW_GIT = """#!/bin/sh
for asked; do :; done
while [ "$1" = check-ignore ] && [ -f "$SLOW_GIT_HOLD" ]; do
    kind= name=
    read -r kind name <"$SLOW_GIT_HOLD"
    [ "$name" = "$asked" ] && { [ "$kind" = folder ] || [ -L "$asked" ]; } || break
    sleep 0.02
done 2>/dev/null
exec "$SLOW_GIT_TRUE" "$@"
"""
FILES = {"a.o": "a" * 5000, "deep/er/b.o": "b" * 300, "deep/c.txt": "the third\n"}


def yes(name):
    """The button in the question. The rows below it have the same names."""
    return f'click "{name if name != "Put Back" else "Put"} this folder{"?" if name != "Put Back" else " back?"}/{name}"'


def ask(button):
    return f'click "{button}"', f'until "storageAsks":"{button}"', MAY_ANSWER


def do(button):
    """With the yes of the person, until it is done and counted."""
    return *ask(button), yes(button.split()[0]), 'until "storageAsks":""', "wait 5", IDLE, COUNTED


class PageTest(FolderTest):
    @classmethod
    def setUpClass(cls):
        """The git of these tests, which waits while the file "hold" is there."""
        built = FOLDERS / f"storage-page-{cls.__name__}"
        remove(built)
        built.mkdir(parents=True)
        cls.addClassCleanup(remove, built)
        if os.name == "nt":
            subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-municode", "tests/slow_git.cpp", "-o", built / "git.exe"], cwd=ROOT, check=True)
        else:
            (built / "git").write_text(SLOW_GIT, encoding="utf-8")
            (built / "git").chmod(0o755)
        cls.git_folder, cls.true_git = built, shutil.which("git")

    def setUp(self):
        super().setUp()
        self.temporary, self.builds, self.home, self.hold = (self.place / name for name in ("temporary", "builds", "home", "hold"))
        for folder in (self.temporary, self.builds, self.home, self.store):
            folder.mkdir()
        self.settle()
        self.project()
        self.fill("tools/out")
        paths = mock.patch.dict(os.environ, {"PATH": f"{self.git_folder}{os.pathsep}{os.environ['PATH']}", "SLOW_GIT_TRUE": self.true_git, "SLOW_GIT_HOLD": str(self.hold)})
        paths.start()
        self.addCleanup(paths.stop)
        self.addCleanup(self.release)

    def release(self):
        """Lets the git go. It reads the file all the time, and Windows does not delete one that is open."""
        def gone():
            try:
                self.hold.unlink(missing_ok=True)
            except PermissionError:
                return False
            return True
        wait_until(gone, 10, "the git never let go of its file")

    def settle(self, **others):
        places = {"storage.temp-folder": self.temporary.as_posix(), "storage.build-folder": self.builds.as_posix()}
        (self.store / "settings.json").write_text(json.dumps({**places, **others}), encoding="utf-8")

    def project(self, folder=None):
        folder = folder or self.folder
        folder.mkdir(exist_ok=True)
        subprocess.run([self.true_git, "init", "--quiet"], cwd=folder, check=True)
        (folder / ".gitignore").write_text(IGNORED + ".nexteditor/\n", encoding="utf-8")

    def fill(self, folder, files=None):
        for name, text in (files or FILES).items():
            self.write(f"{folder}/{name}", text)

    def show(self, *steps, extra=(), **options):
        """With accounts of the test: steps press nothing here with those of the person."""
        return self.play_remembering(*steps, "state", extra=["--accounts", str(self.home), *extra], **{"seconds": 150, **options})[-1]

    def row(self, state, name):
        return next(row for row in state["storageRows"] if row["name"] == name)

    def files_in(self, folder):
        return {file.relative_to(folder).as_posix(): file.read_text(encoding="utf-8") for file in Path(folder).rglob("*") if file.is_file()}

    def assert_untouched(self, folder="tools/out"):
        self.assertFalse(is_link(self.folder / folder))
        self.assertEqual(self.files_in(self.folder / folder), FILES)
        self.assertEqual(self.moved(), [])
        self.assertEqual(list(self.folder.rglob(".next-move-*")), [])

    def moved(self):
        return [file for base in (self.temporary, self.builds) for file in base.glob("*/moved/**/*") if file.is_file()]


class ButtonsTest(PageTest):
    def test_sizes_of_the_open_project(self):
        self.fill("tmp", {"big.bin": "x" * 9000})
        state = self.show(*SEEN)
        self.assertEqual(Path(state["storageProject"]), self.folder)
        found = [(row["kind"], row["name"], row["bytes"]) for row in state["storageRows"] if row["kind"] == "folder"]
        self.assertEqual(found, [("folder", "tmp", 9000), ("folder", "tools/out", sum(map(len, FILES.values())))], "the biggest is first")
        self.assertEqual((self.row(state, "tmp")["noMove"], self.row(state, "tmp")["noClean"]), ("", ""))

    def test_small_ones_are_behind_one_line(self):
        for name in ("a/out", "b/out", "c/out"):
            self.fill(name)
        names = self.play_remembering(*SEEN, "names", 'click "Smaller ones"', "wait 5", "names", extra=["--accounts", str(self.home)])
        shown = [{item[1] for item in each["names"] if item[1].startswith("Clean ")} for each in names]
        self.assertNotIn("Clean a/out", shown[0])
        self.assertLessEqual({"Clean a/out", "Clean b/out", "Clean c/out", "Clean tools/out"}, shown[1])

    def test_clean_deletes_what_is_inside(self):
        self.fill("tmp")
        state = self.show(*SEEN, *do("Clean tools/out"))
        self.assertEqual(list((self.folder / "tools/out").iterdir()), [])
        self.assert_untouched("tmp")
        self.assertIn("tools/out is clean. 5.2 KB are free again", state["storageLast"])
        self.assertEqual(self.row(state, "tools/out")["bytes"], 0)

    def test_move_leaves_a_link(self):
        state = self.show(*SEEN, *do("Move tools/out"))
        place = self.folder / "tools/out"
        self.assertTrue(is_link(place))
        self.assertTrue(place.resolve().is_relative_to(self.builds.resolve()), place.resolve())
        self.assertEqual(self.files_in(place.resolve()), FILES)
        self.assertEqual(list(self.folder.rglob(".next-move-*")), [])
        self.assertIn("tools/out is moved to", state["storageLast"])
        self.assertEqual(self.row(state, "tools/out")["kind"], "moved")

    def test_clean_after_a_move_keeps_the_link(self):
        self.show(*SEEN, *do("Move tools/out"), *do("Clean tools/out"))
        self.assertTrue(is_link(self.folder / "tools/out"))
        self.assertEqual(self.moved(), [])

    def test_folder_of_an_interrupted_move_goes_back(self):
        aside = self.folder / "tools/.next-move-out"
        aside.mkdir()
        (self.folder / "tools/out").rename(aside / "out")
        before = self.show(*SEEN)
        name = next(row["name"] for row in before["storageRows"] if row["kind"] == "interrupted")
        state = self.show(*SEEN, *ask(f"Put Back {name}"), yes("Put Back"), "wait 5", IDLE, COUNTED)
        self.assert_untouched()
        self.assertIn("is in its place again", state["storageLast"])

    def test_another_project_of_the_list(self):
        other = self.place / "other"
        self.project(other)
        (other / "render").mkdir()
        (other / "render/frame.txt").write_text("a frame\n", encoding="utf-8")
        (other / "out").mkdir()
        (other / "out/a.o").write_text("made\n", encoding="utf-8")
        (other / ".gitignore").write_text("out/\nrender/\n", encoding="utf-8")
        (other / ".nexteditor").mkdir()
        (other / ".nexteditor/settings.json").write_text('{"storage.folders": "render"}', encoding="utf-8")
        play("wait 5", folder=other, extra=["--settings", str(self.store), "--accounts", str(self.home)])
        state = self.show(*SEEN, 'click "##project"', "wait 5", 'click "other"', "wait 5", COUNTED, *ask("Clean out"), yes("Clean"), "wait 5", IDLE, COUNTED)
        self.assertEqual(Path(state["storageProject"]), other)
        self.assertEqual({row["name"] for row in state["storageRows"] if row["kind"] == "folder"}, {"out", "render"})
        self.assertEqual(list((other / "out").iterdir()), [])
        self.assert_untouched()


class ReasonTest(PageTest):
    """A button that is off says why, and a click on it does nothing."""

    def assert_off(self, state, button, reason, name="tools/out"):
        self.assertRegex(self.row(state, name)["noMove" if button == "Move" else "noClean"], reason)

    def press(self, *names):
        steps = [part for name in names for part in (f'click "{name}"', "wait 10")]
        state = self.show(*SEEN, *steps)
        self.assertEqual((state["storageAsks"], state["storageWorks"], state["storageLast"]), ("", "", ""))
        return state

    def test_git_does_not_ignore_it(self):
        self.write(".gitignore", ".nexteditor/\n")
        state = self.press("Move tools/out", "Clean tools/out")
        self.assert_off(state, "Clean", "Git does not ignore it")
        self.assert_untouched()

    def test_files_of_it_are_in_git(self):
        subprocess.run([self.true_git, "add", "--force", "tools/out/a.o"], cwd=self.folder, check=True)
        self.assert_off(self.press("Move tools/out", "Clean tools/out"), "Clean", "Files of it are in git")
        self.assert_untouched()

    def test_without_a_folder_in_the_settings_only_move_is_off(self):
        (self.store / "settings.json").write_text("{}", encoding="utf-8")
        state = self.press("Move tools/out")
        self.assertNotEqual(self.row(state, "tools/out")["noMove"], "")
        self.assertEqual(self.row(state, "tools/out")["noClean"], "")
        self.assert_untouched()

    def test_nothing_is_inside(self):
        shutil.rmtree(self.folder / "tools/out")
        (self.folder / "tools/out").mkdir()
        self.press("Clean tools/out")

    def test_one_at_a_time(self):
        self.fill("tmp")
        self.hold.write_text("link out", encoding="utf-8")
        steps = (*SEEN, *ask("Move tools/out"), yes("Move"), 'until "storageStep":"Compares once more"', 'click "Clean tmp"', "wait 10", "state", 'click "Stop"')
        states = self.play_remembering(*steps, extra=["--accounts", str(self.home)], beside=lambda _: (wait_until(lambda: is_link(self.folder / "tools/out"), 60), time.sleep(4), self.release()), seconds=150)
        self.assertEqual((states[-1]["storageAsks"], states[-1]["storageWorks"]), ("", "Move tools/out"))
        self.assert_untouched("tmp")


class QuestionTest(PageTest):
    def test_nothing_goes_without_a_yes(self):
        for name in ("Move tools/out", "Clean tools/out"):
            for no in ('click "Cancel"', "key Enter", "key Escape"):
                with self.subTest(name=name, no=no):
                    state = self.show(*SEEN, *ask(name), no, "wait 10")
                    self.assertEqual((state["storageAsks"], state["storageWorks"], state["storageLast"]), ("", "", ""))
                    self.assert_untouched()

    def test_closing_the_editor_is_no_yes(self):
        self.assertEqual(self.show(*SEEN, *ask("Clean tools/out"))["storageAsks"], "Clean tools/out")
        self.assert_untouched()

    def test_folder_that_changed_after_the_question(self):
        """The engine looks again after the yes."""
        ready = self.place / "ready.png"

        def beside(_):
            wait_until(ready.exists, 100)
            subprocess.run([self.true_git, "add", "--force", "tools/out/a.o"], cwd=self.folder, check=True)
            self.write("go.txt", "")

        state = self.show(*SEEN, *ask("Clean tools/out"), f"shot {ready.as_posix()}", "see go.txt", yes("Clean"), "wait 5", IDLE, COUNTED, beside=beside)
        self.assertIn("was not cleaned: Files of it are in git", state["storageLast"])
        self.assert_untouched()


class StopTest(PageTest):
    def beside_the_link(self, seconds):
        """Lets the git go that holds a move after its swap, some seconds after it came there."""
        def beside(_):
            wait_until(lambda: is_link(self.folder / "tools/out"), 100)
            time.sleep(seconds)
            self.release()
        return beside

    def test_stop_while_it_copies(self):
        many = {f"{i % 20}/{i}.o": "x" * 1000 for i in range(3000 if os.name == "nt" else 12000)}  # Linux copies them faster, and the click has to come before the end
        self.fill("tools/out", many)
        state = self.show(*SEEN, *ask("Move tools/out"), yes("Move"), 'until "storageStep":"Copies"', 'click "Stop"', "wait 5", IDLE, COUNTED)
        self.assertIn("tools/out was not moved", state["storageLast"])
        self.assertEqual(self.files_in(self.folder / "tools/out"), {**FILES, **many})
        self.assertEqual(self.moved(), [])

    def test_stop_after_the_link_puts_all_back(self):
        self.hold.write_text("link out", encoding="utf-8")
        state = self.show(*SEEN, *ask("Move tools/out"), yes("Move"), 'until "storageStep":"Compares once more"', 'click "Stop"', "wait 5", IDLE, COUNTED, beside=self.beside_the_link(4))
        self.assertIn("tools/out was not moved", state["storageLast"])
        self.assert_untouched()

    def test_closing_the_tab_does_not_stop_it(self):
        self.hold.write_text("link out", encoding="utf-8")
        state = self.show(*SEEN, *ask("Move tools/out"), yes("Move"), 'until "storageStep":"Compares once more"', "run file.close", "later 5", IDLE, COUNTED, beside=self.beside_the_link(4))
        self.assertTrue(is_link(self.folder / "tools/out"))
        self.assertEqual(len(self.moved()), len(FILES))
        self.assertIn("tools/out is moved to", state["log"])

    def test_closing_the_editor_puts_all_back(self):
        self.hold.write_text("link out", encoding="utf-8")
        state = self.show(*SEEN, *ask("Move tools/out"), yes("Move"), 'until "storageStep":"Compares once more"', beside=self.beside_the_link(2))
        self.assertEqual(state["storageWorks"], "Move tools/out")
        self.assert_untouched()

    def test_editor_that_ends_in_the_middle_loses_nothing(self):
        """A git that never answers: the editor ends after its longest wait, and the next one shows what is left."""
        self.hold.write_text("link out", encoding="utf-8")
        self.show(*SEEN, *ask("Move tools/out"), yes("Move"), 'until "storageStep":"Compares once more"')
        self.release()
        self.assertEqual(self.files_in(self.folder / "tools/out"), FILES)
        state = self.show(*SEEN)
        self.assertEqual({row["kind"] for row in state["storageRows"]} & {"moved", "old"}, {"moved", "old"})
        old = next(row["name"] for row in state["storageRows"] if row["kind"] == "old")
        self.show(*SEEN, *ask(f"Clean {old}"), yes("Clean"), "wait 5", IDLE, COUNTED)
        self.assertEqual(self.files_in(self.folder / "tools/out"), FILES)
        self.assertEqual(list(self.folder.rglob(".next-move-*")), [])


class OnlyThePersonTest(PageTest):
    """The page deletes files of the person, so no agent, mod or script says yes."""

    def open(self, *steps, until):
        """An editor that stays open where the person left it."""
        parts = (part for step in (*SEEN, *steps, "wait 100000000") for part in ("--step", step))
        editor = self.start("--accounts", str(self.home), *parts)
        wait_until(lambda: until in str(editor.window()["panels"]), 60, "the page never came")
        return editor

    def test_window_input_presses_nothing_on_the_page(self):
        editor = self.open(until="Clean tools/out")
        for step in ('click "Clean tools/out"', 'click "Move tools/out"', 'click "Count again"'):
            with self.subTest(step=step), self.assertRaisesRegex(nexteditor.EditorError, "Settings are changed with|only the person|by the person"):
                editor.window_input(steps=[step])
        self.assert_untouched()

    def test_window_input_does_not_answer(self):
        editor = self.open(*ask("Clean tools/out"), until="Cancel")
        for step in (yes("Clean"), 'click "Cancel"', "key Enter", "key Tab", "click 800 500"):
            with self.subTest(step=step), self.assertRaisesRegex(nexteditor.EditorError, "asks the person about a folder"):
                editor.window_input(steps=[step])
        self.assert_untouched()

    @on_windows  # Linux has no mods yet
    def test_a_mod_does_not_answer(self):
        (self.store / "mods").mkdir()
        (self.store / "mods/presser.py").write_text("import editor\neditor.command('press', 'Press', lambda: editor.call('window_input', steps=['key Tab']))\n", encoding="utf-8")
        editor = self.open(*ask("Clean tools/out"), until="Cancel")
        editor.command("press")
        wait_until(lambda: [line for line in editor.log(limit=500)["messages"] if "asks the person about a folder" in line], 20, "the mod was not refused")
        self.assert_untouched()

    def test_steps_with_the_accounts_of_the_person_press_nothing(self):
        state = self.play_remembering(*SEEN, 'click "Clean tools/out"', "wait 10", 'click "Move tools/out"', "wait 10", "state")[-1]
        self.assertEqual((state["storageAsks"], state["storageWorks"], state["storageLast"]), ("", "", ""))
        self.assertEqual(self.row(state, "tools/out")["noClean"], "", "only the hand is wrong")
        self.assert_untouched()

    def test_no_tool_moves_or_cleans(self):
        editor = self.open(until="Clean tools/out")
        self.assertEqual([name for name in editor.commands() if "torage" in str(name)], [])


if __name__ == "__main__":
    unittest.main()
