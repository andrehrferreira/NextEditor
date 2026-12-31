"""Checks that the whole work of a conversation goes on through restarts, a new build and a fall: its agents, its commands, its
question, what waits, and the ceiling of the agents (docs/specs/nexthost.md, Keepers).

Build first (zig build), then in this folder: python -m unittest test_kept_work
"""
import json
import os
import subprocess
import time
from unittest import mock

from editor import connect, wait_until
from test_agent import ASKS, BASH, ENDS, OPEN, say
from test_ceiling import Job, Person, is_running, left_out
from test_kept_chat import KeptTest
from test_update import UNSIZED, InstalledTest, end

SECONDS = 50  # the agents and the command work for longer than all the restarts of a test take


class KeptWorkTest(InstalledTest, KeptTest):
    def order(self, kind, **values):
        return f"{kind} {json.dumps({'seconds': SECONDS, **values})}"

    def open_installed(self, *steps):
        """The editor of the person, in the place where it is installed."""
        parts = [part for step in ("wait 20", *OPEN, *steps, "wait 1000000") for part in ("--step", step)]
        process = subprocess.Popen([str(self.current / "nexteditor.exe"), str(self.folder), *UNSIZED, *self.options(*self.kept), *parts], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return connect(process.pid, self)

    def begin_all(self):
        """Two agents and a command behind the answer, which asks the person something, and a message that waits."""
        self.settle({"trusted": [self.folder.as_posix()]})  # so a window says how its conversations are
        (self.store / "settings.json").write_text(json.dumps({"agent.cpu-limit": 50, "agent.program-limit": 77, "agent.cpu-away": 10}), encoding="utf-8")
        self.scripts(t="|".join((self.order("agent", name="castle"), self.order("agent", name="door", seconds=SECONDS + 3), self.order("background", description="checks"), "say begun|pause 4", BASH, "say went on")))
        editor = self.open_installed(*say("do t"), 'until "agentLast":"begun"', *say("say third"), ASKS)
        wait_until(lambda: (kept := self.saved().get("keeper")) and kept["ready"] and kept["queue"], 40, "the work did not begin")
        return editor

    def state(self, editor):
        return editor.call("conversations").get("conversations", [{}])[0].get("state")

    def restart(self, editor):
        """The next window, when it has the question of the conversation again."""
        editor.command("app.restart")
        again = self.opened_again([editor])
        wait_until(lambda: self.state(again) == "waits for the person", 30, "the question did not come back")
        return again

    def is_whole(self, claude, job):
        """The same program, with its agents, inside of the same ceiling."""
        self.assertEqual((self.claudes(), self.processes()), (claude, 1))
        self.assertTrue(job.holds(claude[0]))
        self.assertEqual((job.limit(), job.fence()[0]), (50, 77))
        if (os.cpu_count() or 1) in range(8, 65):
            wait_until(lambda: left_out(job.fence()[1]) == os.cpu_count() // 2, 6, "half of the processors is not of the person any more")

    def ends_well(self, claude):
        """The window that was opened last falls, and the one after it has everything until its end."""
        with mock.patch("editor.PROGRAM", self.current / "nexteditor.exe"):  # a keeper lets in only the editor that started it
            asked, went_on, done = self.panel(ASKS, "state", 'click "Yes"', 'until "agentLast":"third"', "state", 'until "agentRunning":[]', 'until "agentBackground":[]', ENDS, extra=self.kept)
        self.assertEqual((asked["agentWaiting"], asked["agentQueue"], asked["agentDraft"]), (1, 1, ""))
        for state in (asked, went_on):
            self.assertEqual((len(state["agentRunning"]), len(state["agentBackground"])), (2, 1), "the work behind the answer is not there, or it ended before the last window and this shows nothing")
        self.assertEqual((self.people(done), done["agentQueue"], done["agentWaiting"], self.processes()), (["person: do t", "person: say third"], 0, 0, 1))
        texts = self.texts(done["agentSession"])
        self.assertEqual([texts.count(each) for each in ("do t", "begun", "went on", "say third", "third")], [1] * 5)
        for name in ("castle", "door", "checks"):
            self.assertEqual(sum(name in text and text.endswith("ended") for text in texts), 1, texts)
        self.assertNotIn("The editor", json.dumps(texts))
        self.assertNotIn("ended before their work was done", json.dumps(self.parts(done["agentSession"])))
        wait_until(lambda: not self.claudes(), 20, "the program went on after the person closed the window")
        self.assertFalse(is_running(claude[0]))

    def test_all_of_the_work_goes_on_through_a_new_build_a_second_restart_and_a_fall(self):
        Person.of(self.store, self).rest(0)
        self.newer_build()
        first = self.begin_all()
        wait_until(lambda: "newBuild" in first.status(), 10, "the new build was not seen")
        claude, job = self.claudes(), Job(self.store, self)
        self.is_whole(claude, job)
        second = self.restart(first)
        self.assertEqual((self.current / "nexteditor.exe").stat().st_mtime, (self.build / "nexteditor.exe").stat().st_mtime)
        self.is_whole(claude, job)
        third = self.restart(second)
        self.is_whole(claude, job)
        third.disconnect()
        end(third.process)
        time.sleep(1)
        self.is_whole(claude, job)
        self.ends_well(claude)
