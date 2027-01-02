"""Checks nexthost.exe: who it takes for whom, what it knows of the windows, and how long it lives.

Build first (zig build), then: python scripts/test.py host
"""
import os
import shutil
import signal
import subprocess
import sys
import time
import unittest
from unittest import mock

from editor import nexteditor, wait_until
from host import HOST, ON, HostTest, is_open, pipe_of
import nexteditor_mcp
from test_agent import BASH, CLAUDE, OPEN, AgentTest, say
from test_release_files import VOICE_FILE
from test_update import NOT_COPIED, InstalledTest


class PipeTest(HostTest):
    def test_says_how_it_is_and_who_may_ask(self):
        host = self.host()
        status = host.call("status")
        self.assertEqual((status["protocol"], status["windows"]), (1, 0))
        self.assertRegex(status["build"], r"^\d{8}-\d{6}$")
        self.refuses("There is no operation statsu", host.call, "statsu")
        self.refuses("status has no parameter key", host.call, "status", key="secret")
        self.refuses("may not ask for hello", host.call, "hello")
        self.refuses("may not ask for report", self.line("bar").call, "report")
        self.assertIn("windows", [tool["name"] for tool in host.call("describe")])
        self.assertNotIn("replace", [tool["name"] for tool in host.call("describe")])

    def test_another_program_does_not_become_a_window_by_saying_so(self):
        self.host()
        ask = f"""
import sys
sys.path.insert(0, {os.path.dirname(os.path.abspath(__file__))!r})
from host import HostLine
HostLine({str(self.store)!r}, "window").call("hello")
"""
        done = subprocess.run([sys.executable, "-B", "-c", ask], capture_output=True, encoding="utf-8", timeout=60, check=False)
        self.assertIn("may not ask for hello. The host takes it for: agent", done.stderr)

    def test_only_one_for_a_store(self):
        self.host()
        self.assertEqual(self.start_host().wait(20), 3)

    def test_a_check_without_a_store_or_with_the_one_of_the_person_does_not_start(self):
        environment = {**os.environ, "APPDATA": str(self.place)}  # stands for the one of the person
        for store in ([], ["--store", str(self.place / "NextEditor")]):
            done = subprocess.run([str(HOST), *store, "--owner", str(os.getpid()), "--hidden", *ON], env=environment, timeout=30, check=False)
            self.assertEqual(done.returncode, 2)

    def test_a_check_never_opens_the_microphone(self):
        line = [str(HOST), "--store", str(self.store), "--owner", str(os.getpid()), "--hidden", "--nextvoice", str(HOST.with_name("nextvoice.exe"))]
        self.assertEqual(subprocess.run(line, timeout=30, check=False).returncode, 2)


class ReportTest(HostTest, AgentTest):
    """What the host knows of the conversations of a window, with the fake Claude."""

    def open_window(self, *steps):
        steps = [part for step in (*OPEN, *steps, "wait 1000000") for part in ("--step", step)]
        _, editor = self.window(None, "--claude", str(CLAUDE), "--accounts", str(self.home), *steps)
        self.events, self.seen = self.line("bar"), 0
        return editor

    def happens(self, kind, seconds=40):
        """Waits for an event of this kind."""
        give_up = time.monotonic() + seconds
        while time.monotonic() < give_up:
            news = self.events.call("events", after=self.seen, seconds=5)
            for event in news["events"]:
                self.seen = event["number"]
                if event["kind"] == kind:
                    return event
        raise AssertionError(f"{kind} never came")

    def conversation(self):
        return self.line().call("windows")["windows"][0]["conversations"][0]

    def test_a_turn_ends_and_says_how(self):
        self.host()  # a turn that ends before there is a host is told to nobody
        self.open_window(*say("pause 2|say All 41 tests pass."))
        event = self.happens("turn.ended")
        self.assertEqual((event["project"], event["text"]), ("folder", "All 41 tests pass."))
        known = self.conversation()
        self.assertEqual((known["state"], known["session"], known["active"]), ("idle", event["session"], True))
        self.assertGreater(known["since"], time.time() - 60)
        self.assertNotIn("41 tests", self.log())

    def test_a_question_is_told_with_its_choices(self):
        self.open_window(*say(BASH))
        event = self.happens("person.needed")
        question = self.conversation()["question"]
        self.assertEqual((question["id"], question["kind"], question["choices"]), (event["question"], "permission", ["Yes", "No"]))
        self.assertEqual((question["detail"], question["isRisky"]), ("npm test", False))
        self.assertEqual(self.conversation()["state"], "waits for the person")

    def test_a_push_is_a_risk(self):
        self.open_window(*say('ask Bash {"command": "npm test && git push origin main"}'))
        self.happens("person.needed")
        self.assertTrue(self.conversation()["question"]["isRisky"])

    def test_only_the_host_asks_a_window(self):
        editor = self.open_window(*say(BASH))
        question = self.happens("person.needed")
        for name, parameters in (("answer_question", {"session": question["session"], "id": question["question"], "choice": 0}), ("last_answer", {}), ("come_forward", {})):
            self.refuses("Only the host of the editor asks for this", editor.call, name, **parameters)
        self.assertEqual(self.conversation()["state"], "waits for the person")


class AgentToolTest(HostTest):
    def setUp(self):
        super().setUp()
        before = os.environ.get("NEXTHOST")
        os.environ["NEXTHOST"] = pipe_of(self.store).removeprefix("NextHost-")
        self.addCleanup(lambda: os.environ.pop("NEXTHOST") if before is None else os.environ.update(NEXTHOST=before))

    def test_the_mcp_server_gives_the_tools_of_the_host(self):
        server = nexteditor_mcp.Host(self.folder)
        self.assertEqual(server.find_tools(set()), [], "there is no host yet")
        self.refuses("The host of the editor is not running", server.call, "windows", {})
        self.start_host()
        wait_until(server.is_open, 20)
        self.assertIn("windows", [tool["name"] for tool in server.find_tools(set())])
        self.assertNotIn("windows", [tool["name"] for tool in server.find_tools({"windows"})], "the editor has one with this name")
        self.assertEqual(server.call("windows", {}), {"windows": []})
        self.refuses("may not ask for events", server.call, "events", {})

    def test_the_server_of_the_person_and_a_window_agree_on_the_pipe(self):
        os.environ.pop("NEXTHOST")
        with mock.patch.dict(os.environ, {"APPDATA": str(self.place)}):
            self.assertEqual(nexteditor_mcp.host_pipe(), pipe_of(self.place / "NextEditor"))
        os.environ["NEXTHOST"] = "none"
        self.assertEqual(nexteditor_mcp.host_pipe(), "NextHost-none")


class LifeTest(HostTest):
    def host_is_here(self, before=0):
        """Waits for a host that is not the one of `before`, which every window found."""
        return wait_until(lambda: is_open(self.store) and self.host_process() not in (0, before) and self.host_process(), 30, "no host came")

    def knows(self, count):
        line = self.line("window")
        return wait_until(lambda: len(windows := line.call("windows")["windows"]) == count and windows, 30, f"the host never had {count} windows")

    def test_two_windows_have_one_host_and_it_ends_after_them(self):
        other = self.place / "other"
        other.mkdir()
        (first, _), (second, there) = self.window(idle=1), self.window(other, idle=1)
        self.assertEqual({window["project"] for window in self.knows(2)}, {"folder", "other"})
        self.assertEqual(self.log().count("Started, build"), 1)
        events = self.line("bar")
        last = events.call("events", after=0, seconds=5)["last"]
        first.kill()
        crashed = events.call("events", after=last, seconds=20)["events"]
        self.assertEqual([(each["kind"], each["project"]) for each in crashed], [("window.crashed", "folder")])
        there.close()
        second.wait(20)
        closed = events.call("events", after=crashed[-1]["number"], seconds=20)["events"]
        self.assertEqual([(each["kind"], each["project"], each["text"]) for each in closed], [("window.closed", "other", "closed")])
        wait_until(lambda: not is_open(self.store), 20, "the host stayed without a window")
        self.assertEqual(self.host_process(), 0)

    def test_server_inside_of_a_window_says_which_project_it_is_in(self):
        """Its command line does not name the folder, so the services once said that no project was open."""
        window, _ = self.window()
        self.host_is_here()
        with mock.patch.dict(os.environ, {"NEXTEDITOR": str(window.pid), "NEXTHOST": pipe_of(self.store).removeprefix("NextHost-")}):
            server = nexteditor_mcp.Server(inside=True)
            self.addCleanup(server.disconnect)
            server.tools()
            self.refuses("The person has to trust this folder first", server.use, "generate_image", {"prompt": "a door", "to": "door.png"})

    def test_comes_back_after_a_fall_and_no_window_waits(self):
        _, editor = self.window()
        before = self.host_is_here()
        self.knows(1)
        os.kill(before, signal.SIGTERM)
        longest = 0
        def is_back():
            nonlocal longest
            start = time.monotonic()
            editor.status()
            longest = max(longest, time.monotonic() - start)
            return is_open(self.store) and self.host_process() not in (0, before)
        wait_until(is_back, 30, "the host did not come back")
        self.assertLess(longest, 0.5)
        self.assertEqual(self.knows(1)[0]["project"], "folder")
        self.assertEqual([each["kind"] for each in self.line("bar").call("events", after=0, seconds=1)["events"]], ["window.opened"], "the window was here all the time")

    def test_a_fall_before_the_window_knows_it_is_only_a_fall(self):
        """The window once took the build for one that does not start, and nobody started a host any more."""
        self.window()
        first = self.host_is_here()
        self.knows(1)
        os.kill(first, signal.SIGTERM)
        give_up = time.monotonic() + 30
        while not (is_open(self.store) and (second := self.host_process()) not in (0, first)):  # without a rest: the window says hello in some milliseconds
            self.assertLess(time.monotonic(), give_up, "no host came")
        os.kill(second, signal.SIGTERM)
        self.host_is_here(second)
        self.assertNotIn("does not start", self.life())

    def test_three_falls_stop_it_until_the_person_wants_it(self):
        _, editor = self.window()
        fallen = 0
        for _ in range(3):
            fallen = self.host_is_here(fallen)
            self.knows(1)
            os.kill(fallen, signal.SIGTERM)
        wait_until(lambda: "3 times in 5 minutes" in self.life(), 20, "nobody counted the falls")
        editor.window_input(steps=['until Host stopped', 'click "Host stopped"'])
        self.host_is_here(fallen)
        self.knows(1)


class BuildTest(HostTest, InstalledTest):
    """An editor in app/current, whose host has the build of the time of its file."""

    def host_of(self, folder, hours_ago, program=HOST):
        shutil.copy(program, folder / "nexthost.exe")
        self.date(folder / "nexthost.exe", hours_ago)
        return time.strftime("%Y%m%d-%H%M%S", time.gmtime((folder / "nexthost.exe").stat().st_mtime))

    def build_now(self):
        try:
            return self.line().call("status")["build"]
        except (AssertionError, OSError, nexteditor.EditorError):
            return None  # one goes and the other comes

    def test_a_newer_build_takes_the_place(self):
        old = self.host_of(self.current, 3)
        first, _ = self.window(program=self.current / "nexteditor.exe")
        wait_until(lambda: self.build_now() == old, 30, "the first build did not start")
        shutil.copytree(self.current, self.place / "newer", ignore=NOT_COPIED)  # it can be written while the host runs from its own folder
        new = self.host_of(self.place / "newer", 2)
        first.kill()
        first.wait()
        shutil.rmtree(self.current)  # as the updater does, with the host running
        (self.place / "newer").rename(self.current)
        self.window(program=self.current / "nexteditor.exe")
        wait_until(lambda: self.build_now() == new, 40, "the new build did not take the place")
        self.assertIn("Gives its place", self.log())
        self.assertTrue((self.store / "host" / old).exists(), "the one of before has to stay")

    def test_the_voice_goes_with_the_host(self):
        build = self.host_of(self.current, 3)
        self.window(program=self.current / "nexteditor.exe")
        wait_until(lambda: self.build_now() == build, 30, "the host did not start")
        copied = self.store / "host" / build
        self.assertEqual((copied / "nextvoice.exe").read_bytes(), HOST.with_name("nextvoice.exe").read_bytes())
        self.assertEqual([file.name for file in copied.rglob("*") if VOICE_FILE.fullmatch(file.name)], [], "the person downloads these")

    def test_a_build_that_ends_at_once_is_left(self):
        old = self.host_of(self.current, 3)
        first, _ = self.window(program=self.current / "nexteditor.exe")
        wait_until(lambda: self.build_now() == old, 30)
        first.kill()
        first.wait()
        broken = self.host_of(self.current, 2, HOST.with_name("nextaskpass.exe"))
        self.window(program=self.current / "nexteditor.exe")
        wait_until(lambda: broken in self.life() and self.build_now() == old, 40, "the one of before did not come back")

    def test_an_old_build_stays_whole_while_a_keeper_runs_from_it(self):
        builds = {}
        for name, hours_ago in (("kept", 6), ("unused", 5), ("before", 4)):
            made = self.store / "host" / name
            shutil.copytree(self.current / "settings", made / "settings")
            build = self.host_of(made, hours_ago)
            builds[name] = made.rename(made.with_name(build))
        stands_still = 4  # it holds its file as one that runs, and the time that a keeper waits for its window does not count
        keeper = subprocess.Popen([str(builds["kept"] / "nexthost.exe"), "--keep", "test", "--store", str(self.store), "--owner", str(os.getpid()), "--hidden"], creationflags=stands_still)
        self.addCleanup(keeper.wait)
        self.addCleanup(keeper.kill)
        new = self.host_of(self.current, 3)
        self.window(program=self.current / "nexteditor.exe")
        wait_until(lambda: self.build_now() == new, 30, "the new build did not start")
        wait_until(lambda: not builds["unused"].exists(), 10, "a build that nobody uses stays")
        for name in ("kept", "before"):
            self.assertTrue((builds[name] / "nexthost.exe").exists() and (builds[name] / "settings/editor-default.json").exists(), name)


if __name__ == "__main__":
    unittest.main()
