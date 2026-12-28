"""Checks the fence of the agents, which holds the processor, the memory and the number of programs, with the fake Claude, which starts busy programs as a build does.

Build first (zig build), then: python scripts/test.py ceiling
What the agents use is read from the job of Windows that holds them, and not from the computer, which others use too.
"""
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import time
import unittest

from editor import command, connect, nexteditor, on_windows, wait_until
from test_agent import ENDS, OPEN, AgentTest, say

RUNNING, BELOW_NORMAL = 259, 0x4000
kernel = ctypes.WinDLL("kernel32", use_last_error=True) if os.name == "nt" else None


class Used(ctypes.Structure):
    _fields_ = [("user", ctypes.c_int64), ("kernel", ctypes.c_int64), ("periods", ctypes.c_int64 * 2), ("faults", wintypes.DWORD), ("all", wintypes.DWORD), ("active", wintypes.DWORD), ("ended", wintypes.DWORD)]


def opened(process):
    kernel.OpenProcess.restype = wintypes.HANDLE
    return wintypes.HANDLE(kernel.OpenProcess(0x1000, False, process))  # only to ask about it


def is_running(process):
    handle, code = opened(process), wintypes.DWORD()
    known = kernel.GetExitCodeProcess(handle, ctypes.byref(code))
    kernel.CloseHandle(handle)
    return bool(known) and code.value == RUNNING


def priority_of(process):
    handle = opened(process)
    priority = kernel.GetPriorityClass(handle)
    kernel.CloseHandle(handle)
    return priority


class Basic(ctypes.Structure):
    _fields_ = [("times", ctypes.c_int64 * 2), ("flags", wintypes.DWORD), ("working", ctypes.c_size_t * 2), ("programs", wintypes.DWORD), ("processors", ctypes.c_size_t), ("priority", wintypes.DWORD), ("scheduling", wintypes.DWORD)]


class Extended(ctypes.Structure):
    _fields_ = [("basic", Basic), ("io", ctypes.c_uint64 * 6), ("of_one", ctypes.c_size_t), ("memory", ctypes.c_size_t), ("peak_of_one", ctypes.c_size_t), ("peak", ctypes.c_size_t)]


PROGRAMS, PROCESSORS, MEMORY = 0x8, 0x10, 0x200  # the limits of a job that say so in its flags

# What a program of an agent may try, as slow.py did on 2026-12-27. It says how each try ended, and then it waits.
TRIES = """
import ctypes, json, os, subprocess, sys, time
from ctypes import wintypes
sys.path.insert(0, TESTS)
from test_ceiling import Basic, Extended, priority_of
kernel = ctypes.WinDLL("kernel32", use_last_error=True)
kernel.GetCurrentProcess.restype = kernel.CreateJobObjectW.restype = wintypes.HANDLE
me = wintypes.HANDLE(kernel.GetCurrentProcess())

def processors():
    own, all = ctypes.c_size_t(), ctypes.c_size_t()
    kernel.GetProcessAffinityMask(me, ctypes.byref(own), ctypes.byref(all))
    return own.value

def loosen(job):
    limits = Extended()
    return bool(kernel.SetInformationJobObject(job, 9, ctypes.byref(limits), ctypes.sizeof(limits)))

said = {"id": os.getpid(), "processors": processors()}
own_one = said["processors"] & -said["processors"]
said["processors after it chose"] = []
for one in (1, own_one):
    kernel.SetProcessAffinityMask(me, ctypes.c_size_t(one))  # Windows says yes and does not do it
    said["processors after it chose"].append(processors())
said["loosens the job that it is in"] = loosen(None)
kernel.SetPriorityClass(me, 0x80)
said["priority"] = priority_of(os.getpid())
own = wintypes.HANDLE(kernel.CreateJobObjectW(None, None))
kernel.AssignProcessToJobObject(own, me)
loosen(own)
wide = Extended()
wide.basic.flags, wide.basic.processors = 0x10, 0xF
kernel.SetInformationJobObject(own, 9, ctypes.byref(wide), ctypes.sizeof(wide))
said["processors after a job of its own"] = processors()
loosen(own)
try:
    subprocess.Popen([sys.executable, "-c", ""], creationflags=0x01000000).wait()  # CREATE_BREAKAWAY_FROM_JOB
    said["child leaves"] = True
except OSError:
    said["child leaves"] = False
blocks = []
try:
    while len(blocks) < 20:
        blocks.append(bytearray(50 << 20))
except MemoryError:
    pass
said["blocks"] = len(blocks)
blocks.clear()
children = []
try:
    while len(children) < 60:
        children.append(subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"]))
except OSError as problem:
    said["problem"] = problem.winerror
said["children"] = len(children)
with open("said.part", "w") as file:
    json.dump(said, file)
os.replace("said.part", "said.json")
time.sleep(60)
"""


class Job:
    """The job of the windows that remember in this folder."""

    def __init__(self, store, test):
        kernel.OpenJobObjectW.restype = wintypes.HANDLE
        name = "Local\\NextEditor-agents-" + hashlib.sha256(store.resolve().as_posix().lower().encode()).hexdigest()[:16]
        self.handle = wintypes.HANDLE(kernel.OpenJobObjectW(4, False, name))  # only to ask about it
        test.assertTrue(self.handle, f"there is no job {name}")
        test.addCleanup(kernel.CloseHandle, self.handle)

    def ask(self, kind, answer):
        if not kernel.QueryInformationJobObject(self.handle, kind, ctypes.byref(answer), ctypes.sizeof(answer), None):
            raise ctypes.WinError(ctypes.get_last_error())
        return answer

    def fence(self):
        """The number of programs, the processors and the memory that it allows, and None for the ones that have no limit."""
        limits = self.ask(9, Extended())
        return tuple(value if limits.basic.flags & flag else None for flag, value in ((PROGRAMS, limits.basic.programs), (PROCESSORS, limits.basic.processors), (MEMORY, limits.memory)))

    def limit(self):
        """In percent of the whole computer, and None without one."""
        flags, rate = self.ask(15, (wintypes.DWORD * 2)())
        return rate / 100 if flags & 1 else None

    def active(self):
        return self.ask(1, Used()).active

    def use(self, seconds=3):
        """What its programs use in these seconds, in percent of the whole computer."""
        def worked():
            used = self.ask(1, Used())
            return (used.user + used.kernel) / 1e7
        before, start = worked(), time.monotonic()
        time.sleep(seconds)
        return (worked() - before) / (time.monotonic() - start) / os.cpu_count() * 100

    def holds(self, process):
        handle, answer = opened(process), wintypes.BOOL()
        kernel.IsProcessInJob(handle, self.handle, ctypes.byref(answer))
        kernel.CloseHandle(handle)
        return bool(answer)


@on_windows
class WindowsTest(AgentTest):
    """Two windows of two folders, which remember in the same one, as those of a person do."""

    def setUp(self):
        super().setUp()
        self.other = self.place / "other"
        self.other.mkdir()
        (self.other / "notes.txt").write_text("one\n", encoding="utf-8")

    def choose(self, percent, **others):
        """As the person does in the settings."""
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"agent.cpu-limit": percent, **{"agent." + name + "-limit": value for name, value in others.items()}}), encoding="utf-8")

    def window(self, folder, *steps, extra=()):
        """Without steps no field has the keyboard, and only then a window reads the settings that another program wrote."""
        after = [*OPEN, *steps, "wait 1000000"] if steps else []
        process = subprocess.Popen(command(*after, folder=folder, extra=[*self.options(), *extra]), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process, connect(process.pid, self)

    def busy(self, folder, extra=()):
        """A window whose agent keeps two processors busy, and the processes that do it."""
        (folder / "t").write_text("burn 2 busy.json|wait", encoding="utf-8")
        window, editor = self.window(folder, *say("do t"), extra=extra)
        file = folder / "busy.json"
        return window, editor, wait_until(lambda: file.is_file() and file.read_text(encoding="utf-8") and json.loads(file.read_text(encoding="utf-8")), 60, "the agent started nothing")

    def shown(self, editor):
        return next((name for name, *_ in sum(editor.window(search="CPU ")["panels"].values(), [])), "")


class CeilingTest(WindowsTest):
    """The part of the processor that the agents of all the windows have together."""

    def test_windows_share_one_ceiling_and_each_ends_only_its_own(self):
        self.choose(10)
        one, editor, its = self.busy(self.folder)
        job = Job(self.store, self)
        self.assertEqual((job.limit(), [job.holds(each) for each in its], job.holds(one.pid)), (10, [True, True], False))
        self.assertEqual([priority_of(each) for each in its], [BELOW_NORMAL, BELOW_NORMAL])
        # The value of a window that opens later is not a change, so the one that is there stays.
        other, _, of_other = self.busy(self.other, extra=["--set", "agent.cpu-limit=50"])
        self.assertEqual((job.limit(), [job.holds(each) for each in of_other], job.holds(other.pid)), (10, [True, True], False))
        used = job.use()
        self.assertTrue(0.5 < used < 12, f"four busy programs used {used:.1f}% under a ceiling of 10%")

        one.kill(), one.wait()
        wait_until(lambda: not any(is_running(each) for each in its), 10, "the programs of the window that closed go on")
        self.assertEqual((job.limit(), [is_running(each) for each in of_other]), (10, [True, True]))
        self.assertTrue(0.5 < job.use() < 12)

    def test_a_change_in_one_window_counts_for_all_and_an_agent_cannot_make_it(self):
        self.choose(10)
        _, _, its = self.busy(self.folder)
        _, editor = self.window(self.other)
        job = Job(self.store, self)
        with self.assertRaises(nexteditor.EditorError) as refused:
            editor.set_settings(values={"agent.cpu-limit": 100})
        self.assertIn("Only the person changes agent.cpu-limit", str(refused.exception))
        for percent, limit in ((25, 25), (0, None), (15, 15)):
            self.choose(percent)
            wait_until(lambda limit=limit: job.limit() == limit, 10, f"{percent} never counted")
        self.assertTrue(all(job.holds(each) for each in its), "the programs of the other window are under it too")

    def test_status_bar_of_every_window_shows_the_use_while_a_program_runs(self):
        self.choose(10)
        _, quiet = self.window(self.other)
        job = Job(self.store, self)
        wait_until(lambda: not job.active(), 30, "a program of the account never ended")
        wait_until(lambda: not self.shown(quiet), 10, "it shows a use of nothing")
        self.busy(self.folder)
        use = wait_until(lambda: re.fullmatch(r"CPU ([1-9]\d*)%( \(limit\))?", self.shown(quiet)), 30, "it never showed the use")
        self.assertLessEqual(int(use[1]), 12)


def memory():
    """All of this computer, in bytes."""
    status = (ctypes.c_uint64 * 8)()
    ctypes.cast(status, ctypes.POINTER(wintypes.DWORD))[0] = ctypes.sizeof(status)
    kernel.GlobalMemoryStatusEx(ctypes.byref(status))
    return status[1]


ALL = (1 << (os.cpu_count() or 1)) - 1


def left_out(processors):
    """How many processors stay for the person."""
    return (ALL & ~processors).bit_count()


class FenceTest(WindowsTest):
    """The limits of the job of the agents, which no program of them can take away. They are small here, so that nothing big is needed."""

    def test_a_program_cannot_leave_or_change_the_fence(self):
        part = 600 * (1 << 20) / memory() * 100
        self.choose(10, memory=part, program=25)
        self.write("tries.py", TRIES.replace("TESTS", repr(str(Path(__file__).parent))))
        self.write("t", "program tries.py|wait")
        _, editor = self.window(self.folder, *say("do t"))
        job = Job(self.store, self)
        said = json.loads(wait_until(lambda: (self.folder / "said.json").is_file() and (self.folder / "said.json").read_text(encoding="utf-8"), 60, "the program never said how it ended"))
        programs, processors, most = job.fence()
        self.assertEqual((programs, round(most / (1 << 20))), (25, 600))
        if os.cpu_count() > 7:
            self.assertGreaterEqual(left_out(processors), 2)
            self.assertFalse(processors & 1, "the first processor is for the person")
        self.assertEqual(said["processors"], processors)
        self.assertEqual((said["loosens the job that it is in"], said["child leaves"], said["priority"]), (False, False, BELOW_NORMAL))
        self.assertEqual(said["processors after it chose"], [processors, processors])
        self.assertEqual(said["processors after a job of its own"], processors)
        self.assertTrue(job.holds(said["id"]))
        self.assertTrue(0 < said["blocks"] < 12, f"it took {said['blocks']} blocks of 50 MB under a limit of 600")
        self.assertTrue(0 < said["children"] < 25, f"it started {said['children']} programs under a limit of 25")
        self.assertEqual(said["problem"], 1816)  # ERROR_NOT_ENOUGH_QUOTA
        self.assertLessEqual(job.active(), 26)  # Windows counts one that it refused until nobody asks about it any more
        self.assertEqual(job.fence(), (programs, processors, most))
        log = wait_until(lambda: (text := self.log()) and "which is the limit" in text and text, 10, "the log does not say it")
        self.assertIn("reached the limit of 0.6 GB of memory", log)
        self.assertEqual(editor.status()["folder"], self.folder.as_posix())

    def log(self):
        return "".join(file.read_text(encoding="utf-8") for file in (self.store / "reports/logs").glob("*.log"))

    def test_claude_code_that_finds_no_room_says_so_and_the_shared_fence_stays(self):
        self.choose(10, program=1)
        state = self.panel(*say("say hello"), ENDS)[-1]
        self.assertEqual(state["agentLines"], ["person: say hello", "problem: Claude Code did not start: the agents of all the windows have as many programs open as they may. Settings > Agent has the limit"])
        self.assertNotIn("limits of their own", self.log())

    def test_the_fence_of_an_older_editor_gets_what_it_did_not_have(self):
        self.choose(10, memory=50)
        name = "Local\\NextEditor-agents-" + hashlib.sha256(self.store.resolve().as_posix().lower().encode()).hexdigest()[:16]
        kernel.CreateJobObjectW.restype = wintypes.HANDLE
        old = wintypes.HANDLE(kernel.CreateJobObjectW(None, name))
        self.addCleanup(kernel.CloseHandle, old)
        limits = Extended()
        limits.basic.flags, limits.basic.priority = 0x20, BELOW_NORMAL

        def put():
            self.assertTrue(kernel.SetInformationJobObject(old, 9, ctypes.byref(limits), ctypes.sizeof(limits)))

        put()
        self.window(self.folder)
        job = Job(self.store, self)
        programs, processors, most = job.fence()
        self.assertEqual((programs, round(most / memory() * 100)), (800, 50))
        self.assertGreater(left_out(processors), 0)
        put()  # and it comes back when a program that knows the name of the job takes it away
        wait_until(lambda: job.fence() == (programs, processors, most), 10, "the fence stayed open")

    def test_a_change_of_the_memory_and_the_programs_counts_at_once(self):
        self.choose(10)
        self.window(self.folder)
        job = Job(self.store, self)
        programs, processors, most = job.fence()
        self.assertEqual((programs, round(most / memory() * 100)), (800, 75))
        self.choose(10, memory=0, program=100)
        wait_until(lambda: job.fence() == (100, processors, None), 10, "the change never counted")


if __name__ == "__main__":
    unittest.main()
