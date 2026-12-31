"""Windowed UI checks for Antigravity (agy) provider inside NextEditor.

Build first (zig build), then in this folder: python -m unittest test_agy_ui -v
Uses tests/fake_agy.py via --agy so no real Antigravity account is touched.
"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
import subprocess
import unittest

from editor import ROOT, FolderTest, command, read_states, wait_until
import fake_agy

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

    def runs(self, *steps, account="", until=()):
        """The names on the screen, the lines, and the arguments of each run of Antigravity, with this account active.
        The window stays open until these subcommands ran: one that closes ends the programs that it just started."""
        folder = self.home / ".nexteditor/accounts/antigravity/work"
        folder.mkdir(parents=True)
        self.store.mkdir(parents=True)
        accounts = {"active": account, "list": [{"id": "work", "name": "Work", "folder": folder.as_posix()}]}
        (self.store / "assistant.json").write_text(json.dumps({"providers": {"antigravity": accounts}}), encoding="utf-8")
        seen = self.place / "seen.txt"
        extra = ["--agy", str(AGY), "--accounts", str(self.home), "--settings", str(self.store)]
        said = self.place / "said.txt"

        def look():
            states, lost = read_states(said.read_text(encoding="utf-8"))
            self.assertFalse(lost)
            runs = [json.loads(line) for line in seen.read_text(encoding="utf-8").split("\n")[:-1]] if seen.exists() else []
            return (states, runs) if states and "agentLines" in states[-1] and {run[0] for run in runs}.issuperset(until) else None

        with said.open("w", encoding="utf-8") as file:
            line = command("wait 20", *steps, "names", "state", "wait 100000000", folder=self.folder, extra=extra)
            process = subprocess.Popen(line, stdout=file, stderr=subprocess.STDOUT, env={**os.environ, "FAKE_AGY_SEEN": str(seen)})
        try:
            (*_, names, state), runs = wait_until(look, 60, f"these never ran all: {until}")
        finally:
            process.kill()
            process.wait()
        self.flags = ["--gemini-dir", folder.as_posix(), "--app-data-dir", (folder / "antigravity-cli").as_posix()]
        return [each[1] for each in names["names"]], state["agentLines"], runs

    # A title, a side question, the list of before, the servers and the quota: each is a subcommand.
    WRITE = "key escape", "wait 5", "run agent.focus", "wait 5"
    ASKS_ALL = (*OPEN, "type second_turn", SEND, 'until "Second reply"', ENDS, "type /btw what is this?", SEND, "until /btw", "wait 30",
                'click "Conversations of before"', "wait 5", *WRITE, "type /mcp", SEND, "wait 30", *WRITE, "type /login", SEND, "wait 30")

    def test_with_another_account_only_the_conversation_runs(self):
        names, lines, runs = self.runs(*self.ASKS_ALL, 'click "More about Work of Antigravity"', "wait 5", account="work")
        self.assertEqual(runs, [["acp", "--stdio", *self.flags]])
        self.assertTrue(any("Your question was not sent" in line and '"Work" is in use' in line for line in lines), lines)
        self.assertIn("Log out", names)
        self.assertNotIn("Refresh", names)

    def test_with_the_default_account_the_subcommands_run(self):
        names, lines, _ = self.runs(*self.ASKS_ALL, 'click "More about Antigravity"', "wait 5", until=("acp", "models", "-p", "conversations", "mcp", "usage"))
        self.assertFalse(any("Your question was not sent" in line for line in lines), lines)
        self.assertIn("Refresh", names)

    def test_a_login_is_for_the_account_in_use(self):
        card = (*OPEN, "type error_login", SEND, ENDS, "see Log in", 'click "Log in"', "wait 5")
        page = (*self.WRITE, "type /login", SEND, "wait 10", 'click "More about Work of Antigravity"', "wait 5", 'click "Log out"')
        _, _, runs = self.runs(*card, *page, account="work", until=("login", "logout"))
        self.assertCountEqual([run for run in runs if run[0] != "acp"], [["login", *self.flags], ["logout", *self.flags]])

    def test_with_another_account_the_conversations_of_the_default_one_go_away(self):
        """They stayed in the list, and one opened with the account that was chosen meanwhile."""
        look = 'click "Conversations of before"'
        names, _, _ = self.runs(*OPEN, look, "see Fake History Chat", "key escape", "wait 5", "key escape", "wait 5",  # the first one leaves the search
                                'click "Account"', "wait 5", 'click "Work"', "wait 5", look, "wait 30")
        self.assertNotIn("Fake History Chat", names)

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

    def test_title_that_was_asked_for_stays_when_the_agent_tells_its_own_later(self):
        """Which of the two came last was chance: 9 of 96 turns ended with the other title on 2026-12-28."""
        state = self.run_editor(*OPEN, "type late_title", SEND, 'until "agentTitle":"Fake Generated Title"', ASKS, "key enter", ENDS)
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

    def test_runs_that_write_down_their_arguments_at_once_lose_no_line(self):
        """Several subcommands run at the same time, and the other tests here read what each of them wrote."""
        seen = self.place / "seen.txt"
        lines = [f"line {number}" for number in range(400)]
        with ThreadPoolExecutor(8) as pool:
            list(pool.map(lambda line: fake_agy.note(str(seen), line + "\n"), lines))
        self.assertEqual(sorted(seen.read_text(encoding="utf-8").splitlines()), sorted(lines))


if __name__ == "__main__":
    unittest.main()
