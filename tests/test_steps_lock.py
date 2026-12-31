"""Checks the lock of the steps: what a smaller model may not run before a step was accepted, and that nobody else notices it.

Build first (zig build), then: python scripts/test.py steps_lock
"""
import json
import os
import sys
import unittest
from unittest import mock

from editor import PROGRAM, nexteditor, on_windows
from test_agent import ACCOUNT_ROW, ENDS, SEND, AgentTest, agent, own, say
from test_other_models import FakeOpenRouter, write_key
from test_services import new_key

sys.path.insert(0, str(PROGRAM.parent / "python"))
import nexteditor_mcp

STEPS = {"version": 1, "works": "Creatures/*", "steps": [{
    "name": "views", "title": "Views", "directive": "views.md", "after": [], "files": [{"name": "front", "what": "Front view"}],
    "references": [], "checks": [], "opens": {"commands": ["tools/generate"], "tools": ["mcp__nexteditor__generate_3d"]}, "person": False}]}
HANDS_IN = own("hand_in", step="views", work="Creatures/Llama", files=["Creatures/Llama/notes.txt"])
SHUT = "python tools/generate.py Creatures/Llama"


def before(tool="Bash", by=None, **given):
    """The answer of the editor before a tool runs."""
    return "before " + json.dumps({"tool": tool, "input": given, **({"agent": by} if by else {})})


@on_windows  # Linux has no other models yet
class LockTest(AgentTest):
    def setUp(self):
        super().setUp()
        self.service, self.key = FakeOpenRouter(self), new_key()
        write_key(self.store, self.key)
        self.write("views.md", "Four views")
        self.write("Creatures/Llama/notes.txt", "wool")
        self.write(".nexteditor/steps.json", json.dumps(STEPS))
        self.settle({"trusted": [self.folder.as_posix()]})

    def options(self, *extra):
        return [*super().options(), "--host", f"--openrouter {self.service.address}", *extra]

    def ask(self, *lines, isSmall=True, first=(), extra=()):
        """What the editor said before each tool, for a model of another company or for Claude."""
        self.scripts(t="|".join([*lines, HANDS_IN, "say done"]))
        choose = (ACCOUNT_ROW, 'until "agentOtherKey":true', "wait 20", 'click "MiniMax M3"', "wait 5") if isSmall else ()
        self.panel(*choose, *first, *say("do t"), ENDS, extra=extra)
        return [json.loads(text.removeprefix("Before: ")) for file in self.home.glob(".claude*/projects/*/*.jsonl") for text in self.texts(file.stem, file.parents[2].name) if text.startswith("Before: ")]

    def handed(self):
        """What the last conversation got for a step that it handed in."""
        return str([part["content"] for file in self.home.glob(".claude*/projects/*/*.jsonl") for part in self.parts(file.stem, file.parents[2].name) if part["type"] == "tool_result"])

    def assert_shut(self, answers):
        refused = [each for each in answers if each]
        self.assertEqual([each["permissionDecision"] for each in refused], ["deny"])
        for word in ("views", "Creatures/Llama", "hand_in"):
            self.assertIn(word, refused[0]["permissionDecisionReason"], "it says what is missing and what to do")

    def assert_not_there(self, answers):
        self.assertEqual(len(answers), 1)
        self.assertNotIn("deny", json.dumps(answers))
        self.assertIn("no steps that are checked", self.handed())

    def test_it_is_shut_for_commands_tools_and_agents(self):
        command, tool, by_agent, free = self.ask(agent("tide", seconds=60), before(command=SHUT), before("mcp__nexteditor__generate_3d", prompt="Creatures/Llama"), before(by="tide", command=SHUT), before(command="git status"))
        for answers in (command, tool, by_agent):
            self.assert_shut(answers)
        self.assertNotIn("deny", json.dumps(free))
        self.assertIn("The person has to accept", self.handed())

    def test_it_is_shut_in_the_mode_that_never_asks(self):
        mode = 'click "What it can do by itself"', "wait 5", 'click "Bypass permissions"', "wait 5"
        answers, = self.ask(before(command=SHUT), first=mode, extra=("--set", "agent.bypass=true"))
        self.assert_shut(answers)

    def test_claude_itself_is_not_checked(self):
        self.assert_not_there(self.ask(before(command=SHUT), isSmall=False))

    def test_a_project_without_steps_is_as_before(self):
        (self.folder / ".nexteditor/steps.json").unlink()
        self.assert_not_there(self.ask(before(command=SHUT)))

    def test_a_folder_without_trust_is_asked_about_and_then_shut(self):
        self.settle({})
        self.scripts(t=before(command=SHUT) + "|say end")
        choose = ACCOUNT_ROW, 'until "agentOtherKey":true', "wait 20", 'click "MiniMax M3"', "wait 5"
        waits, done = self.panel(*choose, *say("do t"), "wait 20", "state", 'click "Yes, I trust it"', "wait 5", SEND, ENDS)
        self.assertEqual((waits["agentMessages"], waits["agentDraft"]), (0, "do t"), "nothing starts before the yes")
        self.assertIn('"deny"', "\n".join(done["agentLines"]))

    def test_off_is_off(self):
        self.assert_not_there(self.ask(before(command=SHUT), extra=("--set", "agent.supervisor=Off")))

    def test_only_advise_shuts_nothing(self):
        answers, = self.ask(before(command=SHUT), extra=("--set", "agent.supervisor=Only advise"))
        self.assertNotIn("deny", json.dumps(answers))
        self.assertIn("The person has to accept", self.handed(), "the check itself is there")

    def test_a_conversation_does_not_switch_it_off(self):
        for name, value in (("agent.supervisor", "Off"), ("agent.supervisor-most", 1), ("agent.supervisor-model", "x")):
            with self.subTest(name=name), self.assertRaisesRegex(nexteditor.EditorError, "Only the person changes"):
                self.start("--settings", str(self.store)).set_settings(values={name: value})

    def test_a_script_does_not_hand_in(self):
        with self.assertRaisesRegex(nexteditor.EditorError, "Only a conversation"):
            self.start("--settings", str(self.store)).hand_in(step="views", work="Creatures/Llama", files=[])


class ListTest(unittest.TestCase):
    def names(self, **environment):
        kept = {name: value for name, value in os.environ.items() if name != "NEXTEDITOR_STEPS"}
        with mock.patch.dict(os.environ, {**kept, **environment}, clear=True):
            return [each["name"] for each in nexteditor_mcp.Server().find_operations()]

    def test_the_tool_is_only_offered_where_steps_are_checked(self):
        usual = self.names()
        self.assertNotIn("hand_in", usual)
        self.assertEqual([each for each in self.names(NEXTEDITOR_STEPS="1") if each != "hand_in"], usual)
        self.assertIn("hand_in", self.names(NEXTEDITOR_STEPS="1"))
