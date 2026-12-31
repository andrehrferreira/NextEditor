"""Checks the table of models: which model an agent begins with, and what the page Spending says of it. Build first (zig build),
then in this folder: python -m unittest test_model_table
"""
from datetime import UTC, datetime, timedelta
import json
import os
import re
import subprocess
from threading import Timer

from test_agent import ENDS
from test_thrift import AgentTokensTest

CALL = "toolu_1"


class ModelTableTest(AgentTokensTest):
    def setUp(self):
        super().setUp()
        self.counts = self.store / "model-table.jsonl"
        self.conversation = self.home / "talk.jsonl"
        self.answered("claude-opus-5-6")

    def answered(self, model, agent=None, call=CALL):
        """Writes the last answer of the conversation, or of an agent of it, with this call, after one of another model."""
        file = self.conversation.with_suffix("") / f"subagents/agent-{agent}.jsonl" if agent else self.conversation
        file.parent.mkdir(parents=True, exist_ok=True)
        lines = [{"type": "assistant", "message": {"role": "assistant", "model": each, "content": [{"type": "tool_use", "id": call}] if each == model else []}} for each in ("claude-haiku-4-5", model)]
        file.write_text("\n".join(json.dumps(line) for line in (*lines, {"type": "user", "message": {"content": '"assistant"'}})) + "\n", encoding="utf-8")

    def hook(self):
        """The hook as the editor gives it to Claude Code, or None."""
        settings = json.loads(self.talk("settings", ENDS)[-1]["agentLast"])
        found = settings["hooks"].get("PreToolUse")
        if not found:
            return None
        self.assertEqual((len(found), found[0]["matcher"], len(found[0]["hooks"])), (1, "Agent", 1))
        return found[0]["hooks"][0]

    def start(self, hook, description="Find the callers of draw", variables=None, asked=None, **task):
        """What the hook answers to the start of an agent, and the line that it counts."""
        given = {"description": description, "prompt": "Look at the secret place.", "subagent_type": "general-purpose", **task}
        told = {"cwd": str(self.folder), "transcript_path": str(self.conversation), "tool_name": "Agent", "tool_use_id": CALL, "tool_input": given, **(asked or {})}
        before = self.counted()
        variables = {name: value for name, value in os.environ.items() if name != "CLAUDE_CODE_SUBAGENT_MODEL"} | {"CLAUDE_CONFIG_DIR": str(self.home / ".claude"), **(variables or {})}
        done = subprocess.run([hook["command"], *hook["args"]], input=json.dumps(told), capture_output=True, encoding="utf-8", timeout=30, env=variables)
        self.assertEqual((done.returncode, done.stderr), (0, ""))
        answer = json.loads(done.stdout)["hookSpecificOutput"] if done.stdout else None
        if answer:
            self.assertEqual(answer, {"hookEventName": "PreToolUse", "updatedInput": given | {"model": answer["updatedInput"]["model"]}})
        new = self.counted()[len(before):]
        return answer and answer["updatedInput"]["model"], new[0] if new else None

    def counted(self):
        return [json.loads(line) for line in self.counts.read_text(encoding="utf-8").splitlines()] if self.counts.exists() else []

    def test_it_only_counts_from_the_start_and_keeps_no_word_of_the_task(self):
        model, line = self.start(self.hook())
        self.assertIsNone(model)
        self.assertRegex(line.pop("time"), r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
        self.assertEqual(line, {"call": CALL, "kind": "search", "from": "opus", "to": "haiku", "changed": False})

    def test_off_gives_no_hook(self):
        self.choose(model_table="Off")
        self.assertIsNone(self.hook())

    def test_on_gives_the_model_of_the_table_which_the_person_can_change(self):
        self.choose(model_table="On", model_docs="Haiku", model_mechanical="As it is")
        hook = self.hook()
        for description, model in {"r3: Find the callers of draw": "haiku", "Write tests for the parser": "sonnet", "Corrigir os testes": "sonnet", "Update the changelog": "haiku", "Rename Foo to Bar": None}.items():
            with self.subTest(description):
                given, line = self.start(hook, description)
                self.assertEqual((given, line["changed"]), (model, model is not None))

    def test_what_is_hard_or_in_doubt_keeps_its_model(self):
        self.choose(model_table="On")
        hook = self.hook()
        for description in ("Review the tests", "Find and fix the bug", "Fix the login and add tests", "Implement the test runner", "Find the cause of the crash", "Paint the castle", ""):
            with self.subTest(description):
                given, line = self.start(hook, description)
                self.assertEqual((given, line["kind"], "to" in line), (None, "rest", False))
        self.assertEqual(self.start(hook, prompt="Find the place. Then fix it.")[0], None)
        self.assertEqual(self.start(hook, prompt="Find the place. Do not edit or fix it.")[0], "haiku")

    def test_named_model_and_type_with_a_model_stay(self):
        self.choose(model_table="On")
        hook = self.hook()
        agents = self.folder / ".claude/agents/team"
        agents.mkdir(parents=True)
        (agents / "a.md").write_text("---\nname: painter\nmodel: opus\n---\nmodel: inherit\n", encoding="utf-8")
        (agents / "b.md").write_text('---\nname: "reader"\ndescription: Reads\n---\nYou read.\n', encoding="utf-8")
        for task, kind in (({"model": "opus"}, "named"), ({"subagent_type": "painter"}, "fixed"), ({"subagent_type": "maker:helper"}, "fixed"), ({"subagent_type": "fork"}, "fixed"), ({"variables": {"CLAUDE_CODE_SUBAGENT_MODEL": "opus"}}, "fixed")):
            with self.subTest(task):
                given, line = self.start(hook, **task)
                self.assertEqual((given, line["kind"]), (None, kind))
        self.assertEqual(self.start(hook, subagent_type="reader")[0], "haiku")
        self.assertEqual(self.start(hook, "The callers of draw", subagent_type="Explore")[0], "haiku")

    def test_it_never_goes_up_and_an_agent_of_an_agent_is_beside_its_own_model(self):
        self.choose(model_table="On")
        hook = self.hook()
        self.answered("claude-haiku-5-5", agent="a1")
        self.assertEqual(self.start(hook, asked={"agent_id": "a1"})[0], None)
        self.answered("claude-sonnet-5-6")
        self.assertEqual([self.start(hook, each)[0] for each in ("Find the callers", "Write the tests")], ["haiku", None])
        self.answered("maker/other-1")
        self.conversation.write_text(self.conversation.read_text(encoding="utf-8").replace("claude-haiku-4-5", "maker/other-1"), encoding="utf-8")
        self.assertEqual(self.start(hook)[0], None)

    def test_answer_with_the_call_can_come_a_moment_later(self):
        self.choose(model_table="On")
        hook = self.hook()
        self.answered("claude-opus-5-6", call="toolu_0")
        Timer(0.2, self.answered, ["claude-haiku-5-5"]).start()
        self.assertEqual(self.start(hook)[1]["from"], "haiku")
        self.answered("claude-opus-5-6", call="toolu_0")
        self.assertEqual(self.start(hook)[1]["from"], "opus")  # it never came

    def test_agent_starts_as_it_was_asked_when_the_hook_fails(self):
        self.choose(model_table="On")
        hook = self.hook()
        self.assertEqual(self.start(hook, asked={"tool_input": None}), (None, None))
        self.assertEqual(self.start(hook, asked={"transcript_path": str(self.home / "none.jsonl")})[0], None)
        self.counts.unlink()
        self.counts.mkdir()  # nothing can be counted
        done = subprocess.run([hook["command"], *hook["args"]], input="{broken", capture_output=True, encoding="utf-8", timeout=30)
        self.assertEqual((done.returncode, done.stdout, done.stderr), (0, "", ""))

    def keep(self, name, call, model, days=1):
        """An agent of this project that read 100 thousand tokens and wrote 1 thousand."""
        file = self.home / ".claude/projects" / re.sub("[^A-Za-z0-9]", "-", str(self.folder)) / f"one/subagents/agent-{name}.jsonl"
        file.parent.mkdir(parents=True, exist_ok=True)
        usage = {"input_tokens": 0, "cache_read_input_tokens": 50000, "cache_creation_input_tokens": 40000, "output_tokens": 1000}
        message = {"id": f"m{name}", "model": model, "role": "assistant", "content": [], "usage": usage}
        file.write_text(json.dumps({"type": "assistant", "timestamp": self.ago(days), "message": message}) + "\n", encoding="utf-8")
        file.with_suffix(".meta.json").write_text(json.dumps({"toolUseId": call}), encoding="utf-8")

    def ago(self, days):
        return (datetime.now(UTC) - timedelta(days=days)).strftime("%Y-%m-%dT%H:%M:%SZ")

    def test_page_says_what_the_table_would_have_saved_and_what_it_saved(self):
        chosen = {"a": ("search", "haiku", False, "claude-opus-5-6"), "b": ("search", "haiku", True, "claude-haiku-5-5"), "c": ("rest", None, False, "claude-opus-5-6"), "d": ("tests", "sonnet", False, "claude-opus-5-6")}
        lines = []
        for name, (kind, to, changed, model) in chosen.items():
            self.keep(name, f"toolu_{name}", model)
            lines.append({"time": self.ago(1), "call": f"toolu_{name}", "kind": kind, "from": "opus", **({"to": to} if to else {}), "changed": changed})
        self.keep("e", "toolu_not_counted", "claude-opus-5-6")
        self.store.mkdir(exist_ok=True)
        self.counts.write_text("{broken\n" + "\n".join(json.dumps(line) for line in lines) + "\n", encoding="utf-8")
        opens = ("run agent.focus", "wait 5", 'click "More"', "wait 5", 'click "Spending"', 'until "agentSpending":{', "wait 5", "state")
        now = self.play(*opens, extra=self.options())[-1]["agentSpending"]["project"]["now"]
        opus = 40000 * 1.25 + 50000 * 0.05 + 1000 * 5
        haiku = (40000 * 1.25 + 50000 * 0.1 + 1000 * 5) * 0.1 / 4
        self.assertEqual(now["looked"], 4)
        table = {line["kind"]: line for line in now["table"]}
        self.assertEqual({kind: (line["model"], line["agents"], line["changed"]) for kind, line in table.items()}, {"search": ("Haiku 5.5", 2, 1), "tests": ("Sonnet 5.6", 1, 0)})
        self.assertAlmostEqual(table["search"]["saved"], opus - haiku)
        self.assertAlmostEqual(table["search"]["saves"], opus - haiku)
        self.assertAlmostEqual(table["tests"]["saves"], opus / 2)
