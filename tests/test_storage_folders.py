"""Checks what finds, moves and cleans the caches of a project (docs/specs/storage.md). Only storage/ is built here, and not the editor,
and it only gets invented projects in zig-out/tests.

    python -m unittest test_storage_folders.py
"""
import ctypes
import json
import os
from pathlib import Path
import shutil
import socket
import string
import subprocess
import unittest

from editor import FOLDERS, remove
from test_reports import link_to
from test_rulebook import build

SOURCES = ["tests/folders_probe.cpp", *(f"src/storage/{name}.cpp" for name in ("folders", "tree", "places", "disk")), *(f"src/platform/{name}.cpp" for name in ("files", "move_files", "process", "places"))]
BEFORE_THE_LAST = ("copy", "compare", "aside", "link", "check")
ENDED = 7
IS_WINDOWS = os.name == "nt"
OTHER_LETTERS = str.upper if IS_WINDOWS else str  # Linux has other folders under them
# git takes the link in the place of a moved folder for a file on Linux, which a pattern with a / at its end does not ignore.
IGNORED = "tmp/\nout/\n/ignored*\n" if IS_WINDOWS else "tmp\nout\n/ignored*\n"


def junction(link, target):
    link_to(target, link)


def is_link(path):
    return os.path.isjunction(path) or os.path.islink(path)


def long(path):
    return Path(f"\\\\?\\{path}") if IS_WINDOWS else path


def missing_drive():
    there = ctypes.windll.kernel32.GetLogicalDrives()
    return next(f"{letter}:/" for i, letter in reversed(list(enumerate(string.ascii_uppercase))) if not there >> i & 1 and letter not in "ABCGLW")


class FoldersTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.built = FOLDERS / f"storage-folders-{cls.__name__}"
        remove(cls.built)
        cls.built.mkdir(parents=True)
        cls.addClassCleanup(remove, cls.built)
        cls.probe = cls.built / "probe.exe"
        build(cls.probe, SOURCES, libraries=["-luser32", "-lshell32", "-lole32", "-ladvapi32"])

    def setUp(self):
        self.place = self.built / "work"
        remove(self.place)
        self.project, self.temporary, self.builds, self.others = (self.place / name for name in ("game", "temporary", "builds", "others"))
        for folder in (self.project, self.temporary, self.builds, self.others):
            folder.mkdir(parents=True)
        (self.others / "work.txt").write_text("the work of somebody\n", encoding="utf-8")
        self.more = ""
        self.git("init", "--quiet")
        self.write(".gitignore", IGNORED)
        self.write("main.cpp", "int main() {}\n")

    def git(self, *arguments, folder=None):
        return subprocess.run(["git", "-c", "core.autocrlf=false", "-c", "user.name=Test", "-c", "user.email=test@example.com", *arguments], cwd=folder or self.project, check=True, capture_output=True, encoding="utf-8").stdout

    def write(self, name, text="something\n"):
        file = self.project / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(text, encoding="utf-8", newline="\n")
        return file

    def fill(self, folder="tools/out"):
        """Some files, with one that cannot be written, an empty folder and an old date."""
        self.write(f"{folder}/a.o", "a" * 1000)
        self.write(f"{folder}/deep/er/b.o", "b" * 500)
        os.chmod(self.write(f"{folder}/deep/read only.o"), 0o444)
        (self.project / folder / "empty").mkdir()
        os.utime(self.project / folder / "a.o", (1_600_000_000, 1_600_000_000))
        return self.project / folder

    def ask(self, *words, code=0):
        given = json.dumps([*map(str, (self.project, self.temporary, self.builds)), self.more, *words])
        done = subprocess.run([self.probe], input=given, capture_output=True, encoding="utf-8", timeout=120)
        self.assertEqual(done.returncode, code, done.stderr)
        return json.loads(done.stdout) if not code else None

    def rows(self):
        return {f"{row['kind']}:{row['name']}": row for row in self.ask("list")}

    def do(self, deed, row, *happens):
        return self.ask(deed, row, *(str(each) for each in happens))

    def assert_done(self, said):
        self.assertEqual((said["done"], said["problem"]), (True, ""))

    def assert_refused(self, said, reason):
        self.assertFalse(said["done"])
        self.assertIn(reason, said["problem"])

    @property
    def own(self):
        """The folders of the project in those of the settings."""
        return next(iter(self.builds.glob("game-*")), self.builds / "game-none")

    @property
    def target(self):
        return self.own / "moved/tools+out/out"

    def assert_no_buttons(self, row, reason):
        """None in the list, and the work itself says the same."""
        said = self.rows()[row]
        self.assertIn(reason, said["noClean"])
        self.assertTrue(said["noMove"])
        for deed in ("clean", "move"):
            before = seen(self.place)
            self.assertFalse(self.do(deed, row)["done"])
            self.assertEqual(seen(self.place), before, deed)


def seen(folder):
    """All that is in a folder: names, dates and what the files hold. Links are only named."""
    found = {}
    for path in sorted(folder.iterdir()):
        if is_link(path):
            found[path.name] = "link to " + os.path.normcase(os.readlink(path)).removeprefix("\\\\?\\")
        elif path.is_dir():
            found[path.name] = seen(path)
        else:
            found[path.name] = (path.stat().st_mtime_ns, path.read_bytes())
    return found


class FindTest(FoldersTest):
    def test_known_names_down_to_three_folders(self):
        large = OTHER_LETTERS("tmp")
        for name in ("tmp/a", "x/out/a", f"x/y/{large}/a", "x/y/z/tmp/a", "out/build/a", "src/a", ".git/tmp/a"):
            self.write(name)
        junction(self.project / "linked", self.others)
        (self.others / "tmp").mkdir()
        self.assertEqual(sorted(self.rows()), ["folder:out", "folder:tmp", "folder:x/out", f"folder:x/y/{large}"])

    def test_size_and_the_newest_file(self):
        self.fill()
        row = self.rows()["folder:tools/out"]
        self.assertEqual((row["bytes"], row["count"], row["noMove"], row["noClean"]), (1510, 3, "", ""))
        self.assertGreater(row["newest"], 1_700_000_000)

    def test_folders_that_the_person_names(self):
        self.write("ignored/renders/a.png")
        self.write("ignored/renders/tmp/a.png")
        self.write("tools/out/deep/a")
        self.more = OTHER_LETTERS("ignored") + "/renders/,../others,.git/objects,.,,nothing," + str(self.others).replace("\\", "/") + ",tools/out/deep"
        self.assertEqual(sorted(self.rows()), ["folder:ignored/renders", "folder:tools/out"])

    def test_caches_of_the_settings(self):
        self.write("tmp/a")
        self.assert_done(self.do("move", "folder:tmp"))  # makes the folder of the project
        own = next(self.temporary.glob("game-*"))
        for name in (own / "temp/a", self.builds / own.name / "python/a", self.builds / "shared/zig/a", self.builds / "somebody/temp/a"):
            name.parent.mkdir(parents=True)
            name.write_text("a", encoding="utf-8")
        rows = self.rows()
        self.assertEqual(sorted(rows), ["cache:python", "cache:temp", "moved:tmp", "shared:shared"])
        for name in ("cache:python", "cache:temp", "shared:shared"):
            self.assertTrue(rows[name]["noMove"])
            self.assert_done(self.do("clean", name))
        self.assertEqual((list((own / "temp").iterdir()), list((self.builds / "shared").iterdir())), ([], []))
        self.assertTrue((self.builds / "somebody/temp/a").is_file())


class RulesTest(FoldersTest):
    """Folders without buttons, and the reason."""

    def test_git_does_not_ignore_it(self):
        self.write("build/mine.txt")
        self.assert_no_buttons("folder:build", "Git does not ignore it")

    def test_a_file_of_it_is_in_git(self):
        self.write("out/keep.txt")
        self.git("add", "--force", "out/keep.txt")
        self.assert_no_buttons("folder:out", "are in git")

    def test_a_file_of_it_is_in_git_with_other_letters(self):
        self.write("OUT/keep.txt")
        self.git("add", "--force", "OUT/keep.txt")
        (self.project / "OUT").rename(self.project / "out")
        self.assert_no_buttons("folder:out", "are in git")

    def test_project_without_git(self):
        remove(self.project / ".git")
        self.git("init", "--quiet", folder=self.place)
        (self.place / ".gitignore").write_text("game/\n", encoding="utf-8")  # the repository around it ignores the project itself
        self.fill()
        self.assert_no_buttons("folder:tools/out", "not in git")

    def test_repository_inside(self):
        self.fill()
        for make in (lambda folder: self.git("init", "--quiet", str(folder)), lambda folder: self.git("init", "--quiet", "--bare", str(folder))):
            inside = self.project / "tools/out/deep/other"
            make(inside)
            self.assert_no_buttons("folder:tools/out", "repository")
            remove(inside)
        self.write("tools/out/worktree/.git", "gitdir: somewhere\n")
        self.assert_no_buttons("folder:tools/out", "repository")

    def test_link_of_somebody_else(self):
        junction(self.project / "tmp", self.others)
        self.assert_no_buttons("folder:tmp", "link")

    def test_setting_inside_of_it(self):
        self.fill()
        self.temporary = self.project / "tools/out/deep"
        self.assert_no_buttons("folder:tools/out", "settings is inside")

    def test_shared_folder_of_somebody_else(self):
        for name in ("zig/a", "photos/a"):
            (self.builds / "shared" / name).parent.mkdir(parents=True)
            (self.builds / "shared" / name).write_text("a", encoding="utf-8")
        self.assert_no_buttons("shared:shared", "not from the editor")
        remove(self.builds / "shared/photos")
        (self.builds / "shared/letter.txt").write_text("a", encoding="utf-8")
        self.assert_no_buttons("shared:shared", "not from the editor")

    @unittest.skipIf(not IS_WINDOWS and os.geteuid() == 0, "root reads every folder")
    def test_folder_that_cannot_be_read(self):
        folder = self.fill()
        closed = folder / "deep"
        if IS_WINDOWS:
            subprocess.run(["icacls", str(closed), "/deny", "*S-1-1-0:(RD)"], check=True, capture_output=True)
        else:
            closed.chmod(0o300)
        try:
            row = self.rows()["folder:tools/out"]
            for deed, reason in (("clean", row["noClean"]), ("move", row["noMove"])):
                self.assertIn("Not all of it can be read", reason)
                self.assert_refused(self.do(deed, "folder:tools/out"), "Not all of it can be read")
        finally:
            if IS_WINDOWS:
                subprocess.run(["icacls", str(closed), "/remove:d", "*S-1-1-0"], check=True, capture_output=True)
            else:
                closed.chmod(0o700)
        self.assertEqual((len(list(closed.iterdir())), (folder / "a.o").is_file()), (2, True))

    def test_moves_that_are_refused(self):
        folder = self.fill()
        before, builds = seen(self.place), self.builds
        away = [(missing_drive() + "Cache", "is not there")] if IS_WINDOWS else []
        for value, reason in (("", "does not say where"), *away, ("//localhost/share/Cache", "of this computer"), ("Cache", "of this computer"), (self.project / "caches", "in the project itself")):
            self.builds = value
            self.assertIn(reason, self.rows()["folder:tools/out"]["noMove"])
            self.assert_refused(self.do("move", "folder:tools/out"), reason)
        self.builds = builds
        self.assertEqual(seen(self.place), before)
        junction(folder / "linked", self.others)
        self.assert_refused(self.do("move", "folder:tools/out"), "A link is inside")
        self.assertTrue((folder / "a.o").is_file())

    def test_disk_without_room(self):
        folder = self.fill()
        large = str(self.write("tools/out/large", ""))
        size = shutil.disk_usage(folder).total * 2
        # It has only a size, and takes nothing of the disk. Python would write all of it on Windows.
        if IS_WINDOWS:
            subprocess.run(["fsutil", "sparse", "setflag", large], check=True, capture_output=True)
            subprocess.run(["fsutil", "file", "seteof", large, str(size)], check=True, capture_output=True)
        else:
            os.truncate(large, size)
        self.assert_refused(self.do("move", "folder:tools/out"), "It needs")
        self.assertEqual(list(self.builds.iterdir()), [])

    def test_other_window_works_on_it(self):
        self.fill()
        self.write("tmp/a")
        self.assert_done(self.do("move", "folder:tmp"))
        name = next(self.temporary.glob("game-*")).name
        if IS_WINDOWS:
            kernel = ctypes.windll.kernel32
            kernel.CreateMutexW.restype = ctypes.c_void_p
            turn = ctypes.c_void_p(kernel.CreateMutexW(None, True, "Local\\NextEditor-storage-" + name))
            self.addCleanup(kernel.CloseHandle, turn)
        else:
            turn = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
            self.addCleanup(turn.close)
            turn.bind(f"\0NextEditor-storage-{os.getuid()}-{name}")
        for deed in ("move", "clean"):
            self.assert_refused(self.do(deed, "folder:tools/out"), "Another window")


class CleanTest(FoldersTest):
    def test_all_inside_goes_and_the_folder_stays(self):
        folder = self.fill()
        deep = long(folder / os.sep.join(["a long name of a folder"] * 14))
        deep.mkdir(parents=True)
        (deep / "file.").write_text("a", encoding="utf-8")
        self.assert_done(self.do("clean", "folder:tools/out"))
        self.assertEqual(list(folder.iterdir()), [])

    def test_link_inside_goes_and_what_it_leads_to_stays(self):
        folder, others = self.fill(), seen(self.others)
        junction(folder / "deep/linked", self.others)
        junction(folder / "broken", self.others / "nothing")
        self.assert_done(self.do("clean", "folder:tools/out"))
        self.assertEqual((list(folder.iterdir()), seen(self.others)), ([], others))

    def test_folder_that_becomes_a_link_right_before(self):
        folder, others = self.fill(), seen(self.others)
        before = seen(folder)
        for swapped in (folder, folder.parent):
            (self.others / "out").mkdir(exist_ok=True)
            (self.others / "out/work.txt").write_text("work", encoding="utf-8")
            others = seen(self.others)
            said = self.do("clean", "folder:tools/out", "delete", f"swap {swapped};{self.others}")
            self.assertFalse(said["done"], said)
            self.assertEqual(seen(self.others), others)
            swapped.unlink()
            Path(f"{swapped}-away").rename(swapped)
            self.assertEqual(seen(folder), before)

    def test_cache_behind_a_link(self):
        self.write("tmp/a")
        self.assert_done(self.do("move", "folder:tmp"))
        (self.others / "python").mkdir()
        (self.others / "python/work.py").write_text("work", encoding="utf-8")
        others = seen(self.others)
        junction(self.builds / next(self.temporary.glob("game-*")).name, self.others)
        self.assert_no_buttons("cache:python", "link")
        self.assertEqual(seen(self.others), others)

    def test_folder_in_use(self):
        folder = self.fill()
        before = seen(folder)
        with open(folder / "deep/er/b.o", "rb"):
            for deed in ("clean", "move"):
                self.assert_refused(self.do(deed, "folder:tools/out"), "A program uses it")
        self.assertEqual((seen(folder), list(self.builds.iterdir())), (before, []))

    def test_stop_keeps_the_rest(self):
        folder = self.fill()
        before = seen(folder)
        said = self.do("clean", "folder:tools/out", "delete", "stop")
        self.assert_refused(said, "canceled")
        self.assertEqual(seen(folder), before)

    def test_folder_that_was_moved(self):
        folder = self.fill()
        self.assert_done(self.do("move", "folder:tools/out"))
        self.assert_done(self.do("clean", "moved:tools/out"))
        self.assertEqual((is_link(folder), list(self.target.iterdir())), (True, []))

    def test_moved_folder_that_nothing_leads_to(self):
        folder = self.fill()
        self.assert_done(self.do("move", "folder:tools/out"))
        folder.unlink()
        self.fill()
        self.assert_refused(self.do("move", "folder:tools/out"), "An earlier move left files")
        self.assert_done(self.do("clean", "rest:tools/out"))
        self.assertEqual((list((self.own / "moved").iterdir()), (folder / "a.o").is_file()), ([], True))
        self.assert_done(self.do("move", "folder:tools/out"))


class MoveTest(FoldersTest):
    def assert_as_before(self, folder, before):
        self.assertFalse(is_link(folder))
        self.assertEqual(seen(folder), before)
        self.assertEqual([each.name for each in folder.parent.iterdir()], ["out"])
        self.assertEqual(list(self.own.glob("moved/*")), [], "a copy stayed")

    def assert_moved(self, folder, before):
        self.assertEqual(os.path.normcase(os.readlink(folder)).removeprefix("\\\\?\\"), os.path.normcase(self.target))
        self.assertEqual(seen(self.target), before)
        self.assertEqual(self.git("status", "--porcelain", "--untracked-files=all"), "?? .gitignore\n?? main.cpp\n")

    def test_link_stays_and_all_is_in_the_folder_of_the_setting(self):
        folder = self.fill()
        before = seen(folder)
        said = self.do("move", "folder:tools/out")
        self.assert_done(said)
        self.assertEqual((said["copied"], said["deleted"]), (1510, 1510))
        self.assert_moved(folder, before)
        self.assertEqual([each.name for each in folder.parent.iterdir()], ["out"])
        row = self.rows()["moved:tools/out"]
        self.assertEqual((os.path.normcase(row["files"]), row["bytes"], row["noClean"]), (os.path.normcase(self.target), 1510, ""))

    @unittest.skipIf(IS_WINDOWS, "git ignores the link there")
    def test_link_that_git_does_not_ignore(self):
        self.write(".gitignore", "out/\n")
        folder = self.fill()
        before = seen(folder)
        self.assert_refused(self.do("move", "folder:tools/out"), "Git does not ignore it")
        self.assert_as_before(folder, before)

    def test_temporary_files_go_to_the_other_setting(self):
        self.write("tools/tmp/a")
        self.assert_done(self.do("move", "folder:tools/tmp"))
        self.assertEqual(len(list(self.temporary.glob("game-*/moved/tools+tmp/tmp/a"))), 1)

    def test_names_that_look_the_same(self):
        self.write("a+b/tmp/a", "first")
        self.write("a/b/tmp/a", "second")
        for name in ("a+b/tmp", "a/b/tmp"):
            self.assert_done(self.do("move", f"folder:{name}"))
        self.assertEqual([(self.project / name / "tmp/a").read_text(encoding="utf-8") for name in ("a+b", "a/b")], ["first", "second"])
        self.assertEqual(sorted(self.rows()), ["moved:a+b/tmp", "moved:a/b/tmp"])

    def test_stop_at_each_step_puts_all_back(self):
        folder = self.fill()
        before = seen(folder)
        for step in BEFORE_THE_LAST:
            with self.subTest(step):
                self.assert_refused(self.do("move", "folder:tools/out", step, "stop"), "canceled")
                self.assert_as_before(folder, before)

    def test_editor_ends_at_each_step(self):
        folder = self.fill()
        before = seen(folder)
        for step in BEFORE_THE_LAST:
            with self.subTest(step):
                self.ask("move", "folder:tools/out", step, "end", code=ENDED)
                rows = self.rows()
                self.assertEqual(self.git("status", "--porcelain", "--untracked-files=all"), "?? .gitignore\n?? main.cpp\n")
                if step == "link":
                    self.assertIn("interrupted", self.do("clean", "interrupted:tools/out")["problem"])
                    self.assert_done(self.do("back", "interrupted:tools/out"))
                    rows = self.rows()
                if step == "check":  # the link was there already, so it counts as moved
                    self.assert_done(self.do("clean", "old:tools/out"))
                    self.assert_moved(folder, before)
                    continue
                self.assertEqual(seen(folder), before)
                if "rest:tools/out" in rows:
                    self.assert_done(self.do("clean", "rest:tools/out"))
                self.assertEqual(list(self.rows()), ["folder:tools/out"])
        self.assertEqual([each.name for each in folder.parent.iterdir()], ["out"])

    def test_last_step_that_does_not_end(self):
        for what, code in (("stop", 0), ("lock", 0), ("end", ENDED)):
            with self.subTest(what):
                folder = self.fill()
                before = seen(folder)
                happens = f"lock {folder.parent / '.next-move-out/out/deep/er/b.o'}" if what == "lock" else what
                said = self.ask("move", "folder:tools/out", "delete", happens, code=code)
                if said:
                    self.assertTrue(said["done"])
                    self.assertIn("It is moved, and", said["problem"])
                self.assert_moved(folder, before)
                self.assertEqual(sorted(self.rows()), ["moved:tools/out", "old:tools/out"])
                self.assert_done(self.do("clean", "old:tools/out"))
                self.assert_moved(folder, before)
                self.assertEqual([each.name for each in folder.parent.iterdir()], ["out"])
                folder.unlink()
                self.assert_done(self.do("clean", "rest:tools/out"))

    def test_link_that_changes_right_before_the_delete(self):
        folder = self.fill()
        before = seen(folder)
        said = self.do("move", "folder:tools/out", "delete", f"swap {folder};{self.others}")
        self.assertIn("It changed meanwhile", said["problem"])
        self.assertEqual(seen(folder.parent / ".next-move-out/out"), before)

    def test_file_that_cannot_be_read(self):
        folder = self.fill()
        before = seen(folder)
        self.assertFalse(self.do("move", "folder:tools/out", "copy", f"lock {folder / 'deep/er/b.o'}")["done"])
        self.assert_as_before(folder, before)

    def test_program_that_starts_to_use_it(self):
        folder = self.fill()
        before = seen(folder)
        self.assert_refused(self.do("move", "folder:tools/out", "aside", f"lock {folder / 'deep/er/b.o'}"), "A program uses it")
        self.assert_as_before(folder, before)

    def test_file_that_changes_meanwhile(self):
        folder = self.fill()
        for step in ("compare", "aside"):
            with self.subTest(step):
                file = folder / f"new at {step}.o"
                self.assert_refused(self.do("move", "folder:tools/out", step, f"write {file}"), "changed while")
                self.assertEqual(file.read_text(encoding="utf-8"), "written meanwhile")
                self.assert_as_before(folder, seen(folder))

    def test_file_that_a_program_writes_through_the_link(self):
        folder = self.fill()
        before = seen(folder)
        said = self.do("move", "folder:tools/out", "check", f"write {folder / 'new.o'}", "check", "stop")
        self.assert_refused(said, "What programs wrote meanwhile is in")
        self.assertEqual(seen(folder), before)
        self.assertEqual((self.target / "new.o").read_text(encoding="utf-8"), "written meanwhile")
        remove(self.own)
        said = self.do("move", "folder:tools/out", "check", f"write {folder / 'new.o'}")  # without a fault it is there after the move
        self.assert_done(said)
        self.assertEqual((folder / "new.o").read_text(encoding="utf-8"), "written meanwhile")

    def test_program_that_makes_the_folder_again(self):
        folder = self.fill()
        before = seen(folder)
        self.assert_refused(self.do("move", "folder:tools/out", "link", f"make {folder}"), "The old files are in")
        self.assertEqual(seen(folder.parent / ".next-move-out/out"), before)
        self.assertIn("Something else is in its place", self.rows()["interrupted:tools/out"]["noBack"])
        self.assertFalse(self.do("back", "interrupted:tools/out")["done"])
        self.assertIn("interrupted", self.do("move", "folder:tools/out")["problem"])
        remove(folder)
        self.assert_done(self.do("back", "interrupted:tools/out"))
        self.assertEqual(seen(folder), before)

    def test_place_behind_a_link(self):
        folder = self.fill()
        self.write("tmp/a")
        self.assert_done(self.do("move", "folder:tmp"))
        own = self.builds / next(self.temporary.glob("game-*")).name
        junction(own, self.others)
        before = seen(self.others)
        self.assert_refused(self.do("move", "folder:tools/out"), "behind a link")
        self.assertTrue((folder / "a.o").is_file())
        remove(self.others / "moved")
        self.assertEqual(seen(self.others), before)


if __name__ == "__main__":
    unittest.main()
