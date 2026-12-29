"""Windowed UI checks for Antigravity (agy) provider inside NextEditor.

Build first (zig build), then in this folder: python -m unittest test_agy_ui -v
Uses tests/fake_agy.py via --agy so no real Antigravity account is touched.
"""
import unittest

from editor import ROOT, FolderTest

AGY = ROOT / "tests/fake_agy.py"
CLAUDE = ROOT / "tests/fake_claude.py"
NOTES = "notes.txt"
LOOK = (f"open {NOTES}", "run agent.focus", "wait 5")
OPEN = (*LOOK, 'click "Yes, I trust it"', "wait 5")
SEND = "key enter"
ASKS = 'until "agentHears":true'
ENDS = 'until "agentAnswering":false'


class AgyUiTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.home = self.place / "home"
        self.write(NOTES, "one\ntwo\nthree\n")

    def run_editor(self, *steps, with_claude=False, extra_args=()):
        extra = ["--agy", str(AGY), "--accounts", str(self.home), "--settings", str(self.store), *extra_args]
        if with_claude:
            extra += ["--claude", str(CLAUDE)]
        return self.play(*steps, "state", extra=extra, seconds=60)[-1]

    def test_standalone_agy_turn_permission_and_answer(self):
        state = self.run_editor(
            *OPEN,
            "type hello",
            SEND,
            ASKS,
            "key enter",
            ENDS,
            'until "agentTitle":"Fake Generated Title"',
        )
        self.assertFalse(state["agentAnswering"])
        self.assertFalse(state["agentHears"])
        self.assertTrue(any("Done." in line for line in state["agentLines"]))
        self.assertEqual(state["agentTitle"], "Fake Generated Title")

    def test_agy_error_limit_stops_turn_cleanly(self):
        state = self.run_editor(
            *OPEN,
            "type error_limit",
            SEND,
            ENDS,
        )
        self.assertFalse(state["agentAnswering"])
        self.assertTrue(any("RESOURCE_EXHAUSTED" in line for line in state["agentLines"]))

    def test_agy_error_login_stops_turn_cleanly(self):
        state = self.run_editor(
            *OPEN,
            "type error_login",
            SEND,
            ENDS,
        )
        self.assertFalse(state["agentAnswering"])
        self.assertTrue(any("UNAUTHENTICATED" in line for line in state["agentLines"]))

    def test_bypass_is_offered_only_with_its_setting_and_auto_approves(self):
        mode_menu = ('click "What it can do by itself"', "wait 5")
        names = self.play(
            *OPEN,
            *mode_menu,
            "names",
            extra=["--agy", str(AGY), "--accounts", str(self.home), "--settings", str(self.store)],
            seconds=60,
        )[-1]["names"]
        self.assertNotIn("Bypass permissions", [each[1] for each in names])

        done = self.run_editor(
            *LOOK,
            *mode_menu,
            'click "Bypass permissions"',
            "wait 5",
            "type mode_reset",
            SEND,
            ENDS,
            extra_args=("--set", "agent.bypass=true"),
        )
        self.assertEqual(done["agentMode"], "bypassPermissions")
        self.assertFalse(done["agentHears"])
        self.assertEqual(done["agentWaiting"], 0)
        self.assertTrue(any("Done." in line for line in done["agentLines"]))

    def test_mode_change_on_bar_and_shift_tab_updates_session(self):
        state = self.run_editor(
            *OPEN,
            "type hello",
            SEND,
            ASKS,
            "key enter",
            ENDS,
            "run agent.focus",
            "wait 3",
            "key shift+tab",
            "wait 5",
        )
        self.assertEqual(state["agentMode"], "acceptEdits")

        planned = self.run_editor(
            *LOOK,
            'click "What it can do by itself"',
            "wait 5",
            'click "Plan"',
            'until "agentMode":"plan"',
        )
        self.assertEqual(planned["agentMode"], "plan")

    def test_interrupt_with_escape_stops_turn(self):
        state = self.run_editor(
            *OPEN,
            "type cancel_me",
            SEND,
            'until "Working on long task..."',
            "key escape",
            ENDS,
        )
        self.assertFalse(state["agentAnswering"])
        self.assertTrue(any("Interrupted" in line for line in state["agentLines"]))

    def test_queued_messages_run_sequentially_in_ui(self):
        state = self.run_editor(
            *OPEN,
            "type cancel_me",
            SEND,
            'until "Working on long task..."',
            "type second_turn",
            SEND,
            "key escape",
            'until "Second reply"',
            ENDS,
        )
        self.assertFalse(state["agentAnswering"])
        self.assertTrue(any("Second reply" in line for line in state["agentLines"]))

    def test_aside_question_with_btw(self):
        state = self.run_editor(
            *OPEN,
            "type /btw what is this?",
            SEND,
            'until "Fake side answer."',
        )
        self.assertTrue(any("Fake side answer." in line for line in state["agentLines"]))

    def test_provider_handoff_to_claude(self):
        state = self.run_editor(
            *OPEN,
            "type hello",
            SEND,
            ASKS,
            "key enter",
            ENDS,
            'click "The model, and how much it thinks"',
            "wait 5",
            'click "Claude Code"',
            "wait 5",
            with_claude=True,
            extra_args=("--set", "agent.provider=Antigravity"),
        )
        self.assertTrue(any("Switched to Claude Code" in line for line in state["agentLines"]))


if __name__ == "__main__":
    unittest.main()
