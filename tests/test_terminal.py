"""Checks the terminal as a person uses it: where to find it, its keys on the keyboards of other countries, several shells, copy,
search, links to files, programs that take the whole screen, and which PowerShell opens.

Build first (zig build), then: python -m unittest test_terminal.py
"""
import ctypes
from ctypes import wintypes
import json
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import unittest
from unittest import mock

from editor import FolderTest, on_windows, remove
from test_rulebook import ROOT, zig

BRAZIL = 0x0416
WINDOWS = os.environ.get("SystemRoot", "C:/Windows")
# A shell that starts at once, and whose prompt is the same on every computer: that of cmd ends with a > and sh is told to.
SHELL, JOIN, CLEAR = ("Command Prompt", "&", "cls") if os.name == "nt" else ("sh", ";", "clear")
EMPTY = r'until "shell":"\n' if os.name == "nt" else 'until "shell":">"'  # cls leaves a line above the prompt
PLAIN = ("--set", f"terminal.shell={SHELL}")
os.environ["PS1"] = "> "
MENU = 'click "##title/Terminal"', "wait 5"


def has_keyboard(language):
    if os.name != "nt":
        return False
    keyboards = (ctypes.c_void_p * 32)()
    return language in [(each or 0) & 0xFFFF for each in keyboards[:ctypes.windll.user32.GetKeyboardLayoutList(32, keyboards)]]


class FindTest(FolderTest):
    """Where a person looks for the terminal."""

    def test_menu_opens_ends_and_hides_terminals(self):
        opened, two, hidden, one, none = self.play(
            *MENU, 'click "New Terminal"', 'until "shells":1', "state",
            *MENU, 'click "New Terminal With"', "wait 10", f'click "{SHELL}"', 'until "shells":2', "state",
            *MENU, 'click "Show or Hide Terminal"', "state",
            *MENU, 'click "Show or Hide Terminal"', *MENU, 'click "Kill Terminal"', 'until "shells":1', "state",
            *MENU, 'click "Kill Terminal"', "wait 5", "state", extra=PLAIN)
        self.assertEqual((opened["bottom"], opened["shellNames"], opened["shellHasKeys"]), ("terminal", [SHELL], True))
        self.assertEqual(two["shellNames"], [SHELL] * 2)
        self.assertEqual((hidden["bottom"], one["bottom"], none["bottom"]), ("none", "terminal", "none"))

    def test_button_of_the_left_bar_shows_and_hides_it(self):
        states = self.play('click "activity/Terminal"', "state", 'click "activity/Terminal"', "state", extra=PLAIN)
        self.assertEqual([state["bottom"] for state in states], ["terminal", "none"])

    def test_keys_go_by_the_place_of_the_key(self):
        self.keys_of_the_place()

    @unittest.skipUnless(has_keyboard(BRAZIL), "Windows has no keyboard of Brazil for this person")
    def test_keys_go_by_the_place_of_the_key_in_brazil(self):
        self.keys_of_the_place("keyboard 0416")
        self.assertEqual(self.play("keyboard 0416", "state")[0]["terminalKeys"], "Ctrl+'")  # the menus show the sign of that key

    def keys_of_the_place(self, *before):
        opened, hidden, again = self.play(*before, "scan 29", "wait 5", "state", "scan 29", "wait 5", "state", "key ctrl+j", "wait 5", "state", extra=PLAIN)
        self.assertEqual((opened["bottom"], hidden["bottom"], again["bottom"]), ("terminal", "none", "terminal"), (again["shells"], again["lines"]))


class UseTest(FolderTest):
    """What a person does in it each day."""

    def shell(self, *steps, **options):
        return self.play("run terminal.new", "until >", *steps, extra=PLAIN, **options)

    def test_search_goes_from_the_last_place_up(self):
        last, before, none, closed = self.shell(
            f"type echo Maçã{JOIN} echo pear{JOIN} echo maçã", "key enter", r"until \nmaçã\n", "key ctrl+f", "wait 5", "type maçã", "wait 5", "state", "key enter", "wait 5", "state",
            "type zzz", "wait 5", "state", "key escape", "wait 5", "state")
        self.assertEqual((last["shellFound"], last["shellSelected"]), ([4, 4], "maçã"))
        self.assertEqual((before["shellFound"], before["shellSelected"]), ([3, 4], "Maçã"))
        self.assertEqual((none["shellFound"], none["shellSelected"]), ([0, 0], ""))
        self.assertTrue(closed["shellHasKeys"])

    def first_row(self):
        """The mouse over the first row of the shell, near its start."""
        names = {name[1]: name[2:] for name in self.shell("names")[0]["names"] if name[0] == "bottom"}
        return f"{names['Problems'][0]} {names['New Terminal'][1] - 2}"

    def test_ctrl_and_a_click_open_a_file_at_its_line(self):
        self.write("src/main.cpp", "one\ntwo\nthree\nfour\n")
        self.write("with space/a b.py", "one\ntwo\nthree\n")
        self.write("a.txt", "one\n")
        place = self.first_row()
        # Of a compiler, of Python, of the compiler of Microsoft, a whole path (of Git Bash on Windows), of a search, and of git.
        whole = (self.folder / "src/main.cpp").as_posix()
        whole, microsoft = (f"/{whole[0].lower()}{whole[2:]}", "src\\main.cpp") if os.name == "nt" else (whole, "src/main.cpp")
        for text, document, line in (("src/main.cpp:3:5: error", "src/main.cpp", 3), ('"with space/a b.py", line 2', "with space/a b.py", 2), (f"{microsoft}(4,1): error", "src/main.cpp", 4),
                                     (f"{whole}:2", "src/main.cpp", 2), ("src/main.cpp:3:three", "src/main.cpp", 3), ("b/src/main.cpp", "src/main.cpp", 1)):
            with self.subTest(text=text):
                write = f"type {CLEAR}{JOIN} echo {text if os.name == 'nt' else shlex.quote(text)}", "key enter", f"until \"shell\":{json.dumps(text)[:-1]}", "wait 5"
                plain, opened = self.shell(*write, f"click {place}", "wait 5", "state", "hold ctrl", f"click {place}", "release ctrl", "wait 5", "state")
                self.assertEqual((plain["document"], opened["document"], opened["line"]), (None, document, line))

    def test_a_selection_is_copied_and_pasted(self):
        place = self.first_row()
        copied = self.shell(f"type {CLEAR}{JOIN} echo palavra-ação outra", "key enter", 'until "shell":"palavra', "wait 5", f"double {place}", "wait 5", "state", "key ctrl+c", "type echo [", "key ctrl+v", "type ]", "key enter", r"until \n[palavra-ação]", "state")[0]
        self.assertEqual(copied["shellSelected"], "palavra-ação")

    def test_a_paste_of_many_lines_asks_first(self):
        """What a selection over two rows copied, in a shell that runs each line as it comes."""
        self.write("two.txt", "echo first\necho second\n")
        place = self.first_row()
        x, y = (int(each) for each in place.split())
        show, first, second = ("type", "\nfirst", r"\nsecond") if os.name == "nt" else ("cat", ">first", "> second")  # sh writes behind its prompt
        copy = f"type {CLEAR}{JOIN} {show} two.txt", "key enter", 'until "shell":"echo first', "wait 5", f"drag {x - 30} {y} {x + 300} {y + 34}", "wait 5", "key ctrl+c", "wait 5", "key ctrl+v", "wait 10", "state"
        asked, cancelled, pasted = self.shell(*copy, "key escape", "wait 10", "state", "key ctrl+v", "wait 10", "key enter", f"until {second}", "state")
        for state in (asked, cancelled):
            self.assertNotIn(first, state["shell"])
        self.assertIn(first, pasted["shell"])
        self.assertTrue(pasted["shellHasKeys"] or cancelled["shellHasKeys"])

    def test_lines_of_before_stay_on_the_screen_until_the_person_goes_back(self):
        count = "for /L %i in (1,1,200) do @echo line %i" if os.name == "nt" else "for i in $(seq 200); do echo line $i; done"
        up, more, end = self.shell(f"type {count}", "key enter", r"until \nline 200\n", "wait 5", "key shift+pageup", "wait 5", "state",
                                   "key shift+pageup", "wait 5", "state", "type x", "wait 5", "state")
        self.assertEqual((up["shellAtEnd"], more["shellAtEnd"], end["shellAtEnd"]), (False, False, True))

    def test_name_of_a_terminal_comes_back_after_a_restart(self):
        rename = f'right "bottom/{SHELL}:2"', "wait 5", "key ctrl+a", "type server", "key enter", "wait 5"
        named = self.play_remembering("run terminal.new", "run terminal.new", "wait 5", *rename, "state", extra=PLAIN)[0]
        self.assertEqual(named["shellNames"], [SHELL, "server"])
        self.assertEqual(self.play_remembering("run panel.terminal", "run panel.terminal", "wait 5", "state", extra=PLAIN)[0]["shellNames"], [SHELL, "server"])

    def test_clear_leaves_an_empty_screen(self):
        before, after = self.shell("type echo first-line", "key enter", r"until \nfirst-line", "state", "run terminal.clear", EMPTY, "until >", "state")
        self.assertIn("first-line", before["shell"])
        self.assertNotIn("first-line", after["shell"])
        self.assertIn(">", after["shell"])


# The edge of the side bar is what makes the panel narrow and wide again.
# How many columns that gives depends on the font, which is not the same on every Linux: 3 is of 31, and 1 is of 156.
COLUMNS_NARROW, COLUMNS_WIDE, WIDTHS = ("31", "158", "[45,93]") if os.name == "nt" else ("3", "1", "[4")
NARROW = 'drag 332 300 1300 300', "wait 5", "later 1", f'until "shellColumns":{COLUMNS_NARROW}', "wait 20"
WIDE = 'drag 1300 300 332 300', "wait 5", "later 1", f'until "shellColumns":{COLUMNS_WIDE}', "wait 20"
LONG = "".join(f"{i:03}-" for i in range(1, 27))


class WidthTest(FolderTest):
    """Long lines when the panel gets another width. The terminal of Windows draws its screen again, and nothing may be there twice."""

    def rows(self, state):
        return [row.rstrip() for row in state["shell"].split("\n")]

    def change_width(self, shell, *steps):
        """Prints a long line, and looks at it wide, narrow and wide again."""
        return self.play("run terminal.new", *steps, f"type echo {LONG}", "key enter", f"until \\n{LONG}", "wait 20", "state", *NARROW, "state", *WIDE, "state", *("key enter", "wait 5") * 16, "wait 30", "state", extra=("--set", f"terminal.shell={shell}"))

    def check_width(self, shell, prompt):
        wide, narrow, again, later = self.change_width(shell, f"until {prompt}")
        self.assertIn(LONG, self.rows(wide))
        self.assertNotIn(LONG, self.rows(narrow))
        # The line that was typed and the one that came.
        for state in (wide, narrow, again, later):
            self.assertEqual("".join(self.rows(state)).count(LONG), 2, state["shell"])
        # A line of which the top of the screen showed only the end is whole again once all of it left the screen.
        self.assertEqual(self.rows(later).count(LONG), 1, later["shell"])

    def test_long_lines_in_the_plain_shell(self):
        self.check_width(SHELL, ">")

    @on_windows
    def test_long_lines_in_powershell(self):
        self.check_width("PowerShell", ">")

    @unittest.skipUnless(shutil.which("bash", path="C:/Program Files/Git/bin"), "There is no Git Bash")
    def test_long_lines_in_git_bash(self):
        self.check_width("Git Bash", "$")

    def count(self, last):
        """Types a loop that writes this many long lines with their numbers."""
        line = f"%i-{'a' * 60}-{'b' * 60}"
        return f"type for /L %i in (1,1,{last}) do @echo ^<{line}^>" if os.name == "nt" else f'type for i in $(seq {last}); do echo "<{line.replace("%", "$")}>"; done', "key enter"

    def numbers(self, *steps):
        """The numbers of the lines that are there after the steps, each line whole."""
        text = self.play("run terminal.new", "until >", *steps, "state", extra=(*PLAIN, "--set", "terminal.kept-lines=100000"))[0]["shell"].replace("\n", "")
        return [int(number) for number in re.findall(r"<(\d+)-a{60}-b{60}>", text)]

    def test_lines_that_left_the_screen_are_wrapped_too(self):
        lines = *self.count(200), f"until <200-{'a' * 60}", "wait 5"
        self.assertEqual(self.numbers(*lines, *NARROW), [*range(1, 201)])
        self.assertEqual(self.numbers(*lines, *NARROW, *WIDE), [*range(1, 201)])

    def test_nothing_is_lost_or_twice_when_the_width_changes_while_text_comes(self):
        lines = *self.count(3000), "until <100-"
        self.assertEqual(self.numbers(*lines, *(*NARROW, *WIDE) * 3, "until <3000-", "wait 5"), [*range(1, 3001)])

    def test_text_that_comes_with_the_new_width_moves_the_lines_before_it(self):
        """The last line has no end yet, so Windows sends it only when it draws its screen again."""
        script = self.write("lines.py", f"import sys\nfor i in range(1, 3001):\n    sys.stdout.write(f'\\n<{{i}}-{'a' * 60}-{'b' * 60}>')\n    sys.stdout.flush()\n")
        run = f'type "{sys.executable}" {script.name}', "key enter", "until <100-"
        self.assertEqual(self.numbers(*run, *(*NARROW, *WIDE) * 3, "until <3000-", "wait 5"), [*range(1, 3001)])

    def test_selection_and_search_stay_at_their_text(self):
        states = self.play("run terminal.new", "until >", f"type echo {LONG}", "key enter", f"until \\n{LONG}", "wait 5", "key ctrl+f", "wait 5", "type 023-024", "wait 5", "state", *NARROW, "state", *WIDE, "state", extra=PLAIN)
        self.assertEqual([state["shellSelected"] for state in states], ["023-024"] * 3)
        self.assertEqual([state["shellFound"] for state in states], [[2, 2]] * 3)

    def test_a_line_comes_back_whole_after_a_restart(self):
        self.play_remembering(NARROW[0], "run terminal.new", "until >", "wait 20", f"type echo {LONG}", "key enter", r"until \n001-002", "wait 20", WIDE[0], "wait 5", extra=PLAIN)
        again = self.play_remembering("wait 20", "later 1", "wait 20", "state", extra=PLAIN)[0]
        self.assertIn(LONG, self.rows(again))


@on_windows
class StreamTest(unittest.TestCase):
    """What the terminal of Windows sends around a new size, byte for byte, as it was recorded. No program and no clock are part of
    it, so a line that gets lost here gets lost each time. It builds only the screen of the terminal, not the editor."""
    PLACE = ROOT / f"zig-out/tests/terminal-{os.getpid()}"
    @classmethod
    def setUpClass(cls):
        cls.PLACE.mkdir(parents=True, exist_ok=True)
        cls.addClassCleanup(shutil.rmtree, cls.PLACE)
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/imgui",
                        "tests/terminal_probe.cpp", "src/terminal/terminal_screen.cpp", "-o", cls.PLACE / "probe.exe"], cwd=ROOT, check=True)

    @staticmethod
    def wrap(lines, columns):
        """The rows of the lines, each with whether its line ends there."""
        return [(line[at:at + columns], at + columns >= len(line)) for line in lines for at in range(0, max(len(line), 1), columns)]

    def lines_after(self, lines, unseen, later, old, new, end=""):
        """The lines that the terminal has after it showed `lines`, got another size and drew its screen again with `unseen` on it.
        Both sizes are columns and rows. The end of the last row can be sent in two parts, and then the second is still of the old
        size: `end` is "return" when the first part has the return, and "full" when the last line fills its row and goes on in the
        next one. The lines have to be the same at each place where the size can have been asked."""
        (columns, height), (new_columns, new_height) = old, new
        start = "\r\n".join(lines) + ("\r" if end == "return" else "")
        if end == "full":
            start = start[:columns - len(lines[-1])]
        # The rows of before that are on the screen.
        rows = self.wrap(lines, columns)[-(height - (1 if end == "return" else 0)):]
        there = "".join(text + ("\n" if is_end else "") for text, is_end in rows).removesuffix("\n").split("\n")
        drawn = self.wrap([*there, *unseen], new_columns)[-new_height:]
        again = "".join(text + ("\x1b[K\r\n" if is_end else "") for text, is_end in drawn).removesuffix("\r\n")
        again += "\r\n\x1b[K" * (new_height - len(drawn)) + f"\x1b[{len(drawn)};{len(drawn[-1][0]) + 1}H"
        second = (f"\x1b[{new_height};1H" if new_height < height else "") + "\n" if end else ""
        text = f"{start}\x1b[?25l\x1b[8;{new_height};{new_columns}t{second}\x1b[H{again}\x1b[?25h" + "".join("\r\n" + line for line in later)
        results = {subprocess.run([self.PLACE / "probe.exe", *map(str, (columns, height, place, new_columns, new_height))], input=text.encode(), capture_output=True, check=True, timeout=60).stdout.decode()
                   for place in (len(start) - 300, len(start) - 1, len(start))}
        self.assertEqual(len(results), 1)
        return results.pop().replace("\r", "").rstrip("\n").split("\n")

    def test_each_line_is_there_once_after_a_new_size(self):
        numbered = [f"<{i}-{'a' * 60}-{'b' * 60}>" for i in range(101, 141)]
        sizes = ((158, 13), (31, 13)), ((31, 13), (158, 13)), ((158, 13), (100, 13)), ((100, 13), (158, 13)), ((158, 13), (31, 8)), ((100, 13), (31, 8)), ((100, 13), (80, 8)), ((31, 8), (158, 13)), ((158, 13), (158, 8))
        for old, new in sizes:
            for end in ("", "return", "full") if old[0] == 100 else ("", "return"):
                # Windows never sends the unseen text that is more than its new screen.
                for unseen in range(1 if end == "return" else 0, 3 if len(self.wrap(numbered[:2], new[0])) <= new[1] else 2):
                    with self.subTest(old=old, new=new, end=end, unseen=unseen):
                        self.assertEqual(self.lines_after(numbered[:30], numbered[30:30 + unseen], numbered[30 + unseen:], old, new, end), numbered)

    def test_lines_that_are_all_the_same_keep_their_count(self):
        same = ["." * 125] * 40
        for end in ("", "return"):
            unseen = int(end == "return")
            self.assertEqual(self.lines_after(same[:30], same[:unseen], same[30 + unseen:], (158, 13), (31, 13), end), same)

    def test_what_was_shown_stays_when_more_than_a_screen_came(self):
        """Windows never sends the lines that left its screen before it was drawn. Those that it had sent stay."""
        numbered = [f"<{i}-{'a' * 60}-{'b' * 60}>" for i in range(101, 141)]
        there = self.lines_after(numbered[:20], numbered[20:35], numbered[35:], (158, 13), (31, 13))
        self.assertEqual(there[:20], numbered[:20])
        self.assertEqual(there[-7:], numbered[-7:])


class SignTest(FolderTest):
    """Signs that the font of the terminal does not have."""

    def test_signs_of_usual_tools_have_a_font(self):
        state = self.play("run terminal.new", "until >", "type echo ✓ ✔ ✗ ❯ ➜ ⠋ ✅ ⚡ ✨ 🚀 ⚠️", "until 🚀 ⚠", "wait 30", "state", extra=PLAIN)[0]
        self.assertIn("✓ ✔ ✗ ❯ ➜ ⠋ ✅ ⚡ ✨ 🚀", state["shell"])
        self.assertLessEqual(state["shellMissingSigns"], 0 if os.name == "nt" else 1)  # Ubuntu has the rocket only in colors, which the editor cannot draw

    @on_windows
    def test_the_cursor_goes_over_signs_of_two_cells(self):
        """The terminal of Windows says where the cursor goes, so both have to give a sign the same width."""
        for sign in ("日本", "⚡", "✨🚀", "✓"):
            with self.subTest(sign=sign):
                state = self.play("run terminal.new", "until >", f"type echo {sign}xz", f"until >echo {sign}xz", "wait 5", "key leftarrow", "wait 5", "type y", "until xyz", "wait 5", "state", extra=PLAIN)[0]
                self.assertTrue(state["shell"].endswith(f">echo {sign}xyz"), state["shell"])


class SplitTest(FolderTest):
    """Terminals side by side."""

    def test_split_types_moves_and_ends(self):
        two, left, narrow, one = self.play(
            "run terminal.new", "until >", "type echo left-one", "key enter", r"until \nleft-one", "key ctrl+shift+5", "wait 20", "until >", "wait 5", "later 1", "wait 10", "state",
            "key alt+leftarrow", "wait 10", "type echo again-left", "key enter", r"until \nagain-left", "state",
            'drag "Edge between terminals" 700 900', "wait 5", "later 1", f'until "shellWidths":{WIDTHS}', "state",
            "run terminal.kill", "wait 10", "state", extra=PLAIN)
        self.assertEqual((two["shells"], len(two["shellWidths"]), two["shellHasKeys"]), (2, 2, True))
        self.assertNotIn("left-one", two["shell"])
        self.assertLess(abs(two["shellWidths"][0] - two["shellWidths"][1]), 4)
        self.assertIn("left-one", left["shell"])
        self.assertLess(narrow["shellWidths"][0], narrow["shellWidths"][1])
        self.assertEqual((one["shells"], len(one["shellWidths"]), one["shellHasKeys"]), (1, 1, True))
        self.assertNotIn("left-one", one["shell"])

    def test_menu_and_button_split_and_a_new_one_is_alone(self):
        split, more, alone = self.play("run terminal.new", "until >", *MENU, 'click "Split Terminal"', "wait 10", "state", 'click "bottom/Split Terminal"', "wait 10", "state", "run terminal.new", "wait 10", "state", extra=PLAIN)
        self.assertEqual([len(state["shellWidths"]) for state in (split, more, alone)], [2, 3, 1])

    def test_split_comes_back_after_a_restart(self):
        before = self.play_remembering("run terminal.new", "wait 10", "run terminal.new", "wait 10", "run terminal.split", "wait 20", 'drag "Edge between terminals" 700 900', "wait 5", "later 1", f'until "shellWidths":{WIDTHS}', "state", extra=PLAIN)[0]
        after = self.play_remembering("wait 10", "later 1", f'until "shellWidths":{WIDTHS}', "state", extra=PLAIN)[0]
        self.assertEqual((after["shells"], after["shellWidths"]), (3, before["shellWidths"]))


class PlaceTest(FolderTest):
    """A terminal comes back after a restart in the folder where its shell was."""

    def go(self, shell, folder, *steps):
        """Goes there in a new terminal, and returns the state of the next start."""
        where = f'until "shellFolder":{json.dumps(self.place_of(folder), ensure_ascii=False)}'
        self.play_remembering("run terminal.new", *steps, f'type cd "{folder}"', "key enter", where, "wait 5", extra=("--set", f"terminal.shell={shell}"))
        return self.play_remembering("run panel.output", "run panel.terminal", "wait 20", "state", extra=("--set", f"terminal.shell={shell}"))[0]

    def there(self, folder):
        """The shell is in this folder. The prompt of cmd says so, and that of sh does not."""
        return f"until {folder}>" if os.name == "nt" else f'until "shellFolder":{json.dumps(self.place_of(folder), ensure_ascii=False)}'

    def place_of(self, folder):
        return str(self.folder / folder).replace("\\", "/")

    def check(self, shell, prompt, end):
        # PowerShell keeps the lines that are typed in the history of the person, but none with this word.
        folder = "secret ação 日本"
        (self.folder / folder).mkdir()
        after = self.go(shell, folder, f"until {prompt}")
        self.assertEqual((after["shellFolder"], after["shellNotice"], after["shellNames"]), (self.place_of(folder), "", [shell]))
        # What the new shell itself says, below the lines of before.
        ready = self.play_remembering("run panel.output", "run panel.terminal", "run terminal.clear", "wait 20", f"until {end}", "state", extra=("--set", f"terminal.shell={shell}"))[0]
        self.assertIn(end.replace(r"\n", "\n"), ready["shell"])

    @on_windows
    def test_command_prompt(self):
        self.check("Command Prompt", ">", "secret ação 日本>")

    @on_windows
    def test_powershell(self):
        self.check("PowerShell", ">", "secret ação 日本>")

    @unittest.skipIf(os.name == "nt", "Windows has no sh")
    def test_sh(self):
        self.check("sh", ">", ">")

    @unittest.skipUnless(shutil.which("bash", path="C:/Program Files/Git/bin"), "There is no Git Bash")
    def test_git_bash(self):
        self.check("Git Bash", "$", r"secret ação 日本\n$")

    def test_each_one_side_by_side_has_its_own(self):
        for name in ("left", "right"):
            (self.folder / name).mkdir()
        self.play_remembering("run terminal.new", "until >", "type cd left", "key enter", self.there("left"), "run terminal.split", "wait 20", "until >", "type cd right", "key enter", self.there("right"), "wait 5", extra=PLAIN)
        right, left = self.play_remembering("run panel.output", "run panel.terminal", "wait 20", "state", "key alt+leftarrow", "wait 5", "state", extra=PLAIN)
        self.assertEqual([right["shellFolder"], left["shellFolder"]], [self.place_of("right"), self.place_of("left")])

    def test_a_folder_that_is_gone_says_so_until_the_person_types(self):
        (self.folder / "gone").mkdir()
        self.play_remembering("run terminal.new", "until >", "type cd gone", "key enter", self.there("gone"), "wait 5", extra=PLAIN)
        remove(self.folder / "gone")
        said, typed = self.play_remembering("run panel.output", "run panel.terminal", "wait 20", "state", "type x", "wait 5", "state", extra=PLAIN)
        self.assertEqual((said["shellFolder"], said["shellProblem"]), (str(self.folder).replace("\\", "/"), ""))
        self.assertIn("gone is gone, so this terminal opened in", said["shellNotice"])
        self.assertEqual(typed["shellNotice"], "")

    @on_windows
    def test_a_drive_of_the_network_that_does_not_answer_does_not_hold_the_window(self):
        self.play_remembering("run terminal.new", "until >", "wait 5", extra=PLAIN)
        away = "//192.0.2.1/share/folder"  # an address that is only for documents, so nobody is there
        kept = next(file for file in self.store.rglob("*.json") if '"terminals"' in file.read_text(encoding="utf-8"))
        session = json.loads(kept.read_text(encoding="utf-8"))
        session["terminals"]["list"][0]["folder"] = away
        kept.write_text(json.dumps(session), encoding="utf-8")
        opened, said = self.play_remembering("state", f'until "shellNotice":"{away}', "until >", "state", extra=PLAIN)
        self.assertEqual((opened["shells"], opened["shellFolder"], opened["shellNotice"]), (1, away, ""))
        self.assertEqual((said["shellFolder"], said["shellProblem"]), (str(self.folder).replace("\\", "/"), ""))


def make_store_link(file, target):
    """The link that Windows makes for a program of the Store: no bytes, and only the start of a program follows it."""
    text = "\0".join(("Microsoft.PowerShell_8wekyb3d8bbwe", "Microsoft.PowerShell_8wekyb3d8bbwe!App", str(target), "0")) + "\0"
    data = struct.pack("<I", 3) + text.encode("utf-16-le")
    data = struct.pack("<IHH", 0x8000001B, len(data), 0) + data
    file.parent.mkdir(parents=True, exist_ok=True)
    file.touch()
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    handle = wintypes.HANDLE(kernel.CreateFileW(str(file), 0x40000000, 7, None, 3, 0x02200000, None))
    size = wintypes.DWORD()
    done = kernel.DeviceIoControl(handle, 0x900A4, data, len(data), None, 0, ctypes.byref(size), None)
    problem = ctypes.get_last_error()
    kernel.CloseHandle(handle)
    if not done:
        raise ctypes.WinError(problem)


@on_windows
class PowerShellTest(FolderTest):
    """Which one opens, in folders of programs that are not those of this computer. Each program is a copy of cmd."""

    def setUp(self):
        super().setUp()
        self.programs, self.old, self.local = self.place / "programs", self.place / "programs (x86)", self.place / "local"
        self.store_link = self.local / "Microsoft/WindowsApps/pwsh.exe"
        places = {"ProgramW6432": self.programs, "ProgramFiles": self.programs, "ProgramFiles(x86)": self.old, "LOCALAPPDATA": self.local, "PATH": f"{WINDOWS}\\System32;{WINDOWS}\\System32\\WindowsPowerShell\\v1.0"}
        change = mock.patch.dict(os.environ, {name: str(path) for name, path in places.items()})
        change.start()
        self.addCleanup(change.stop)

    def install(self, folder, bits=64):
        program = folder / "PowerShell/7/pwsh.exe"
        program.parent.mkdir(parents=True)
        shutil.copyfile(f"{WINDOWS}/{'System32' if bits == 64 else 'SysWOW64'}/cmd.exe", program)
        return str(program)

    def opened(self):
        return self.play_remembering("run panel.output", "run panel.terminal", "wait 5", "state")[0]

    def test_a_64_bit_one_wins_over_an_old_one(self):
        old, new = self.install(self.old, 32), self.install(self.programs)
        self.assertEqual(self.opened()["shellProgram"].replace("/", "\\"), new)
        remove(self.programs)  # the program ends a moment after the editor
        self.assertEqual(self.opened()["shellProgram"].replace("/", "\\"), old)

    def test_a_package_of_the_store_is_found(self):
        self.install(self.old, 32)
        make_store_link(self.store_link, self.place / "Microsoft.PowerShell_7.5.4.0_x64__8wekyb3d8bbwe/pwsh.exe")
        self.assertEqual(self.store_link.lstat().st_size, 0)
        self.assertEqual(self.opened()["shellProgram"].replace("/", "\\"), str(self.store_link))

    def test_a_terminal_of_before_opens_without_its_program(self):
        self.install(self.old, 32)
        self.assertEqual(self.opened()["shellNames"], ["PowerShell"])
        remove(self.old)
        after = self.opened()
        self.assertEqual((after["shellNames"], after["shellProblem"]), (["PowerShell"], ""))
        self.assertTrue(after["shellProgram"].lower().endswith("powershell.exe"), after["shellProgram"])

    def test_a_terminal_of_before_whose_shell_is_gone_takes_the_usual_one(self):
        self.opened()
        kept = next(file for file in self.store.rglob("*.json") if '"terminals"' in file.read_text(encoding="utf-8"))
        session = json.loads(kept.read_text(encoding="utf-8"))
        session["terminals"]["list"][0]["shell"] = "Shell of Before"
        kept.write_text(json.dumps(session), encoding="utf-8")
        after = self.opened()
        self.assertEqual((after["shellNames"], after["shellProblem"]), (["PowerShell"], ""))


if __name__ == "__main__":
    unittest.main()
