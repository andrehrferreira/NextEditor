"""Checks the command "next" of a terminal, and how it gets to the PATH of the user. Nothing here changes the real one.

Build first (zig build), then: python -m unittest test_command.py
"""
import os
import shutil
import subprocess
import unittest

from editor import PROGRAM, on_windows

if os.name == "nt":
    import winreg

KEY = "Software\\NextEditorTest"
VARIABLES = KEY + "\\Environment"
COMMANDS = PROGRAM.parent / "bin"


def delete(key):
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key, 0, winreg.KEY_ALL_ACCESS) as opened:
            while winreg.QueryInfoKey(opened)[0]:
                delete(key + "\\" + winreg.EnumKey(opened, 0))
        winreg.DeleteKey(winreg.HKEY_CURRENT_USER, key)
    except FileNotFoundError:
        pass


@on_windows
class PathTest(unittest.TestCase):
    def setUp(self):
        delete(KEY)
        self.addCleanup(delete, KEY)

    def put(self, text):
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, VARIABLES) as key:
            winreg.SetValueEx(key, "Path", 0, winreg.REG_EXPAND_SZ, text)

    def path(self):
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, VARIABLES) as key:
            return winreg.QueryValueEx(key, "Path")

    def run_action(self, action):
        done = subprocess.run([str(PROGRAM), action, "--classes", KEY], capture_output=True, encoding="utf-8", timeout=30)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    def test_the_rest_of_the_path_stays_as_it_was(self):
        before = "%USERPROFILE%\\bin;C:\\Other;;D:\\Last" + ";C:\\Long" * 600
        self.put(before)
        self.run_action("--register")
        self.run_action("--register")  # only once in it
        self.assertEqual(self.path(), (f"{before};{COMMANDS}", winreg.REG_EXPAND_SZ))
        self.run_action("--unregister")
        self.assertEqual(self.path(), (before, winreg.REG_EXPAND_SZ))

    def test_a_user_without_a_path_gets_one(self):
        self.run_action("--register")
        self.assertEqual(self.path()[0], str(COMMANDS))


class CommandTest(unittest.TestCase):
    """The option --operations answers without a window, and shows that the arguments get to the editor."""
    def test_every_terminal_has_the_command(self):
        environment = {**os.environ, "PATH": f"{COMMANDS}{os.pathsep}{os.environ['PATH']}"}
        file, lines = COMMANDS / "next", [["sh", "-c", "next --operations"], ["bash", "-c", "next --operations"]]
        if os.name == "nt":
            file, lines = COMMANDS / "next.cmd", [["cmd", "/c", "next --operations >nul"], ["powershell", "-NoProfile", "-Command", "next --operations; exit $LASTEXITCODE"]]
        self.assertEqual(shutil.which("next", path=environment["PATH"]).lower(), str(file).lower())
        for line in lines:
            with self.subTest(terminal=line[0]):
                self.assertEqual(subprocess.run(line, env=environment, capture_output=True, timeout=30).returncode, 0)


if __name__ == "__main__":
    unittest.main()
