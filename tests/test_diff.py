"""The diff of a file against git: what it shows of the work of now, and what it does with files that nobody can read as lines."""
import subprocess
import unittest

from editor import FolderTest, play

LOADED = 'until "diffLoaded":true'


class DiffTest(FolderTest):
    LINES = "".join(f"line {number}\n" for number in range(1, 31))

    def git(self, *arguments):
        return subprocess.run(["git", *arguments], cwd=self.folder, capture_output=True, encoding="utf-8", check=True).stdout.strip()

    def commit(self, subject):
        self.git("add", "--all")
        self.git("commit", "--quiet", "-m", subject)

    def setUp(self):
        super().setUp()
        self.git("init", "--quiet", "--initial-branch=trunk")
        for name, value in (("user.name", "Test"), ("user.email", "test@example.com"), ("core.autocrlf", "false")):
            self.git("config", name, value)
        self.write("src/kept.txt", self.LINES)
        self.commit("First")

    @staticmethod
    def show(changes, file):
        """The section over the files that says that there is no remote moves them when it comes, so it has to be there first."""
        return "run side.changes", "see side/Push", f"see side/Changes ({changes})", f'click "side/{file}"', LOADED

    @staticmethod
    def staged(file):
        return "run side.changes", "see side/Push", "see side/Staged Changes (1)", f'click "side/{file}"', LOADED

    @staticmethod
    def counts(state):
        return state["diffAdded"], state["diffRemoved"], state["diffRefusal"]

    # ─── The state of now ────────────────────────────────────────────────────

    def test_save_of_the_same_file_is_in_the_diff(self):
        self.write("src/kept.txt", self.LINES + "more\n")
        first, saved = self.play(*self.show(1, "kept.txt"), "state", 'click "center/Open File"', "wait 5", "key ctrl+home", "type top", "wait 5", "key ctrl+s", "wait 5", 'click "side/kept.txt"', 'until "diffAdded":2', "state")
        self.assertEqual((self.counts(first), self.counts(saved)), ((1, 0, ""), (2, 1, "")))

    def test_diff_beside_the_file_follows_it_too(self):
        """Only the active document is told about each frame, and that is the file while a person writes in it."""
        self.write("src/kept.txt", self.LINES + "more\n")
        self.write("other.txt", "other\n")
        state = self.play(*self.show(2, "kept.txt"), 'click "center/Open File"', "wait 5", "run view.split-right", "wait 10", "click 1400 500", "wait 5", "key ctrl+home", "type top", "wait 5", "key ctrl+s", "wait 5",
                          "key ctrl+1", "wait 5", "state", 'until "diffAdded":2', "state")[-1]
        self.assertEqual((state["document"], self.counts(state)), ("diff:src/kept.txt", (2, 1, "")))

    def test_stage_takes_the_change_out_of_the_diff_of_the_work(self):
        self.write("src/kept.txt", self.LINES + "more\n")
        first, after = self.play(*self.show(1, "kept.txt"), "state", 'move "side/kept.txt"', "wait 3", 'click "side/Stage Changes"', "see side/Staged Changes (1)", 'until "diffAdded":0', "state")
        self.assertEqual((first["diffAdded"], after["changes"], self.counts(after)), (1, 1, (0, 0, "")))

    def test_commit_takes_the_change_out_of_the_diff_of_the_index(self):
        # The hook makes a new file, so that there are as many changes after the commit as before it.
        (self.folder / ".git/hooks").mkdir(exist_ok=True)
        (self.folder / ".git/hooks/post-commit").write_text("#!/bin/sh\necho new > new.txt\n", encoding="utf-8", newline="\n")
        (self.folder / ".git/hooks/post-commit").chmod(0o755)
        self.write("src/kept.txt", self.LINES + "more\n")
        self.git("add", "--all")
        first, after = self.play(*self.staged("kept.txt"), "state", 'click "side/##message"', "type Second", 'click "side/Commit"', "see side/new.txt", 'until "diffAdded":0', "state")
        self.assertEqual((first["diffStaged"], first["diffAdded"], after["changes"], self.counts(after)), (True, 1, 1, (0, 0, "")))

    def test_diff_of_a_commit_comes_back_with_the_session(self):
        """Git did not look yet when the tab opens again, and a clean repository gives no second reason to look."""
        self.write("src/kept.txt", self.LINES + "more\n")
        self.commit("Second")
        opened = self.play_remembering("run side.changes", "see side/Push", "see side/Second", 'click "side/Second"', "see side/kept.txt", 'click "side/kept.txt"', LOADED, "state", "wait 5")[-1]
        back = self.play_remembering(LOADED, "state")[-1]
        self.assertEqual((opened["diffAdded"], back["document"], self.counts(back)), (1, opened["document"], (1, 0, "")))

    def test_history_of_the_file_has_the_new_commit(self):
        self.write("src/kept.txt", self.LINES + "more\n")
        self.git("add", "--all")
        before, after = self.play(*self.staged("kept.txt"), 'click "center/History"', 'until "diffCommits":1', "state", 'click "side/##message"', "type Second", 'click "side/Commit"', 'until "diffCommits":2', "state")
        self.assertEqual((before["diffCommits"], after["diffCommits"]), (1, 2))

    def test_history_of_a_renamed_file_has_the_commits_before(self):
        self.write("src/kept.txt", self.LINES + "more\n")
        self.commit("Second")
        self.git("mv", "src/kept.txt", "src/moved.txt")
        waiting = self.play(*self.staged("moved.txt"), 'click "center/History"', 'until "diffCommits":2', "state")[0]  # the new name is in no commit yet
        self.commit("Moved")
        self.write("src/moved.txt", self.LINES + "more\nand more\n")
        done = self.play(*self.show(1, "moved.txt"), 'click "center/History"', 'until "diffCommits":3', "state")[0]
        self.assertEqual((waiting["diffCommits"], done["diffCommits"]), (2, 3))

    def test_history_has_only_the_commits_of_the_file(self):
        self.write("src/[kept].txt", "one\n")
        self.commit("A name that is a pattern too")
        self.write("other.txt", "other\n")
        self.commit("Another file")
        self.write("src/[kept].txt", "two\n")
        state = self.play(*self.show(1, "[kept].txt"), 'click "center/History"', 'until "diffCommits":1', "state")[0]
        self.assertEqual(state["diffCommits"], 1)

    def test_window_goes_on_while_the_diff_is_made(self):
        """Git has the text before only on a remote, and that one answers after a file that is written in the window meanwhile. So no
        speed counts: a window that waited for the comparison would never write it."""
        remote, slow = self.place / "remote.git", self.place / "slow.sh"
        self.git("clone", "--quiet", "--bare", ".", str(remote))
        slow.write_text(f'#!/bin/sh\nfor i in $(seq 200); do [ -s "{(self.folder / "go.txt").as_posix()}" ] && break; sleep 0.1; done\nexec git-upload-pack "$@"\n', encoding="utf-8", newline="\n")
        for name, value in (("core.repositoryformatversion", "1"), ("extensions.partialClone", "origin"), ("remote.origin.promisor", "true"), ("remote.origin.url", remote.as_posix()),
                            ("remote.origin.uploadpack", f"sh '{slow.as_posix()}'")):
            self.git("config", name, value)
        blob = self.git("rev-parse", "HEAD:src/kept.txt")
        text = self.folder / ".git/objects" / blob[:2] / blob[2:]
        text.chmod(0o666)  # git makes it read-only, and Windows does not delete such a file
        text.unlink()
        self.write("src/kept.txt", self.LINES + "more\n")
        self.write("go.txt", "")
        making, made = self.play("run side.changes", "see side/Push", "see side/Changes (2)", 'click "side/kept.txt"', "state", "open go.txt", "wait 5", "type go", "wait 5", "key ctrl+s", "wait 5",
                                 'click "side/kept.txt"', LOADED, "state")
        self.assertEqual((making["document"], making["diffLoaded"], self.counts(made)), ("diff:src/kept.txt", False, (1, 0, "")))
        self.assertEqual((self.folder / "go.txt").read_text(encoding="utf-8"), "go")

    # ─── Names ───────────────────────────────────────────────────────────────

    def test_renamed_file_is_compared_with_its_name_before(self):
        self.git("mv", "src/kept.txt", "src/moved.txt")
        self.write("src/moved.txt", self.LINES + "more\n")
        self.git("add", "--all")
        staged = self.play(*self.staged("moved.txt"), "state")[-1]
        self.assertEqual((self.counts(staged), staged["diffLeft"]), ((1, 0, ""), "HEAD  src/kept.txt"))
        self.git("commit", "--quiet", "-m", "Moved")
        committed = self.play("run side.changes", "see side/Push", "see side/Moved", 'click "side/Moved"', "see side/moved.txt", 'click "side/moved.txt"', LOADED, "state")[-1]
        self.assertEqual(self.counts(committed), (1, 0, ""))
        self.assertTrue(committed["diffLeft"].endswith("^  src/kept.txt"), committed["diffLeft"])

    # ─── Files that have no lines to show ────────────────────────────────────

    def test_binary_file_says_so(self):
        (self.folder / "data.bin").write_bytes(b"\x00\x01\n\x02" * 500)
        state = self.play(*self.show(1, "data.bin"), "state")[-1]
        self.assertEqual(self.counts(state), (0, 0, "This file is binary, so it has no lines to compare"))

    def test_huge_file_says_so_on_the_disk_and_in_git(self):
        (self.folder / "huge.txt").write_bytes(b"many words\n" * (51 * 1024 * 1024 // 11))
        refusal = "This file is larger than the 50 MB that are compared"
        self.assertEqual(self.counts(self.play(*self.show(1, "huge.txt"), "state")[-1]), (0, 0, refusal))
        self.git("add", "--all")
        self.assertEqual(self.counts(self.play(*self.staged("huge.txt"), "state")[-1]), (0, 0, refusal))

    def test_file_of_too_many_lines_says_so(self):
        (self.folder / "short.txt").write_bytes(b"\n" * 1_000_001)
        self.assertEqual(self.counts(self.play(*self.show(1, "short.txt"), "state")[-1]), (0, 0, "This file has more than the 1000000 lines that are compared"))

    def test_submodule_says_that_it_has_no_text(self):
        """Its folder is missing, so it is in the changes too, and that one is the first of the two with its name."""
        self.git("update-index", "--add", "--cacheinfo", f"160000,{self.git('rev-parse', 'HEAD')},part")
        self.git("commit", "--quiet", "-m", "Part")
        work, commit = self.play(*self.show(1, "part"), "state", "see side/Part", 'click "side/Part"', "see side/part:2", 'click "side/part:2"', 'until "document":"diff:commit:', LOADED, "state")
        self.assertEqual([self.counts(state) for state in (work, commit)], [(0, 0, "There is no text of this file to compare")] * 2)

    # ─── On the screen ───────────────────────────────────────────────────────

    def test_long_line_is_cut_only_on_the_screen_and_can_be_read_to_its_end(self):
        long = "é" * 1_500_000
        self.write("long.txt", long + "\n")
        self.commit("Long")
        self.write("long.txt", long + "end\n")
        state = self.play(*self.show(1, "long.txt"), "state", "move 900 400", "hold shift", *["wheel -20"] * 60, "wait 5", "release shift", "state")
        self.assertEqual((self.counts(state[0]), state[0]["diffColumns"]), ((1, 1, ""), 1001))  # 2000 bytes, and the sign that there is more
        self.assertGreater(state[1]["diffScrollX"], 1000)

    def test_buttons_are_icons_in_a_narrow_pane_with_large_letters(self):
        """The window has a smallest size, so half of it is what makes the pane narrow."""
        self.write("src/kept.txt", self.LINES + "more\n")
        self.write("other.txt", "other\n")
        wide, narrow, state = play("open other.txt", *self.show(2, "kept.txt"), "names", "run view.split-right", "wait 10", "names", 'click "Inline"', "wait 5", 'click "center2/History"', 'until "diffCommits":1', "state",
                                   folder=self.folder, extra=["--scale", "2"])
        between = [{name: x for panel, name, x, _ in each["names"] if panel.startswith("center")} for each in (wide, narrow)]
        self.assertEqual([places["Open File"] - places["Inline"] < 100 for places in between], [False, True], between)
        self.assertIs(state["diffSideBySide"], False)


if __name__ == "__main__":
    unittest.main()
