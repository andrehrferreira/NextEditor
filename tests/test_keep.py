"""Checks the keeper of a program, nexthost.exe --keep, and the window that talks to it.

Build first (zig build), then: python scripts/test.py keep
The program that is kept is a small script here, which does what the lines on its input say. Every keeper ends with this process.
"""
import ctypes
from ctypes import wintypes
import hashlib
import itertools
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import time
import unittest
import uuid

from editor import FOLDERS, ROOT, FolderTest, nexteditor, on_windows, wait_until
from host import HOST, pipe_of
from test_ceiling import (
    Extended,
    Job,
    Person,
    is_running,
    kernel,
    left_out,
    opened,
    priority_of,
)
from test_update import InstalledTest

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

NO_ROOM, IDLE, BELOW_NORMAL = 1816, 0x40, 0x4000
SOURCES = ["tests/keep_probe.cpp", "src/nexthost/keep/kept_output.cpp", "src/remote/channel.cpp", "src/remote/host_copy.cpp", "src/remote/kept_pipe.cpp",
           *(f"src/platform/{name}.cpp" for name in ("kept_process", "agent_ceiling", "files", "guard", "guard_rules", "process", "processors", "programs"))]
KEPT = """
import hashlib, os, subprocess, sys, time
said = 0
def say(text):
    sys.stdout.buffer.write(text if isinstance(text, bytes) else (text + "\\n").encode())
    sys.stdout.buffer.flush()
for line in sys.stdin.buffer:
    word, _, rest = line.decode().rstrip("\\n").partition(" ")
    if word == "count":
        sys.stdout.buffer.write(b"".join(b"%d\\n" % number for number in range(said + 1, said + 1 + int(rest))))
        sys.stdout.buffer.flush()
        said += int(rest)
    elif word == "slowly":
        for number in range(int(rest)):
            said += 1
            say(str(said))
            time.sleep(0.01)
    elif word == "long":
        say("x" * int(rest))
    elif word == "bytes":
        say(bytes.fromhex(rest))
    elif word == "hash":
        say(hashlib.sha256(os.environ.get(rest, "").encode()).hexdigest())
    elif word == "child":
        say(str(subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"]).pid))
    elif word == "exit":
        sys.exit(int(rest))
    elif word == "stay":
        time.sleep(120)
    else:
        say("heard " + line.decode().rstrip("\\n"))
say("no more input")
"""

IN_TERMINAL = """
import msvcrt, os, shutil, subprocess, sys, time
def say(text, end="\\n"):
    sys.stdout.write(text + end)
    sys.stdout.flush()
def whole_screen():
    say("\\x1b[?1049h\\x1b[?25l", "")
    drawn = None
    while not msvcrt.kbhit():
        size = shutil.get_terminal_size()
        if size != drawn:
            drawn = size
            say(f"\\x1b[2J\\x1b[Hdrawn at {size[0]}x{size[1]}\\x1b[{size[1]};1Hbottom", "")
        time.sleep(0.02)
    msvcrt.getwch()
    say("\\x1b[?25h\\x1b[?1049l", "")
say("ready")
for line in sys.stdin:
    word, _, rest = line.strip().partition(" ")
    if word == "lines":
        for number in range(int(rest)):
            print(f"{number:06} \u00e9 " + "x" * 60)
        say("all " + "said")
    elif word == "later":
        time.sleep(float(rest))
        say("said " + "later")
    elif word == "paste":
        say("\\x1b[?2004h", "")
    elif word == "size":
        say("now {}x{}".format(*shutil.get_terminal_size()))
    elif word == "child":
        say("child {} runs".format(subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"]).pid))
    elif word == "go":
        os.chdir(rest)
        say("went")
    elif word == "screen":
        whole_screen()
    elif word == "exit":
        sys.exit(int(rest))
    else:
        say("heard " + line.strip().upper())
"""


class Line:
    """A window at the pipe of a keeper, in its own words."""

    def __init__(self, keeper):
        self.path, self.pending = f"{nexteditor.PIPES}\\NextKeep-{keeper}", b""
        self.pipe = wait_until(self._open, 20, "the keeper does not take connections")

    def _open(self):
        try:
            return open(self.path, "r+b", buffering=0)
        except OSError:
            return None

    def say(self, *messages):
        text = b"".join(message.encode() + b"\n" for message in messages)
        while text:
            text = text[self.pipe.write(text):]

    def hear(self, seconds=20):
        """The next message. Waits only this long, and gives None when the keeper is gone."""
        import msvcrt
        handle, give_up = wintypes.HANDLE(msvcrt.get_osfhandle(self.pipe.fileno())), time.monotonic() + seconds
        while b"\n" not in self.pending:
            available = wintypes.DWORD()
            if not kernel.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None):
                return None
            if available.value:
                self.pending += self.pipe.read(available.value)
            elif time.monotonic() > give_up:
                raise AssertionError("the keeper said nothing more")
            else:
                time.sleep(0.005)
        message, self.pending = self.pending.split(b"\n", 1)
        return message

    def lines(self, count):
        """The next lines of the program, as (number, text)."""
        found = []
        while len(found) < count:
            word, number, text = self.hear().split(b" ", 2)
            if word != b"line":
                raise AssertionError(f"{word} came, and not a line")
            found.append((int(number), text.decode("utf-8", "surrogateescape")))
        return found

    def attach(self, after):
        self.say(f"attach {after}")
        word, _, answer = self.hear().decode().partition(" ")
        if word != "attached":
            raise AssertionError(f"{word} {answer}")
        return json.loads(answer)

    def output(self, until, seconds=20):
        """What a terminal says, up to the message with this text in it."""
        found = b""
        while until.encode() not in found:
            message = self.hear(seconds)
            if message is None or not message.startswith(b"bytes "):
                raise AssertionError(f"{message} came after {found[-300:]}")
            found += re.sub(rb"\\(.)", lambda sign: b"\n" if sign[1] == b"n" else sign[1], message[6:])
        return found

    def leave(self):
        self.pipe.close()


@on_windows
class KeptTest(FolderTest):
    names = itertools.count(1)

    def setUp(self):
        super().setUp()
        self.script = self.write("kept.py", KEPT)
        self.ceiling = pipe_of(self.store).removeprefix("NextHost-")

    def keeper(self, idle=60, owner=None):
        """A new keeper without a program: its process and its name."""
        name = f"test{os.getpid()}x{next(self.names)}"
        process = subprocess.Popen([str(HOST), "--keep", name, "--store", str(self.store), "--idle", str(idle), "--owner", str(owner or os.getpid()), "--hidden"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process, name

    def line(self, name):
        line = Line(name)
        self.addCleanup(line.leave)
        return line

    def start(self, idle=60, limits=None, program=sys.executable, **variables):
        """A keeper with the script. Gives its process, its name, the window that started it, and the process of the script."""
        process, name = self.keeper(idle)
        line = self.line(name)
        environment = [f"{key}={value}" for key, value in {**os.environ, **variables}.items()]
        line.say("start " + json.dumps({"program": program, "arguments": ["-X", "utf8", str(self.script)], "folder": str(self.folder), "variables": environment,
                                        "ceiling": {"name": self.ceiling, "processor": 0, "memory": 0, "programs": 0, **(limits or {})}}))
        word, _, answer = line.hear().decode().partition(" ")
        self.assertEqual(word, "attached", answer)
        return process, name, line, json.loads(answer)["process"]

    def ends(self, process, seconds=20):
        wait_until(lambda: not is_running(process), seconds, f"the process {process} goes on")


class LinesTest(KeptTest):
    def test_no_line_is_lost_or_doubled_between_windows(self):
        _, name, line, _ = self.start()
        line.say("send count 1000", "send slowly 300", "send count 700")
        heard = line.lines(400)
        line.leave()  # as one that crashed: what was on its way to it is gone with it
        for much in (300, 350):  # the second comes while the program still speaks, and the third too
            line = self.line(name)
            self.assertEqual(line.attach(len(heard))["first"], len(heard) + 1)
            heard += line.lines(much)
            line.leave()
        time.sleep(1)  # nobody is there meanwhile
        line = self.line(name)
        line.attach(len(heard))
        heard += line.lines(2000 - len(heard))
        self.assertEqual(heard, [(number, str(number)) for number in range(1, 2001)])

    def test_keeps_only_what_no_session_has(self):
        _, name, line, _ = self.start()
        line.say("send count 50")
        line.lines(50)
        line.say("have 30")
        line.leave()
        again = self.line(name)
        self.assertEqual(again.attach(0)["first"], 31)
        self.assertEqual([number for number, _ in again.lines(20)], list(range(31, 51)))
        again.say("have 9000", "send count 1")  # not more than it got
        self.assertEqual(again.lines(1), [(51, "51")])
        again.say("attach 90")
        self.assertEqual(again.hear(), b"refused The program has said 51 lines, and not 90")

    def test_a_line_comes_as_it_was(self):
        _, _, line, _ = self.start()
        line.say("send long 5000000", "send bytes " + b"\xff\x00 {}\r\nnext\n\nlast\n".hex(), "send é 1")
        self.assertEqual(len(line.lines(1)[0][1]), 5000000)
        self.assertEqual([text.encode("utf-8", "surrogateescape") for _, text in line.lines(5)], [b"\xff\x00 {}", b"next", b"", b"last", "heard é 1".encode()])

    def test_the_end_comes_after_the_last_line(self):
        _, name, line, program = self.start()
        line.say("send count 3000", "send child", "send exit 7")  # the child holds the output of the program
        self.assertEqual(len(line.lines(3001)), 3001)
        self.assertEqual(line.hear(), b"ended 7")
        self.assertFalse(is_running(program))
        line.leave()
        again = self.line(name)  # it is told to the next window too
        self.assertFalse(again.attach(3001)["takesInput"])
        self.assertEqual(again.hear(), b"ended 7")

    def test_the_input_ends(self):
        _, _, line, _ = self.start()
        line.say("send one", "last two", "send three")
        self.assertEqual([text for _, text in line.lines(3)], ["heard one", "heard two", "no more input"])
        self.assertEqual(line.hear(), b"ended 0")


class WindowTest(KeptTest):
    def test_only_the_last_window_speaks(self):
        keeper, name, first, program = self.start()
        second = self.line(name)
        second.say("send too early")
        self.assertTrue(second.hear().startswith(b"refused"))
        second.attach(0)
        first.say("send from the first", "last ", "have 1", "end")
        self.assertEqual(first.hear(), b"taken")
        for _ in range(4):
            self.assertEqual(first.hear(), b"refused The program is with another window now")
        second.say("send from the second")
        self.assertEqual(second.lines(1), [(1, "heard from the second")])
        self.assertTrue(is_running(program) and is_running(keeper.pid))

    def test_a_window_ends_the_program(self):
        keeper, _, line, program = self.start()
        line.say("send child")
        child = int(line.lines(1)[0][1])
        line.say("end")
        self.assertEqual(keeper.wait(10), 0)
        self.ends(program)
        self.ends(child)
        self.assertEqual(list((self.store / "host/keep").glob("*.lines")), [])

    def test_only_a_window_of_this_person_comes_in(self):
        _, name, line, _ = self.start()
        self.assertEqual(self.rule_of(line), self.as_windows_writes(f"D:P(A;;FA;;;{self.own_user()})"))  # nobody else, not even an administrator
        with subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE) as other:
            _, name = self.keeper(owner=other.pid)  # this process is neither an editor nor started by that one
            stranger = self.line(name)
            self.assertEqual(stranger.hear(), b"refused Only a window of the editor may talk to the keeper of a program")
            stranger.leave()
            other.communicate(b"\n")

    def rule_of(self, line):
        import msvcrt
        security, text = ctypes.c_void_p(), wintypes.LPWSTR()
        windows = ctypes.WinDLL("advapi32")
        handle = wintypes.HANDLE(msvcrt.get_osfhandle(line.pipe.fileno()))
        self.assertEqual(windows.GetSecurityInfo(handle, 6, 4, None, None, None, None, ctypes.byref(security)), 0)
        self.assertTrue(windows.ConvertSecurityDescriptorToStringSecurityDescriptorW(security, 1, 4, ctypes.byref(text), None))
        return text.value

    def as_windows_writes(self, rule):
        """The same rule as Windows writes it, which has two letters for some accounts: LA for the Administrator of this computer, who runs
        the tests in the CI."""
        security, text = ctypes.c_void_p(), wintypes.LPWSTR()
        windows = ctypes.WinDLL("advapi32")
        self.assertTrue(windows.ConvertStringSecurityDescriptorToSecurityDescriptorW(rule, 1, ctypes.byref(security), None))
        self.assertTrue(windows.ConvertSecurityDescriptorToStringSecurityDescriptorW(security, 1, 4, ctypes.byref(text), None))
        return text.value

    def own_user(self):
        done = subprocess.run(["whoami", "/user", "/nh"], capture_output=True, text=True, check=True)
        return done.stdout.split()[-1]

    def test_a_secret_is_in_no_file_and_in_no_command_line(self):
        secret = "invented" + hashlib.sha256(os.urandom(8)).hexdigest()
        keeper, _, line, program = self.start(SECRET_OF_TEST=secret)
        line.say("send hash SECRET_OF_TEST")
        self.assertEqual(line.lines(1)[0][1], hashlib.sha256(secret.encode()).hexdigest())  # the program has it
        files = [file for file in self.store.rglob("*") if file.is_file()]
        self.assertTrue([file for file in files if file.suffix == ".lines"] and [file for file in files if file.suffix == ".log"])
        said = [self.bytes_of(file) for file in files]
        ask = f"Get-CimInstance Win32_Process -Filter 'ProcessId={keeper.pid} or ProcessId={program}' | ForEach-Object CommandLine"
        lines = subprocess.run(["powershell", "-NoProfile", "-Command", ask], capture_output=True, check=True).stdout
        self.assertTrue(b"--keep" in lines and b"kept.py" in lines)
        for text in (*said, lines):
            self.assertFalse(secret.encode() in text or secret.encode("utf-16-le") in text)

    def bytes_of(self, file):
        """What is in a file that the keeper has open, and that Windows deletes after it."""
        kernel.CreateFileW.restype = wintypes.HANDLE
        handle = wintypes.HANDLE(kernel.CreateFileW(str(file), 0x80000000, 7, None, 3, 0, None))
        self.assertNotEqual(handle.value, wintypes.HANDLE(-1).value, file)
        buffer, read = ctypes.create_string_buffer(1 << 20), wintypes.DWORD()
        self.assertTrue(kernel.ReadFile(handle, buffer, len(buffer), ctypes.byref(read), None))
        kernel.CloseHandle(handle)
        return buffer.raw[:read.value]


class LifeTest(KeptTest):
    def test_a_keeper_that_falls_ends_only_its_own_program(self):
        keeper, _, line, program = self.start()
        _, _, other, spared = self.start()
        line.say("send child")
        child = int(line.lines(1)[0][1])
        keeper.kill()
        self.ends(program)
        self.ends(child)
        self.assertIsNone(line.hear())
        other.say("send still here")
        self.assertEqual(other.lines(1), [(1, "heard still here")])
        self.assertTrue(is_running(spared))
        self.assertEqual(len(list((self.store / "host/keep").glob("*.lines"))), 1)

    def test_without_a_window_the_answer_ends_and_then_all_of_it(self):
        keeper, _, line, program = self.start(idle=2)
        line.say("send slowly 250")  # longer than the time without a window
        line.lines(1)
        line.leave()
        time.sleep(1)
        self.assertTrue(is_running(program))
        self.assertEqual(keeper.wait(15), 0)
        self.ends(program)

    def test_a_program_that_does_not_end_is_ended(self):
        keeper, _, line, program = self.start(idle=1)
        line.say("send heard", "send stay")
        line.lines(1)
        line.leave()
        self.assertEqual(keeper.wait(15), 0)
        self.ends(program)

    def test_a_window_that_comes_back_keeps_it(self):
        keeper, name, line, _ = self.start(idle=3)
        for _ in range(3):
            line.leave()
            time.sleep(1.5)
            line = self.line(name)
            line.attach(0)
        time.sleep(4)  # longer than that, with a window
        line.say("send one")
        self.assertEqual(line.lines(1), [(1, "heard one")])
        self.assertIsNone(keeper.poll())

    def test_a_keeper_without_a_program_ends(self):
        keeper, name = self.keeper()
        line = self.line(name)
        line.say("start " + json.dumps({"program": str(self.store / "nothing.exe"), "arguments": [], "folder": str(self.folder), "variables": []}))
        self.assertTrue(line.hear().startswith(b"failed "))
        line.leave()
        self.assertEqual(keeper.wait(10), 0)

    def test_it_ends_with_its_program(self):
        for order, lines, code in (("send count 2", 2, 3), ("send exit 4", 0, 4)):
            keeper, _, line, _ = self.start()
            line.say(order, f"send exit {code}")
            line.lines(lines)
            self.assertEqual(line.hear(), f"ended {code}".encode())
            if lines:
                time.sleep(0.5)
                self.assertIsNone(keeper.poll())  # no session has the lines yet
                line.say(f"have {lines}")
            self.assertEqual(keeper.wait(10), 0)

    def test_a_program_of_the_project_is_not_started(self):
        _, name = self.keeper()
        line = self.line(name)
        planted = self.folder / "tools/claude.exe"
        planted.parent.mkdir()
        shutil.copy(Path(os.environ["SystemRoot"]) / "System32/whoami.exe", planted)
        for program in (planted, self.store / "../folder/tools/claude.exe", "claude.exe", "tools/claude.exe"):
            line.say("start " + json.dumps({"program": str(program), "arguments": [], "folder": str(self.folder), "variables": []}))
            self.assertRegex(line.hear().decode(), "^failed (A program in the folder of the project|The program has to be named)")

    def test_it_waits_without_work(self):
        keeper, name, line, _ = self.start()
        line.say("send one")
        line.lines(1)
        before = self.worked(keeper.pid)
        time.sleep(2)
        line.leave()
        time.sleep(2)
        self.assertLess(self.worked(keeper.pid) - before, 0.05)
        self.line(name).attach(1)

    def worked(self, process):
        """Seconds of processor that a program used."""
        handle, times = opened(process), [ctypes.c_uint64() for _ in range(4)]
        self.assertTrue(kernel.GetProcessTimes(handle, *map(ctypes.byref, times)))
        kernel.CloseHandle(handle)
        return (times[2].value + times[3].value) / 1e7

    def test_two_keepers_do_not_have_one_name(self):
        _, name = self.keeper()
        self.line(name)
        done = subprocess.run([str(HOST), "--keep", name, "--store", str(self.store), "--owner", str(os.getpid()), "--hidden"], timeout=20, check=False)
        self.assertEqual(done.returncode, 3)


class FenceTest(KeptTest):
    def test_the_program_is_inside_of_the_ceiling_of_all_the_windows(self):
        keeper, _, line, program = self.start(limits={"processor": 30, "memory": 25, "programs": 9})
        line.say("send child")
        child = int(line.lines(1)[0][1])
        job = Job(self.store, self)
        self.assertEqual([job.holds(process) for process in (program, child, keeper.pid)], [True, True, False])
        self.assertEqual((job.limit(), job.fence()[0]), (30, 9))
        self.assertAlmostEqual(job.fence()[2] / self.memory(), 0.25, places=2)
        self.assertEqual(priority_of(program), BELOW_NORMAL)
        self.slow(job)  # as the guard does, from a window
        wait_until(lambda: priority_of(program) == IDLE and priority_of(child) == IDLE, 5, "the guard does not slow it down")

    @unittest.skipUnless((os.cpu_count() or 1) in range(8, 65), "a small computer leaves the same at all times, and a big one nothing")
    def test_half_of_the_processors_is_of_the_person_also_while_no_window_is_there(self):
        person, half = Person.of(self.store, self), os.cpu_count() // 2
        person.rest(60)
        self.start(limits={"processor": 40, "away": 10})[2].leave()
        job = Job(self.store, self)
        self.assertLess(left_out(job.fence()[1]), half)
        for minutes, there in ((0, True), (11, False)):
            person.rest(minutes)
            wait_until(lambda there=there: (left_out(job.fence()[1]) == half) == there, 6, f"nobody looked after {minutes} minutes")

    def memory(self):
        status = (ctypes.c_uint64 * 8)()
        ctypes.cast(status, ctypes.POINTER(wintypes.DWORD))[0] = 64
        self.assertTrue(kernel.GlobalMemoryStatusEx(status))
        return status[1]

    def slow(self, job):
        limits = job.ask(9, Extended())
        limits.basic.priority = IDLE
        name = f"Local\\NextEditor-agents-{self.ceiling}"
        handle = wintypes.HANDLE(kernel.OpenJobObjectW(2, False, name))
        self.assertTrue(kernel.SetInformationJobObject(handle, 9, ctypes.byref(limits), ctypes.sizeof(limits)))
        kernel.CloseHandle(handle)

    def test_the_ceiling_holds_while_no_window_is_there_and_counts_every_keeper(self):
        _, _, line, _ = self.start(limits={"programs": 1})
        _, _, other, program = self.start(limits={"programs": 5})  # the first one gave the limits
        self.assertEqual(other.hear(), f"ended {NO_ROOM}".encode())
        self.assertFalse(is_running(program))
        line.say("send one")
        self.assertEqual(line.lines(1), [(1, "heard one")])


class TerminalTest(KeptTest):
    """A keeper with a program in a terminal."""

    def terminal(self, idle=60):
        process, name = self.keeper(idle)
        line, script = self.line(name), self.write("terminal.py", IN_TERMINAL)
        line.say("start " + json.dumps({"program": sys.executable, "arguments": ["-X", "utf8", str(script)], "folder": str(self.folder), "variables": [f"{key}={value}" for key, value in os.environ.items()],
                                        "terminal": {"columns": 80, "rows": 25}}))
        word, _, answer = line.hear().decode().partition(" ")
        self.assertEqual(word, "attached", answer)
        line.output("ready")
        return process, name, line, json.loads(answer)["process"]

    def test_the_output_goes_on_without_a_window(self):
        _, name, line, program = self.terminal()
        line.say("type later 1\r")
        line.leave()
        time.sleep(2)
        line = self.line(name)
        answer = line.attach(0)
        self.assertEqual([answer[key] for key in ("process", "first", "columns", "rows", "modes")], [program, 1, 80, 25, ""])
        self.assertIn(b"ready", line.output("said later"))
        line.say("type a\\\\n\r")  # a sign of its own, and not an end of line
        line.output("heard A\\N")

    def test_the_last_megabyte_is_kept(self):
        _, name, line, _ = self.terminal()
        line.say("type paste\r", "type lines 30000\r")
        time.sleep(1)  # nobody reads for a while, and nothing is lost
        text = line.output("all said").decode()
        self.assertEqual(sorted(set(re.findall(r"(\d{6}) \u00e9 x", text))), [f"{number:06}" for number in range(30000)])
        line.leave()
        line = self.line(name)
        answer = line.attach(0)
        self.assertGreater(answer["first"], 1)
        self.assertTrue(1000000 < answer["last"] - answer["first"] < 1400000, answer)
        self.assertIn("\x1b[?2004h", answer["modes"])
        line.output("all said").decode()  # no letter is cut
        line.say("type hello\r")
        line.output("heard HELLO")

    def test_the_size(self):
        _, name, line, _ = self.terminal()
        line.say("size 100 30", "type size\r")
        line.output("now 100x30")
        line.say("size 0", "size 5", "send no")
        self.assertEqual([line.hear() for _ in range(3)], [b"refused A number is missing", b"refused A number is missing", b"refused There is no such message"])
        line.leave()
        self.assertEqual(self.line(name).attach(0)["columns"], 100)

    def test_a_program_of_the_whole_screen_draws_itself_again(self):
        _, name, line, _ = self.terminal()
        line.say("type screen\r")
        line.output("bottom")
        line.leave()
        line = self.line(name)
        line.attach(0)
        self.assertIn(b"\x1b[?1049h", line.output("bottom"))
        line.say("size 80 25")  # the same as before
        self.assertIn(b"drawn at 80x25", line.output("bottom"))
        line.say("size 90 30")
        line.output("drawn at 90x30")
        line.say("type q", "type back\r")
        line.output("heard BACK")

    def test_a_keeper_that_falls_ends_only_its_own_terminal(self):
        keeper, _, line, program = self.terminal()
        _, _, other, _ = self.terminal()
        line.say("type child\r")
        child = int(re.search(rb"child (\d+) runs", line.output(" runs"))[1])
        keeper.kill()
        self.ends(program)
        self.ends(child)
        other.say("type still here\r")
        other.output("heard STILL HERE")

    def test_the_end(self):
        keeper, _, line, _ = self.terminal()
        line.say("type child\r")  # it does not hold the terminal open
        child = int(re.search(rb"child (\d+) runs", line.output(" runs"))[1])
        line.say("type exit 7\r")
        while (message := line.hear()).startswith(b"bytes "):
            pass
        self.assertEqual(message, b"ended 7")
        self.assertEqual(keeper.wait(20), 0)
        self.ends(child)
        keeper, _, line, program = self.terminal()
        line.say("end")
        self.assertEqual(keeper.wait(20), 0)
        self.ends(program)

    def test_it_takes_input_until_nobody_came_for_too_long(self):
        keeper, name, line, program = self.terminal(idle=2)
        line.leave()
        time.sleep(2.7)
        line = self.line(name)
        self.assertTrue(line.attach(0)["takesInput"])
        line.say("type hello\r")
        line.output("heard HELLO")
        line.leave()
        self.assertEqual(keeper.wait(15), 0)
        self.ends(program)
        self.assertTrue((self.store / f"host/keep/{name}.alone").exists())


class ProbeTest(KeptTest):
    """Has kept_process in the hands of a small window."""

    @classmethod
    def setUpClass(cls):
        cls.probes = FOLDERS / f"keep-probe-{cls.__name__}"
        shutil.rmtree(cls.probes, ignore_errors=True)
        cls.probes.mkdir(parents=True)
        cls.addClassCleanup(shutil.rmtree, cls.probes, ignore_errors=True)
        cls.probe = cls.probes / "probe.exe"
        subprocess.run([find_zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann",
                        *SOURCES, "-lpsapi", "-lntdll", "-lshell32", "-lole32", "-luser32", "-ladvapi32", "-lbcrypt", "-o", cls.probe], cwd=ROOT, check=True)

    def window(self, program=None, **variables):
        window = subprocess.Popen([program or self.probe], env={**os.environ, **variables}, stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8")
        self.addCleanup(self.close_window, window)
        return window

    def close_window(self, window):
        """Lets it end its program first. One that is killed falls, and then its program goes on."""
        window.stdin.close()
        try:
            window.wait(20)
        finally:
            window.kill()
            window.wait()
            window.stdout.close()

    def ask(self, window, word, said=None):
        window.stdin.write(word if said is None else f"{word} {json.dumps(said)}")
        window.stdin.write("\n")
        window.stdin.flush()
        return json.loads(window.stdout.readline())

    def begin(self, window, **more):
        """Starts the script and gives the state once it runs."""
        self.assertTrue(self.ask(window, "start", {"keeper": str(HOST), "store": str(self.store), "owner": os.getpid(), "ceiling": self.ceiling, "program": sys.executable, "arguments": ["-X", "utf8", str(self.script)],
                                                   "folder": str(self.folder), **more}))
        self.ask(window, "send", "hello")
        self.assertEqual(self.ask(window, "read", 1), ["heard hello"])
        state = self.ask(window, "state")
        self.assertTrue(state["running"] and state["takesInput"] and state["process"])
        return state


class ProcessTest(ProbeTest):
    def test_a_program_goes_on_when_the_window_falls(self):
        window = self.window()
        state = self.begin(window)
        self.ask(window, "send", "slowly 200")
        heard = self.ask(window, "read", 20)
        last = self.ask(window, "state")["last"]
        self.assertEqual(last, len(heard) + 1)
        os.kill(window.pid, signal.SIGTERM)
        window.wait()
        again = self.window()
        self.assertTrue(self.ask(again, "attach", {"keeper": state["keeper"], "after": last}))
        heard += self.ask(again, "read", 200 - len(heard))
        self.assertEqual(heard, [str(number) for number in range(1, 201)])
        self.assertEqual(self.ask(again, "state")["process"], state["process"])

    def test_leave_lets_it_go_on_and_kill_ends_it(self):
        window = self.window()
        state = self.begin(window)
        self.ask(window, "send", "one\ntwo")  # two lines, and never a message of its own to the keeper
        self.assertFalse(self.ask(window, "leave")["running"])
        self.assertTrue(is_running(state["process"]))
        self.assertTrue(self.ask(window, "attach", {"keeper": state["keeper"], "after": 1}))
        self.assertEqual(self.ask(window, "read", 2), ["heard one", "heard two"])
        self.assertFalse(self.ask(window, "kill")["running"])
        self.ends(state["process"])
        self.assertFalse(self.ask(window, "attach", {"keeper": state["keeper"], "after": 3}))

    def test_a_window_that_comes_back_and_closes_at_once_ends_it(self):
        window = self.window()
        state = self.begin(window)
        self.ask(window, "leave")
        self.assertTrue(is_running(state["process"]))
        self.ask(window, "end", {"keeper": state["keeper"]})  # before the keeper answered, or was even reached
        self.ends(state["process"])

    def test_a_window_that_closes_ends_its_program(self):
        window = self.window()
        state = self.begin(window)
        window.stdin.close()
        window.wait(10)
        self.ends(state["process"])

    def test_another_window_takes_it(self):
        window, other = self.window(), self.window()
        state = self.begin(window)
        self.assertTrue(self.ask(other, "attach", {"keeper": state["keeper"], "after": 1}))
        wait_until(lambda: self.ask(window, "state")["taken"], 10, "the first window does not know it")
        self.assertEqual(self.ask(window, "send", "not me")["problem"], "Another window has it now")
        self.ask(window, "kill")  # it is not the one of this window any more
        self.ask(other, "send", "me")
        self.assertEqual(self.ask(other, "read", 1), ["heard me"])

    def test_the_end_of_a_program(self):
        window = self.window()
        self.begin(window)
        self.ask(window, "last", "count 2\nexit 5")
        self.assertEqual(self.ask(window, "read", 9), ["1", "2"])
        state = self.ask(window, "state")
        self.assertEqual((state["running"], state["code"], state["problem"]), (False, 5, ""))

    def test_a_keeper_that_falls_or_never_comes_is_told(self):
        window = self.window()
        state = self.begin(window)
        self.assertTrue(state["keeper"])
        ask = f"(Get-CimInstance Win32_Process -Filter 'ProcessId={state['process']}').ParentProcessId"
        keeper = int(subprocess.run(["powershell", "-NoProfile", "-Command", ask], capture_output=True, check=True).stdout)
        os.kill(keeper, signal.SIGTERM)
        wait_until(lambda: not self.ask(window, "state")["running"], 10, "the window does not know it")
        self.assertEqual(self.ask(window, "state")["problem"], "The program that holds it ended")
        self.ends(state["process"])
        wrong = self.write("not_a_program.exe", "text")
        self.assertTrue(self.ask(window, "start", {"keeper": str(HOST), "store": str(self.store), "owner": os.getpid(), "program": str(wrong)}))
        wait_until(lambda: not self.ask(window, "state")["running"], 20, "it never ended")
        self.assertNotIn(self.ask(window, "state")["problem"], ("", "The program that holds it ended"))

    def test_the_guard_knows_it_and_ends_only_what_it_started(self):
        window = self.window()
        program = self.begin(window)["process"]
        self.ask(window, "send", "child")
        child = int(self.ask(window, "read", 1)[0])
        self.assertEqual(self.ask(window, "guard", {"ceiling": self.ceiling, "process": program}), {"agent": program, "refuses": "it is the Claude Code of a conversation"})
        self.assertEqual(self.ask(window, "guard", {"ceiling": self.ceiling, "process": child}), {"agent": program, "refuses": ""})
        self.ends(child)
        self.assertTrue(is_running(program))


TOOLS = """
import json, sys
for line in sys.stdin:
    print(json.dumps({"jsonrpc": "2.0", "id": json.loads(line)["id"], "result": {}}), flush=True)
"""


class KeptTerminalTest(ProbeTest):
    def begin_terminal(self, window):
        self.write("terminal.py", IN_TERMINAL)
        self.assertEqual(self.ask(window, "terminal-start", {"keeper": str(HOST), "store": str(self.store), "owner": os.getpid(), "program": sys.executable, "arguments": ["-X", "utf8", str(self.folder / "terminal.py")],
                                                             "folder": str(self.folder)}), "")
        self.assertIn("ready", self.ask(window, "terminal-read", "ready")["now"])
        return self.ask(window, "terminal-state")

    def test_it_goes_on_when_the_window_falls(self):
        window = self.window()
        state = self.begin_terminal(window)
        self.ask(window, "terminal-type", "later 1\r")
        self.ask(window, "terminal-size", [90, 30])
        time.sleep(0.5)
        window.kill()
        time.sleep(1.5)
        again = self.window()
        self.assertTrue(self.ask(again, "terminal-attach", state["keeper"]))
        said = self.ask(again, "terminal-read", "said later")
        self.assertIn("ready", said["before"])
        self.assertEqual((said["now"], said["columns"]), ("", 90))
        self.ask(again, "terminal-type", f"go {self.store}\r")
        self.assertIn("went", self.ask(again, "terminal-read", "went")["now"])
        now = self.ask(again, "terminal-state")
        self.assertEqual((now["process"], Path(now["folder"])), (state["process"], self.store))

    def test_leave_lets_it_go_on_and_kill_ends_it(self):
        window = self.window()
        state = self.begin_terminal(window)
        self.assertFalse(self.ask(window, "terminal-leave")["running"])
        self.assertTrue(is_running(state["process"]))
        self.assertTrue(self.ask(window, "terminal-attach", state["keeper"]))
        self.ask(window, "terminal-kill")
        self.ends(state["process"])
        self.assertFalse(self.ask(window, "terminal-attach", state["keeper"]))

    def test_the_end_and_a_limit(self):
        window = self.window()
        self.begin_terminal(window)
        self.assertFalse(self.ask(window, "terminal-much", (1 << 26) + 1))
        self.assertTrue(self.ask(window, "terminal-type", "exit 7\r"))
        self.ask(window, "terminal-read", "never said")
        state = self.ask(window, "terminal-state")
        self.assertEqual((state["running"], state["code"], state["problem"]), (False, 7, ""))

    def test_a_cut_is_in_no_letter_and_in_no_sequence(self):
        parts = ["a", "\u00e9", "\U0001f600", "\x1b[?1049;25h", "\x1b[38;5;1m", "\x1b]0;a title\x07", "\x1bP1$words\x1b\\", "\x1b(B", "\x1b[?25l", "z"]
        unit = "".join(parts)
        starts = {(unit * 2)[sum(map(len, parts[:i])):][:12] for i in range(len(parts))}
        for cut in self.ask(self.window(), "cuts", unit):
            self.assertIn(cut["text"][:12], starts)
            self.assertIn("\x1b[?1049h", cut["modes"])
            shown = "h" if cut["text"].startswith(tuple(unit[unit.index(part):][:12] for part in parts[4:9])) else "l"
            self.assertIn(f"\x1b[?25{shown}", cut["modes"])
            self.assertTrue((1 << 20) - len(unit.encode()) <= cut["kept"] <= 1 << 20)


class ClaudeTest(ProbeTest, InstalledTest):
    """The fake Claude in a keeper, as the chat will have it. The small window stands for the editor, whose chat does not use it yet."""

    def claude(self, window, keeper):
        """Starts it, and gives the name of its keeper and its process."""
        tools = json.dumps({"mcpServers": {"nexteditor": {"command": sys.executable, "args": [str(self.write("tools.py", TOOLS))]}}})
        self.assertTrue(self.ask(window, "start", {"keeper": keeper, "store": str(self.store), "owner": os.getpid(), "ceiling": self.ceiling, "program": sys.executable, "folder": str(self.folder),
                                                   "arguments": ["-X", "utf8", str(ROOT / "tests/fake_claude.py"), "--session-id", str(uuid.uuid4()), "--mcp-config", tools]}))
        wait_until(lambda: self.ask(window, "state")["process"], 20, "it did not start")
        state = self.ask(window, "state")
        return state["keeper"], state["process"]

    def account(self):
        folder = self.place / "account"
        folder.mkdir()
        (folder / "fake.json").write_text('{"in": true, "used": 0.1}', encoding="utf-8")
        return {"CLAUDE_CONFIG_DIR": str(folder)}

    def say(self, window, script):
        self.ask(window, "send", json.dumps({"type": "user", "uuid": str(uuid.uuid4()), "message": {"role": "user", "content": [{"type": "text", "text": script}]}}))

    def until_result(self, window):
        """What it said, message by message, up to the end of the turn."""
        said = []
        while not said or said[-1]["type"] != "result":
            line = self.ask(window, "read", 1)
            self.assertTrue(line, "it said nothing more")
            said += map(json.loads, line)
        return said

    def texts(self, said):
        return [part["text"] for each in said if each["type"] == "assistant" for part in each["message"]["content"] if part["type"] == "text"]

    def test_an_answer_goes_on_while_the_window_falls_and_comes_back(self):
        account = self.account()
        window = self.window(**account)
        keeper, claude = self.claude(window, str(HOST))
        self.say(window, " | ".join(f"say part {number} | pause 0.2" for number in range(20)))
        said = [json.loads(line) for line in self.ask(window, "read", 12)]
        last = self.ask(window, "state")["last"]
        os.kill(window.pid, signal.SIGTERM)
        window.wait()
        time.sleep(1)
        again = self.window(**account)
        self.assertTrue(self.ask(again, "attach", {"keeper": keeper, "after": last}))
        said += self.until_result(again)
        self.assertEqual(self.texts(said), [f"part {number}" for number in range(20)])
        self.assertEqual(self.ask(again, "state")["process"], claude)
        self.say(again, "say and one more")  # the same conversation goes on
        self.assertEqual(self.texts(self.until_result(again)), ["and one more"])
        self.ask(again, "kill")
        self.ends(claude)

    def test_an_update_of_the_editor_does_not_wait_for_it(self):
        account, beside = self.account(), self.current / "window.exe"
        shutil.copy(self.probe, beside)
        self.newer_build()
        shutil.copy(self.probe, self.build / "window.exe")
        self.date(self.build / "nexthost.exe", 1)
        window = self.window(beside, **account)
        copy = Path(self.ask(window, "copy", {"store": str(self.store)}))
        self.assertTrue(copy.is_relative_to(self.store / "host"))
        keeper, claude = self.claude(window, str(copy))
        self.say(window, " | ".join(f"say part {number} | pause 0.5" for number in range(60)))
        said = [json.loads(line) for line in self.ask(window, "read", 12)]
        last = self.ask(window, "state")["last"]
        os.kill(window.pid, signal.SIGTERM)
        window.wait()
        editor = self.open(began_in=self.place)
        wait_until(lambda: "newBuild" in editor.status(), 10, "the new build was not seen")
        editor.command("app.restart")
        self.opened_again([editor])
        self.assertEqual((self.current / "nexteditor.exe").stat().st_mtime, (self.build / "nexteditor.exe").stat().st_mtime)
        self.assertTrue(is_running(claude))
        again = self.window(beside, **account)
        self.assertNotEqual(Path(self.ask(again, "copy", {"store": str(self.store)})), copy)  # the next keeper is of the new build
        self.assertTrue(self.ask(again, "attach", {"keeper": keeper, "after": last}))
        said += self.until_result(again)
        self.assertEqual(self.texts(said), [f"part {number}" for number in range(60)])
        self.ask(again, "kill")
        self.ends(claude)


if __name__ == "__main__":
    unittest.main()
