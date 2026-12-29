"""End-to-end tests for multi-provider agent links (ACP, Codex, custom ACP config, handoff).

Build first (zig build), then in this folder: python -m unittest test_providers -v
"""
import json
import os
import unittest
from unittest import mock

from editor import ROOT, FolderTest

ACP = ROOT / "tests/fake_acp.py"
CODEX = ROOT / "tests/fake_codex.py"
NOTES = "notes.txt"
LOOK = (f"open {NOTES}", "run agent.focus", "wait 5")
OPEN = (*LOOK, 'click "Yes, I trust it"', "wait 5")
MODES = ('click "What it can do by itself"', "wait 5")
BYPASS = ("--set", "agent.bypass=true")
TRUST = "Yes, I trust it"
SEND = "key enter"
ASKS = 'until "agentHears":true'
ENDS = 'until "agentAnswering":false'


class MultiProviderTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.home = self.place / "home"
        self.write(NOTES, "alpha\nbeta\n")

    def test_acp_link_turn_and_permission_approval(self):
        extra = ["--acp", str(ACP), "--accounts", str(self.home), "--settings", str(self.store)]
        state = self.play(
            *OPEN,
            "type ask_perm",
            SEND,
            ASKS,
            "key enter",
            ENDS,
            "state",
            extra=extra,
            seconds=60,
        )[-1]
        self.assertEqual(state["agentProvider"], "opencode")
        self.assertIn("opencode", state["agentProviders"])
        self.assertFalse(state["agentAnswering"])
        self.assertTrue(any("ACP Done." in line for line in state["agentLines"]))

    def test_codex_app_server_turn_and_approval(self):
        extra = ["--codex", str(CODEX), "--accounts", str(self.home), "--settings", str(self.store)]
        state = self.play(
            *OPEN,
            "type ask_perm",
            SEND,
            ASKS,
            "key enter",
            ENDS,
            "state",
            extra=extra,
            seconds=60,
        )[-1]
        self.assertEqual(state["agentProvider"], "codex")
        self.assertIn("codex", state["agentProviders"])
        self.assertFalse(state["agentAnswering"])
        self.assertTrue(any("Codex Approved." in line for line in state["agentLines"]))

    def test_custom_acp_agent_from_setting(self):
        custom = f"MyBot={ACP.as_posix()} acp"
        extra = ["--set", f"agent.acp-agents={custom}", "--accounts", str(self.home), "--settings", str(self.store)]
        state = self.play(
            *OPEN,
            "type hello custom",
            SEND,
            ENDS,
            "state",
            extra=extra,
            seconds=60,
        )[-1]
        self.assertEqual(state["agentProvider"], "acp:mybot")
        self.assertIn("acp:mybot", state["agentProviders"])
        self.assertTrue(any("ACP reply:" in line and "hello custom" in line for line in state["agentLines"]))

    def test_handoff_from_acp_to_codex_carries_timeline_context(self):
        extra = ["--acp", str(ACP), "--codex", str(CODEX), "--accounts", str(self.home), "--settings", str(self.store)]
        state = self.play(
            *OPEN,
            "type first question on acp",
            SEND,
            ENDS,
            'click "Account"',
            "wait 5",
            'click "Codex"',
            "wait 5",
            "type continue on codex",
            SEND,
            ENDS,
            "state",
            extra=extra,
            seconds=60,
        )[-1]
        self.assertEqual(state["agentProvider"], "codex")
        self.assertTrue(any("CODEX_HANDOFF_OK:" in line and "OpenCode" in line for line in state["agentLines"]))

    def test_timeline_menu_handoff_opens_new_tab_with_context(self):
        extra = ["--acp", str(ACP), "--codex", str(CODEX), "--accounts", str(self.home), "--settings", str(self.store)]
        state = self.play(
            *OPEN,
            "type initial goal on opencode",
            SEND,
            ENDS,
            'click "More"',
            "wait 5",
            'click "Codex"',
            "wait 5",
            "run agent.focus",
            "wait 5",
            "type carry on",
            SEND,
            ENDS,
            "state",
            extra=extra,
            seconds=60,
        )[-1]
        self.assertEqual(state["agentTabs"], 2)
        self.assertEqual(state["agentProvider"], "codex")
        self.assertTrue(any("CODEX_HANDOFF_OK:" in line and "OpenCode" in line for line in state["agentLines"]))

    def test_provider_isolated_account_folder_sets_env(self):
        # Pre-seed an isolated Codex account folder in accounts store to verify CODEX_HOME isolation.
        isolated = self.home / ".nexteditor/accounts/codex/work"
        isolated.mkdir(parents=True, exist_ok=True)
        self.store.mkdir(parents=True, exist_ok=True)
        store_file = self.store / "assistant.json"
        store_file.write_text(json.dumps({
            "providers": {
                "codex": {
                    "active": "work",
                    "list": [{"id": "work", "name": "Work", "folder": isolated.as_posix()}],
                }
            }
        }), encoding="utf-8")
        extra = ["--codex", str(CODEX), "--accounts", str(self.home), "--settings", str(self.store)]
        state = self.play(
            *OPEN,
            "type show_env",
            SEND,
            ENDS,
            "state",
            extra=extra,
            seconds=60,
        )[-1]
        self.assertEqual(state["agentProvider"], "codex")
        self.assertTrue(any("CODEX_ENV=" in line and "work" in line.lower() for line in state["agentLines"]))

    def codex(self, *steps, extra=(), opens=OPEN):
        return self.play(*opens, *steps, "state", extra=["--codex", str(CODEX), "--accounts", str(self.home), "--settings", str(self.store), *extra], seconds=60)[-1]

    def names(self, *steps, extra):
        shown = self.play(*steps, "names", extra=[*extra, "--accounts", str(self.home), "--settings", str(self.store)], seconds=60)[-1]["names"]
        return [each[1] for each in shown]

    def test_another_mode_gives_codex_other_rights(self):
        show = ("run agent.focus", "wait 3", "type show_rights", SEND, ENDS)
        state = self.codex(*show, *MODES, 'click "Read only"', "wait 5", *show)
        rights = [line for line in state["agentLines"] if "RIGHTS" in line]
        self.assertEqual(state["agentMode"], "plan")
        self.assertEqual(len(rights), 2, state["agentLines"])
        self.assertIn("workspaceWrite", rights[0])
        self.assertIn("readOnly", rights[1])

    def test_codex_leaves_the_mode_that_never_asks(self):
        show = ("run agent.focus", "wait 3", "type show_rights", SEND, ENDS)
        state = self.codex(*MODES, 'click "Bypass permissions"', "wait 5", *show, *MODES, 'click "Ask before edits"', "wait 5", *show, extra=BYPASS)
        rights = [line for line in state["agentLines"] if "RIGHTS" in line]
        self.assertEqual(state["agentMode"], "default")
        self.assertIn("RIGHTS never dangerFullAccess", rights[0])
        self.assertIn("RIGHTS untrusted workspaceWrite", rights[1])

    def test_leaving_the_mode_that_never_asks_stops_the_work(self):
        state = self.codex(*MODES, 'click "Bypass permissions"', "wait 5", "type go_slow", SEND, 'until "Codex works on it"', *MODES, 'click "Read only"', ENDS, extra=BYPASS)
        self.assertEqual(state["agentMode"], "plan")
        self.assertTrue(any("worked without asking" in line for line in state["agentLines"]), state["agentLines"])

    def test_another_mode_waits_for_the_end_of_an_answer(self):
        steps = (*OPEN, "type go_slow", SEND, 'until "Codex works on it"', *MODES, 'click "Auto"', "wait 10", "state")
        working, ended = self.play(*steps, "run agent.focus", "wait 3", "key escape", ENDS, "wait 5", "state", extra=["--codex", str(CODEX), "--accounts", str(self.home)], seconds=60)
        self.assertTrue(working["agentAnswering"])
        self.assertEqual(working["agentMode"], "default")
        self.assertTrue(any("goes to the mode Auto when this answer ends" in line for line in working["agentLines"]), working["agentLines"])
        self.assertEqual(ended["agentMode"], "auto")

    def test_a_conversation_comes_back_without_the_mode_that_never_asks(self):
        steps = (*MODES, 'click "Bypass permissions"', "wait 5", "type hello", SEND, ENDS)
        self.assertEqual(self.codex(*steps, extra=BYPASS)["agentMode"], "bypassPermissions")
        again = self.codex(opens=LOOK)
        self.assertTrue(again["agentTitle"])
        self.assertEqual(again["agentMode"], "default")

    def test_menu_has_only_the_modes_that_may_be_chosen(self):
        agent = ["--acp", str(ACP)]
        before = self.names(*OPEN, *MODES, extra=agent)
        self.assertIn("Default", before)
        self.assertNotIn("Plan", before)  # nobody knows its modes before it starts
        steps = (*LOOK, "type hello", SEND, ENDS, *MODES)
        with mock.patch.dict(os.environ, {"FAKE_ACP_MODES": json.dumps({"now": "build", "all": ["build", "yolo", "plan"]})}):
            asks = self.names(*steps, extra=agent)
            offers = self.names(*steps, extra=[*agent, *BYPASS])
        self.assertIn("Plan", asks)
        self.assertNotIn("Yolo", asks)
        self.assertNotIn("Bypass permissions", asks)
        self.assertIn("Yolo", offers)

    def test_another_agent_starts_only_in_a_folder_that_is_trusted(self):
        for agent in (["--acp", str(ACP)], ["--codex", str(CODEX)]):
            with self.subTest(agent[0]):
                extra = [*agent, "--accounts", str(self.home), "--settings", str(self.place / agent[0])]
                asked, trusted = self.play(*LOOK, "type hello", SEND, "wait 20", "state", f'click "{TRUST}"', "wait 5", SEND, ENDS, "state", extra=extra, seconds=60)
                self.assertFalse(any("hello" in line for line in asked["agentLines"]))
                self.assertTrue(any("reply: " in line and "hello" in line for line in trusted["agentLines"]), trusted["agentLines"])

    def test_provider_is_no_setting_while_the_others_are_not_ready(self):
        editor = self.start("--accounts", str(self.home))
        listed = json.dumps(editor.settings())
        self.assertIn("agent.permission", listed)
        self.assertNotIn("agent.provider", listed)


if __name__ == "__main__":
    unittest.main()
