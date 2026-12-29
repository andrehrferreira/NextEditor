"""Checks what the editor asks when a person closes a window in which Claude works. A quiet window closes at once.

Build first (zig build), then in this folder: python -m unittest test_closing
"""
import subprocess
import unittest

from editor import command, connect, nexteditor, on_windows, wait_until
from test_agent import CLAUDE, ENDS, OPEN, AgentTest, agent, background, say
from test_update import CLOSE, QUERY_END, send

EXIT, BUTTON = "run file.exit", "click 1577 12"  # the X of a window of 1600
WORKS, ASKED, ANSWERED = 'until "agentAnswering":true', 'until "asks":true', 'until "asks":false'
BOX = "Claude is at work here. Close anyway?"
TO_REOPEN = 1  # kClosesToReopen of src/platform/host.h


class ClosingTest(AgentTest):
    def closes(self, script, *steps, extra=None):
        """Sends the script to Claude, plays the steps and returns what they said. The window has to be gone before the last one."""
        self.scripts(t=script)
        states = self.play(*OPEN, *say("do t"), *steps, "wait 20", "state", extra=self.options() if extra is None else extra)
        self.assertEqual(len(states), sum(step in ("state", "names") for step in steps), "the window closed without the question, or is still open")
        return states

    def listed(self, names):
        """The lines of the box about what works."""
        return [name for panel, name in names["names"] if panel == BOX and ": " in name]

    def play(self, *steps, **options):
        states = super().play(*steps, **options)
        return [{"names": [item[:2] for item in state["names"]]} if "names" in state else state for state in states]

    def test_quiet_window_closes_at_once(self):
        for way in (EXIT, BUTTON):
            with self.subTest(way=way):
                self.forget()
                self.closes("say done", 'until "agentLast":"done"', ENDS, way)

    def test_window_at_work_asks_and_only_close_closes(self):
        names, *stays = self.closes("wait", WORKS, EXIT, ASKED, "wait 5", "names", "key escape", ANSWERED, "wait 10", "state", BUTTON, ASKED, "wait 5", "key enter", ANSWERED, "wait 10", "state",
                                    EXIT, ASKED, "wait 5", 'click "Stay"', ANSWERED, "wait 10", "state", BUTTON, ASKED, "wait 5", 'click "Close"')
        line, = self.listed(names)
        self.assertRegex(line, "^(New conversation|\".+\"): Claude is working$")
        self.assertEqual([state["agentAnswering"] for state in stays], [True] * 3, "the answer does not stop, also not with Esc")

    def test_enter_stays_also_when_close_has_the_keyboard(self):
        self.closes("wait", WORKS, EXIT, ASKED, "wait 5", "key tab", "wait 5", "key enter", ANSWERED, "state", EXIT, ASKED, "wait 5", 'click "Close"')

    def test_what_goes_on_after_the_answer_asks_too(self):
        for script, said in ((background("Long check", seconds=60), "1 command in the background (Long check)"), (agent("castle", seconds=60) + "|" + agent("farm", seconds=60), "2 agents (castle, farm)")):
            with self.subTest(said=said):
                self.forget()
                names, = self.closes(script + "|say begun", 'until "agentLast":"begun"', ENDS, EXIT, ASKED, "wait 5", "names", 'click "Close"')
                line, = self.listed(names)
                self.assertTrue(line.endswith(": " + said), line)

    def test_work_that_ends_while_it_asks_does_not_close(self):
        state, names = self.closes("pause 3|say done", WORKS, EXIT, ASKED, 'until "agentLast":"done"', ENDS, "wait 5", "state", "names", 'click "Close"')
        self.assertEqual((state["asks"], self.listed(names)), (True, []))

    def test_files_that_are_not_saved_come_after_it(self):
        """Without a place for the session, which would bring them back."""
        self.scripts(t="wait")
        states = self.play(OPEN[0], "wait 5", "type x", *OPEN[1:], *say("do t"), WORKS, EXIT, ASKED, "wait 5", "names", 'click "Close"', "wait 10", "names", 'click "Cancel"', ANSWERED, "state",
                           EXIT, ASKED, "wait 5", 'click "Close"', "wait 10", 'click "Don\'t Save"', "wait 20", "state", extra=["--claude", str(CLAUDE), "--accounts", str(self.home)])
        self.assertEqual(len(states), 3, "the window closed without the question, or is still open")
        (first, second, kept) = states
        self.assertEqual((len(self.listed(first)), kept["unsaved"]), (1, ["notes.txt"]))
        self.assertIn(["Do you want to save the changes?", "Don't Save"], second["names"])

    def begin(self):
        """An editor that stays open with Claude at work."""
        self.scripts(t="wait", b="b\n")
        steps = ("wait 20", *OPEN, *say("do t"), WORKS, "open b", "wait 1000000")
        process = subprocess.Popen(command(*steps, folder=self.folder, extra=self.options()), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editor = connect(process.pid, self)
        wait_until(lambda: editor.status()["document"] == "b", 30, "Claude did not begin")
        return process, editor

    @on_windows
    def test_windows_asks_when_a_person_closes_it_and_not_when_the_session_ends(self):
        process, editor = self.begin()
        self.assertEqual(send(process.pid, QUERY_END), 1)
        self.assertNotIn("asksThePerson", editor.status())
        send(process.pid, CLOSE)
        self.assertEqual(editor.status()["asksThePerson"], "if the window closes while Claude works")
        with self.assertRaisesRegex(nexteditor.EditorError, "if the window closes while Claude works"):
            editor.window_input(steps=["key escape"])
        self.assertIsNone(process.poll())

    @on_windows
    def test_updater_closes_a_window_at_work_without_a_question(self):
        process, _ = self.begin()
        send(process.pid, CLOSE, TO_REOPEN)
        self.assertEqual(process.wait(20), 0)


if __name__ == "__main__":
    unittest.main()
