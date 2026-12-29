"""Checks the terminal as a person uses it: where to find it, its keys on the keyboards of other countries, several shells, copy,
search, links to files, programs that take the whole screen, and which PowerShell opens.

Build first (zig build), then: python -m unittest test_terminal.py
"""
import ctypes
from ctypes import wintypes
import json
import os
import shlex
import shutil
import struct
import unittest
from unittest import mock

from editor import FolderTest, on_windows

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
        self.assertEqual((opened["bottom"], hidden["bottom"], again["bottom"]), ("terminal", "none", "terminal"))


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
        shutil.rmtree(self.programs)
        self.assertEqual(self.opened()["shellProgram"].replace("/", "\\"), old)

    def test_a_package_of_the_store_is_found(self):
        self.install(self.old, 32)
        make_store_link(self.store_link, self.place / "Microsoft.PowerShell_7.5.4.0_x64__8wekyb3d8bbwe/pwsh.exe")
        self.assertEqual(self.store_link.lstat().st_size, 0)
        self.assertEqual(self.opened()["shellProgram"].replace("/", "\\"), str(self.store_link))

    def test_a_terminal_of_before_opens_without_its_program(self):
        self.install(self.old, 32)
        self.assertEqual(self.opened()["shellNames"], ["PowerShell"])
        shutil.rmtree(self.old)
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
