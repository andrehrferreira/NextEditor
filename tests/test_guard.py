"""Checks the guard of the agents, which slows their programs down and ends one when the computer cannot go on.

Build first (zig build), then: python scripts/test.py guard
Nothing here is heavy: the numbers are made up, and the programs only sleep. The editor takes the numbers from the file of --guard:

    {"pace": 10, "memory": 64, "free": 1, "promise": 32, "late": 0, "start": 0, "programs": [{"id": 1, "memory": 20, "worked": 0}]}

Memory is in GB and time in seconds. "pace" makes its clock run faster, and a program without numbers took nothing.
"""
import ctypes
from ctypes import wintypes
import json
import os
import shutil
import subprocess
import sys
import time
import unittest

from editor import FOLDERS, ROOT, on_windows, wait_until
from test_agent import say
from test_ceiling import BELOW_NORMAL, Job, WindowsTest, is_running, kernel, priority_of

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

IDLE, ENDED_BY_GUARD = 0x40, 1450
SOURCES = ["tests/guard_probe.cpp", *(f"src/platform/{name}.cpp" for name in ("guard", "guard_rules", "agent_ceiling", "programs", "process", "processors"))]
SLEEPER = "import os, time\nwith open({0!r} + '.part', 'w') as file:\n    file.write(str(os.getpid()))\nos.replace({0!r} + '.part', {0!r})\ntime.sleep(120)\n"

# The programs of a computer: the editor, its Claude Code in the fence, a shell of it with a build, and a browser of the person.
EDITOR, CLAUDE, SHELL, BUILD, BROWSER = 10, 20, 30, 40, 50


def program(id, parent=0, name="tool.exe", memory=0.0, worked=0.0, agents=False, born=None):
    return {"id": id, "parent": parent, "name": name, "memory": memory, "worked": worked, "ofAgents": agents, "born": born or id}


def computer(build=1.0, browser=1.0, more=(), kind="memory"):
    return [program(EDITOR, name="nexteditor.exe"), program(CLAUDE, EDITOR, "python.exe", agents=True), program(SHELL, CLAUDE, "bash.exe", agents=True),
            program(BUILD, SHELL, "zig.exe", agents=True, **{kind: build}), program(BROWSER, name="browser.exe", **{kind: browser}), *more]


@on_windows
class ProbeTest(unittest.TestCase):
    """A small program with the guard and without the editor."""

    @classmethod
    def setUpClass(cls):
        cls.place = FOLDERS / f"guard-probe-{cls.__name__}"
        shutil.rmtree(cls.place, ignore_errors=True)
        cls.place.mkdir(parents=True)
        cls.addClassCleanup(shutil.rmtree, cls.place, ignore_errors=True)
        cls.probe = cls.place / "probe.exe"
        subprocess.run([find_zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann",
                        *SOURCES, "-lpsapi", "-lntdll", "-lshell32", "-lole32", "-luser32", "-ladvapi32", "-o", cls.probe], cwd=ROOT, check=True)

    def ask(self, *arguments):
        done = subprocess.run([self.probe, *map(str, arguments)], capture_output=True, encoding="utf-8", timeout=60, check=False)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)


class RulesTest(ProbeTest):
    """What the guard decides, with a look each second."""

    def rules(self, *parts, **scene):
        """Each part is a number of looks and what is so in them."""
        looks = []
        for count, so in parts:
            for _ in range(count):
                looks.append({"now": float(len(looks)), "programs": computer(), **so})
        file = self.place / f"{self._testMethodName}.json"
        file.write_text(json.dumps({"looks": looks, **scene}), encoding="utf-8")
        self.said = self.ask("rules", file)
        return [(each["at"], each["kind"], each["id"]) for each in self.said["steps"]]

    def test_nothing_happens_while_all_is_well_and_the_programs_are_seldom_read(self):
        self.assertEqual(self.rules((21, {})), [])
        self.assertEqual(self.said["asked"], [0, 6, 12, 18])

    def test_a_short_trouble_does_nothing(self):
        self.assertEqual(self.rules((10, {}), (5, {"free": 1}), (1, {}), (5, {"free": 1}), (40, {})), [])

    def test_slows_down_then_ends_the_one_that_grew_most_then_gives_the_speed_back(self):
        full = {"free": 1, "programs": computer(build=20, browser=3)}
        steps = self.rules((10, {}), (18, full), (40, {"programs": computer(build=0, browser=3)}))
        self.assertEqual(steps, [(15, "slow", 0), (26, "end", BUILD), (57, "back", 0)])
        ends = self.said["steps"][1]
        self.assertEqual((ends["reason"], ends["deed"], ends["agent"]), ("1.0 GB of 64 GB of memory were free, and 3.2 GB have to stay free", "it took 19.0 GB", CLAUDE))

    def test_memory_that_cannot_be_promised_counts_too(self):
        steps = self.rules((10, {}), (7, {"promise": 2}))
        self.assertEqual(steps, [(15, "slow", 0)])
        self.assertEqual(self.said["steps"][0]["reason"], "Windows could give only 2.0 GB of memory more, and 3.2 GB have to stay")

    def test_a_computer_that_does_not_answer(self):
        """Then the work counts, and not the memory."""
        busy = computer(build=300, browser=20, kind="worked")
        for trouble, reason in (({"start": 8}, "a new program took 8.0 s to start, and 5 s is the most"), ({"late": 3}, "the computer stood still for 3.0 s, and 1 s is the most")):
            with self.subTest(trouble):
                steps = self.rules((10, {}), (18, {**trouble, "programs": busy}))
                self.assertEqual(steps, [(15, "slow", 0), (26, "end", BUILD)])
                self.assertEqual((self.said["steps"][1]["reason"], self.said["steps"][1]["deed"]), (reason, "it worked for 300 s"))

    def test_one_late_look_alone_does_nothing_and_two_do(self):
        self.assertEqual(self.rules((10, {}), (1, {"late": 30}), (30, {})), [])
        self.assertEqual(self.rules((10, {}), (1, {"late": 30}), (6, {}), (1, {"late": 2}), (3, {})), [(17, "slow", 0)])

    def test_nothing_ends_when_a_program_of_the_person_grew_more(self):
        full = {"free": 1, "programs": computer(build=5, browser=30)}
        steps = self.rules((10, {}), (120, full))
        self.assertEqual(steps, [(15, "slow", 0), (26, "leave", BROWSER)])
        self.assertEqual(self.said["steps"][1]["deed"], "it took 29.0 GB")

    def test_a_browser_of_many_processes_is_one_program(self):
        tabs = [program(100 + each, name="browser.exe", memory=2) for each in range(10)]
        steps = self.rules((10, {}), (120, {"free": 1, "programs": computer(build=10, more=tabs)}))
        self.assertEqual([each[1] for each in steps], ["slow", "leave"])
        self.assertEqual(self.said["steps"][1]["deed"], "it took 20.0 GB")

    def test_what_was_large_before_is_not_the_cause(self):
        before = {"programs": computer(build=1, browser=40)}
        self.assertEqual(self.rules((10, before), (18, {"free": 1, "programs": computer(build=12, browser=41)}))[1], (26, "end", BUILD))

    def test_a_program_with_an_id_that_is_used_again_took_all_that_it_has(self):
        again = [program(EDITOR, name="nexteditor.exe"), program(CLAUDE, EDITOR, "python.exe", agents=True), program(60, CLAUDE, agents=True, memory=3), program(BUILD, CLAUDE, "new.exe", agents=True, memory=10, born=99)]
        steps = self.rules((10, {"programs": computer(build=9)}), (18, {"free": 1, "programs": again}))
        self.assertEqual((steps[1], self.said["steps"][1]["deed"]), ((26, "end", BUILD), "it took 10.0 GB"))

    def test_claude_code_and_the_editor_never_end(self):
        """By their name, and the program that an editor put into the fence by its place."""
        never = [program(EDITOR, name="nexteditor.exe"), program(CLAUDE, EDITOR, "python.exe", agents=True, memory=20)]
        never += [program(100 + each, CLAUDE, name, agents=True, memory=20) for each, name in enumerate(("claude.exe", "Claude.EXE", "nexteditor.exe", "nexthost.exe"))]
        steps = self.rules((10, {}), (60, {"free": 1, "programs": never}))
        self.assertEqual(steps, [(15, "slow", 0), (26, "leave", 0)])

    def test_of_many_small_ones_it_is_who_starts_them(self):
        small = [program(100 + each, BUILD, "part.exe", agents=True, memory=0.2) for each in range(100)]
        steps = self.rules((10, {}), (18, {"free": 1, "programs": computer(more=small)}))
        self.assertEqual(steps[1], (26, "end", BUILD))
        self.assertEqual(self.said["steps"][1]["deed"], "it took 20.0 GB with the programs that it started")

    def test_the_second_of_the_same_starter_ends_the_starter(self):
        def child(id):
            return {"free": 1, "programs": computer(more=[program(id, BUILD, "part.exe", agents=True, memory=20)])}
        steps = self.rules((10, {}), (17, child(100)), (12, child(101)))
        self.assertEqual(steps, [(15, "slow", 0), (26, "end", 100), (37, "end", BUILD)])

    def test_of_many_small_ones_twice_the_starter_of_both_ends_and_all_of_them_count(self):
        def family(id):
            return {"free": 1, "programs": computer(more=[program(id, BUILD, "make.exe", agents=True), *(program(1000 + each, id, "part.exe", agents=True, memory=0.2) for each in range(100))])}
        steps = self.rules((10, {}), (17, family(100)), (12, family(101)))
        self.assertEqual(steps, [(15, "slow", 0), (26, "end", 100), (37, "end", BUILD)])
        self.assertEqual(self.said["steps"][2]["deed"], "it took 20.0 GB with the programs that it started")

    def test_nobody_ends_for_one_that_ended_and_is_still_there(self):
        """Windows needs long to take a large program away from a full computer."""
        full = {"free": 1, "programs": computer(build=20)}
        self.assertEqual(self.rules((10, {}), (60, full)), [(15, "slow", 0), (26, "end", BUILD)])
        more = {"free": 1, "programs": computer(build=20, more=[program(60, CLAUDE, agents=True, memory=5)])}
        self.assertEqual(self.rules((10, {}), (17, full), (60, more))[2:], [(37, "end", 60)])

    def test_one_that_does_not_end_is_left_for_the_next(self):
        full = {"free": 1, "programs": computer(build=20, more=[program(60, SHELL, agents=True, memory=5)])}
        self.assertEqual(self.rules((10, {}), (18, full), refuses=BUILD), [(15, "slow", 0), (26, "end", BUILD), (27, "end", 60)])

    def test_without_agents_or_turned_off_nothing_happens_and_the_speed_comes_back(self):
        full = {"free": 1, "programs": computer(build=20)}
        self.assertEqual(self.rules((40, full), on=False), [])
        self.assertEqual(self.rules((40, {**full, "running": 0})), [])
        self.assertEqual(self.rules((40, full), memory=0), [])
        self.assertEqual(self.rules((10, {}), (7, full), (3, {"running": 0})), [(15, "slow", 0), (17, "back", 0)])

    def test_a_window_goes_on_with_what_another_one_slowed_down(self):
        self.assertEqual(self.rules((40, {}), isSlow=True), [(30, "back", 0)])
        self.assertEqual(self.rules((12, {"free": 1, "programs": computer(build=20)}), isSlow=True), [(10, "end", BUILD)])


@unittest.skipUnless(os.name == "nt", "jobs of Windows")
class EndTest(ProbeTest):
    """Who can end: only what is in the job, with programs that sleep. The rules are not asked here, so that a wrong choice of theirs would end nothing either."""

    def setUp(self):
        kernel.CreateJobObjectW.restype = wintypes.HANDLE
        self.name = f"Local\\NextEditor-test-guard-{os.getpid()}-{self._testMethodName}"
        self.job = wintypes.HANDLE(kernel.CreateJobObjectW(None, self.name))
        self.addCleanup(kernel.CloseHandle, self.job)

    def outside(self, *arguments, probe=None, **options):
        process = subprocess.Popen([probe or self.probe, *arguments], stdout=subprocess.DEVNULL if arguments[0] == "sleep" else subprocess.PIPE, encoding="utf-8", **options)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        if process.stdout:
            self.addCleanup(process.stdout.close)
        return process

    def agent(self, *arguments, probe=None):
        """A program that is put into the job as Claude Code is, and the id of the one that it starts there."""
        parent = self.outside("parent", str(probe or self.probe), *(arguments or ("sleep",)), stdin=subprocess.PIPE)
        self.addCleanup(parent.stdin.close)
        self.assertTrue(kernel.AssignProcessToJobObject(self.job, wintypes.HANDLE(int(parent._handle))))
        parent.stdin.write("\n")
        parent.stdin.flush()
        child = int(parent.stdout.readline())
        self.addCleanup(self.close, child)
        return parent, child

    def close(self, process):
        """The probe that started it can be gone."""
        kernel.OpenProcess.restype = wintypes.HANDLE
        if handle := kernel.OpenProcess(1, False, process):
            kernel.TerminateProcess(wintypes.HANDLE(handle), 1)
            kernel.CloseHandle(wintypes.HANDLE(handle))

    def end(self, process, born=None):
        return self.ask("end", self.name, process, born or self.ask("born", process))

    def test_a_program_of_an_agent_ends_with_the_code_of_the_guard(self):
        parent, child = self.agent()
        kernel.OpenProcess.restype = wintypes.HANDLE
        handle = wintypes.HANDLE(kernel.OpenProcess(0x1000, False, child))
        self.addCleanup(kernel.CloseHandle, handle)
        self.assertEqual(self.end(child), "")
        code = wintypes.DWORD()
        kernel.GetExitCodeProcess(handle, ctypes.byref(code))
        self.assertEqual((code.value, parent.poll()), (ENDED_BY_GUARD, None))
        self.assertEqual(self.end(child, 1), "it is gone")

    def test_a_program_outside_of_the_job_is_never_touched(self):
        self.agent()
        other = self.outside("sleep")
        self.assertEqual(self.end(other.pid), "it is not of the agents")
        self.assertIsNone(other.poll())
        self.assertEqual(self.ask("end", "Local\\NextEditor-test-no-such-job", other.pid, self.ask("born", other.pid)), "it is not of the agents")
        self.assertIsNone(other.poll())

    def test_an_id_that_is_used_again_ends_nobody(self):
        """The program that was chosen is gone, and another one, inside or outside of the job, has its id."""
        parent, gone = self.agent()
        born = self.ask("born", gone)
        _, child = self.agent()
        other = self.outside("sleep")
        parent.stdin.write("\n")
        parent.stdin.flush()
        parent.wait()
        self.assertEqual(self.end(gone, born), "it is gone")
        for now in (other.pid, child):
            self.assertEqual(self.end(now, born), "another program has its number now")
            self.assertTrue(is_running(now))

    def test_claude_code_and_the_programs_of_the_editor_stay(self):
        parent, _ = self.agent()
        self.assertEqual(self.end(parent.pid), "it is the Claude Code of a conversation")
        named = self.place / "claude.exe"
        shutil.copyfile(self.probe, named)
        _, claude = self.agent(probe=named)
        self.assertEqual(self.end(claude), "it is Claude Code or the editor")
        _, server = self.agent("sleep", "python/nexteditor_mcp.py")
        self.assertEqual(self.end(server), "it is the server of the editor")
        self.assertEqual([is_running(each) for each in (parent.pid, claude, server)], [True] * 3)

    def test_one_whose_starter_is_gone_can_still_end(self):
        parent, child = self.agent()
        parent.kill()
        parent.wait()
        self.assertTrue(is_running(child))
        self.assertEqual(self.end(child), "")
        self.assertFalse(is_running(child))

    def test_what_it_measures_on_this_computer(self):
        parent, child = self.agent()
        said = self.ask("senses", self.name)
        self.assertEqual((said["running"], said["late"]), (len(said["ofAgents"]), 0.25))
        self.assertLessEqual({parent.pid, child}, set(said["ofAgents"]))  # Windows can start a conhost.exe beside them
        self.assertTrue(0 < said["free"] < said["memory"] and 0 < said["promise"], said)
        self.assertTrue(0 < said["start"] < 20, said)
        self.assertGreater(said["all"], 2)


class GuardTest(WindowsTest):
    """The guard in the editor, with a conversation whose program sleeps."""

    def setUp(self):
        super().setUp()
        self.choose(20)
        self.numbers = self.place / "guard.json"
        self.so(free=32)
        self.outsider = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"])
        self.addCleanup(self.outsider.wait)
        self.addCleanup(self.outsider.kill)

    def so(self, **numbers):
        part = self.numbers.with_suffix(".part")
        part.write_text(json.dumps({"pace": 10, **numbers}), encoding="utf-8")
        wait_until(lambda: self.replaced(part), 5, "the numbers could not be written")

    def replaced(self, part):
        try:
            os.replace(part, self.numbers)
        except PermissionError:  # the editor reads it now
            return False
        return True

    def guarded(self, folder, *steps):
        return self.window(folder, *steps, extra=["--guard", str(self.numbers)])

    def working(self):
        """A window whose agent has one program that sleeps, with the id of that."""
        self.write("tool.py", SLEEPER.format("tool.txt"))
        self.write("t", "program tool.py|wait")
        window, editor = self.guarded(self.folder, *say("do t"))
        file = self.folder / "tool.txt"
        wait_until(file.is_file, 60, "the agent started nothing")
        return window, editor, int(file.read_text())

    def notice(self, editor):
        return " ".join(name for name, *_ in sum(editor.window(search="GB have to stay free")["panels"].values(), []))

    def is_recorded(self, text):
        """The recorder has a thread of its own, so its line can come later than what it tells."""
        def lines():
            return "".join(file.read_text(encoding="utf-8", errors="replace") for file in (self.store / "reports/recorder").glob("window_*.txt"))
        wait_until(lambda: text in lines(), 10, f"the recorder does not say: {text}")

    def test_slows_down_and_gives_back_and_ends_nothing_that_did_not_grow(self):
        _, editor, tool = self.working()
        job = Job(self.store, self)
        self.assertEqual((job.limit(), priority_of(tool)), (20, BELOW_NORMAL))
        self.so(free=1)
        wait_until(lambda: job.limit() == 5, 20, "it never slowed down")
        wait_until(lambda: priority_of(tool) == IDLE, 10, "the priority stayed")
        wait_until(lambda: "slowed down" in self.shown(editor), 20, "the status bar does not say it")
        wait_until(lambda: "No program of the agents stands out" in self.notice(editor), 20, "it never said that nothing ends")
        self.assertTrue(is_running(tool))
        self.so(free=32)
        wait_until(lambda: job.limit() == 20, 20, "the speed never came back")
        wait_until(lambda: priority_of(tool) == BELOW_NORMAL, 10, "the priority never came back")
        self.assertTrue(is_running(tool))
        self.is_recorded("The programs of the agents work slower now: 1.0 GB of 64 GB of memory were free")

    def test_ends_the_program_that_grew_and_says_so_in_every_window(self):
        window, editor, tool = self.working()
        _, quiet = self.guarded(self.other)
        self.so(free=1, programs=[{"id": tool, "memory": 20}, {"id": self.outsider.pid, "memory": 3}])
        wait_until(lambda: not is_running(tool), 30, "it never ended")
        for each in (editor, quiet):
            said = wait_until(lambda each=each: self.notice(each), 20, "a window does not say it")
            self.assertIn(f"(process {tool}) was ended, which an agent had started: it took 20.0 GB", said)
        self.so(free=32)
        self.assertEqual((window.poll(), self.outsider.poll()), (None, None))
        self.is_recorded("was ended: it took 20.0 GB")

    def test_a_program_of_the_person_stays_when_the_rules_are_told_wrongly(self):
        """The numbers say that it is of the agents and took most. The job of Windows says no, and the next one is chosen."""
        _, _, tool = self.working()
        self.so(free=1, programs=[{"id": self.outsider.pid, "memory": 40, "ofAgents": True, "parent": 0},{"id": tool, "memory": 5}])
        wait_until(lambda: not is_running(tool), 30, "the next one never ended")
        self.assertIsNone(self.outsider.poll())
        self.is_recorded(f"(process {self.outsider.pid}) was not ended: it is not of the agents")

    def test_nothing_ends_when_a_program_of_the_person_is_the_cause(self):
        _, editor, tool = self.working()
        self.so(free=1, programs=[{"id": self.outsider.pid, "memory": 40}, {"id": tool, "memory": 5}])
        said = wait_until(lambda: self.notice(editor), 30, "it never said it")
        self.assertIn(f"(process {self.outsider.pid}) runs outside of them, and it took 40.0 GB", said)
        time.sleep(3)  # thirty seconds of its clock
        self.assertEqual((is_running(tool), self.outsider.poll()), (True, None))

    def answers(self):
        """What Claude wrote, from the files of its conversations."""
        records = [json.loads(line) for file in (self.home / ".claude").glob("projects/*/*.jsonl") for line in file.read_text(encoding="utf-8").split("\n") if line.endswith("}")]
        return [part["text"] for record in records if record["type"] == "assistant" for part in record["message"]["content"] if part["type"] == "text"]

    def test_the_agents_learn_why_the_command_failed(self):
        """Each of them once, because the editor does not know whose command it was."""
        self.write("tool.py", SLEEPER.format("tool.txt"))
        self.write("quick.py", "pass\n")
        self.write("t", "run tool.py|run quick.py|run quick.py helper|run quick.py helper|wait")
        self.guarded(self.folder, *say("do t"))
        file = self.folder / "tool.txt"
        wait_until(file.is_file, 60, "the agent started nothing")
        tool = int(file.read_text())
        self.so(free=1, programs=[{"id": tool, "memory": 20}])
        wait_until(lambda: not is_running(tool), 30, "it never ended")
        self.so(free=32)
        own, again, helper, last = wait_until(lambda: (said := self.answers()) and len(said) == 4 and said, 60, "the commands never ended")
        for said in (own, helper):
            self.assertRegex(said, rf"^The editor told: NextEditor ended \S+ \(process {tool}\), which a command of this conversation or of one of its agents had started, .* it took 20\.0 GB\. .* 3\.2 GB have to stay free\.")
            self.assertIn("Give it less to do at the same time", said)
        self.assertEqual((again, last), ("The editor told: nothing",) * 2)

    def test_the_next_message_tells_it_when_the_command_worked_behind_the_answer(self):
        self.write("tool.py", SLEEPER.format("tool.txt"))
        self.write("quick.py", "pass\n")
        self.guarded(self.folder, *say("program tool.py"), 'until "agentAnswering":false', "see Close the notice", "run agent.focus", "wait 3", *say("told"), 'until "agentMessages":3', 'until "agentAnswering":false', *say("run quick.py"))
        file = self.folder / "tool.txt"
        wait_until(file.is_file, 60, "the agent started nothing")
        tool = int(file.read_text())
        self.so(free=1, programs=[{"id": tool, "memory": 20}])
        wait_until(lambda: not is_running(tool), 30, "it never ended")
        self.so(free=32)  # as when its memory came back, or the guard goes on to look for a cause
        told, after = wait_until(lambda: (said := self.answers()) and len(said) == 2 and said, 60, "Claude was never told")
        self.assertRegex(told, r"^<system-reminder>NextEditor ended \S+ \(process \d+\), which a command of this conversation")
        self.assertEqual(after, "The editor told: nothing")

    def test_a_conversation_learns_it_once_also_after_its_window_fell_twice(self):
        """The program is ended while no window has the conversation, by the guard of another one."""
        owner = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE)  # the keeper ends with it
        self.addCleanup(owner.stdin.close), self.addCleanup(owner.wait), self.addCleanup(owner.kill)
        kept = "--guard", str(self.numbers), "--set", "keep.programs=true", "--host", f"--owner {owner.pid}"
        self.write("tool.py", SLEEPER.format("tool.txt"))
        self.write("t", "program tool.py|say begun")
        first, _ = self.window(self.folder, *say("do t"), extra=kept)
        self.guarded(self.other)
        file = self.folder / "tool.txt"
        wait_until(lambda: file.is_file() and self.answers() == ["begun"], 60, "the agent started nothing")
        time.sleep(2)  # its window writes down that the answer is over
        first.kill(), first.wait()
        tool = int(file.read_text())
        self.so(free=1, programs=[{"id": tool, "memory": 20}])
        wait_until(lambda: not is_running(tool), 30, "it never ended")
        self.so(free=32)
        for count in (2, 3):
            window, _ = self.window(self.folder, "open tool.py", "run agent.focus", "wait 5", *say("told"), extra=kept)
            wait_until(lambda count=count: len(self.answers()) == count, 60, "Claude never answered")
            time.sleep(2)
            window.kill(), window.wait()
        _, told, after = self.answers()
        self.assertIn(f"(process {tool}), which a command of this conversation", told)
        self.assertNotIn("NextEditor ended", after)

    def test_another_window_goes_on_when_the_one_that_watches_closes(self):
        first, _ = self.guarded(self.other)
        time.sleep(1)
        _, _, tool = self.working()
        first.kill(), first.wait()
        self.so(free=1, programs=[{"id": tool, "memory": 20}])
        wait_until(lambda: not is_running(tool), 30, "nobody watched any more")

    def test_turned_off_it_does_nothing(self):
        self.choose(20)
        settings = self.store / "settings.json"
        settings.write_text(json.dumps({**json.loads(settings.read_text(encoding="utf-8")), "agent.guard": False}), encoding="utf-8")
        _, _, tool = self.working()
        self.so(free=1, programs=[{"id": tool, "memory": 20}])
        time.sleep(4)  # forty seconds of its clock
        self.assertEqual((is_running(tool), Job(self.store, self).limit()), (True, 20))


if __name__ == "__main__":
    unittest.main()
