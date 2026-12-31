"""Checks the window around the text: tabs, explorer, search, source control, palette, settings, panels and what is left when
the editor breaks.

Build first (zig build), then: python -m unittest test_workbench.py
Items are found by the name that a person reads on them; the step "names" prints all of them.
"""
import ctypes
from ctypes import wintypes
import itertools
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import time
import unittest
import zlib

from editor import PROGRAM, ROOT, FolderTest, command, on_windows, play, wait_until

# The repositories of these tests know nothing of the person.
os.environ.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
BIN = "Move to Recycle Bin" if os.name == "nt" else "Move to Trash"


def names(state, panel):
    """What a person reads in a part of the window."""
    return [name for where, name, _, _ in state["names"] if where == panel and not name.startswith("##")]


def place(state, name):
    return next((x, y) for where, item, x, y in state["names"] if f"{where}/{item}" == name)


def pixels(file, count):
    """The first rows of a PNG of 8 bits, as bytes."""
    data, at, packed = file.read_bytes(), 8, b""
    while at < len(data):
        size, kind = struct.unpack(">I4s", data[at:at + 8])
        if kind == b"IHDR":
            width, _, _, color = struct.unpack(">IIBB", data[at + 8:at + 18])
        if kind == b"IDAT":
            packed += data[at + 8:at + 8 + size]
        at += 12 + size
    step = {2: 3, 6: 4}[color]
    raw, rows, above = zlib.decompress(packed), [], bytearray(width * step)
    for start in range(0, count * (width * step + 1), width * step + 1):
        how, row = raw[start], bytearray(raw[start + 1:start + 1 + width * step])
        for i in range(len(row) if how else 0):
            left, up, corner = row[i - step] if i >= step else 0, above[i], above[i - step] if i >= step else 0
            near = min((left, up, corner), key=lambda each: abs(left + up - corner - each))
            row[i] = (row[i] + (0, left, up, (left + up) // 2, near)[how]) & 255
        rows.append(bytes(row))
        above = row
    return step, rows


class TabTest(FolderTest):
    OPEN = "open a.txt", "open b.txt", "open c.txt"

    def setUp(self):
        super().setUp()
        for name in ("a.txt", "b.txt", "c.txt"):
            self.write(name, name[0] + "\n")

    def test_new_tab_goes_beside_the_active_one(self):
        state = self.play("open a.txt", "open b.txt", 'click "center/a.txt"', "open c.txt", "open b.txt", "state")[0]
        self.assertEqual((state["documents"], state["document"]), (["a.txt", "c.txt", "b.txt"], "b.txt"))

    def test_closed_tabs_open_again_the_last_one_first(self):
        closed, first, second = self.play(*self.OPEN, "run file.close", 'click "center/Close a.txt"', "state", "key ctrl+shift+t", "state", "key ctrl+shift+t", "state")
        self.assertEqual((closed["documents"], closed["document"]), (["b.txt"], "b.txt"))
        self.assertEqual((first["document"], second["document"]), ("a.txt", "c.txt"))

    def test_closed_file_that_is_gone_is_left_out(self):
        self.write("d.txt", "d\n")
        ed = self.start(remembers=False)
        for name in ("a.txt", "d.txt"):
            ed.open(path=name)
            ed.close_document(path=name)
        (self.folder / "d.txt").unlink()
        self.assertEqual(ed.command("file.reopen")["document"], "a.txt")

    def test_middle_button_closes(self):
        self.assertEqual(self.play(*self.OPEN, 'drag-middle "center/b.txt" "center/b.txt"', "state")[0]["documents"], ["a.txt", "c.txt"])

    def test_close_others_keeps_what_is_not_saved(self):
        state = self.play("open a.txt", "wait 5", "type x", "open b.txt", "open c.txt", 'right "center/c.txt"', 'click "Close Others"', "state")[0]
        self.assertEqual((state["documents"], state["unsaved"], state["asks"]), (["a.txt", "c.txt"], ["a.txt"], False))

    def test_dragged_tab_changes_place_and_stays_active(self):
        state = self.play(*self.OPEN, 'drag "center/a.txt" "center/c.txt"', "wait 5", 'click "center/a.txt"', "state")[0]
        self.assertEqual((state["documents"][0], state["document"]), ("b.txt", "a.txt"))
        self.assertEqual(sorted(state["documents"]), ["a.txt", "b.txt", "c.txt"])

    def test_keys_go_around_the_tabs(self):
        states = self.play(*self.OPEN, "key ctrl+tab", "state", "key ctrl+shift+tab", "state", "key ctrl+shift+tab", "state")
        self.assertEqual([state["document"] for state in states], ["a.txt", "c.txt", "b.txt"])

    def test_active_tab_is_brought_into_sight(self):
        many = [f"a-file-with-a-long-name-{number}.txt" for number in range(20)]
        for name in many:
            self.write(name, "")
        first, last = self.play(*(f"open {name}" for name in many), "wait 5", "names", f"open {many[0]}", "wait 5", "names")
        self.assertIn(many[-1], names(first, "center"))
        self.assertNotIn(many[0], names(first, "center"))
        self.assertIn(many[0], names(last, "center"))

    def test_text_as_it_was_saved_is_not_dirty(self):
        states = self.play("open a.txt", "wait 5", "type x", "state", "key ctrl+z", "state", "key ctrl+y", "key ctrl+s", "wait 5", "state")
        self.assertEqual([(state["dirty"], state["unsaved"]) for state in states], [(True, ["a.txt"]), (False, []), (False, [])])
        self.assertEqual((self.folder / "a.txt").read_text(encoding="utf-8"), "xa\n")


class UnsavedTest(FolderTest):
    WRITE = "open a.txt", "wait 5", "type x"

    def setUp(self):
        super().setUp()
        self.file = self.write("a.txt", "a\n")

    def ask(self, answer, *steps):
        """Closes the tab, and what the editor and the file have after the answer."""
        asked, after = self.play(*self.WRITE, *steps, "key ctrl+w", "wait 5", "state", answer, "wait 5", "state")
        self.assertEqual((asked["asks"], asked["documents"], after["asks"]), (True, ["a.txt"], False))
        return after["documents"], self.file.read_text(encoding="utf-8")

    def test_save_writes_and_closes(self):
        self.assertEqual(self.ask('click "Save"'), ([], "xa\n"))

    def test_do_not_save_closes_and_keeps_the_file(self):
        self.assertEqual(self.ask('click "Don\'t Save"'), ([], "a\n"))

    def test_cancel_and_escape_keep_the_tab(self):
        for answer in ('click "Cancel"', "key escape"):
            with self.subTest(answer=answer):
                self.assertEqual(self.ask(answer), (["a.txt"], "a\n"))

    def test_shortcuts_wait_for_the_answer(self):
        state = self.play(*self.WRITE, "key ctrl+w", "wait 5", "key ctrl+b", "key ctrl+s", "state")[0]
        self.assertEqual((state["asks"], state["side"], self.file.read_text(encoding="utf-8")), (True, "files", "a\n"))

    def test_editor_without_a_place_for_the_session_asks_before_it_closes(self):
        kept, = self.play(*self.WRITE, "run file.exit", "wait 5", 'click "Cancel"', "state", "run file.exit", "wait 5", 'click "Don\'t Save"', "wait 30", "state")
        self.assertEqual((kept["asks"], kept["unsaved"]), (False, ["a.txt"]))

    def test_new_files_have_the_lowest_free_number(self):
        two, one = self.play("key ctrl+n", "wait 5", "key ctrl+n", "wait 5", "state", "key ctrl+w", "wait 5", "state", "key ctrl+n", "wait 5")
        self.assertEqual((two["documents"], two["unsaved"], one["documents"]), (["untitled:Untitled-1", "untitled:Untitled-2"], [], ["untitled:Untitled-1"]))
        self.assertEqual([file.name for file in self.folder.iterdir()], ["a.txt"])

    def test_new_file_goes_where_the_person_says(self):
        before, after = self.play("key ctrl+n", "wait 5", "type new", "wait 5", "state", "key ctrl+s", 'until "unsaved":[]', "state", "type er ", "wait 5", "key ctrl+s", 'until "unsaved":[]')
        self.assertEqual((before["unsaved"], after["documents"]), (["untitled:Untitled-1"], ["Untitled-1.txt"]))
        self.assertIn("new", (self.folder / "Untitled-1.txt").read_text(encoding="utf-8"))
        self.assertIn("er ", (self.folder / "Untitled-1.txt").read_text(encoding="utf-8"), "the second Save writes too, without a warning")
        self.assertEqual({file.name for file in self.folder.iterdir()}, {"a.txt", "Untitled-1.txt"})

    def test_save_as_keeps_the_old_file_and_its_ends_of_line(self):
        self.file.write_bytes(b"a\r\nb\r\n")
        state, = self.play(*self.WRITE, "place c.txt", "key ctrl+shift+s", 'until "unsaved":[]', "state")
        self.assertEqual(state["documents"], ["c.txt"])
        self.assertEqual((self.file.read_bytes(), (self.folder / "c.txt").read_bytes()), (b"a\r\nb\r\n", b"xa\r\nb\r\n"))

    def test_save_as_refuses_a_file_of_another_tab_and_cancel_changes_nothing(self):
        other = self.write("b.txt", "b\n")
        for answer in ("place b.txt", "place"):
            with self.subTest(answer=answer):
                state, = self.play("open b.txt", *self.WRITE, answer, "key ctrl+shift+s", "wait 30", "state")
                self.assertEqual((sorted(state["documents"]), state["unsaved"]), (["a.txt", "b.txt"], ["a.txt"]))
                self.assertEqual((self.file.read_text(encoding="utf-8"), other.read_text(encoding="utf-8")), ("a\n", "b\n"))

    def test_question_waits_for_the_place_of_a_new_file(self):
        closed, = self.play("key ctrl+n", "wait 5", "type new", "key ctrl+w", "wait 5", 'click "Save"', 'until "asks":false', "wait 5", "state")
        self.assertEqual((closed["documents"], (self.folder / "Untitled-1.txt").read_text(encoding="utf-8")), ([], "new"))
        kept, = self.play("key ctrl+n", "wait 5", "type more", "key ctrl+w", "wait 5", "place", 'click "Save"', 'until "asks":false', "wait 5", "state")
        self.assertEqual(kept["unsaved"], ["untitled:Untitled-1"])

    def test_save_all_saves_every_tab(self):
        other = self.write("b.txt", "b\n")
        state = self.play(*self.WRITE, "open b.txt", "wait 5", "type y", "key ctrl+alt+s", "wait 5", "state")[0]
        self.assertEqual((state["unsaved"], self.file.read_text(encoding="utf-8"), other.read_text(encoding="utf-8")), ([], "xa\n", "yb\n"))


class ExplorerTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.write("src/main.txt", "main\n")
        self.write("notes.txt", "notes\n")

    def tree(self):
        return sorted(file.relative_to(self.folder).as_posix() for file in self.folder.rglob("*"))

    def test_folder_opens_closes_and_stays_as_the_person_left_it(self):
        states = self.play("see side/src", 'click "side/src"', "see side/main.txt", 'click "side/main.txt"', "wait 5", 'click "side/src"', "wait 5", "names", "open notes.txt", "wait 5", "open src/main.txt", "wait 5", "names")
        self.assertNotIn("main.txt", names(states[0], "side"), "the folder of the open file does not close")
        self.assertIn("main.txt", names(states[1], "side"), "the tree did not go to the file that came to the front")

    def test_new_file_is_made_with_its_folders_and_opens_empty(self):
        state = self.play("see side/src", 'click "side/New File..."', "type deep/er/x.txt", "key enter", "see side/x.txt", "wait 5", "state")[0]
        self.assertEqual((state["document"], state["dirty"], state["lines"]), ("deep/er/x.txt", False, 1), "the key that ended the name went to the text too")
        self.assertEqual((self.folder / "deep/er/x.txt").read_bytes(), b"")

    def test_new_file_and_folder_go_to_the_chosen_folder(self):
        self.play("open notes.txt", "wait 5", "see side/src", 'click "side/src"', 'click "side/New File..."', "type a.txt", "key enter", "see side/a.txt",
                  'right "side/src"', 'click "New Folder...:2"', "wait 3", "type inner", "key enter", "see side/inner")
        self.assertEqual(self.tree(), ["notes.txt", "src", "src/a.txt", "src/inner", "src/main.txt"])

    def test_escape_gives_up_the_name(self):
        self.play("see side/src", 'click "side/New File..."', "type a.txt", "key escape", 'click "side/src"', "key f2", "wait 3", "type other", "key escape", "wait 5")
        self.assertEqual(self.tree(), ["notes.txt", "src", "src/main.txt"])

    def test_name_that_exists_is_refused(self):
        made, renamed = self.play("see side/src", 'click "side/New File..."', "type notes.txt", "key enter", "wait 5", "state",
                                  'right "side/notes.txt"', 'click "Rename..."', "wait 3", "type src", "key enter", "wait 5", "state")
        self.assertEqual((made["log"], renamed["log"]), ("notes.txt already exists", "src already exists"))
        self.assertEqual((self.folder / "notes.txt").read_text(encoding="utf-8"), "notes\n")

    def test_renamed_folder_takes_its_tabs_and_what_was_not_saved(self):
        state = self.play("open src/main.txt", "wait 5", "type new ", "open notes.txt", "wait 5", 'click "side/src"', "key f2", "wait 3", "type code", "key enter", "see side/code", "wait 5",
                          'click "center/main.txt"', "wait 5", "state", "key ctrl+s", "wait 5")[0]
        self.assertEqual((state["documents"], state["unsaved"], state["lineText"], state["column"]), (["code/main.txt", "notes.txt"], ["code/main.txt"], "new main", 5))
        self.assertEqual(self.tree(), ["code", "code/main.txt", "notes.txt"])
        self.assertEqual((self.folder / "code/main.txt").read_text(encoding="utf-8"), "new main\n")

    def test_only_the_case_of_a_name_can_change(self):
        self.play("see side/src", 'right "side/notes.txt"', 'click "Rename..."', "wait 3", "type NOTES.txt", "key enter", "see side/NOTES.txt")
        self.assertIn("NOTES.txt", self.tree())

    def test_delete_asks_first_and_closes_the_tab(self):
        kept, deleted = self.play("open src/main.txt", "open notes.txt", "wait 5", 'right "side/src"', 'click "Delete"', "wait 5", 'click "Delete?/Cancel"', "wait 5", "state",
                                  'click "side/src"', "key delete", "wait 5", f'click "{BIN}"', "wait 10", "state")
        self.assertEqual((kept["documents"], deleted["documents"]), (["src/main.txt", "notes.txt"], ["notes.txt"]))
        self.assertEqual(self.tree(), ["notes.txt"])

    def test_tree_follows_the_disk(self):
        ed = self.start(remembers=False)

        def files():
            return {each[0] for each in ed.window()["panels"]["side"]}

        wait_until(lambda: {"src", "notes.txt"} <= files())
        self.write("made outside.txt", "")
        (self.folder / "notes.txt").unlink()
        wait_until(lambda: "made outside.txt" in files() and "notes.txt" not in files(), 10)


# The explorer has done all that it was asked to do with files.
FILES_DONE = 'until "fileWork":false'


class ExplorerFilesTest(FolderTest):
    """Copy, cut, paste, duplicate and drag in the tree. A hidden editor has a clipboard of its own."""
    def setUp(self):
        super().setUp()
        self.write("src/main.txt", "main\n")
        self.write("notes.txt", "notes\n")

    def tree(self):
        return {file.relative_to(self.folder).as_posix(): file.read_text(encoding="utf-8") for file in self.folder.rglob("*") if file.is_file()}

    def test_file_that_a_click_opened_is_copied_and_pasted_by_keys(self):
        state = self.play("see side/src", 'click "side/notes.txt"', "wait 5", "key ctrl+c", 'click "side/src"', "wait 5", "key ctrl+v", FILES_DONE, "see side/notes.txt:2", "names", "state")
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n", "src/notes.txt": "notes\n"})
        self.assertEqual((state[1]["document"], state[1]["dirty"]), ("notes.txt", False), "the keys went to the text")
        self.assertEqual(names(state[0], "side").count("notes.txt"), 2)

    def test_reveal_shows_the_folder_of_a_file_and_a_folder_itself(self):
        """A hidden editor opens no window of Windows, and writes down which folder it would show."""
        reveal = 'click "Reveal in File Explorer"' if os.name == "nt" else 'click "Open in File Manager"'
        self.play_remembering('right "side/notes.txt"', reveal, "wait 5", 'right "side/src"', reveal, "wait 5")
        logs = "".join(file.read_text(encoding="utf-8") for file in (self.store / "reports/logs").glob("editor_*.log"))
        shown = [Path(line.split("Would show ")[1]) for line in logs.splitlines() if "Would show " in line]
        self.assertEqual(shown, [self.folder, self.folder / "src"])

    def test_double_click_goes_on_to_write_in_the_file(self):
        state = self.play("see side/notes.txt", 'double "side/notes.txt"', "wait 10", "type new ", "wait 5", "state")[0]
        self.assertEqual((state["document"], state["lineText"]), ("notes.txt", "new notes"))

    def test_cut_moves_the_file_with_its_tab_and_what_was_not_saved_and_only_once(self):
        state = self.play("open notes.txt", "wait 5", "type new ", 'right "side/notes.txt"', 'click "Cut"', "wait 5", 'right "side/src"', 'click "Paste"', FILES_DONE, "state",
                          'right "side/src"', 'click "Paste"', FILES_DONE, "key ctrl+s", "wait 5")[0]
        self.assertEqual((state["documents"], state["unsaved"], state["lineText"]), (["src/notes.txt"], ["src/notes.txt"], "new notes"))
        self.assertEqual(self.tree(), {"src/main.txt": "main\n", "src/notes.txt": "new notes\n"})

    def test_folder_moves_with_all_that_is_inside_and_its_tabs(self):
        self.write("deep/er/x.txt", "x\n")
        state = self.play("open deep/er/x.txt", "wait 5", "type new ", "see side/src", 'right "side/deep"', 'click "Cut"', "wait 5", 'right "side/src"', 'click "Paste"', FILES_DONE, "state")[0]
        self.assertEqual((state["documents"], state["unsaved"]), (["src/deep/er/x.txt"], ["src/deep/er/x.txt"]))
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n", "src/deep/er/x.txt": "x\n"})

    def test_copy_beside_itself_and_duplicate_take_a_free_name(self):
        self.play("see side/src", 'right "side/notes.txt"', 'click "Duplicate"', "see side/notes copy.txt", 'right "side/notes.txt"', 'click "Copy"', "wait 5", 'right "side/notes.txt"', 'click "Paste"', "see side/notes copy 2.txt",
                  'right "side/src"', 'click "Duplicate"', FILES_DONE)
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "notes copy.txt": "notes\n", "notes copy 2.txt": "notes\n", "src/main.txt": "main\n", "src copy/main.txt": "main\n"})

    def paste_over(self, *steps, how="Copy"):
        self.write("src/notes.txt", "old\n")
        return self.play("see side/src", 'right "side/notes.txt"', f'click "{how}"', "wait 5", 'right "side/src"', 'click "Paste"', "see The name exists already/Cancel", "names", *steps, FILES_DONE, "state")

    def test_name_that_exists_is_asked_about(self):
        asked, _ = self.paste_over('click "The name exists already/Cancel"')
        self.assertIn("Replace", names(asked, "The name exists already"))
        self.assertEqual(self.tree()["src/notes.txt"], "old\n")

    def test_both_files_can_stay(self):
        self.paste_over('click "Keep Both"', how="Cut")
        self.assertEqual(self.tree(), {"src/main.txt": "main\n", "src/notes.txt": "old\n", "src/notes copy.txt": "notes\n"})

    def test_file_is_replaced_when_the_person_says_so(self):
        self.paste_over('click "Replace"')
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n", "src/notes.txt": "notes\n"})
        self.paste_over('click "Replace"', how="Cut")
        self.assertEqual(self.tree(), {"src/main.txt": "main\n", "src/notes.txt": "notes\n"})

    def test_file_with_changes_that_are_not_saved_is_not_replaced(self):
        self.write("src/notes.txt", "old\n")
        state = self.play("open src/notes.txt", "wait 5", "type mine ", "see side/notes.txt:2", 'right "side/notes.txt:2"', 'click "Cut"', "wait 5", 'right "side/src"', 'click "Paste"', "see Replace", 'click "Replace"', FILES_DONE, "state")[0]
        self.assertEqual(state["log"], "notes.txt was not moved: src/notes.txt has changes that are not saved")
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n", "src/notes.txt": "old\n"})
        self.assertEqual(state["unsaved"], ["src/notes.txt"])

    def test_folder_does_not_go_into_itself(self):
        self.write("src/in/x.txt", "x\n")
        state = self.play("see side/src", 'right "side/src"', 'click "Copy"', "wait 5", 'click "side/src"', "see side/in", 'right "side/in"', 'click "Paste"', FILES_DONE, "state")[0]
        self.assertEqual(state["log"], "src was not copied: a folder cannot go into itself")

    def test_files_of_the_explorer_of_windows_are_pasted(self):
        outside = self.place / "outside"
        outside.mkdir()
        (outside / "photo.txt").write_text("photo\n", encoding="utf-8")
        self.play("see side/src", f"copied {outside / 'photo.txt'}", 'click "side/src"', "wait 5", "key ctrl+v", FILES_DONE)
        self.assertEqual(self.tree()["src/photo.txt"], "photo\n")
        self.assertTrue((outside / "photo.txt").exists())

    def test_drag_asks_and_moves_and_with_ctrl_copies(self):
        kept, moved = self.play("see side/src", 'drag "side/notes.txt" "side/src"', "see Move?/Cancel", 'click "Move?/Cancel"', FILES_DONE, "state", 'click "side/src"', "see side/main.txt", 'drag "side/main.txt" "side/notes.txt"',
                                "see Move?/Move", 'click "Move?/Move"', FILES_DONE, "state", "hold ctrl", 'drag "side/notes.txt" "side/src"', "release ctrl", FILES_DONE)
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "main.txt": "main\n", "src/notes.txt": "notes\n"})

    @unittest.skipIf(os.name == "nt", "a name is always Unicode on Windows")
    def test_file_with_a_name_that_is_not_utf8_is_pasted(self):
        file = self.place / os.fsdecode(b"relat\xf3rio.txt")
        file.write_text("old\n", encoding="utf-8")
        self.play("see side/src", f"copied {file}", 'click "side/src"', "wait 5", "key ctrl+v", FILES_DONE)
        self.assertEqual(self.tree()[f"src/{file.name}"], "old\n")

    @unittest.skipIf(os.name == "nt" or not hasattr(os, "geteuid") or os.geteuid() == 0, "Windows has no folders of this kind, and root may do everything")
    def test_copy_that_failed_leaves_nothing_of_folders_that_cannot_be_written(self):
        outside = self.place / "outside"
        for number in range(8):
            self.addCleanup((outside / f"{number}").chmod, 0o755)
            (outside / f"{number}").mkdir(parents=True)
            (outside / f"{number}/x.txt").write_text("x\n", encoding="utf-8")
            (outside / f"{number}").chmod(0o555)
            (outside / f"closed {number}.txt").touch(0o000)
        state = self.play("see side/src", f"copied {outside}", 'click "side/src"', "wait 5", "key ctrl+v", FILES_DONE, "state")[0]
        self.assertIn("outside was not copied", state["log"])
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n"})
        self.assertEqual([each.name for each in (self.folder / "src").iterdir()], ["main.txt"])

    def test_paste_waits_for_a_program_that_holds_the_clipboard(self):
        self.play("see side/src", 'right "side/notes.txt"', 'click "Cut"', FILES_DONE, "hold-clipboard 300", 'right "side/src"', 'click "Paste"', FILES_DONE)
        self.assertEqual(self.tree(), {"src/main.txt": "main\n", "src/notes.txt": "notes\n"})

    def test_paste_that_cannot_wait_longer_says_so_and_moves_nothing(self):
        state = self.play("see side/src", 'right "side/notes.txt"', 'click "Cut"', FILES_DONE, "hold-clipboard 600000", 'right "side/src"', 'click "Paste"', FILES_DONE, "state")[0]
        self.assertEqual(state["log"], "Not pasted: another program holds the clipboard. Try it again")
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n"})

    def test_copy_that_failed_does_not_paste_what_was_there_before(self):
        # The paste has to come while the copy still waits, which is 3 seconds: by keys, because menus took longer on a busy computer.
        state = self.play("see side/src", 'right "side/notes.txt"', 'click "Cut"', FILES_DONE, 'click "side/src"', "see side/main.txt", 'click "side/main.txt"', "wait 5", "hold-clipboard 600000", "key ctrl+c", "key ctrl+v",
                  FILES_DONE, "state")[0]
        self.assertEqual(state["log"], "Not copied: another program holds the clipboard. Try it again")
        self.assertEqual(self.tree(), {"notes.txt": "notes\n", "src/main.txt": "main\n"})

    def test_large_folder_goes_to_its_last_file(self):
        for number in range(8000):
            (self.folder / f"many {number:05}.txt").touch()
        ed = self.start(remembers=False)
        start = time.monotonic()
        ed.open(path="many 07999.txt")
        ed.window_input(steps=["until side/many 07999.txt"])
        self.assertLess(time.monotonic() - start, 10)
        self.assertLess(len(ed.window()["panels"]["side"]), 200, "rows out of sight are drawn")


class SearchTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.write("src/main.txt", "alpha\n\n    Alpha beta\nalphabet\n")
        self.write("notes.txt", "one a.c\ntwo abc\n")

    def search(self, text, *steps, found):
        return self.play("key ctrl+shift+f", "wait 5", *steps, f"type {text}", f"see side/{found}", "names")[0]

    def test_results_are_grouped_by_file_and_open_their_line(self):
        found, opened = self.play("key ctrl+shift+f", "wait 5", "type alpha", "see side/3 results in 1 files", "names", 'click "side/Alpha beta"', "wait 5", "state")
        self.assertEqual(names(found, "side")[-4:], ["src/main.txt", "alpha", "Alpha beta", "alphabet"])
        self.assertEqual((opened["document"], opened["line"]), ("src/main.txt", 3))

    def test_case_word_and_regular_expression(self):
        self.search("alpha", 'click "side/Match Case"', 'click "side/##search"', found="2 results in 1 files")
        self.search("alpha", 'click "side/Match Whole Word"', 'click "side/##search"', found="2 results in 1 files")
        self.search("a.c", found="1 results in 1 files")
        regex = 'click "side/Use Regular Expression"', 'click "side/##search"'
        self.search("a.c$", *regex, found="2 results in 1 files")
        self.search("a(", *regex, found="This is not a valid regular expression")
        self.search("nothing like it", found="No results found")

    def test_folder_without_files_has_no_results(self):
        (self.folder / "src/main.txt").unlink(), (self.folder / "notes.txt").unlink()
        self.search("alpha", found="No results found")

    def test_match_far_in_a_long_line_is_in_sight(self):
        self.write("long.txt", "word " * 60 + "needle and more\n" + "x" * 300 + "needle\n" + "é" * 100 + "needle\n    near needle\n")
        found = names(self.search("needle", found="4 results in 1 files"), "side")[-4:]
        self.assertEqual(found[0], "… word word word word word needle and more")
        self.assertEqual((found[1], found[2], found[3]), ("…" + "x" * 26 + "needle", "…" + "é" * 13 + "needle", "near needle"))

    def test_results_follow_the_files(self):
        ed = self.start(remembers=False)
        ed.window_input(steps=["key ctrl+shift+f", "wait 5", "type fresh", "until side/No results found"])
        ed.change_code(path="new.txt", text="fresh\n")
        ed.window_input(steps=["until side/1 results in 1 files"])

    def test_every_place_of_a_line_is_a_result(self):
        found = self.search("a", 'click "side/Match Case"', 'click "side/##search"', found="8 results in 2 files")
        self.assertEqual(names(found, "side")[-8:], ["two abc", "src/main.txt", *["alpha"] * 2, *["Alpha beta"] * 2, *["alphabet"] * 2])

    def test_what_git_ignores_is_left_out(self):
        self.write(".gitignore", "built/\n*.log\n")
        self.write("built/out.txt", "needle\n"), self.write("run.log", "needle\n"), self.write("src/kept.txt", "needle\n")
        self.search("needle", found="3 results in 3 files")  # without git the folder has no rules
        subprocess.run(["git", "init", "--quiet"], cwd=self.folder, capture_output=True, check=True)
        found = self.search("needle", found="1 results in 1 files")
        self.assertEqual(names(found, "side")[-2:], ["src/kept.txt", "needle"])

    def test_text_that_is_not_saved_is_searched_as_it_is_on_the_screen(self):
        self.play("open notes.txt", "type fresh", "key ctrl+shift+f", "wait 5", "type fresh", "see side/1 results in 1 files", 'click "center/notes.txt"', "run edit.undo", "see side/No results found")


class FindInFileTest(FolderTest):
    """The box of Find over the text of a file."""

    def setUp(self):
        super().setUp()
        self.write("a.txt", "Cat cat\nconcat cat_1\ncat\n")

    def find(self, *steps):
        return self.play("open a.txt", "wait 5", "key ctrl+f", "wait 5", "type cat", "see center/1 of 5", *steps)

    def test_options_by_keys_and_by_clicks(self):
        self.find("key alt+c", "see center/1 of 4", "key alt+w", "see center/1 of 2", "key alt+w", "key alt+c", "see center/2 of 5",
                  'click "center/Match Case"', "see center/1 of 4", 'click "center/Match Whole Word"', "see center/1 of 2",
                  'click "center/Use Regular Expression"', "wait 3", "type [", "see center/This is not a valid regular expression", "key backspace", "wait 3", "type $", "see center/1 of 2")

    def test_box_hides_no_line(self):
        self.write("long.txt", "needle\n" + "line\n" * 500)
        steps = "state", "key ctrl+h", "wait 5", "state", "key escape", "wait 5", "state"
        before, opened, closed, low, stays, back = (state["textTop"] for state in self.play("open long.txt", "wait 5", *steps, "key ctrl+end", "wait 5", "key ctrl+g", "wait 5", "type 200", "key enter", "wait 5", *steps))
        self.assertEqual((before, closed), ([0, 0], [0, 0]))
        self.assertEqual(opened[1], 0)
        self.assertGreater(opened[0], 40)
        # In the middle of the file the lines stay where they were on the screen: the text begins lower, and as many lines later.
        self.assertGreater(stays[1], low[1])
        self.assertEqual(back, low)

    def test_next_and_previous_go_around(self):
        states = self.find("key enter", "wait 5", "state", "key shift+enter", "key shift+enter", "wait 5", "state", "key enter", "wait 5", "state")
        self.assertEqual([(state["line"], state["column"]) for state in states], [(1, 8), (3, 4), (1, 4)])

    def test_in_selection(self):
        selected = "open a.txt", "wait 5", "key shift+downarrow", "key ctrl+h", "wait 5", "key alt+l", "wait 3", "type cat", "see center/1 of 2"
        state, closed = self.play(*selected, "key tab", "wait 3", "type dog", 'click "center/Replace All"', "see center/No results", 'click "center/Find in Selection"', "see center/1 of 3", "state",
                                  *["key escape", "wait 5"], "key ctrl+home", "wait 3", "state")
        self.assertEqual((state["line"], closed["lineText"]), (2, "dog dog"))

    def test_replace_goes_to_the_next_match_and_undo_takes_one_step(self):
        steps = "key ctrl+h", "wait 5", "key tab", "wait 3", "type <$&>", 'click "center/Use Regular Expression"', "wait 3", 'click "center/Replace"', "wait 5", "state"
        one, every, undone = self.find(*steps, 'click "center/Replace All"', "wait 5", "key escape", "key ctrl+home", "wait 3", "state", "run edit.undo", "wait 3", "state")
        self.assertEqual((one["lineText"], one["column"]), ("<Cat> cat", 10))
        self.assertEqual((every["lineText"], undone["lineText"]), ("<<Cat>> <cat>", "<Cat> cat"))

    def test_large_file_is_searched_beside_the_window(self):
        self.write("a.txt", "one two three\n" * 200_000 + "needle\n")
        state = self.play("open a.txt", "wait 5", "key ctrl+f", "wait 5", "type needle", "see center/1 of 1", "wait 5", "state")[0]
        self.assertEqual((state["line"], state["column"]), (200_001, 7))

    def test_box_in_a_narrow_split_keeps_its_buttons_apart(self):
        """Each split has half of the room: first all is in the line of the field, then under it, then in two lines under it."""
        files = [self.write(f"{letter}.txt", "cat\n").name for letter in "bcd"]
        box = "wait 5", "key ctrl+h", "wait 5", "names"
        shown = self.play("open a.txt", *box, *[step for name in files for step in ("key ctrl+\\", "wait 5", f"open {name}", *box)], extra=["--size", "1300x800"])
        wanted = ["Toggle Replace", "Match Case", "Match Whole Word", "Use Regular Expression", "Previous Match", "Next Match", "Find in Selection", "Close", "Replace", "Replace All"]
        heights = []
        for state in shown:
            panel = next(where for where, name, *_ in reversed(state["names"]) if name == "Find in Selection")
            places = {name: place(state, f"{panel}/{name}") for name in wanted}
            heights.append(len({y for _, y in places.values()}))
            near = [(one, other) for one, other in itertools.combinations(wanted, 2) if all(abs(a - b) < 22 for a, b in zip(places[one], places[other], strict=True))]
            self.assertEqual(near, [], "buttons lie over each other")
        self.assertEqual(heights, [2, 2, 3, 4], "lines, with the one of the new text")

    def test_box_has_its_own_back_beside_the_button_that_runs(self):
        self.write("a.py", "one = 1\n")
        picture = self.folder / "box.png"
        shown = self.play("open a.py", "wait 5", "key ctrl+f", "wait 5", "names", f"shot {picture.as_posix()}", "wait 5")[0]
        x, y = (int(each) for each in place(shown, "center/Toggle Replace"))
        step, rows = pixels(picture, y + 15)
        self.assertEqual(tuple(rows[y + 14][x * step:x * step + 3]), (32, 33, 34))


class LineCommandTest(FolderTest):
    """The commands for lines, by their id, in the palette and by their keys."""
    TEXT = "b\na\nc\n"
    CHANGES = {"copy-line-up": "b\na\na\nc\n", "copy-line-down": "b\na\na\nc\n", "move-line-up": "a\nb\nc\n", "move-line-down": "b\nc\na\n", "comment": "b\n# a\nc\n",
               "join-lines": "b\na c\n", "sort-ascending": "a\nb\nc\n", "sort-descending": "c\nb\na\n"}

    def changes(self, how):
        """What each step of `how` makes of a file of its own, with the cursor in the second line."""
        files = {name: self.write(f"{name}.py", self.TEXT) for name in how}
        states = self.play(*[step for name, change in how.items() for step in (f"open {name}.py", "wait 5", "key downarrow", *change, "wait 5", "state", "key ctrl+s", "wait 5")])
        return {name: file.read_text() for name, file in files.items()}, [state["line"] for state in states]

    def test_each_one_by_its_id(self):
        texts, lines = self.changes({name: [f"run edit.{name}"] for name in self.CHANGES})
        self.assertEqual(texts, self.CHANGES)
        self.assertEqual(lines[:4], [2, 3, 1, 3])

    def test_each_one_by_its_keys(self):
        keys = {"copy-line-up": "alt+shift+uparrow", "copy-line-down": "alt+shift+downarrow", "move-line-up": "alt+uparrow", "move-line-down": "alt+downarrow", "comment": "ctrl+/"}
        texts, lines = self.changes({name: [f"key {each}"] for name, each in keys.items()})
        self.assertEqual(texts, {name: self.CHANGES[name] for name in keys})
        self.assertEqual(lines[:4], [2, 3, 1, 3])

    def test_join_and_sort_in_the_palette(self):
        titles = {"join-lines": "join lines", "sort-ascending": "sort lines asc", "sort-descending": "sort lines desc"}
        texts, _ = self.changes({name: ["key ctrl+shift+p", "wait 5", f"type {title}", "wait 5", "key enter"] for name, title in titles.items()})
        self.assertEqual(texts, {name: self.CHANGES[name] for name in titles})

    def test_keys_change_nothing_while_something_else_has_the_keyboard(self):
        self.write("a.py", self.TEXT)
        keys = "key alt+downarrow", "key alt+shift+downarrow", "key ctrl+/", "wait 5", "state"
        states = self.play("open a.py", "wait 5", "key ctrl+f", "wait 5", *keys, "key escape", "key ctrl+shift+f", "wait 5", *keys, 'click "side/##search"', *keys, "run agent.focus", "wait 10", *keys, 'click "center/a.py"', "wait 5", *keys)
        self.assertEqual([state["unsaved"] for state in states], [[], [], [], [], ["a.py"]])

    def test_held_keys_go_on(self):
        self.write("a.py", "first\n" + "x\n" * 200)
        state = self.play("open a.py", "wait 5", "hold alt", "hold downarrow", 'until "line":6', "release downarrow", "release alt", "wait 5", "state")[0]
        self.assertGreaterEqual(state["line"], 6)
        self.assertEqual(state["lineText"], "first")

    def test_line_moves_while_words_are_suggested(self):
        self.write("a.txt", "apple\n\nlast\n")
        state = self.play("open a.txt", "wait 5", "key downarrow", "type app", "wait 10", "key alt+downarrow", "wait 5", "state")[0]
        self.assertEqual((state["line"], state["lineText"]), (3, "app"))

    def test_file_without_comments_stays(self):
        self.write("a.txt", self.TEXT)
        state = self.play("open a.txt", "wait 5", "key ctrl+/", "wait 5", "state")[0]
        self.assertEqual(state["unsaved"], [])


class PairTest(FolderTest):
    """Brackets and quotes that are typed into a file."""

    def typed(self, *steps, text=""):
        file = self.write("a.py", text)
        self.play("open a.py", "wait 5", *steps, "wait 5", "key ctrl+s", "wait 5")
        return file.read_text()

    def test_typing_a_line_as_always(self):
        self.assertEqual(self.typed('type print(f"a[{b}]", \'c\')  # don\'t "'), 'print(f"a[{b}]", \'c\')  # don\'t "')

    def test_what_is_not_closed_yet_is_there_already(self):
        self.assertEqual(self.typed("type a = {", "key enter", 'type "b'), 'a = {\n    "b"\n}')

    def test_backspace_and_selection(self):
        self.assertEqual(self.typed("type (", "key backspace", "key ctrl+a", "type [", 'type "', text="one"), '["one"]')

    def test_turned_off_in_the_settings(self):
        self.write(".nexteditor/settings.json", '{"code.auto-close": false}')
        self.assertEqual(self.typed('type a("'), 'a("')


class FoldTest(FolderTest):
    """Blocks of a file that are closed, so that only their first line is left."""
    CODE = "int F() {\n    if (a) {\n        b;\n        c;\n    } else {\n        d;\n        e;\n    }\n}\n\nint g;\n"

    def after(self, *steps, text=CODE, name="a.cpp"):
        """The line of the cursor and how many lines are hidden, at each "state"."""
        self.write(name, text)
        return [(state["line"], state["hiddenLines"]) for state in self.play(f"open {name}", "wait 5", *steps)]

    def test_keys_and_the_palette(self):
        look = "wait 5", "state"
        palette = "key ctrl+shift+p", "wait 5"
        states = self.after("key downarrow", "key ctrl+shift+[", *look, "key ctrl+shift+[", *look, "key ctrl+shift+]", *look, "key ctrl+shift+]", *look, "key ctrl+k", "key ctrl+0", *look, "key ctrl+k", "key ctrl+j", *look,
                            *palette, "type fold all", "wait 5", "key enter", *look, "run edit.unfold-all", *look, "run edit.fold", *look)
        self.assertEqual(states, [(2, 2), (1, 7), (1, 2), (1, 2), (1, 7), (1, 0), (1, 7), (1, 0), (1, 7)])

    def test_the_mouse_on_the_arrow_and_on_the_count(self):
        look = "wait 5", "state"
        states = self.after(
            "run edit.fold-all", "wait 5", 'click "Unfold"', *look, 'click "Unfold:1"', *look, 'click "Fold:2"', *look, 'click "2 lines"', *look, "run edit.fold-all", *look, 'click "7 lines"', *look)
        self.assertEqual([hidden for _, hidden in states], [4, 2, 4, 2, 7, 4])

    def test_up_and_down_go_over_it(self):
        states = self.after("key downarrow", "key end", "key ctrl+shift+[", "key downarrow", "wait 5", "state", "key uparrow", "wait 5", "state", "key pagedown", "wait 5", "state", "key pageup", "wait 5", "state")
        self.assertEqual(states, [(5, 2), (2, 2), (12, 2), (1, 2)])

    def test_the_cursor_opens_what_hides_it(self):
        close = "run edit.fold-all", "wait 5"
        states = self.after(*close, "key ctrl+g", "wait 5", "type 3", "key enter", "wait 10", "state", *close, "key ctrl+f", "wait 5", "type d;", "wait 10", "state", "key escape", "wait 5",
                            "run edit.unfold-all", "key ctrl+g", "wait 5", "type 4", "key enter", "wait 5", "type x", *close, "key ctrl+z", "wait 5", "state")
        self.assertEqual(states, [(3, 2), (6, 2), (4, 2)])

    def test_the_cursor_goes_out_of_what_is_closed(self):
        state = self.play_one("key ctrl+g", "wait 5", "type 6", "key enter", "wait 5", "key ctrl+shift+[", "wait 5", "state")
        self.assertEqual((state["line"], state["lineText"], state["column"], state["unsaved"]), (5, "    } else {", 13, []))

    def play_one(self, *steps):
        self.write("a.cpp", self.CODE)
        return self.play("open a.cpp", "wait 5", *steps)[0]

    def test_a_click_on_the_number_takes_all_of_it(self):
        self.write("a.cpp", self.CODE)
        close = "open a.cpp", "wait 5", "run edit.fold-all", "wait 5"
        shown = self.play(*close, "names")[0]["names"]
        x, y = next(item[2:4] for item in shown if item[1] == "Unfold")
        self.play(*close, f"click {x - 30:.0f} {y:.0f}", "wait 5", "key delete", "key ctrl+s", "wait 5")
        self.assertEqual((self.folder / "a.cpp").read_text(), "}\n\nint g;\n")

    def test_typing_above_and_in_its_first_line_leaves_it_closed(self):
        self.assertEqual(self.after("run edit.fold", "key home", "key enter", "wait 5", "state", "key end", "type  // x", "wait 5", "state", "key enter", "wait 5", "state"), [(2, 7), (2, 7), (3, 0)])

    def test_a_long_file_is_read_beside_the_window(self):
        text = self.CODE * 10000
        self.write("a.cpp", text)
        states = self.play("open a.cpp", "wait 5", "run edit.fold-all", "wait 5", "state", "key ctrl+end", "wait 5", "state", "key ctrl+home", "type // x", "key enter", "wait 60", "state", "run edit.unfold-all", "wait 5", "state",
                           "key ctrl+g", "wait 5", "type 60001", "key enter", "wait 10", "state", "key ctrl+k", "key ctrl+0", "wait 10", "state")
        self.assertEqual([state["hiddenLines"] for state in states], [70000, 70000, 70000, 0, 0, 70000])
        self.assertAlmostEqual(states[-1]["textTop"][1], states[-2]["textTop"][1], delta=11, msg="the text stays where it was")

    def test_by_the_indent_in_python(self):
        self.assertEqual(self.after("run edit.fold-all", "wait 5", "state", text="class A:\n    def b(self):\n        pass\n\n    c = 1\n\nd = 2\n", name="a.py"), [(1, 4)])


class LeadTest(FolderTest):
    """The first lines of the blocks at the top of the window, which stay there."""
    CODE = "int F() {\n    if (a) {\n" + "        b;\n" * 60 + "    }\n    else\n    {\n" + "        c;\n" * 60 + "    }\n}\n" + "int g;\n" * 60
    HEADS = "int F() {", "if (a) {", "else"

    def look(self, *steps, extra=()):
        """The heads that are there, the first line under the top, counted from 1, and the one of the cursor, at each "names"."""
        self.write("a.cpp", self.CODE)
        states = self.play("open a.cpp", "wait 5", *(each for step in steps for each in ((step, "state") if step == "names" else (step,))), extra=extra)
        return [([name for name in self.HEADS if name in names(shown, "center")], round(state["textTop"][1] + 1), state["line"]) for shown, state in itertools.batched(states, 2)]

    @staticmethod
    def go(line):
        return "key ctrl+g", "wait 5", f"type {line}", "key enter", "wait 10"

    def test_the_blocks_of_the_top_line(self):
        shown = [heads for heads, _, _ in self.look("names", *self.go(45), "names", *self.go(110), "names", *self.go(170), "names")]
        self.assertEqual(shown, [[], ["int F() {", "if (a) {"], ["int F() {", "else"], []])

    def test_a_click_goes_there(self):
        looks = self.look(*self.go(110), 'click "center/else"', "wait 10", "names", *self.go(110), 'click "center/int F() {"', "wait 10", "names")
        self.assertEqual(looks, [(["int F() {"], 63, 64), ([], 1, 1)])

    def test_the_cursor_is_never_under_them(self):
        for heads, top, line in self.look(*self.go(50), *["key uparrow", "wait 2", "names"] * 35):
            self.assertGreaterEqual(line - top, len(heads), (heads, top, line))

    def test_large_letters_and_the_setting(self):
        small = "--size", "1000x420", "--set"
        self.assertEqual(self.look(*self.go(45), "names", extra=(*small, "code.text-size=28", "--set", "code.line-height=220"))[0][0], ["int F() {"])
        self.assertEqual(self.look(*self.go(45), "names", extra=(*small, "code.sticky-scroll=false"))[0][0], [])


class WrapTest(FolderTest):
    """Lines that are longer than the window go on in the next row."""
    LONG = "    // " + " ".join(f"word{i:03}" for i in range(100))
    CODE = f"int F() {{\n{LONG}\n    b;\n}}\n\nint g;\n"
    ON = "--set", "code.word-wrap=true"
    LOOK = "wait 5", "state"

    def after(self, *steps, text=CODE, extra=ON):
        self.write("a.cpp", text)
        return self.play("open a.cpp", "wait 10", *steps, extra=extra)

    def width(self, *before):
        """The letters in the first row of the long line."""
        return self.after(*before, "key downarrow", "key end", *self.LOOK)[0]["column"] - 1

    @staticmethod
    def places(states):
        return [(state["line"], state["column"], state["row"]) for state in states]

    def test_the_key_the_palette_and_the_setting(self):
        """It is off until the person wants it, and the next window has it as this one left it."""
        self.write("a.cpp", self.CODE)
        look = "open a.cpp", "wait 10", "state"
        states = self.play_remembering(*look, "key alt+z", *self.LOOK, "key alt+z", *self.LOOK, "key ctrl+shift+p", "wait 5", "type toggle word wrap", "wait 5", "key enter", *self.LOOK, "wait 60")
        rows = [state["rows"] for state in states]
        self.assertEqual((rows[0], rows[2]), (7, 7))
        self.assertGreater(rows[1], 8)
        self.assertEqual([rows[3], self.play_remembering(*look)[0]["rows"], self.after("state")[0]["rows"]], [rows[1]] * 3)

    def test_home_and_end_go_to_the_row_and_then_to_the_line(self):
        down = "key downarrow", "key rightarrow", "key downarrow"
        states = self.after(*down, *["key end", *self.LOOK] * 2, *["key home", *self.LOOK] * 2, *["key uparrow"] * 9, *down, *["key home", *self.LOOK] * 3)
        size, last = len(self.LONG) + 1, states[1]["row"]
        self.assertEqual(self.places(states)[1], (2, size, last))
        self.assertEqual((states[0]["row"], states[0]["line"]), (3, 2))
        self.assertLess(states[0]["column"], size)
        self.assertEqual((states[2]["row"], states[3]["row"], states[3]["column"]), (last, 2, 5))
        self.assertEqual([state["row"] for state in states[4:]], [3, 2, 2])
        self.assertEqual([state["column"] for state in states[5:]], [5, 1])

    def test_up_and_down_go_by_rows_and_keep_the_column(self):
        """The rows after the first one begin under the text of the line, so the fifth letter there is the ninth of the row."""
        width = self.width()
        ways = *["key downarrow", "key rightarrow", "key rightarrow", "key rightarrow", "key rightarrow", "key rightarrow", "key rightarrow", "key downarrow"], *self.LOOK
        first, *rest = self.after(*ways, *["key uparrow", *self.LOOK], *["key downarrow"] * 12, *self.LOOK, *["key uparrow"] * 5, *self.LOOK)
        self.assertEqual(self.places([first, rest[0]]), [(2, width + 3, 3), (2, 7, 2)])
        self.assertEqual((rest[1]["line"], rest[1]["column"]), (7, 1))
        self.assertEqual((rest[2]["line"], rest[2]["row"], (rest[2]["column"] > width)), (2, rest[1]["row"] - 5, True))

    def test_the_end_of_a_row_is_not_the_start_of_the_next_one(self):
        states = self.after("key downarrow", "key end", *self.LOOK, "key rightarrow", *self.LOOK, "key leftarrow", *self.LOOK, "key home", *self.LOOK, "key uparrow", "key end", "key downarrow", "key end", "key downarrow", *self.LOOK)
        self.assertEqual([state["row"] for state in states], [2, 3, 3, 2, 3])
        self.assertEqual(states[0]["column"], states[2]["column"])

    def rows_of_the_screen(self):
        """Where the first row is, how high each one is, and where the text begins, from the arrows of two closed blocks."""
        self.write("b.cpp", "int F() {\n    a;\n}\nint G() {\n    b;\n}\n")
        shown = self.play("open b.cpp", "wait 10", "run edit.fold-all", "wait 5", "names", extra=self.ON)[0]["names"]
        (x, first), (_, second) = [item[2:4] for item in shown if item[1].startswith("Unfold")]
        return x + 30, first, (second - first) / 2

    def test_a_click_and_a_drag_in_the_second_row(self):
        x, top, height = self.rows_of_the_screen()
        width = self.width()
        click = f"click {x + 120:.0f} {top + 2 * height:.0f}"
        drag = f"drag {x:.0f} {top + 2 * height:.0f} {x:.0f} {top + 3 * height:.0f}"
        states = self.after(click, *self.LOOK, f"click {x + 900:.0f} {top + height:.0f}", *self.LOOK, drag, "wait 5", "key delete", *self.LOOK, f"double {x + 120:.0f} {top + 2 * height:.0f}", "wait 5", "key delete", *self.LOOK)
        self.assertEqual((states[0]["line"], states[0]["row"]), (2, 3))
        self.assertGreater(states[0]["column"], width)
        self.assertEqual(states[1]["row"], 2)
        cut = states[2]["lineText"]
        self.assertEqual(cut[:width], self.LONG[:width])
        self.assertTrue(self.LONG.endswith(cut[width:]) and len(cut) < len(self.LONG) - 50, cut)
        self.assertRegex(states[3]["lineText"][width:], r"  |^ ")

    def test_a_column_goes_over_the_rows_of_one_line(self):
        """The same columns of the screen in the second and the third row, which are two places far from each other in the text."""
        x, top, height = self.rows_of_the_screen()
        width = self.width()
        column = f"click {x + 60:.0f} {top + 2 * height:.0f}", "hold alt", "hold shift", f"drag {x + 60:.0f} {top + 2 * height:.0f} {x + 160:.0f} {top + 3 * height:.0f}", "release shift", "release alt"
        marked, typed, back = self.after(*column, *self.LOOK, "type |", *self.LOOK, "key ctrl+z", *self.LOOK)
        self.assertEqual((marked["cursors"], typed["cursors"], back["lineText"]), (2, 2, self.LONG))
        before, between, after = typed["lineText"].split("|")
        size = (len(self.LONG) - len(before + between + after)) // 2
        self.assertGreater(size, 5)
        self.assertEqual(self.LONG, before + self.LONG[len(before):][:size] + between + self.LONG[-len(after) - size:][:size] + after)
        self.assertGreater(len(before), width)
        self.assertGreater(size + len(between), width / 2)

    def test_find_goes_to_a_row_far_in_one_line(self):
        words = " ".join(f"word{i}" for i in range(9000))
        states = self.after("key ctrl+f", "wait 5", "type word8000", "wait 10", "state", "key escape", *self.LOOK, text=words + "\nend\n")
        rows = states[1]["rows"]
        top = (states[1]["textTop"][1]) * (rows - 2)
        self.assertEqual(states[1]["line"], 1)
        self.assertTrue(rows > 300 and 0.8 * rows < states[1]["row"] < rows, states[1]["row"])
        self.assertTrue(states[1]["row"] - 60 < top < states[1]["row"], (top, states[1]["row"]))

    def test_a_closed_block_hides_all_of_its_rows(self):
        states = self.after("state", "run edit.fold-all", *self.LOOK, "key downarrow", *self.LOOK, "key uparrow", "run edit.unfold-all", *self.LOOK)
        self.assertEqual([state["rows"] for state in states], [states[0]["rows"], 5, 5, states[0]["rows"]])
        self.assertEqual((states[2]["line"], states[2]["row"]), (4, 2))

    def test_the_first_lines_stay_at_the_top_over_wrapped_ones(self):
        self.write("a.cpp", "int F() {\n" + (self.LONG + "\n") * 60 + "}\n" + "int g;\n" * 60)
        go = "open a.cpp", "wait 10", "key ctrl+g", "wait 5", "type 40", "key enter", "wait 10", "names"
        self.assertIn("int F() {", names(self.play(*go, extra=self.ON)[0], "center"))
        for state in self.play(*go[:-1], *["key uparrow", "wait 2", "state"] * 60, extra=self.ON):
            self.assertGreater(state["line"] + 1, state["textTop"][1])

    def test_the_marks_of_git_and_a_problem_go_along_all_rows(self):
        """The bar of a changed line is as high as its rows, and so is what is under each row of a line with a problem."""
        def git(*arguments):
            subprocess.run(["git", "-c", "user.name=Test", "-c", "user.email=test@example.com", *arguments], cwd=self.folder, capture_output=True, check=True)
        long = "value = [" + ", ".join(str(i) for i in range(100, 200)) + "]"
        self.write("a.py", "a = 1\nb = 2\n")
        git("init", "--quiet"), git("add", "--all"), git("commit", "--quiet", "-m", "First")
        self.write("a.py", f"a = 1\n{long} x\n")
        seen = []
        for wrap in "false", "true":
            shot = self.place / f"{wrap}.png"
            state = self.play("open a.py", 'until "marks":[0,1,0]', 'until "problems":1', "wait 5", "state", f"shot {shot.as_posix()}", "wait 5", extra=("--set", f"code.word-wrap={wrap}"))[0]
            step, rows = pixels(shot, 400)
            bar = max(sum(row[x * step:x * step + 3] == bytes((137, 185, 239)) for row in rows[60:]) for x in range(335, 480))
            red = [sum(row[x * step] > max(row[x * step + 1:x * step + 3]) + 40 for x in range(410, 460)) > 5 for row in rows[90:]]
            seen.append((state["rows"] - 2, bar, sum(isRed and not above for above, isRed in itertools.pairwise(red))))
        (one, bar, line), (more, bars, lines) = seen
        self.assertEqual((one, line), (1, 1))
        self.assertGreater(more, 2)
        self.assertAlmostEqual(bars, bar * more, delta=2)
        self.assertEqual(lines, more)

    def test_the_first_line_stays_when_the_width_changes_and_in_the_next_window(self):
        self.write("a.cpp", self.CODE * 60)
        go = "open a.cpp", "wait 10", "key ctrl+g", "wait 5", "type 200", "key enter", "wait 10"
        states = self.play_remembering(*go, "state", "run view.side", "wait 30", "state", "run view.side", "wait 30", "state", "key alt+z", "wait 10", "state", "key alt+z", "wait 10", "state", "wait 60", extra=self.ON)
        tops = [state["textTop"][1] for state in states]
        self.assertNotEqual(states[0]["rows"], states[1]["rows"])
        for top in tops:
            self.assertAlmostEqual(top, tops[0], delta=0.3)
        back = self.play_remembering("wait 20", "state", extra=self.ON)[0]
        self.assertAlmostEqual(back["textTop"][1], tops[-1], delta=0.3)

    def test_typing_makes_a_row_more_and_an_undo_takes_it_back(self):
        states = self.after("key ctrl+end", "type " + "typed " * 60, *self.LOOK, *["key ctrl+z"] * 60, *self.LOOK)
        self.assertGreater(states[0]["rows"], states[1]["rows"])
        self.assertEqual((states[1]["rows"], states[1]["line"]), (self.after("state")[0]["rows"], 7))

    def test_a_long_file_wraps_when_the_width_rests(self):
        """Not in each frame while somebody drags the side of the window: that takes too long for so many lines."""
        # As many digits beside the text as the long file has: they take from the width, and in some fonts a row more comes of it.
        # Each width in a window of its own, with the side as it is before the file opens: so many lines wait for the width to rest.
        self.write("a.cpp", (self.LONG + "\n") * 10000)
        few = [self.play(*side, "open a.cpp", "wait 10", "state", extra=self.ON)[0]["rows"] - 1 for side in ((), ("run view.side", "wait 10"))]
        self.write("a.cpp", (self.LONG + "\n") * 60000)
        self.play("open a.cpp", f'until "rows":{few[0] * 6 + 1},', "run view.side", f'until "rows":{few[1] * 6 + 1},', extra=self.ON)
        self.assertGreater(few[0], few[1])


class CaretTest(FolderTest):
    """Several cursors, with the keys and the mouse. The text of each file is what a person gets after saving it."""
    UP, DOWN, NEXT, SAME = "key ctrl+alt+uparrow", "key ctrl+alt+downarrow", "key ctrl+d", "key ctrl+shift+l"

    def after(self, text, *steps):
        file = self.write("a.txt", text)
        states = self.play("open a.txt", "wait 5", *steps, "wait 5", "state", "key ctrl+s", "wait 5")
        return file.read_text(), [state["cursors"] for state in states]

    def test_a_cursor_above_and_below(self):
        self.assertEqual(self.after("one\nto\nsix\n", "key end", self.DOWN, self.DOWN, "wait 3", "type !"), ("one!\nto!\nsix!\n", [3]))
        self.assertEqual(self.after("one\nto\nsix\n", "key downarrow", "key downarrow", self.UP, "wait 3", "key end", "key backspace", "wait 3", "key enter", "type x"), ("one\nt\nx\nsi\nx\n", [2]))

    def test_the_same_word_next_and_all(self):
        self.assertEqual(self.after("on one On on\n", self.NEXT, "wait 2", self.NEXT, "wait 2", "state", "type x"), ("x one On x\n", [2, 2]))
        self.assertEqual(self.after("on one On on\n", "key shift+end", "key home", "key ctrl+shift+rightarrow", "key shift+leftarrow", self.SAME, "wait 2", "type x"), ("x xe x x\n", [4]))
        self.assertEqual(self.after("on one On on\n", "run edit.select-same", "wait 2", "type x"), ("x one On x\n", [2]))

    def test_escape_leaves_the_first_and_undo_takes_all_back(self):
        self.assertEqual(self.after("a\nb\n", self.DOWN, "wait 3", "key escape", "wait 3", "type x"), ("xa\nb\n", [1]))
        self.assertEqual(self.after("a\nb\n", self.DOWN, "wait 3", "type x", "wait 3", "state", "key ctrl+z"), ("a\nb\n", [2, 2]))

    def test_tab_copy_and_brackets_at_each(self):
        self.assertEqual(self.after("ab\nc\n", "key end", self.DOWN, "wait 3", "key tab", "wait 3", "type ("), ("ab  ()\nc   ()\n", [2]))
        self.assertEqual(self.after("ab\ncd\n", self.DOWN, "key shift+rightarrow", "key ctrl+c", "key end", "key ctrl+v"), ("aba\ncdc\n", [2]))

    def test_the_mouse(self):
        self.write("b.txt", "a\n    a\nb\n    b\n")
        shown = self.play("open b.txt", "wait 10", "run edit.fold-all", "wait 5", "names")[0]["names"]
        (x, first), (_, second) = [item[2:4] for item in shown if item[1].startswith("Unfold")]

        def row(number):
            return first + number * (second - first)

        def click(number):
            return f"click {x + 600:.0f} {row(number):.0f}"

        text = "aaaaaaaa\nbbbbbbbb\ncccccccc\n"
        self.assertEqual(self.after(text, "key end", "hold alt", click(1), click(2), "wait 25", "state", click(1), "release alt", "wait 3", "type !"), ("aaaaaaaa!\nbbbbbbbb\ncccccccc!\n", [3, 2]))
        self.assertEqual(self.after(text, "key end", "hold alt", f"drag {x + 600:.0f} {row(1):.0f} {x + 600:.0f} {row(2):.0f}", "release alt", "wait 3", "type !"), ("aaaaaaaa!\nbbbbbbbb!\n", [2]))
        column, cursors = self.after(text, "hold alt", "hold shift", f"drag {x + 60:.0f} {row(1):.0f} {x + 45:.0f} {row(2):.0f}", "release shift", "release alt", "wait 3", "key delete")
        left = [len(line) for line in column.split()]
        self.assertEqual((cursors, len(set(left))), ([3], 1))
        self.assertTrue(0 < left[0] < 8, column)

    def test_what_a_person_sees(self):
        """The status, and that the keys do nothing in another field."""
        self.write("a.txt", "on\non\n")
        shown, state, elsewhere = self.play("open a.txt", "wait 5", self.SAME, "wait 5", "names", "state", "key escape", "key ctrl+f", "wait 5", self.DOWN, self.SAME, "wait 5", "state")
        self.assertIn("2 selections (4 characters selected)", names(shown, "##status"))
        self.assertEqual((state["cursors"], elsewhere["cursors"]), (2, 1))


class SpaceTest(FolderTest):
    """The dots and arrows in the place of spaces and tabs."""

    def picture(self, shown, *steps):
        self.write("a.txt", "a   b\n\tc\n    d\n")
        file = self.folder / "a.png"
        self.play("open a.txt", "wait 15", *steps, "wait 10", f"shot {file.as_posix()}", "wait 5", extra=("--set", f"code.whitespace={shown}"))
        step, rows = pixels(file, 200)
        return [[row[at:at + step] for at in range(0, len(row), step)] for row in rows]

    def marks(self, shown, *steps):
        """What each line has more than without the marks: a dot is as wide as high, and an arrow is wider."""
        changed = [{x for x, pair in enumerate(zip(*rows, strict=True)) if pair[0] != pair[1]} for rows in zip(self.picture("Never", *steps), self.picture(shown, *steps), strict=True)]
        cursor = {x for x in set().union(*changed) if sum(x in row for row in changed) > 12}  # it blinks
        lines = []
        for isNew, rows in itertools.groupby(changed, lambda row: bool(row - cursor)):
            if isNew:
                columns = sorted(set().union(*rows) - cursor)
                starts = [x for x in columns if x - 1 not in columns]
                lines.append("".join("." if x + 5 not in columns else ">" for x in starts))
        return lines

    def test_in_the_selection_or_everywhere(self):
        select = "key rightarrow", "key shift+downarrow", "key shift+end"
        self.assertEqual(self.marks("Selection", *select), ["...", ">"])
        self.assertEqual(self.marks("Selection"), [])
        self.assertEqual(self.marks("Always"), ["...", ">", "...."])


class ReplaceTest(FolderTest):
    """The new text in the place of the old one, in the files of the folder."""

    def setUp(self):
        super().setUp()
        self.write("a.txt", "old one old\n\told two\n"), self.write("b.txt", "old\n"), self.write("c.txt", "none\n")

    @staticmethod
    def look(old, new, found, *options, row="[old > new] two"):
        """Opens the search with both texts, and waits until the results are of all that was typed: `row` has the new text."""
        return ("key ctrl+shift+f", "wait 5", *[f'click "side/{each}"' for each in ("Toggle Replace", *options)], 'click "side/##search"', "key ctrl+a", f"type {old}",
                'click "side/##replace"', "key ctrl+a", f"type {new}", f"see side/{found}", f"see side/{row}")

    @staticmethod
    def press(row, button="Replace"):
        return f'move "side/{row}"', "wait 3", f'click "side/{button}"', "wait 5"

    def texts(self):
        return [(self.folder / name).read_bytes().decode() for name in ("a.txt", "b.txt", "c.txt")]

    def test_one_place_then_one_file(self):
        before = self.texts()
        shown, = self.play(*self.look("old", "new", "4 results in 2 files"), "names")
        self.assertEqual(names(shown, "side")[-6:], ["a.txt", "[old > new] one old", "old one [old > new]", "[old > new] two", "b.txt", "[old > new]"])
        self.assertEqual(self.texts(), before, "something changed before it was asked for")
        left, = self.play(*self.look("old", "new", "4 results in 2 files"), *self.press("old one [old > new]"), "see side/3 results in 2 files", "names")
        self.assertEqual(self.texts(), ["old one new\n\told two\n", "old\n", "none\n"])
        self.assertIn("[old > new] one new", names(left, "side"))
        self.play(*self.look("old", "new", "3 results in 2 files"), *self.press("a.txt", "Replace All in File"), "see side/1 results in 1 files")
        self.assertEqual(self.texts(), ["new one new\n\tnew two\n", "old\n", "none\n"])

    def test_all_asks_first_with_the_numbers(self):
        before = self.texts()
        ask = *self.look("old", "new", "4 results in 2 files"), 'click "side/Replace All"', 'see 4 places in 2 files: "old" becomes "new".'
        self.play(*ask, 'click "Cancel"', "wait 10")
        self.play(*ask, "key escape", "wait 10")
        self.assertEqual(self.texts(), before)
        self.play(*ask, 'click "Replace in all these files?/Replace"', "see side/No results found")
        self.assertEqual(self.texts(), ["new one new\n\tnew two\n", "new\n", "none\n"])

    def test_open_file_gets_it_as_one_step_of_undo(self):
        done, undone = self.play("open a.txt", *self.look("old", "new", "4 results in 2 files"), *self.press("a.txt", "Replace All in File"), "state", "run edit.undo", "wait 5", "state")
        self.assertEqual((done["lineText"], done["unsaved"]), ("new one new", []))
        self.assertEqual((undone["lineText"], undone["unsaved"]), ("old one old", ["a.txt"]))
        self.assertEqual(self.texts()[0], "new one new\n\tnew two\n")

    def test_unsaved_text_never_goes_to_the_disk(self):
        steps = *self.look("old", "new", "4 results in 2 files"), 'click "side/Replace All"', "see 1 file with unsaved text: the change is in the tab, and you save it.", 'click "Replace in all these files?/Replace"', "see side/No results found"
        state, = self.play("open a.txt", "type mine ", *steps, "state")
        self.assertEqual((state["lineText"], state["unsaved"]), ("mine new one new", ["a.txt"]))
        self.assertEqual(self.texts(), ["old one old\n\told two\n", "new\n", "none\n"])

    def test_tab_of_the_session_before_keeps_its_unsaved_text(self):
        self.play_remembering("open a.txt", "type mine ", "open c.txt", "wait 60")  # a.txt has no editor yet when the next one opens
        state, = self.play_remembering(*self.look("old", "new", "4 results in 2 files"), *self.press("a.txt", "Replace All in File"), "see side/1 results in 1 files", "open a.txt", "wait 5", "state")
        self.assertEqual((state["lineText"], state["unsaved"]), ("mine new one new", ["a.txt"]))
        self.assertEqual(self.texts()[0], "old one old\n\told two\n")

    def test_encoding_tabs_and_ends_of_line_stay(self):
        (self.folder / "a.txt").write_bytes(b"\xef\xbb\xbfold\tone\r\n\told\ttwo\r\nmixed\nold")
        (self.folder / "b.txt").write_bytes("old ol\xe9\n".encode("latin-1"))
        (self.folder / "c.txt").write_bytes((self.folder / "a.txt").read_bytes())
        self.play("open c.txt", *self.look("old", "não", "7 results in 3 files", row="[old > não]"), 'click "side/Replace All"', 'click "Replace in all these files?/Replace"', "see side/1 results in 1 files")
        new = "\ufeffnão\tone\r\n\tnão\ttwo\r\nmixed\nnão".encode()
        self.assertEqual([(self.folder / name).read_bytes() for name in ("a.txt", "c.txt")], [new, new])
        self.assertEqual((self.folder / "b.txt").read_bytes(), b"old ol\xe9\n", "a file that is not UTF-8 was changed")

    def test_regular_expression_gives_its_groups_and_knows_the_ends_of_a_line(self):
        (self.folder / "a.txt").write_bytes(b"first last\r\nfirst last\r\n")
        self.write("b.txt", "xxx xx\n"), self.write("c.txt", "\u00e9t\u00e9\n")
        regex = "Use Regular Expression",
        self.play(*self.look(r"(\w+) (\w+)$", "$2 $1", "3 results in 2 files", *regex, row="[first last > last first]"), *self.press("a.txt", "Replace All in File"), "wait 10")
        self.play(*self.look("^x", "y", "1 results in 1 files", *regex, row="[x > y]xx xx"), *self.press("b.txt", "Replace All in File"), "wait 10")
        self.play(*self.look(r"\bx", "z", "1 results in 1 files", *regex, row="yxx [x > z]x"), *self.press("b.txt", "Replace All in File"), "wait 10")
        self.play(*self.look("t.", "$1-", "3 results in 2 files", *regex, row="\u00e9[t\u00e9 > -]"), *self.press("c.txt", "Replace All in File"), "wait 10")
        self.assertEqual(self.texts(), ["last first\r\nlast first\r\n", "yxx zx\n", "\u00e9-\n"])
        self.play(*self.look("yxx", "$1$&", "1 results in 1 files", row="[yxx > $1$&] zx"), *self.press("b.txt", "Replace All in File"), "wait 10")
        self.assertEqual(self.texts()[1], "$1$& zx\n", "a text that is not an expression was read as one")

    def test_line_that_changed_since_the_search_stays(self):
        ed = self.start(remembers=False)
        ed.window_input(steps=[step.replace("see ", "until ", 1) for step in self.look("old", "new", "4 results in 2 files")])
        self.write("b.txt", "an old friend\n")
        ed.window_input(steps=[*self.press("b.txt", "Replace All in File"), "wait 10"])
        self.assertIn("b.txt: 1 place changed since the search", str(ed.log()))
        self.assertEqual(self.texts()[1], "an old friend\n")


class ExplorerGitTest(FolderTest):
    """The names in the explorer have the colours of git, and a folder the one of what changed inside it."""
    COLORS = {"new": (134, 200, 142), "changed": (228, 187, 117), "conflict": (231, 148, 142)}

    def git(self, *arguments):
        subprocess.run(["git", *arguments], cwd=self.folder, capture_output=True, check=True)

    def setUp(self):
        super().setUp()
        self.store.mkdir()  # its own settings, with the colours of the editor
        self.git("init", "--quiet")
        self.git("config", "user.name", "Test")
        self.git("config", "user.email", "test@example.com")
        self.write("changed/deep/kept.txt", "kept\n"), self.write("same/a.txt", "a\n"), self.write(".gitignore", "built/\n")
        self.git("add", "--all")
        self.git("commit", "--quiet", "-m", "First")
        self.write("changed/deep/kept.txt", "other\n"), self.write("changed/new.txt", "new\n"), self.write("fresh/new.txt", "new\n"), self.write("built/out.txt", "out\n")

    def look(self, state, shot, name):
        """The colour of the name of a row, and the one of the dot at its end, from a picture of the window."""
        x, y = place(state, f"side/{name}")
        step, rows = pixels(shot, y + 5)
        band = [tuple(row[at * step:at * step + 3]) for row in rows[y - 4:y + 5] for at in range(x - 130, x + 40)]
        end = [tuple(row[at * step:at * step + 3]) for row in rows[y - 4:y + 5] for at in range(x + 60, 2 * x)]

        def colour(pixels):
            # The edges of the letters mix with the panel, so a colour is told by its direction from the panel, not by its value.
            def direction(pixel):
                away = [a - b for a, b in zip(pixel, (25, 26, 27), strict=True)]
                size = sum(each * each for each in away) ** 0.5
                return [each / size for each in away] if size > 60 else None
            near = dict.fromkeys(self.COLORS, 0)
            for each in filter(None, map(direction, pixels)):
                closest = max([*self.COLORS, "grey"], key=lambda key: sum(a * b for a, b in zip(each, direction(self.COLORS.get(key, (255, 255, 255))), strict=True)))
                near[closest] = near.get(closest, 0) + 1
            near.pop("grey", None)
            return max(near, key=near.get) if max(near.values()) >= 5 else None
        bright = sum(min(pixel) > 200 and max(pixel) - min(pixel) < 12 for pixel in band)
        return colour(band) or ("text" if bright >= 3 else "faint"), colour(end)

    def test_folders_have_the_colour_of_what_changed_inside(self):
        shot = self.place / "explorer.png"
        state, = self.play_remembering('until "changes":3', "wait 5", "names", f"shot {shot.as_posix()}", "wait 3")
        looks = {name: self.look(state, shot, name) for name in ("built", "changed", "fresh", "same")}
        # A change wins over a new file, the folder that git ignores whole is faint, and only a folder with changes has the dot.
        self.assertEqual(looks, {"built": ("faint", None), "changed": ("changed", "changed"), "fresh": ("new", "new"), "same": ("text", None)})


class SourceControlTest(FolderTest):
    # The commit has no remote to go to. The section that says so comes when git was read, over the files, and moves them.
    SHOW = "run side.changes", "see side/Push", "see side/Changes (2)"

    def git(self, *arguments):
        return subprocess.run(["git", *arguments], cwd=self.folder, capture_output=True, encoding="utf-8", check=True).stdout.strip()

    def setUp(self):
        super().setUp()
        self.git("init", "--quiet", "--initial-branch=trunk")
        self.git("config", "user.name", "Test")
        self.git("config", "user.email", "test@example.com")
        self.write("src/kept.txt", "kept\n")
        self.git("add", "--all")
        self.git("commit", "--quiet", "-m", "First")
        self.write("src/kept.txt", "changed\n")
        self.write("new.txt", "new\n")

    @staticmethod
    def press(file, button):
        """The buttons of a file are there while the mouse is over it."""
        return f'move "side/{file}"', "wait 3", f'click "side/{button}"'

    def test_status_shows_the_branch_and_the_files(self):
        shown = self.play('until "changes":2', "wait 5", 'click "##status/trunk*"', "see side/Changes (2)", "names", "state")
        self.assertEqual((shown[1]["branch"], shown[1]["side"]), ("trunk", "changes"))
        self.assertLessEqual({"new.txt - Untracked", "src/kept.txt - Modified"}, set(names(shown[0], "side")))

    def test_file_is_staged_unstaged_and_committed(self):
        state = self.play(*self.SHOW, *self.press("kept.txt", "Stage Changes"), "see side/Staged Changes (1)", *self.press("kept.txt", "Unstage Changes"), "see side/Changes (2)",
                          *self.press("kept.txt", "Stage Changes"), "see side/Staged Changes (1)", 'click "side/##message"', "type Second one", 'click "side/Commit"', 'until "changes":1', "state")[0]
        self.assertEqual((self.git("log", "-1", "--format=%s"), self.git("status", "--short")), ("Second one", "?? new.txt"))
        self.assertEqual(state["changes"], 1)

    def test_all_are_staged_and_unstaged(self):
        self.play(*self.SHOW, 'click "side/Stage All Changes"', "see side/Staged Changes (2)")
        self.assertEqual(self.git("diff", "--cached", "--name-only").split(), ["new.txt", "src/kept.txt"])
        self.play("run side.changes", "see side/Staged Changes (2)", 'click "side/Unstage All Changes"', "see side/Changes (2)")
        self.assertEqual(self.git("diff", "--cached", "--name-only"), "")

    def test_commit_that_a_hook_refuses_keeps_the_message(self):
        (self.folder / ".git/hooks").mkdir(exist_ok=True)
        (self.folder / ".git/hooks/pre-commit").write_text("#!/bin/sh\necho no way >&2\nexit 1\n", encoding="utf-8", newline="\n")
        (self.folder / ".git/hooks/pre-commit").chmod(0o755)  # git runs no hook without it on Linux
        self.play(*self.SHOW, 'click "side/Stage All Changes"', "see side/Staged Changes (2)", 'click "side/##message"', "type Try", 'click "side/Commit"', "see side/no way",
                  "wait 5", "run side.files")
        self.assertEqual(self.git("log", "--format=%s"), "First")
        (self.folder / ".git/hooks/pre-commit").unlink()

    def test_discard_asks_first(self):
        discard = self.press("kept.txt", "Discard Changes")
        self.play(*self.SHOW, *discard, "wait 5", 'click "Discard changes?/Cancel"', "wait 5", *discard, "wait 5", "key escape", "wait 5")
        self.assertEqual((self.folder / "src/kept.txt").read_text(encoding="utf-8"), "changed\n")
        self.play(*self.SHOW, *discard, "wait 5", 'click "Discard changes?/Discard"', "see side/Changes (1)", *self.press("new.txt", "Discard Changes"), "wait 5",
                  'click "Discard changes?/Discard"', 'until "changes":0')
        self.assertEqual(((self.folder / "src/kept.txt").read_text(encoding="utf-8"), (self.folder / "new.txt").exists()), ("kept\n", False))

    def test_file_opens_by_its_path_also_from_a_folder_inside(self):
        states = play(*self.SHOW, 'click "side/kept.txt"', "wait 10", 'until "diffAdded":1', "state", 'click "side/new.txt"', "wait 10", 'until "diffAdded":1', "state", folder=self.folder / "src")
        self.assertEqual([state["document"] for state in states], ["diff:kept.txt", "diff:" + (self.folder / "new.txt").as_posix()])
        self.assertEqual([(state["diffAdded"], state["diffRemoved"]) for state in states], [(1, 1), (1, 0)])

    def test_clicking_change_opens_diff_and_toggles_inline_and_opens_file(self):
        sbs, inline, opened = self.play(
            *self.SHOW,
            'click "side/kept.txt"',
            'until "diffAdded":1',
            "state",
            'click "Inline"',
            "wait 5",
            "state",
            'click "Open File"',
            "wait 5",
            "state",
        )
        self.assertEqual((sbs["diffPath"], sbs["diffSideBySide"], sbs["diffAdded"], sbs["diffRemoved"]), ("src/kept.txt", True, 1, 1))
        self.assertEqual((inline["diffSideBySide"], inline["diffAdded"], inline["diffRemoved"]), (False, 1, 1))
        self.assertEqual(opened["document"], "src/kept.txt")

    def test_branch_create_switch_and_history_show_commits(self):
        created = self.play(
            *self.SHOW,
            'click "side/trunk"',
            "wait 5",
            'click "##new-branch"',
            "type feat-x",
            'click "Create"',
            'until "branch":"feat-x"',
            "wait 5",
            "names",
            "state",
        )
        self.assertEqual(created[1]["branch"], "feat-x")
        self.assertTrue(any("First" in label for label in names(created[0], "side")))
        switched = self.play(
            *self.SHOW,
            'click "side/feat-x"',
            "see trunk",
            'click "trunk"',
            'until "branch":"trunk"',
            "state",
        )[-1]
        self.assertEqual(switched["branch"], "trunk")

    def test_history_commit_expands_files_and_opens_diff(self):
        opened = self.play(
            *self.SHOW,
            *self.press("new.txt", "Stage Changes"),
            "see side/Staged Changes (1)",
            'click "side/##message"',
            "type Added new",
            'click "side/Commit"',
            'until "changes":1',
            'see side/Added new',
            'click "side/Added new"',
            'see side/new.txt',
            'click "side/new.txt"',
            'until "diffAdded":1',
            "state",
        )[-1]
        self.assertEqual(opened["diffPath"], "new.txt")
        self.assertGreater(opened["diffAdded"], 0)

    def commit(self, subject, **files):
        """A commit of these files, each with one line. In a name, __ is a point."""
        for name, text in files.items():
            self.git("add", self.write(name.replace("__", "."), text).name)
        self.git("commit", "--quiet", "-m", subject)

    def commit_in_the_panel(self, subject):
        return *self.press("new.txt", "Stage Changes"), "see side/Staged Changes (1)", 'click "side/##message"', f"type {subject}", 'click "side/Commit"', 'until "changes":1'

    def test_names_with_accents_brackets_and_two_dots(self):
        self.write("ação [1].txt", "one\n"), self.write("..notes/x.txt", "one\n")
        self.git("add", "ação [1].txt", "..notes/x.txt")
        self.git("commit", "--quiet", "-m", "Names"), self.git("branch", "revisão")
        for name, path in (("ação [1].txt", "ação [1].txt"), ("x.txt", "..notes/x.txt")):
            with self.subTest(path):
                state = self.play(*self.SHOW, "see side/Names", 'click "side/Names"', f"see side/{name}", f'click "side/{name}"', 'until "diffAdded":1', "state")[0]
                self.assertEqual((state["diffPath"], state["diffAdded"], state["diffRemoved"]), (path, 1, 0))
        self.play(*self.SHOW, 'click "side/trunk"', "see revisão", 'click "revisão"', 'until "branch":"revisão"')
        self.assertEqual(self.git("branch", "--show-current"), "revisão")

    def test_commit_without_a_branch_is_not_in_the_list_of_branches(self):
        self.git("switch", "--quiet", "--detach")
        commit = self.play('until "changes":2', "state")[0]["branch"]
        self.assertTrue(self.git("rev-parse", "HEAD").startswith(commit))
        shown = self.play(*self.SHOW, f'click "side/{commit}"', "see trunk", "names")[0]
        self.assertEqual([name for _, name, *_ in shown["names"] if "detached" in name or name.startswith("(")], [])

    def test_merge_commit_lists_what_it_brought(self):
        self.git("switch", "--quiet", "-c", "other")
        self.commit("On the other", brought__txt="one\n")
        self.git("switch", "--quiet", "trunk")
        self.commit("On the trunk", ours__txt="one\n")
        self.git("merge", "--quiet", "--no-ff", "-m", "Joined", "other")
        shown = names(self.play(*self.SHOW, "see side/Joined", 'click "side/Joined"', "see side/brought.txt", "wait 5", "names")[0], "side")
        self.assertEqual((shown.count("brought.txt"), shown.count("ours.txt")), (1, 0))

    def test_marks_of_the_lines_follow_the_commit(self):
        done = self.play("open src/kept.txt", 'until "marks":[0,1,0]', *self.SHOW, *self.press("kept.txt", "Stage Changes"), "see side/Staged Changes (1)", 'click "side/##message"', "type Second",
                         'click "side/Commit"', 'until "marks":[0,0,0]', "state")[0]
        self.assertEqual((done["document"], self.git("log", "-1", "--format=%s")), ("src/kept.txt", "Second"))

    def test_marks_of_names_with_brackets_and_two_dots(self):
        self.write("[id].ts", "one\ntwo\n"), self.write("..notes/x.txt", "one\ntwo\n")
        self.git("add", "[id].ts", "..notes/x.txt")
        self.git("commit", "--quiet", "-m", "Names")
        for name in ("[id].ts", "..notes/x.txt"):
            with self.subTest(name):
                self.write(name, "one\nother\nthree\n")
                self.play(f"open {name}", 'until "marks":[1,1,0]')

    def test_tabs_and_the_mark_of_the_file_are_no_change(self):
        for name, text in (("tabs.txt", "one\n\ttwo\n\t\tthree\n"), ("mark.txt", "\ufeffone\ntwo\nthree\n")):
            with self.subTest(name):
                self.write(name, text), self.git("add", name)
                self.git("commit", "--quiet", "-m", name)
                self.write(name, text.replace("three", "other"))
                self.play(f"open {name}", 'until "marks":[0,1,0]')
                self.play(f"open {name}", 'until "marks":[0,1,0]', extra=["--set", "code.indent=2"])

    def test_marks_follow_the_typing_and_the_branch(self):
        self.git("switch", "--quiet", "--discard-changes", "-c", "other")
        self.commit("More on the other", more__txt="one\ntwo\n")
        self.git("switch", "--quiet", "-c", "longer")
        self.commit("Longer", more__txt="one\ntwo\nthree\n")
        self.git("switch", "--quiet", "other")
        typed = 'open more.txt', 'until "marks":[0,0,0]', "wait 5", "key ctrl+home", "key end", "type x", 'until "marks":[0,1,0]', "key ctrl+z", 'until "marks":[0,0,0]'
        # What was typed is not saved, so only the commit to compare with changes.
        longer = "key ctrl+end", "type three", "key enter", 'until "marks":[1,0,0]', "run side.changes", 'click "side/other"', "see longer", 'click "longer"', 'until "branch":"longer"', 'until "marks":[0,0,0]'
        state = self.play(*typed, *longer, "state")[0]
        self.assertEqual((state["document"], state["dirty"], state["branch"]), ("more.txt", True, "longer"))

    @staticmethod
    def has_blue_mark(file):
        """Blue pixels under each other in the documents, on the right of the icons, whose badge has the same blue."""
        step, rows = pixels(file, 200)
        blue = bytes((137, 185, 239))
        return any(all(row[at:at + 3] == blue for row in rows[top:top + 12]) for top in range(60, 180, 6) for at in range(335 * step, len(rows[0]), step))

    def test_marks_of_a_file_beside_the_active_one_follow_the_commit(self):
        """Only the active document is told about each frame. The bar of the change is blue, and leaves the picture with the commit."""
        before, after = self.place / "before.png", self.place / "after.png"
        self.play("open src/kept.txt", 'until "marks":[0,1,0]', "run view.split-right", "wait 10", "open new.txt", "wait 10", f"shot {before.as_posix()}", "wait 3", *self.SHOW,
                  *self.press("kept.txt", "Stage Changes"), "see side/Staged Changes (1)", 'click "side/##message"', "type Second", 'click "side/Commit"', "see side/Second", "wait 400", f"shot {after.as_posix()}", "wait 3")
        self.assertEqual((self.has_blue_mark(before), self.has_blue_mark(after)), (True, False))

    def test_large_file_is_compared_beside_the_window(self):
        self.commit("Large", large__txt="".join(f"line {i}\n" for i in range(3000)))
        self.write("large.txt", "".join(f"other {i}\n" for i in range(3000)))
        self.play('watch "marks":"comparing"', "open large.txt", 'until "marks":"comparing"', 'until "marks":[0,3000,0]')

    def test_two_changes_far_from_each_other_in_a_large_file(self):
        """Too many lines to compare each with each, and only those that changed have a mark. Every other line is empty, so not each line is a sure one."""
        lines = [text for i in range(3000) for text in (f"line {i}\n", "\n")]
        self.commit("Large", large__txt="".join(lines))
        lines[0], lines[3001:3001], lines[5998] = "first\n", ["new\n", "newer\n"], "last\n"
        del lines[4000]
        self.write("large.txt", "".join(lines))
        self.play("open large.txt", 'until "marks":[2,2,1]')

    def test_open_commit_keeps_its_files_when_there_is_a_new_one(self):
        self.commit("Old", old__txt="one\n")
        shown = names(self.play(*self.SHOW, "see side/Old", 'click "side/Old"', "see side/old.txt", *self.commit_in_the_panel("Newer"), "see side/Newer", "wait 10", "names")[0], "side")
        self.assertIn("old.txt", shown)

    def test_two_commits_opened_one_after_the_other(self):
        self.commit("One", one__txt="one\n"), self.commit("Two", two__txt="one\n")
        shown = names(self.play(*self.SHOW, "see side/One", 'click "side/One"', 'click "side/Two"', "see side/two.txt", "names")[0], "side")
        self.assertNotIn("one.txt", shown)

    def other_pushes(self, **files):
        """A bare repository as the remote of this one, and a commit there of somebody else."""
        remote, other = self.place / "remote.git", self.place / "other"
        self.git("init", "--quiet", "--bare", "--initial-branch=trunk", str(remote))
        self.git("remote", "add", "origin", str(remote)), self.git("push", "--quiet", "-u", "origin", "trunk")
        self.git("clone", "--quiet", str(remote), str(other))
        for name, text in files.items():
            (other / name.replace("__", ".")).write_text(text, encoding="utf-8")
        self.git("-C", str(other), "add", "--all")
        self.git("-C", str(other), "-c", "user.name=Other", "-c", "user.email=other@example.com", "commit", "--quiet", "-m", "From the other")
        self.git("-C", str(other), "push", "--quiet")

    def test_pull_brings_the_commits_and_the_history_shows_them(self):
        self.other_pushes(theirs__txt="one\n")
        state = self.play("run side.changes", "see side/Changes (2)", "see side/First", 'click "side/Pull"', "see side/From the other", "run side.files", "see side/theirs.txt", 'until "changes":2', "state")[0]
        self.assertEqual((state["changes"], (self.folder / "theirs.txt").read_text(encoding="utf-8")), (2, "one\n"))

    BOTH_MOVED = "see side/Both sides have new commits: 1 here and 1 on origin/trunk. They were not joined and no file was changed. Merge or rebase in the terminal"

    def test_pull_never_merges_or_rebases_by_itself(self):
        """Also with the settings that the installer of Git for Windows writes, which nobody chose for this repository."""
        self.other_pushes(theirs__txt="one\n")
        self.commit("Mine", mine__txt="one\n")
        head = self.git("rev-parse", "HEAD")
        for rebase in ("false", "true"):
            with self.subTest(rebase=rebase):
                self.git("config", "pull.rebase", rebase)
                self.play("run side.changes", "see side/Changes (2)", 'click "side/Pull"', self.BOTH_MOVED)
                self.assertEqual((self.git("rev-parse", "HEAD"), (self.folder / "theirs.txt").exists(), (self.folder / "src/kept.txt").read_text(encoding="utf-8")), (head, False, "changed\n"))
                self.assertEqual(self.git("status", "--short").split("\n"), ["M src/kept.txt", "?? new.txt"])

    def test_pull_says_which_changes_are_in_its_way(self):
        self.commit("Shared", shared__txt="one\n")
        self.other_pushes(shared__txt="theirs\n", new__txt="theirs\n")
        self.write("shared.txt", "mine\n")
        head = self.git("rev-parse", "HEAD")
        self.play("run side.changes", "see side/Changes (3)", 'click "side/Pull"', "see side/The new commits change files that have changes here which are in no commit: new.txt, shared.txt. No file was changed. Commit or discard them, and pull again")
        self.assertEqual((self.git("rev-parse", "HEAD"), *((self.folder / name).read_text(encoding="utf-8") for name in ("shared.txt", "new.txt"))), (head, "mine\n", "new\n"))

    def follow_a_silent_remote(self):
        """A remote that does not answer: the program in the place of ssh only waits."""
        for name, value in {"remote.origin.url": "ssh://example.invalid/x", "remote.origin.fetch": "+refs/heads/*:refs/remotes/origin/*", "branch.trunk.remote": "origin", "branch.trunk.merge": "refs/heads/trunk",
                            "core.sshCommand": "sleep 60 #", "ssh.variant": "simple"}.items():
            self.git("config", name, value)
        self.git("update-ref", "refs/remotes/origin/trunk", "HEAD")

    def test_pull_stops_when_the_person_says_so(self):
        self.follow_a_silent_remote()
        self.play("run side.changes", "see side/Changes (2)", 'click "side/Pull"', "see side/Stop Pull", 'click "side/Stop Pull"', "see side/The pull was stopped. No file was changed", "see side/Pull")

    def test_pull_ends_after_its_longest_time(self):
        self.follow_a_silent_remote()
        self.play("run side.changes", "see side/Changes (2)", 'click "side/Pull"', "see side/The pull was ended because it took longer than 0.02 minutes. No file was changed", extra=["--set", "git.pull-minutes=0.02"])

    def test_empty_box_of_the_message_has_a_hint(self):
        self.place.joinpath("pictures").mkdir()
        empty, written = (self.place / f"pictures/{name}.png" for name in ("empty", "written"))
        box, = self.play(*self.SHOW, "wait 5", "names", f"shot {empty.as_posix()}", "wait 3", 'click "side/##message"', "type .", "wait 5", f"shot {written.as_posix()}", "wait 3")
        x, y = place(box, "side/##message")

        def letters(file):
            step, rows = pixels(file, y + 10)
            return sum(max(row[at:at + 3]) > 60 for row in rows[y - 25:y + 5] for at in range((x - 110) * step, (x + 60) * step, step))

        self.assertGreater(letters(empty), 200)
        self.assertLess(letters(written), 100)


class PaletteTest(FolderTest):
    def play(self, *steps, **options):
        """Without the explorer, which shows the same names."""
        return super().play("run view.side", *steps, **options)

    def setUp(self):
        super().setUp()
        self.write("src/main_window.txt", "one\ntwo\nthree\n")
        self.write("src/other.txt", "")

    def test_file_is_found_by_some_of_its_letters(self):
        state = self.play('click "##title/##search"', "wait 5", "type mawi", "see main_window.txt", "key enter", "wait 5", "state")[0]
        self.assertEqual((state["document"], state["dirty"]), ("src/main_window.txt", False))

    def test_line_after_the_name_and_alone(self):
        far, back = self.play("key ctrl+p", "wait 5", "type main:3", "see main_window.txt", "key enter", "wait 5", "state", "key ctrl+p", "wait 5", "type :2", "key enter", "wait 5", "state")
        self.assertEqual((far["line"], back["line"], back["document"]), (3, 2, "src/main_window.txt"))

    def test_commands_keep_their_mark_when_the_person_types(self):
        state = self.play("key ctrl+shift+p", "wait 5", "type toggle panel", "see Toggle Panel", "key enter", "wait 5", "state")[0]
        self.assertEqual(state["bottom"], "terminal")

    def test_arrows_choose_and_go_around(self):
        self.write("same_1.txt", ""), self.write("same_2.txt", "")
        choose = "key ctrl+p", "wait 5", "type same_", "see same_2.txt"
        states = self.play(*choose, "key downarrow", "key enter", "wait 5", "state", "run file.close", *choose, "key uparrow", "key enter", "wait 5", "state")
        self.assertEqual([state["document"] for state in states], ["same_2.txt", "same_2.txt"])

    def test_open_tabs_come_first_and_escape_changes_nothing(self):
        shown, after = self.play("open src/other.txt", "run tools.settings", "key ctrl+p", "wait 5", "names", "type hhh", "key delete", "key escape", "wait 5", "state")
        results = [name for where, name, _, _ in shown["names"] if where.startswith("##Popup") and not name.startswith("##")]
        self.assertEqual(results, ["Settings", "other.txt"])
        self.assertEqual((after["documents"], after["unsaved"]), (["src/other.txt", "Settings"], []))


class SettingsTest(FolderTest):
    """Defaults, then the file of the user, then the file of the open folder."""
    ROW = 'click "center/##search"', "type code.text-size", "wait 5"
    OPEN = "run tools.settings", "wait 5", *ROW
    MORE = 'click "center/More"'
    OF_THE_FOLDER = 'click "center/Folder"'

    def setUp(self):
        super().setUp()
        self.store.mkdir()
        self.user, self.own = self.store / "settings.json", self.folder / ".nexteditor/settings.json"
        self.own.parent.mkdir()

    @staticmethod
    def read(path):
        return json.loads(path.read_text(encoding="utf-8"))

    def values(self, *steps):
        """The settings that are not the default, after the steps."""
        found = self.play_remembering(*steps, "state")[-1]["settings"]
        found.pop("rulebook.install")
        return found

    def test_folder_wins_over_the_user(self):
        self.user.write_text('{"code.text-size": 16, "code.minimap": false}', encoding="utf-8")
        self.own.write_text('{"code.text-size": 18}', encoding="utf-8")
        self.assertEqual(self.values(), {"code.text-size": 18, "code.minimap": False})

    def test_folder_does_not_decide_what_an_agent_may_do(self):
        self.own.write_text('{"agent.permission": "Auto mode", "agent.bypass": true, "code.minimap": false}', encoding="utf-8")
        self.assertEqual(self.values(), {"code.minimap": False})
        self.user.write_text('{"agent.permission": "Plan mode"}', encoding="utf-8")
        self.assertEqual(self.values(), {"agent.permission": "Plan mode", "code.minimap": False})
        of_user, of_folder = self.play_remembering("run tools.settings", "wait 5", 'click "center/##search"', "type agent.bypass", "wait 5", "state", self.OF_THE_FOLDER, "wait 5", "state")
        self.assertEqual((of_user["shown"], of_folder["shown"], of_folder["layer"]), (1, 0, "folder"))

    def test_folder_does_not_decide_who_controls_the_editor_or_what_a_terminal_runs(self):
        # An agent can write the file of the folder: with these it would let other programs in, or choose the program of a terminal.
        chosen, other = ("Command Prompt", "WSL") if os.name == "nt" else ("bash", "sh")
        self.user.write_text(json.dumps({"remote.enabled": False, "terminal.shell": chosen}), encoding="utf-8")
        self.own.write_text(json.dumps({"remote.enabled": True, "remote.patience": 600, "terminal.shell": other, "code.minimap": False}), encoding="utf-8")
        self.assertEqual(self.values(), {"remote.enabled": False, "terminal.shell": chosen, "code.minimap": False})

    def test_zoom_makes_the_whole_interface_larger_and_stays(self):
        def zoom(*keys):
            return [step for key in keys for step in (f"key {key}", "wait 5")]

        def edit_menu(names):
            return next(where for panel, name, *where in names["names"] if panel == "##title" and name == "Edit")
        # VS Code steps of 20 percent, and the menus of the title grow with it.
        small, large = (state for state in self.play_remembering("names", *zoom("ctrl+="), "names") if "names" in state)
        self.assertGreater(edit_menu(large)[0], edit_menu(small)[0] * 1.15)
        self.assertEqual(self.read(self.user), {"appearance.scale": 120})
        # It comes back with the editor. + is Shift and = on most keyboards, and the keypad has its own keys.
        self.assertEqual(self.values(*zoom("ctrl+shift+=", "ctrl+keypadadd")), {"appearance.scale": 175})
        self.assertEqual(self.values(*zoom("ctrl+-", "ctrl+keypadsubtract", "ctrl+shift+-", "ctrl+-")), {"appearance.scale": 85})
        # With the keyboard in the box of a search too, as in any field.
        self.assertEqual(self.values("run tools.settings", "wait 5", 'click "center/##search"', *zoom("ctrl+0")), {})
        self.assertEqual(self.read(self.user), {})

    def test_change_goes_to_the_file_of_its_layer_and_undo_takes_it_back(self):
        self.play_remembering(*self.OPEN, self.MORE, "wait 5")
        self.assertEqual((self.read(self.user), self.own.exists()), ({"code.text-size": 15}, False))
        self.play_remembering(*self.OPEN, self.OF_THE_FOLDER, "wait 5", self.MORE, "wait 5")
        self.assertEqual((self.read(self.user), self.read(self.own)), ({"code.text-size": 15}, {"code.text-size": 16}))
        self.play_remembering(*self.OPEN, self.MORE, "wait 5", "key ctrl+z", "wait 5")
        self.assertEqual(self.read(self.user), {"code.text-size": 15})

    def test_reset_goes_back_to_the_layer_below(self):
        self.user.write_text('{"code.text-size": 16}', encoding="utf-8")
        self.own.write_text('{"code.text-size": 20}', encoding="utf-8")
        self.play_remembering(*self.OPEN, self.OF_THE_FOLDER, "wait 5", 'click "Go back to the user: 16 px"', "wait 5")
        self.assertEqual((self.read(self.own), self.read(self.user)), ({}, {"code.text-size": 16}))

    def test_broken_file_is_kept_as_it_is(self):
        for file, layer in ((self.user, ()), (self.own, (self.OF_THE_FOLDER, "wait 5"))):
            with self.subTest(file=file.name, layer=layer):
                file.write_text('{"code.text-size": ', encoding="utf-8")
                state = self.play_remembering(*self.OPEN, *layer, self.MORE, "wait 5", "state")[0]
                self.assertEqual(file.read_text(encoding="utf-8"), '{"code.text-size": ')
                self.assertTrue(any("cannot be read" in line for line in state["lines"]), state["lines"])

    def test_corrected_file_counts_at_once(self):
        self.own.write_text("{", encoding="utf-8")
        ed = self.start()
        self.own.write_text('{"code.text-size": 19}', encoding="utf-8")
        wait_until(lambda: ed.settings(search="code.text-size")["Code editor"][0]["value"] == 19, 10)

    def test_what_this_version_does_not_know_stays_in_the_file(self):
        self.user.write_text('{"of.the-future": 7, "code.minimap": "big", "code.indent": 99}', encoding="utf-8")
        self.assertEqual(self.values(*self.OPEN, self.MORE, "wait 5"), {"code.text-size": 15, "code.indent": 8})
        self.assertEqual(self.read(self.user), {"of.the-future": 7, "code.minimap": "big", "code.indent": 8, "code.text-size": 15})

    def test_shortcut_is_recorded_with_the_signs_of_the_keyboard(self):
        find = "run tools.settings", "wait 5", 'click "center/##search"', "type shortcut.view.bottom", "wait 5"
        recording, after = self.play_remembering(*find, 'click "center/Ctrl+J"', "wait 3", "state", "key ctrl+.", "wait 5", "key ctrl+.", "state")
        self.assertEqual((recording["recording"], after["recording"], after["bottom"]), ("shortcut.view.bottom", "", "terminal"))
        self.assertEqual(self.read(self.user), {"shortcut.view.bottom": "Ctrl+."})
        self.play_remembering(*find, 'click "center/Ctrl+."', "wait 3", "key escape", "wait 3")
        self.assertEqual(self.read(self.user), {"shortcut.view.bottom": "Ctrl+."})
        self.play_remembering(*find, 'click "center/Ctrl+."', "wait 3", "key backspace", "wait 3")
        self.assertEqual(self.read(self.user), {"shortcut.view.bottom": ""})

    def test_longer_names_of_keys_still_count(self):
        self.user.write_text('{"shortcut.view.bottom": "Ctrl+Period"}', encoding="utf-8")
        self.assertEqual(self.play_remembering("key ctrl+.", "state")[0]["bottom"], "terminal")


class DeclarationTest(unittest.TestCase):
    def test_every_setting_is_used_and_every_used_one_is_declared(self):
        """A setting that changes nothing, or a value of the code that is in no list, is found here."""
        sections = json.loads((ROOT / "settings/editor-default.json").read_text(encoding="utf-8"))["sections"]
        declared = {setting["id"] for section in sections for setting in section["settings"]}
        code = "".join(path.read_text(encoding="utf-8") for path in (ROOT / "src").rglob("*") if path.suffix in (".cpp", ".h"))
        self.assertEqual({setting for setting in declared if f'"{setting}"' not in code}, set())
        used = set(re.findall(r'(?:On|Number|Text|Choice|Find)\("([a-z0-9]+\.[a-z-]+)"\)', code))
        self.assertGreater(len(used), 20)
        self.assertEqual(used - declared, set())


class BlockTest(FolderTest):
    """The bar of activities, the blocks around the document, their sizes and the status bar."""

    def test_activity_changes_the_side_bar_and_a_second_click_closes_it(self):
        states = self.play('click "activity/Search"', "state", 'click "activity/Source Control"', "state", 'click "activity/Source Control"', "state", 'click "activity/Explorer"', "state")
        self.assertEqual([state["side"] for state in states], ["search", "changes", "none", "files"])

    def test_switches_of_the_title_and_their_keys(self):
        self.write("a.txt", "a\n")

        def blocks(state):
            return state["side"], state["bottom"], state["document"]
        clicked, pressed = self.play("open a.txt", 'click "##title/Toggle Primary Side Bar"', 'click "##title/Toggle Panel"', 'click "##title/Toggle Agent"', "wait 5", "state", "key ctrl+b", "key ctrl+j", "key ctrl+alt+b", "wait 5", "state")
        self.assertEqual((blocks(clicked), blocks(pressed)), (("none", "terminal", "agent:1"), ("files", "none", "a.txt")))

    def test_same_key_shows_a_panel_and_hides_it(self):
        states = self.play("key ctrl+shift+m", "state", "key ctrl+shift+u", "state", "key ctrl+shift+u", "state", "key ctrl+`", "state", "key ctrl+`", "state", "key ctrl+shift+u", 'click "bottom/Problems"', "state", 'click "bottom/Hide Panel"', "state")
        self.assertEqual([state["bottom"] for state in states], ["problems", "output", "none", "terminal", "none", "problems", "none"])

    def test_problem_goes_to_its_line(self):
        self.write("broken.py", "one = 1\nif one\n")
        opened, there = self.play("open broken.py", 'until "problems":1', "wait 5", 'click "##status/Problems"', "wait 5", "names", "key ctrl+home", 'click "bottom/expected \':\'"', "wait 5", "state")
        self.assertIn("expected ':'", names(opened, "bottom"))
        self.assertEqual((there["line"], there["bottom"]), (2, "problems"))

    def test_edges_of_the_blocks_move(self):
        before, after = self.play("run panel.output", "wait 5", "names", 'drag "##workbench/##side-edge" 450 500', 'drag "##workbench/##bottom-edge" 700 500', "wait 5", "names")
        self.assertAlmostEqual(place(after, "side/Refresh Explorer")[0] - place(before, "side/Refresh Explorer")[0], 118, delta=4)
        self.assertLess(place(after, "bottom/Output")[1], 540)

    def test_small_window_still_shows_every_block(self):
        """Windows does not make it smaller than the least size that the editor asks for."""
        self.write("a.txt", "a\n")
        shown, state = self.play("run panel.problems", "open a.txt", "run agent.focus", "wait 10", 'click "center/a.txt"', "wait 5", "type x", "names", "state", "run tools.settings", "wait 5", "run tools.plugins", "wait 5", "run tools.learning", "wait 5",
                                 "key ctrl+p", "wait 5", extra=["--size", "200x120"])
        left, top, right, bottom = state["window"]
        self.assertLess((right - left, bottom - top), (1000, 700))
        self.assertEqual([name for _, name, x, y in shown["names"] if not (0 <= x <= right - left and 0 <= y <= bottom - top)], [])
        self.assertLessEqual({"activity", "side", "center", "center2", "bottom"}, {where for where, *_ in shown["names"]})
        self.assertEqual(state["lineText"], "xa")

    def test_status_tells_the_place_in_the_file(self):
        self.write("a.txt", "one\r\ntwo\r\n")
        first, second = self.play("open a.txt", "wait 5", "names", "key ctrl+end", "wait 5", "names")
        self.assertIn("Ln 1, Col 1", names(first, "##status"))
        self.assertIn("Ln 3, Col 1", names(second, "##status"))

    def test_menu_runs_a_command_and_shows_what_is_available(self):
        self.write("a.txt", "a\n")
        state = self.play("open a.txt", "wait 5", 'click "##title/File"', "wait 5", 'click "Close Editor"', "wait 5", "state")[0]
        self.assertEqual(state["documents"], [])


def width_of_the_screen():
    if os.name == "nt":
        return ctypes.WinDLL("user32").GetSystemMetrics(0)
    x11 = ctypes.CDLL("libX11.so.6")
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XDisplayWidth.argtypes, x11.XCloseDisplay.argtypes = [ctypes.c_void_p, ctypes.c_int], [ctypes.c_void_p]
    display = x11.XOpenDisplay(None)
    width = x11.XDisplayWidth(display, 0)
    x11.XCloseDisplay(display)
    return width


class FileTest(FolderTest):
    """Files that come from outside, or go away."""

    def drop(self, process, files):
        """What the Explorer of Windows does when files are dropped on the window of this process."""
        user, kernel = ctypes.WinDLL("user32"), ctypes.WinDLL("kernel32")
        kernel.GlobalAlloc.restype = kernel.GlobalLock.restype = ctypes.c_void_p
        kernel.GlobalAlloc.argtypes = [wintypes.UINT, ctypes.c_size_t]
        kernel.GlobalLock.argtypes = kernel.GlobalUnlock.argtypes = [ctypes.c_void_p]
        user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, ctypes.c_void_p, ctypes.c_void_p]
        data = struct.pack("<IiiII", 20, 700, 300, 0, 1) + ("\0".join(map(str, files)) + "\0\0").encode("utf-16-le")
        memory = kernel.GlobalAlloc(0x42, len(data))  # movable, and zero at first
        ctypes.memmove(kernel.GlobalLock(memory), data, len(data))
        kernel.GlobalUnlock(memory)
        windows = []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def look(window, _):
            owner = wintypes.DWORD()
            user.GetWindowThreadProcessId(wintypes.HWND(window), ctypes.byref(owner))
            if owner.value == process and user.GetWindowLongW(wintypes.HWND(window), -20) & 0x10:  # it accepts files
                windows.append(window)
            return True

        user.EnumWindows(look, 0)
        self.assertEqual(len(windows), 1)
        self.assertTrue(user.PostMessageW(windows[0], 0x233, memory, None))

    @on_windows
    def test_dropped_files_open_in_tabs(self):
        inside, outside = self.write("a.txt", "a\n"), self.place / "outside.txt"
        outside.write_text("b\n", encoding="utf-8")
        ed = self.start(remembers=False)
        self.drop(ed.process, [inside, outside])
        wait_until(lambda: [each["path"] for each in ed.documents()] == ["a.txt", outside.as_posix()], 10)

    def test_file_that_does_not_exist_is_told(self):
        state = self.play("open none.txt", "state")[0]
        self.assertEqual((state["documents"], state["log"]), ([], "none.txt does not exist"))

    def test_deleted_file_stays_on_the_screen_and_can_be_saved(self):
        file = self.write("a.txt", "a\n")
        ed = self.start(remembers=False)
        ed.open(path="a.txt")
        file.unlink()
        ed.window_input(steps=["wait 90"])
        self.assertEqual(ed.read("a.txt"), "a\n\n")
        ed.change_code(path="a.txt", changes=[{"old": "a", "new": "b"}])
        ed.save()
        self.assertEqual(file.read_text(encoding="utf-8"), "b\n")


class StartTest(FolderTest):
    """How the program starts, and what it says when it does not."""

    @staticmethod
    def run_program(*arguments):
        return subprocess.run([str(PROGRAM), *map(str, arguments)], capture_output=True, encoding="utf-8", timeout=30, check=False)

    @on_windows
    def test_the_picture_follows_a_window_that_its_own_button_makes_larger(self):
        """The new size comes while the window is drawn. It was dropped, and Windows stretched the picture of before over the window."""
        shot = self.folder / "large.png"
        self.play('click "Maximize"', "wait 10", f"shot {shot.as_posix()}", "wait 5", "state")
        screen = wintypes.RECT()
        ctypes.windll.user32.SystemParametersInfoW(0x30, 0, ctypes.byref(screen), 0)  # the part of the screen without the task bar
        self.assertEqual(struct.unpack(">II", shot.read_bytes()[16:24]), (screen.right - screen.left, screen.bottom - screen.top))

    def test_files_of_the_command_line_open_in_tabs(self):
        file = self.write("a.txt", "a\n")
        states = play("state", folder=self.folder, extra=[str(file)]) + play("state", extra=[str(file)])
        self.assertEqual([(state["folder"], state["documents"]) for state in states], [("folder", ["a.txt"]), ("", [file.as_posix()])])

    def test_without_a_folder_the_window_works(self):
        shown, page = play("wait 5", "names", 'click "center/##view.commands"', "wait 5", "type settings", "see Settings", "key enter", "wait 5", "run side.search", "run side.changes", "run panel.problems", "wait 5", "state")
        self.assertIn("Open Folder", names(shown, "side"))
        self.assertEqual((page["folder"], page["document"]), ("", "Settings"))

    def test_windows_without_a_folder_are_in_the_menu_and_on_the_start_page(self):
        page, menu = self.play("wait 5", "names", 'click "File"', "wait 5", "names")
        self.assertLessEqual({"##file.new", "##file.open", "##file.open-folder", "##file.new-window"}, {name for _, name, _, _ in page["names"]})
        self.assertLessEqual({"New File", "New Window", "Save As...", "Close Folder"}, {name for _, name, _, _ in menu["names"]})

    def test_keys_of_two_steps_close_the_folder(self):
        self.write("a.txt", "a\n")
        state = self.play("wait 5", "open a.txt", "wait 5", "type x", "wait 5", "key ctrl+k", "key f", "wait 5", "state")[0]
        self.assertEqual((state["asks"], state["lineText"]), (True, "xa"))

    def test_what_cannot_be_opened_is_refused_with_the_reason(self):
        for reason, arguments in (("There is no file or folder at", [self.folder / "none"]), ("Only one folder", [self.folder, self.place]), ("--jump was not understood", ["--jump"])):
            with self.subTest(reason=reason):
                done = self.run_program("--hidden", *arguments)
                self.assertEqual((done.returncode, reason in done.stdout), (2, True), done.stdout)

    def test_help_names_every_option(self):
        text = self.run_program("--help").stdout
        for option in ("--empty", "--new-window", "--register", "--operations", "--set", "--settings", "--step", "--github", "--claude"):
            self.assertIn(option, text)

    def test_window_is_the_same_after_a_reset_of_the_graphics_card(self):
        """Windows resets the card when any program hangs it. The window stayed frozen, with the editor alive behind it."""
        before, after = (self.place / f"{name}.png" for name in ("before", "after"))
        self.play("wait 60", f"shot {before.as_posix()}", "wait 3", "lose-card", "wait 400", f"shot {after.as_posix()}", "wait 3")
        self.assertGreater(before.stat().st_size, 10000)
        self.assertEqual(before.read_bytes(), after.read_bytes())


class CrashTest(FolderTest):
    """The report that is left when the editor itself breaks."""

    def break_with(self, *steps):
        reports = self.store / "reports/crashes"
        known = set(reports.glob("*")) if reports.exists() else set()
        process = subprocess.run(command("wait 20", *steps, folder=self.folder, extra=["--settings", str(self.store)]), stdout=subprocess.DEVNULL, timeout=60, check=False)
        self.assertNotEqual(process.returncode, 0)
        made = set(reports.glob("*")) - known
        self.assertEqual(len(made), 1)
        folder = made.pop()
        return folder, (folder / "crash.txt").read_text(encoding="utf-8")

    def test_report_says_what_broke_and_what_the_person_did(self):
        folder, text = self.break_with('click "activity/Search"', "run view.bottom", "break memory")
        self.assertIn("What:    Wrote to memory that is not there", text)
        # Windows knows the lines of the source. Linux gives the address in the program, for addr2line.
        place = r"\({}:\d+\)" if os.name == "nt" else r"\(nexteditor \+ 0x[0-9A-F]+\)"
        self.assertRegex(text, r"Where:   next::CrashOnPurpose  " + place.format("crash_report.cpp"))
        self.assertRegex(text, r"next::Driver::\w+  " + place.format("driver.cpp"))
        self.assertRegex(text, r"button 0 at \d+ \d+ in ##workbench/##activity")
        self.assertIn("view.bottom", (folder / "editor.log").read_text(encoding="utf-8"))
        if os.name == "nt":
            self.assertEqual((folder / "crash.dmp").read_bytes()[:4], b"MDMP")

    def test_other_ways_to_break_leave_a_report_too(self):
        for kind, expected in {"exception": "nobody caught: exception on purpose", "stack": "stack overflow", "abort": "(abort)"}.items():
            with self.subTest(kind=kind):
                text = self.break_with(f"break {kind}")[1]
                self.assertIn(expected, text)
                self.assertRegex(text, r"Where:   next::")

    def test_editor_that_opens_again_shows_the_report_once(self):
        folder = self.break_with("break memory")[0]
        shown, closed = self.play("state", "key escape", "wait 5", "state", extra=("--after-crash", str(folder)))
        self.assertIn("CrashOnPurpose", shown["crashReport"])
        self.assertIsNone(closed["crashReport"])


def windows_of(process, kind):
    """The windows of Windows of this process with this class, also those that nobody sees."""
    user, found = ctypes.WinDLL("user32"), []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def look(window, _):
        owner, name = wintypes.DWORD(), ctypes.create_unicode_buffer(100)
        user.GetWindowThreadProcessId(wintypes.HWND(window), ctypes.byref(owner))
        user.GetClassNameW(wintypes.HWND(window), name, 100)
        if (owner.value, name.value) == (process, kind):
            found.append(wintypes.HWND(window))
        return True

    user.EnumWindows(look, 0)
    return found


class GroupTest(FolderTest):
    """Groups of tabs side by side and one under the other, as in VS Code, with the conversations of the agent as tabs."""
    OPEN = "open a.txt", "open b.txt", "open c.txt"

    def setUp(self):
        super().setUp()
        for name in ("a.txt", "b.txt", "c.txt"):
            self.write(name, name[0] + "\n")

    def groups(self, state):
        return state["layout"], state["groups"], state["activeGroup"], state["document"]

    def test_split_moves_the_tab_to_a_new_group_and_keys_go_to_each_group(self):
        split, down, first, second = self.play(*self.OPEN, "key ctrl+\\", "wait 5", "state", "run view.split-down", "wait 5", "state", "key ctrl+1", "wait 5", "state", "key ctrl+2", "wait 5", "state")
        self.assertEqual(self.groups(split), ("row[1,2]", [["a.txt", "b.txt"], ["c.txt"]], 1, "c.txt"))
        self.assertEqual(self.groups(down), ("row[1,column[2,3]]", [["a.txt", "b.txt"], ["c.txt"], []], 2, None))
        self.assertEqual(self.groups(first)[2:], (0, "b.txt"))
        self.assertEqual(self.groups(second)[2:], (1, "c.txt"))

    def test_new_tab_opens_in_the_active_group_and_a_file_open_elsewhere_is_shown_there(self):
        state, again = self.play("open a.txt", "open b.txt", "key ctrl+\\", "open c.txt", "wait 5", "state", 'click "center/a.txt"', "open c.txt", "wait 5", "state")
        self.assertEqual(self.groups(state), ("row[1,2]", [["a.txt"], ["b.txt", "c.txt"]], 1, "c.txt"))
        self.assertEqual(self.groups(again), ("row[1,2]", [["a.txt"], ["b.txt", "c.txt"]], 1, "c.txt"))

    def test_group_without_tabs_goes_away(self):
        closed, emptied = self.play(*self.OPEN, "key ctrl+\\", "run file.close", "wait 5", "state", "key ctrl+2", "wait 5", 'click "center2/Close Group"', "wait 5", "state")
        self.assertEqual(self.groups(closed), ("1", [["a.txt", "b.txt"]], 0, "b.txt"))
        self.assertEqual(self.groups(emptied), ("1", [["a.txt", "b.txt"]], 0, "b.txt"))

    def test_tab_moves_to_a_window_of_its_own_and_back(self):
        moved, back = self.play(*self.OPEN, "run view.move-new-window", "wait 5", "state", "run view.move-main-window", "wait 5", "state")
        self.assertEqual(self.groups(moved), ("1", [["a.txt", "b.txt"], ["c.txt"]], 1, "c.txt"))
        self.assertEqual([window["layout"] for window in moved["tabWindows"]], ["2"])
        self.assertEqual(self.groups(back), ("1", [["a.txt", "b.txt", "c.txt"]], 0, "c.txt"))
        self.assertEqual(back["tabWindows"], [])

    def test_tab_let_go_outside_of_the_window_opens_one_and_dragged_back_closes_it(self):
        out, back = self.play(*self.OPEN, 'drag "center/c.txt" 1000 -40', "wait 5", "state", 'drag "center2/c.txt" "center/a.txt"', "wait 5", "state")
        self.assertEqual((self.groups(out), len(out["tabWindows"])), (("1", [["a.txt", "b.txt"], ["c.txt"]], 1, "c.txt"), 1))
        self.assertEqual((self.groups(back), back["tabWindows"]), (("1", [["c.txt", "a.txt", "b.txt"]], 0, "c.txt"), []))

    def test_window_with_tabs_comes_back_with_the_session_and_with_its_unsaved_text(self):
        kept = "--settings", str(self.folder / "store")
        before, = self.play(*self.OPEN, "run view.move-new-window", "wait 5", "type x", "wait 90", "state", extra=kept)
        after, = self.play("wait 5", "state", extra=kept)
        self.assertEqual(before["unsaved"], ["c.txt"])
        self.assertEqual((self.groups(after), after["unsaved"], after["tabWindows"]), (self.groups(before), before["unsaved"], before["tabWindows"]))

    def test_closing_a_window_closes_its_tabs_but_what_is_not_saved_goes_to_the_main_one(self):
        moved, closed = self.play(*self.OPEN, "run view.move-new-window", "wait 5", "open b.txt", "run view.move-next-group", "wait 5", "type x", "wait 5", "state", "run view.close-window", "wait 5", "state")
        self.assertEqual(self.groups(moved)[1], [["a.txt"], ["c.txt", "b.txt"]])
        self.assertEqual((self.groups(closed), closed["unsaved"], closed["tabWindows"]), (("1", [["a.txt", "b.txt"]], 0, "b.txt"), ["b.txt"], []))

    def test_tab_gets_a_real_window_of_windows(self):
        real, lost = self.play(*self.OPEN, "run view.move-new-window", "wait 10", "state", "lose-card", "wait 20", "state", extra=("--windows",))
        self.assertEqual([window["isReal"] for window in real["tabWindows"] + lost["tabWindows"]], [True, True])
        self.assertEqual(self.groups(lost), self.groups(real))

    def test_key_after_a_click_goes_to_the_tab_of_that_window(self):
        there, here = self.play(*self.OPEN, "run view.move-new-window", "wait 10", 'click "center/b.txt"', "wait 5", 'click "center2/c.txt"', "wait 5", "type x", "wait 5", "state",
                                'click "center/b.txt"', "wait 5", "type y", "wait 5", "state", extra=("--windows",))
        self.assertEqual((there["activeGroup"], there["document"], there["unsaved"]), (1, "c.txt", ["c.txt"]))
        self.assertEqual((here["activeGroup"], here["document"], here["unsaved"]), (0, "b.txt", ["b.txt", "c.txt"]))

    def test_window_on_a_screen_that_is_gone_comes_back_on_one_that_is_there(self):
        kept = "--settings", str(self.store), "--windows"
        before, = self.play(*self.OPEN, "run view.move-new-window", "wait 90", "state", extra=kept)
        file = next(file for file in (self.store / "sessions").iterdir() if '"windows"' in file.read_text(encoding="utf-8"))
        session = json.loads(file.read_text(encoding="utf-8"))
        session["windows"][0]["place"][:2] = [90000, 90000]
        file.write_text(json.dumps(session), encoding="utf-8")
        after, = self.play("wait 20", "state", extra=kept)
        self.assertEqual(self.groups(after)[:2], self.groups(before)[:2])
        left, top, width, height = after["tabWindows"][0]["place"]
        main = after["window"]
        self.assertAlmostEqual(left + width / 2, (main[0] + main[2]) / 2, delta=2)  # over the main window
        self.assertAlmostEqual(top + height / 2, (main[1] + main[3]) / 2, delta=2)

    def test_window_that_hangs_over_the_edge_of_the_screen_stays_there(self):
        kept = "--settings", str(self.store), "--windows"
        self.play(*self.OPEN, "run view.move-new-window", "wait 90", extra=kept)
        file = next(file for file in (self.store / "sessions").iterdir() if '"windows"' in file.read_text(encoding="utf-8"))
        session = json.loads(file.read_text(encoding="utf-8"))
        session["windows"][0]["place"][:2] = place = [width_of_the_screen() - 200, 300]
        file.write_text(json.dumps(session), encoding="utf-8")
        after, = self.play("wait 20", "state", extra=kept)
        self.assertEqual(after["tabWindows"][0]["place"][:2], place)

    @on_windows
    def test_windows_closes_the_window_as_the_button_of_its_title_bar(self):
        ed = self.start("--windows", remembers=False)
        ed.window_input(steps=["wait 5"])
        for unsaved in (False, True):
            with self.subTest(unsaved=unsaved):
                ed.open(path="a.txt")
                ed.open(path="b.txt")
                ed.command("view.move-new-window")
                if unsaved:
                    ed.change_code(path="b.txt", changes=[{"old": "b", "new": "x"}])
                window, = wait_until(lambda: windows_of(ed.process, "ImGui Platform"), 10)
                user = ctypes.WinDLL("user32")
                user.GetWindow.restype = wintypes.HWND
                self.assertIsNone(user.GetWindow(window, 4), "it belongs to no other window, or it would be minimized with that one")
                self.assertTrue(user.PostMessageW(window, 0x10, 0, 0))
                wait_until(lambda: not windows_of(ed.process, "ImGui Platform"), 10, "the window is still there")
                self.assertEqual([(each["path"], each.get("unsaved", False)) for each in ed.documents()], [("a.txt", False), ("b.txt", True)] if unsaved else [("a.txt", False)])

    @on_windows
    def test_tabs_go_on_while_the_main_window_is_minimized(self):
        for is_alone in (False, True):
            with self.subTest(is_alone=is_alone):
                steps = *self.OPEN, *([] if is_alone else ["run view.move-new-window"]), "wait 20", "state", "wait 2000", "state"
                process = subprocess.Popen(command(*steps, folder=self.folder, extra=("--windows",)), stdout=subprocess.PIPE, encoding="utf-8")
                self.addCleanup(process.stdout.close)
                self.addCleanup(process.wait)
                self.addCleanup(process.kill)
                self.assertIn('"layout"', process.stdout.readline())
                window, = windows_of(process.pid, "NextEditor")
                user = ctypes.WinDLL("user32")
                style = user.GetWindowLongW(window, -16)
                user.SetWindowLongW(window, -16, style | 0x20000000)  # minimized for the editor, and never shown
                self.assertTrue(user.IsIconic(window))
                if is_alone:
                    with self.assertRaises(subprocess.TimeoutExpired, msg="nobody sees anything of it, so it rests"):
                        process.wait(10)
                    user.SetWindowLongW(window, -16, style)
                    user.PostMessageW(window, 0, 0, 0)
                self.assertEqual(process.wait(60), 0)

    def test_tab_goes_to_the_window_that_lies_over_the_main_one(self):
        """The new window is in the middle of the main one, over the text of its group."""
        moved, dragged, back = self.play(*self.OPEN, "run view.move-new-window", "wait 10", "state", 'drag "center/a.txt" "center2/c.txt"', "wait 10", "state",
                                         'drag "center2/a.txt" "center/b.txt"', "wait 10", "state", extra=("--windows",))
        self.assertEqual(self.groups(moved)[1], [["a.txt", "b.txt"], ["c.txt"]])
        self.assertEqual(self.groups(dragged), ("1", [["b.txt"], ["a.txt", "c.txt"]], 1, "a.txt"))
        self.assertEqual(self.groups(back), ("1", [["a.txt", "b.txt"], ["c.txt"]], 0, "a.txt"))

    def test_keys_of_the_groups_go_from_window_to_window(self):
        first, second = self.play(*self.OPEN, "run view.move-new-window", "wait 10", "key ctrl+1", "wait 10", "type x", "wait 5", "state", "key ctrl+2", "wait 10", "type y", "wait 5", "state", extra=("--windows",))
        self.assertEqual((first["activeGroup"], first["document"], first["unsaved"]), (0, "b.txt", ["b.txt"]))
        self.assertEqual((second["activeGroup"], second["document"], second["unsaved"]), (1, "c.txt", ["b.txt", "c.txt"]))

    def test_only_tab_leaves_the_main_window_with_a_group(self):
        moved, = self.play("open a.txt", "run view.move-new-window", "wait 5", "state")
        self.assertEqual(self.groups(moved), ("1", [[], ["a.txt"]], 1, "a.txt"))

    def test_tab_dragged_to_an_edge_makes_a_group_and_to_another_group_goes_there(self):
        edge, back = self.play(*self.OPEN, 'drag "center/c.txt" 1500 500', "wait 5", "state", 'drag "center2/c.txt" "center/a.txt"', "wait 5", "state")
        self.assertEqual(self.groups(edge), ("row[1,2]", [["a.txt", "b.txt"], ["c.txt"]], 1, "c.txt"))
        self.assertEqual(self.groups(back), ("1", [["c.txt", "a.txt", "b.txt"]], 0, "c.txt"))

    def test_command_moves_the_tab_to_a_group_that_exists(self):
        state, around, back, emptied = self.play(*self.OPEN, "key ctrl+\\", "key ctrl+1", "run view.move-next-group", "wait 5", "state", "run view.move-next-group", "wait 5", "state",
                                                 "run view.move-previous-group", "wait 5", "state", "key ctrl+1", "run view.move-next-group", "wait 5", "state")
        self.assertEqual(self.groups(state), ("row[1,2]", [["a.txt"], ["c.txt", "b.txt"]], 1, "b.txt"))
        self.assertEqual(self.groups(around), ("row[1,2]", [["a.txt", "b.txt"], ["c.txt"]], 0, "b.txt"))
        self.assertEqual(self.groups(back), ("row[1,2]", [["a.txt"], ["c.txt", "b.txt"]], 1, "b.txt"))
        self.assertEqual(self.groups(emptied), ("1", [["c.txt", "b.txt", "a.txt"]], 0, "a.txt"))
        with self.assertRaisesRegex(AssertionError, "command not available: view.move-next-group"):
            self.play("open a.txt", "run view.move-next-group")

    def test_tab_dragged_to_the_bottom_makes_a_group_under_it(self):
        state = self.play(*self.OPEN, 'drag "center/c.txt" 900 900', "wait 5", "state")[0]
        self.assertEqual(self.groups(state), ("column[1,2]", [["a.txt", "b.txt"], ["c.txt"]], 1, "c.txt"))

    def test_edge_between_groups_moves(self):
        before, after = self.play(*self.OPEN, "key ctrl+\\", "wait 5", "names", 'drag "##workbench/##group-edge" 700 500', "wait 5", "names")
        self.assertLess(place(after, "center2/c.txt")[0], place(before, "center2/c.txt")[0] - 200)

    def test_long_name_leaves_the_button_that_closes_the_tab_in_sight(self):
        name = "long-" * 20 + ".txt"
        self.write(name, "one\n")
        shown = self.play("open a.txt", f"open {name}", "key ctrl+\\", "wait 5", "names")[0]
        self.assertLess(place(shown, f"center2/Close {name}")[0], place(shown, "center2/Split Editor Right")[0])

    def test_agent_opens_as_a_tab_at_the_right_of_the_files(self):
        state, shown = self.play("open a.txt", "run agent.focus", "wait 10", "state", "names")
        self.assertEqual(self.groups(state), ("row[1,2]", [["a.txt"], ["agent:1"]], 1, "agent:1"))
        self.assertIn("New conversation", names(shown, "center2"))

    def test_three_conversations_side_by_side_and_a_file_with_two(self):
        three, mixed = self.play("run agent.focus", "wait 5", "key ctrl+\\", "wait 5", "key ctrl+\\", "wait 5", "state", "key ctrl+1", "open a.txt", "wait 5", "state")
        self.assertEqual(self.groups(three)[:2], ("row[1,2,3]", [["agent:1"], ["agent:2"], ["agent:3"]]))
        self.assertEqual((three["agentTabs"], three["agentActive"]), (3, 2))
        self.assertEqual(self.groups(mixed)[:2], ("row[1,2,3]", [["agent:1", "a.txt"], ["agent:2"], ["agent:3"]]))

    def test_closing_the_tab_of_a_conversation_closes_it(self):
        state = self.play("run agent.focus", "wait 5", "run agent.new", "wait 5", "run file.close", "wait 5", "state")[0]
        self.assertEqual((state["groups"], state["agentTabs"]), ([["agent:1"]], 1))

    def test_groups_and_their_sizes_come_back(self):
        self.play_remembering(*self.OPEN, "key ctrl+\\", "key ctrl+1", "run view.split-down", "wait 5", 'drag "##workbench/##group-edge:2" 700 500', "wait 5")
        state, shown = self.play_remembering("wait 5", "state", "names")
        self.assertEqual(self.groups(state), ("row[column[1,2],3]", [["a.txt"], ["b.txt"], ["c.txt"]], 1, "b.txt"))
        self.assertLess(place(shown, "center3/c.txt")[0], 800)


if __name__ == "__main__":
    unittest.main()
