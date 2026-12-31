"""Checks that everything is as it was when the editor opens again.

Build first (zig build), then: python -m unittest test_session.py
"""
import json
import os
import signal
import time
import unittest

from editor import FolderTest, nexteditor, wait_until

CODE = "".join(f"line {number}\n" for number in range(1, 301))


class SessionTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.write("src/one.txt", CODE)
        self.write("two.txt", "two\n")

    def test_tabs_and_their_order_come_back(self):
        self.play_remembering("open src/one.txt", "open two.txt", "open src/one.txt")
        state = self.play_remembering("state")[0]
        self.assertEqual((state["documents"], state["document"]), (["src/one.txt", "two.txt"], "src/one.txt"))

    def test_place_in_the_file_comes_back(self):
        before = self.play_remembering("open src/one.txt", "wait 5", "key ctrl+end", "key uparrow", "key rightarrow", "wait 5", "state")[0]
        after = self.play_remembering("wait 5", "state")[0]
        self.assertGreater(before["line"], 290)
        self.assertEqual([(state["line"], state["column"]) for state in (after,)], [(before["line"], before["column"])])

    def test_text_that_was_not_saved_comes_back(self):
        self.play_remembering("open two.txt", "wait 5", "type new ", "wait 5")
        self.assertEqual((self.folder / "two.txt").read_text(), "two\n")
        state = self.play_remembering("wait 5", "state", "run file.save", "wait 5")[0]
        self.assertEqual((state["lineText"], state["unsaved"]), ("new two", ["two.txt"]))
        self.assertEqual((self.folder / "two.txt").read_text(), "new two\n")

    def test_text_without_a_file_comes_back_and_an_empty_one_does_not(self):
        self.play_remembering("run file.new", "wait 5", "type new text", "wait 5", "run file.new", "wait 5")
        state, = self.play_remembering("wait 5", "state")
        self.assertEqual((state["documents"], state["unsaved"], state["lineText"]), (["untitled:Untitled-1"], ["untitled:Untitled-1"], "new text"))

    def test_text_that_was_not_saved_comes_back_behind_another_tab(self):
        self.play_remembering("open two.txt", "wait 5", "type new ", "wait 5", "open src/one.txt", "wait 5")
        for _ in range(2):  # also when nobody looked at it in between
            state = self.play_remembering("wait 5", "state")[0]
            self.assertEqual((state["document"], state["unsaved"]), ("src/one.txt", ["two.txt"]))

    def test_text_that_was_not_saved_never_replaces_a_newer_file_without_a_warning(self):
        self.play_remembering("open two.txt", "wait 5", "type new ", "wait 5")
        (self.folder / "two.txt").write_text("from another program\n")
        first, second = self.play_remembering("wait 5", "run file.save", "wait 5", "state", "run file.save", "wait 5", "state")
        self.assertIn("another program changed it", first["log"])
        self.assertEqual((first["unsaved"], second["unsaved"]), (["two.txt"], []))

    def test_text_of_a_file_that_is_gone_comes_back(self):
        self.play_remembering("open two.txt", "wait 5", "type new ", "wait 5")
        (self.folder / "two.txt").unlink()
        state = self.play_remembering("wait 5", "state")[0]
        self.assertEqual((state["documents"], state["lineText"]), (["two.txt"], "new two"))

    def test_saved_file_that_is_gone_does_not_come_back(self):
        self.play_remembering("open two.txt", "open src/one.txt")
        (self.folder / "two.txt").unlink()
        self.assertEqual(self.play_remembering("state")[0]["documents"], ["src/one.txt"])

    def test_blocks_come_back(self):
        self.play_remembering("run side.search", "run panel.problems")
        state = self.play_remembering("state")[0]
        self.assertEqual((state["side"], state["bottom"]), ("search", "problems"))

    def test_terminals_come_back_with_their_lines(self):
        before = self.play_remembering("run panel.terminal", "wait 60", "type echo first-shell", "key enter", r"until \nfirst-shell", "wait 5", "state")[0]
        self.assertEqual(before["shells"], 1)
        # The lines of before, and a new shell that works.
        after = self.play_remembering("wait 60", "run panel.terminal", "run panel.terminal", "wait 5", "type echo second-shell", "key enter", r"until \nsecond-shell", "wait 5", "state")[0]
        self.assertEqual(after["shells"], 1)
        self.assertLess(after["shell"].index("\nfirst-shell"), after["shell"].index("\nsecond-shell"))

    def test_a_broken_session_opens_an_editor_without_tabs(self):
        self.play_remembering("open two.txt")
        session = next((self.store / "sessions").glob("*.json"))
        session.write_text('{"window": 3, "tabs": [', encoding="utf-8")
        self.assertEqual(self.play_remembering("state")[0]["documents"], [])

    def test_a_check_without_a_store_remembers_nothing(self):
        self.play("open two.txt")
        self.assertFalse(self.store.exists())
        self.assertEqual(self.play("state")[0]["documents"], [])

    def test_an_editor_that_is_killed_loses_at_most_a_second(self):
        editor = self.start()
        editor.change_code(path="two.txt", changes=[{"old": "two", "new": "not saved"}], show=True)
        session = wait_until(lambda: next((self.store / "sessions").glob("*.json"), None))

        def is_written():
            try:
                return "not saved" in session.read_text(encoding="utf-8")
            except PermissionError:
                return False  # the editor puts the new file in its place at this moment

        wait_until(is_written, seconds=3, problem="the session was not written in time")
        os.kill(editor.process, signal.SIGTERM)  # on Windows this ends the process at once
        self.assertEqual(self.play_remembering("wait 5", "state")[0]["lineText"], "not saved")

    def test_the_folder_goes_to_the_list_of_recent_ones(self):
        self.play_remembering()
        self.assertEqual(json.loads((self.store / "recent.json").read_text(encoding="utf-8")), [self.folder.as_posix()])


LARGE = "".join(f"line {number} of a text that is too large to be written with the session each second\n" for number in range(1, 40_001))


class LargeTextTest(FolderTest):
    """A text over 1 MB that is not saved has a file of its own beside the session."""

    def setUp(self):
        super().setUp()
        self.write("large.txt", LARGE)
        self.write("two.txt", "two\n")

    def begin(self):
        """An editor that ends at once with kill, as in a crash."""
        editor = self.start()
        self.kill = lambda: (os.kill(editor.process, signal.SIGTERM), wait_until(lambda: editor.process not in nexteditor.processes(), 10, "the editor did not end"))
        return editor

    def change(self, editor, words, path="large.txt"):
        """Puts these words in the place of the first line."""
        editor.change_code(path=path, changes=[{"old": editor.code(path=path, to=1)["text"].rstrip("\n"), "new": words}], show=True)

    def text(self, editor, path="large.txt"):
        return editor.read(path).removesuffix("\n")  # each line that comes has an end, also the last one

    def texts(self):
        return sorted((self.store / "sessions").glob("*.text"))

    def session(self):
        try:
            return json.loads(next((self.store / "sessions").glob("*.json")).read_text(encoding="utf-8"))
        except (StopIteration, PermissionError):
            return {"tabs": []}  # none yet, or the editor puts the new one in its place at this moment

    def named(self):
        """The text in the file that the session names."""
        for tab in self.session()["tabs"]:
            if "unsavedFile" in tab:
                return (self.store / "sessions" / tab["unsavedFile"]).read_text(encoding="utf-8")
        return ""

    def wait_named(self, words):
        wait_until(lambda: self.named().startswith(words + "\n"), 10, f"no file has the text: {words}")

    def test_the_whole_text_comes_back_after_a_crash_and_its_file_goes_away_with_saving(self):
        editor = self.begin()
        self.change(editor, "not saved")
        self.wait_named("not saved")
        self.assertNotIn("too large to be written", next((self.store / "sessions").glob("*.json")).read_text(encoding="utf-8"))
        self.kill()
        expected = LARGE.replace("line 1 of a text that is too large to be written with the session each second", "not saved", 1)
        self.assertEqual((self.folder / "large.txt").read_text(encoding="utf-8"), LARGE)
        editor = self.begin()
        self.assertEqual(self.text(editor), expected)
        self.kill()  # before or after the new window wrote a copy of its own
        editor = self.begin()
        self.assertEqual(self.text(editor), expected)
        editor.save()
        self.assertEqual((self.folder / "large.txt").read_text(encoding="utf-8"), expected)
        wait_until(lambda: not self.texts(), 10, "the file of a text that was saved is still there")

    def test_a_crash_in_the_middle_of_a_copy_leaves_a_whole_text(self):
        for wait in (0, 0.3, 0.35):
            editor = self.begin()
            self.change(editor, f"first {wait}")
            self.wait_named(f"first {wait}")
            self.change(editor, f"second {wait}")
            time.sleep(wait)
            self.kill()
            first, rest = self.text(self.begin()).split("\n", 1)
            self.assertIn(first, (f"first {wait}", f"second {wait}"))
            self.assertEqual(rest, LARGE.split("\n", 1)[1])
            self.kill()

    def test_a_window_that_closes_at_once_loses_nothing(self):
        self.play_remembering("open large.txt", "wait 5", "type new ")
        state = self.play_remembering("wait 5", "state")[0]
        self.assertEqual((state["lineText"].split(" of ")[0], state["unsaved"]), ("new line 1", ["large.txt"]))

    def test_the_file_goes_away_with_its_tab(self):
        editor = self.begin()
        self.change(editor, "not saved")
        self.wait_named("not saved")
        editor.close_document(path="large.txt", discard=True)
        wait_until(lambda: not self.texts(), 10, "the file of a text that was closed is still there")

    def test_a_write_that_is_refused_leaves_the_older_copy_and_says_so(self):
        editor = self.begin()
        self.change(editor, "older")
        self.wait_named("older")
        start, number = self.texts()[0].stem.rsplit("-", 1)
        for i in range(int(number) + 1, int(number) + 40):
            (self.store / "sessions" / f"{start}-{i}.text").mkdir()  # no file can take this name
        self.change(editor, "newer")
        self.change(editor, "small", path="two.txt")
        wait_until(lambda: "A text that is not saved was not written" in str(editor.log(limit=500)), 20, "nobody says it")
        wait_until(lambda: any(tab.get("unsaved") == "small\n" for tab in self.session()["tabs"]), 10, "the other text was not written")
        self.wait_named("older")
        self.kill()
        editor = self.begin()
        self.assertEqual((self.text(editor).split("\n", 1)[0], self.text(editor, "two.txt")), ("older", "small\n"))

    def test_a_file_that_no_session_names_stays_for_some_days(self):
        self.play_remembering()
        start = next((self.store / "sessions").glob("*.json")).stem
        fresh, old = (self.store / "sessions" / f"{start}.1-{birth}-1.text" for birth in ("8", "9"))
        for each in (fresh, old):
            each.write_text("the only copy", encoding="utf-8")
        os.utime(old, (time.time() - 15 * 24 * 3600,) * 2)
        self.play_remembering()
        self.assertEqual(self.texts(), [fresh])


if __name__ == "__main__":
    unittest.main()
