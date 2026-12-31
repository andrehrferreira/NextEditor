"""Checks the fence of the agents, which holds the processor, the memory and the number of programs, with the fake Claude, which starts busy programs as a build does.

Build first (zig build), then: python scripts/test.py ceiling
What the agents use is read from the job of Windows that holds them, and not from the computer, which others use too.
"""
import ctypes
from ctypes import wintypes
import hashlib
import json
import math
import os
from pathlib import Path
import re
import subprocess
import threading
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
    if os.name != "nt":
        try:
            return Path(f"/proc/{process}/stat").read_text(encoding="utf-8").rpartition(")")[2].split()[0] != "Z"
        except (FileNotFoundError, ProcessLookupError):
            return False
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
        name = name_of("agents", store)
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


def name_of(kind, store):
    return f"Local\\NextEditor-{kind}-" + hashlib.sha256(store.resolve().as_posix().lower().encode()).hexdigest()[:16]


class Person(ctypes.Structure):
    """What the windows with one ceiling know together about the person. Here a test says how long they did nothing, so it needs no mouse."""
    _fields_ = [("is_set", ctypes.c_int), ("is_given", ctypes.c_int), ("away", ctypes.c_double), ("rested", ctypes.c_double)]

    @classmethod
    def of(cls, store, test):
        kernel.CreateFileMappingW.restype = wintypes.HANDLE
        kernel.CreateFileMappingW.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.DWORD, wintypes.LPCWSTR]
        kernel.MapViewOfFile.restype = ctypes.c_void_p
        memory = kernel.CreateFileMappingW(wintypes.HANDLE(-1), None, 4, 0, ctypes.sizeof(cls), name_of("person", store))
        seen = kernel.MapViewOfFile(wintypes.HANDLE(memory), 0xF001F, 0, 0, ctypes.sizeof(cls))
        test.assertTrue(seen, "the memory of the windows does not open")
        test.addCleanup(kernel.CloseHandle, wintypes.HANDLE(memory))
        test.addCleanup(kernel.UnmapViewOfFile, ctypes.c_void_p(seen))
        return cls.from_address(seen)

    def rest(self, minutes):
        self.rested, self.is_given = minutes * 60, 1


@on_windows
class WindowsTest(AgentTest):
    """Two windows of two folders, which remember in the same one, as those of a person do."""

    def setUp(self):
        super().setUp()
        self.other = self.place / "other"
        self.other.mkdir()
        (self.other / "notes.txt").write_text("one\n", encoding="utf-8")
        self.person = Person.of(self.store, self)
        self.person.rest(0)

    def choose(self, percent, away=10, **others):
        """As the person does in the settings."""
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"agent.cpu-limit": percent, "agent.cpu-away": away, **{"agent." + name + "-limit": value for name, value in others.items()}}), encoding="utf-8")

    def window(self, folder, *steps, extra=()):
        """Without steps no field has the keyboard, and only then a window reads the settings that another program wrote."""
        after = [*OPEN, *steps, "wait 1000000"] if steps else []
        process = subprocess.Popen(command(*after, folder=folder, extra=[*self.options(), *extra]), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editor = connect(process.pid, self)
        editor.status()  # its pipe is there before its fence, and an answer comes only after both
        return process, editor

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
        inside = seen_as(processors)
        self.assertIn(said["processors"], inside)
        self.assertEqual((said["loosens the job that it is in"], said["child leaves"], said["priority"]), (False, False, BELOW_NORMAL))
        self.assertLessEqual({*said["processors after it chose"], said["processors after a job of its own"]}, inside)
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
        name = name_of("agents", self.store)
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


def processors_of(process):
    handle, own, all = opened(process), ctypes.c_size_t(), ctypes.c_size_t()
    kernel.GetProcessAffinityMask(handle, ctypes.byref(own), ctypes.byref(all))
    kernel.CloseHandle(handle)
    return own.value


def seen_as(processors):
    """What a program in this fence can have. An agent runs the tests in a job too, which can be narrower and come while they run, for the
    programs of the test or only for the test itself."""
    return {processors, processors & processors_of(os.getpid())}


# A program of an agent with jobs of its own inside of the fence, as Assets3D makes them for its crowds of workers, and one with a thread on
# a processor that it chose. It writes the processes, and then they all work a little, again and again. Never more than 3 at once: on the
# computer of the owner a watcher of Assets3D puts more of them, of any project, into a job with the last 4 processors.
CROWDS = """
import ctypes, json, os, subprocess, sys, time
from ctypes import wintypes
sys.path.insert(0, TESTS)
from test_ceiling import Extended, kernel
kernel.CreateJobObjectW.restype = kernel.GetCurrentThread.restype = wintypes.HANDLE
WORKS = "import time\\nwhile True: sum(range(20000)); time.sleep(0.05)"
PINNED = "import ctypes; from ctypes import wintypes; k = ctypes.WinDLL('kernel32'); k.GetCurrentThread.restype = wintypes.HANDLE; k.SetThreadAffinityMask(wintypes.HANDLE(k.GetCurrentThread()), ctypes.c_size_t(%d))\\n" % PIN
made, jobs = {}, []
for name, processors in CHOSEN.items():
    jobs.append(wintypes.HANDLE(kernel.CreateJobObjectW(None, None)))
    limits = Extended()
    limits.basic.flags, limits.basic.processors = 0x10, processors
    assert kernel.SetInformationJobObject(jobs[-1], 9, ctypes.byref(limits), ctypes.sizeof(limits))
    worker = subprocess.Popen([sys.executable, "-c", WORKS])
    assert kernel.AssignProcessToJobObject(jobs[-1], wintypes.HANDLE(int(worker._handle)))
    made[name] = worker.pid
made["pinned"] = subprocess.Popen([sys.executable, "-c", PINNED + WORKS]).pid
made["plain"] = os.getpid()
with open("crowds.part", "w") as file:
    json.dump(made, file)
os.replace("crowds.part", "crowds.json")
time.sleep(120)
"""


@unittest.skipUnless((os.cpu_count() or 1) in range(8, 65), "a small computer leaves the same at all times, and a big one nothing")
class PersonTest(WindowsTest):
    """Half of the processors is of the person while they are at the computer, or less when they chose a higher limit. A test never moves a mouse: it says how long they did nothing."""

    def now(self, job):
        return job.fence()[1]

    def comes(self, job, there, seconds=6):
        """Until the agents have what they get while the person is there, or away. Gives the processors."""
        half = os.cpu_count() // 2
        right = (lambda left: left == half) if there else (lambda left: 0 < left < half)
        return wait_until(lambda: (now := self.now(job)) and right(left_out(now)) and now, seconds, f"never what they get while the person is {'there' if there else 'away'}: {self.now(job):x}")

    def stays(self, job, processors, seconds=5):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.assertEqual(self.now(job), processors, "the windows do not agree")
            time.sleep(0.005)

    def test_half_is_of_the_person_until_ten_minutes_without_input(self):
        self.choose(10)
        _, _, its = self.busy(self.folder)
        _, _, of_other = self.busy(self.other)
        job, all = Job(self.store, self), its + of_other
        half = self.comes(job, there=True)
        self.assertFalse(half & 1, "the first processor is for the person")
        for minutes, there in ((9.9, True), (10.1, False), (0, True), (600, False), (0, True)):
            self.person.rest(minutes)
            if minutes != 9.9:
                processors = self.comes(job, there)
                self.assertEqual(half & ~processors, 0, "the half of the agents is a part of what they get later")
            else:
                processors = half
            self.stays(job, processors)
            self.assertLessEqual({processors_of(each) for each in all}, seen_as(processors))
        self.assertEqual([is_running(each) for each in all], [True] * 4)
        self.assertEqual((job.limit(), job.fence()[0]), (10, 800))

    def test_the_minutes_count_at_once_for_all_the_windows_and_0_never_keeps_the_half(self):
        self.choose(10)
        self.window(self.folder)
        self.window(self.other, "wait 1")  # it does not read the change, and it does not undo it
        job = Job(self.store, self)
        self.person.rest(20)
        self.comes(job, there=False)
        for away, there in ((30, True), (15, False), (0, False), (30, True)):
            self.choose(10, away=away)
            self.stays(job, self.comes(job, there, 10), 4)
        self.choose(10, away=0)
        self.comes(job, there=False, seconds=10)
        self.person.rest(0)
        self.stays(job, self.now(job))
        self.comes(job, there=False)

    def test_a_limit_above_the_half_is_what_they_reach_while_the_person_is_there(self):
        self.choose(40)
        self.window(self.folder)
        self.window(self.other)
        job = Job(self.store, self)
        half = self.comes(job, there=True, seconds=10)
        self.choose(0)
        most = self.comes(job, there=False, seconds=10)

        def is_right(processors, percent):
            asked = math.ceil(os.cpu_count() * (percent or 100) / 100)
            return 0 <= processors.bit_count() - min(asked, most.bit_count()) < 2 if asked > half.bit_count() else processors == half  # whole cores

        for percent in (80, 100, 60, 50, 0, 80, 40):
            self.choose(percent)
            wait_until(lambda percent=percent: job.limit() == (percent or None) and is_right(self.now(job), percent), 10, f"{percent}% never counted")
            processors = self.now(job)
            self.assertEqual((half & ~processors, processors & ~most), (0, 0), "they get more of the half of the person, and never the first cores")
            if percent != 50 and percent != 40:
                self.person.rest(60)  # the minutes change nothing here
            self.stays(job, processors, 3)
            self.person.rest(0)

    def test_an_editor_of_before_does_not_take_the_processors_back_again_and_again(self):
        self.choose(40)
        self.window(self.folder)
        job = Job(self.store, self)
        half = self.comes(job, there=True)
        self.person.rest(60)
        most = self.comes(job, there=False)
        self.person.rest(0)
        self.comes(job, there=True)
        before = wintypes.HANDLE(kernel.OpenJobObjectW(6, False, name_of("agents", self.store)))
        self.addCleanup(kernel.CloseHandle, before)
        ends, changes = threading.Event(), []

        def follow():
            """What such an editor does, which knows only the half and all but the first cores."""
            while not ends.wait(0.5):
                limits, wanted = job.ask(9, Extended()), half if self.person.rested < self.person.away * 60 else most
                if limits.basic.processors != wanted:
                    limits.basic.processors = wanted
                    kernel.SetInformationJobObject(before, 9, ctypes.byref(limits), ctypes.sizeof(limits))
                    changes.append(wanted)

        thread = threading.Thread(target=follow)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(ends.set)
        self.choose(80)
        for away in (10, 15):
            self.person.away = away  # it also writes the minutes that the person chose
            wait_until(lambda: job.limit() == 80 and self.now(job) == most, 10, "the limit never counted beside it")
            time.sleep(3)
            count = len(changes)
            self.stays(job, most, 6)
            self.assertEqual(len(changes), count)
        self.choose(40)
        self.stays(job, self.comes(job, there=True, seconds=10))
        for minutes, there in ((16, False), (14, True)):  # and the minutes are still those
            self.person.rest(minutes)
            self.stays(job, self.comes(job, there), 3)

    def test_a_job_of_a_program_inside_of_the_fence_goes_on(self):
        self.choose(10)
        self.person.rest(60)
        job_of = {"first": 0xF0, "last": 0xF << (os.cpu_count() - 4)}
        values = {"TESTS": repr(str(Path(__file__).parent)), "CHOSEN": repr(job_of), "PIN": str(1 << 5)}
        self.write("crowds.py", re.sub(r"\b(TESTS|CHOSEN|PIN)\b", lambda word: values[word[0]], CROWDS))
        self.write("t", "program crowds.py|wait")
        self.window(self.folder, *say("do t"))
        file = self.folder / "crowds.json"
        made = json.loads(wait_until(lambda: file.is_file() and file.read_text(encoding="utf-8"), 60, "the program made no jobs"))
        job = Job(self.store, self)
        for there in (False, True, False, True):
            self.person.rest(0 if there else 60)
            # Windows gives a job the whole fence when some of its processors are outside of it, and its own again later.
            wanted = [{name: chosen if not chosen & ~fence else fence for name, chosen in job_of.items()} | {"pinned": fence, "plain": fence} for fence in seen_as(self.comes(job, there))]
            self.assertIn({name: processors_of(each) for name, each in made.items()}, wanted)
            self.assertTrue(all(is_running(each) and job.holds(each) for each in made.values()))

    def test_a_minimized_window_gives_the_half_back_too(self):
        self.choose(10)
        self.person.rest(60)
        process, _ = self.window(self.folder)
        job = Job(self.store, self)
        self.comes(job, there=False)
        user, found = ctypes.WinDLL("user32", use_last_error=True), []

        @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def look(window, _):
            owner = wintypes.DWORD()
            user.GetWindowThreadProcessId(wintypes.HWND(window), ctypes.byref(owner))
            if owner.value == process.pid:
                found.append(window)
            return True

        user.EnumWindows(look, 0)
        user.GetWindowLongW.argtypes, user.SetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int], [wintypes.HWND, ctypes.c_int, ctypes.c_long]
        for window in found:
            user.SetWindowLongW(window, -16, user.GetWindowLongW(window, -16) | 0x20000000)  # minimized for the editor, and never shown
        self.assertTrue(any(user.IsIconic(wintypes.HWND(window)) for window in found))
        time.sleep(3)
        self.person.rest(0)
        self.comes(job, there=True)

    def test_windows_says_how_long_the_person_did_nothing(self):
        self.choose(10, away=240)
        self.person.is_given = 0
        self.window(self.folder)

        class Last(ctypes.Structure):
            _fields_ = [("size", wintypes.UINT), ("time", wintypes.DWORD)]
        last = Last(8)
        self.assertTrue(ctypes.WinDLL("user32").GetLastInputInfo(ctypes.byref(last)))
        minutes = ((kernel.GetTickCount() - last.time) & 0xFFFFFFFF) / 60000
        self.comes(Job(self.store, self), there=minutes < 240)


if __name__ == "__main__":
    unittest.main()
