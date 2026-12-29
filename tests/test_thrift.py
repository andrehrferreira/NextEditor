"""Checks how the editor saves tokens of the agents, and the page that says where the tokens went. Build first (zig build),
then in this folder: python -m unittest test_thrift
"""
from datetime import UTC, datetime, timedelta
import json
import os
import re
import unittest
from unittest.mock import patch

from test_agent import ENDS, AgentTest, agent


def before(tool, name=None, **given):
    return "before " + json.dumps({"tool": tool, "input": given, **({"agent": name} if name else {})})


class AgentTokensTest(AgentTest):
    def choose(self, **values):
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"agent." + name.replace("_", "-"): value for name, value in values.items()}), encoding="utf-8")

    def told(self, script):
        """What the hooks before the last tool of the script answered."""
        last = self.talk(script, ENDS)[-1]["agentLast"]
        self.assertIn("Before: ", last)
        return json.loads(last.split("Before: ")[1])


class LongestWaitTest(AgentTokensTest):
    WORKS = agent("farm", seconds=30) + "|pause 1|"

    def test_long_command_of_an_agent_ends_its_wait_after_four_minutes(self):
        [answer] = self.told(self.WORKS + before("Bash", "farm", command="make", timeout=600000, description="Builds"))
        self.assertEqual(answer["hookEventName"], "PreToolUse")
        self.assertEqual(answer["updatedInput"], {"command": "make", "timeout": 240000, "description": "Builds"})
        self.assertIn("at most 4 minutes each", answer["additionalContext"])
        self.assertNotIn("permissionDecision", answer)

    def test_other_commands_stay_as_they_are(self):
        for given in [{"timeout": 60000}, {"timeout": 240000}, {}, {"timeout": 600000, "run_in_background": True}]:
            with self.subTest(given):
                self.assertEqual(self.told(self.WORKS + before("Bash", "farm", command="make", **given)), [None])

    def test_main_conversation_waits_as_long_as_it_asked(self):
        self.assertEqual(self.told(before("Bash", command="make", timeout=600000)), [None])

    def test_person_chooses_the_time_or_turns_it_off(self):
        asks = self.WORKS + before("PowerShell", "farm", command="make", timeout=600000)
        self.choose(longest_wait=2.5)
        self.assertEqual(self.told(asks)[0]["updatedInput"]["timeout"], 150000)
        self.choose(longest_wait=0)
        self.assertEqual(self.told(asks), [None])
        self.choose(hour_cache=True)
        self.assertEqual(self.told(asks), [None])

    def test_command_is_not_ended_where_claude_has_no_background(self):
        with patch.dict(os.environ, CLAUDE_CODE_DISABLE_BACKGROUND_TASKS="1"):
            self.assertEqual(self.told(self.WORKS + before("Bash", "farm", command="make", timeout=600000)), [None])


class HandOverTest(AgentTokensTest):
    def test_agent_with_a_long_conversation_is_told_once(self):
        works = agent("farm", seconds=30, context=163000) + "|pause 2|"
        [answer] = self.told(works + before("Read", "farm", file_path="a.txt"))
        self.assertIn("163 thousand tokens", answer["additionalContext"])
        self.assertEqual(self.told(works + before("Read", "farm", file_path="a.txt") + "|" + before("Read", "farm", file_path="a.txt")), [None])

    def test_short_one_and_one_that_the_person_lets_go_on_are_not(self):
        asks = before("Read", "farm", file_path="a.txt")
        self.assertEqual(self.told(agent("farm", seconds=30, context=90000) + "|pause 2|" + asks), [None])
        self.choose(hand_over_at=0)
        self.assertEqual(self.told(agent("farm", seconds=30, context=163000) + "|pause 2|" + asks), [None])


class ThriftyStartTest(AgentTokensTest):
    def test_claude_is_told_to_spend_little_and_the_long_cache_is_a_choice(self):
        self.assertEqual(self.talk("thrift", ENDS)[-1]["agentLast"], "True None")
        self.choose(save_tokens=False, hour_cache=True)
        self.assertEqual(self.talk("thrift", ENDS)[-1]["agentLast"], "False 1h")


class SpendingTest(AgentTokensTest):
    def request(self, id, days, read, written, output=100, thinking=0, content=()):
        time = (datetime.now(UTC) - timedelta(days=days)).strftime("%Y-%m-%dT%H:%M:%S.000Z")
        usage = {"input_tokens": 0, "cache_read_input_tokens": read, "cache_creation_input_tokens": written, "output_tokens": output, "output_tokens_details": {"thinking_tokens": thinking}}
        return json.dumps({"type": "assistant", "timestamp": time, "message": {"id": id, "role": "assistant", "content": list(content), "usage": usage}})

    def keep(self, name, *lines, account=".claude"):
        project = re.sub("[^A-Za-z0-9]", "-", str(self.folder))
        file = self.home / account / "projects" / name.replace("<project>", project)
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text("\n".join(lines) + "\n", encoding="utf-8")

    def page(self, *steps):
        opens = ("run agent.focus", "wait 5", 'click "More"', "wait 5", 'click "Spending"', 'until "agentSpending":{', "wait 5")
        return self.play(*opens, *steps, "state", extra=self.options())[-1]

    def test_all_accounts_count_and_what_was_carried_counts_once(self):
        """The folder has the drive in the other spelling in the second account, as Claude Code makes it from another program."""
        self.two_accounts()
        project = re.sub("[^A-Za-z0-9]", "-", str(self.folder))
        first, second = self.request("a1", 1, 0, 40000, 0), self.request("a2", 1, 40000, 1000, 0)
        self.keep("<project>/one.jsonl", first)
        self.keep(f"{project[0].swapcase()}{project[1:]}/one.jsonl", first, second, account=".claude-accounts/studio")
        now = self.page()["agentSpending"]["project"]["now"]
        self.assertEqual((now["requests"], now["lost"]), (2, 0))
        self.assertAlmostEqual(now["cost"], 40000 * 1.25 + 40000 * 0.05 + 1000 * 1.25)

    def test_page_tells_what_was_paid_again_and_offers_the_long_cache(self):
        command = {"type": "tool_use", "id": "t", "name": "Bash", "input": {"command": "make"}}
        waits = [self.request("a1", 1, 0, 100000, 200, 100, [command]), json.dumps({"type": "user", "text": '"output_tokens" in a result'}), self.request("a2", 1, 0, 101000, 0)]
        self.keep("<project>/one/subagents/agent-a.jsonl", *waits)
        self.keep("<project>/two.jsonl", waits[0])  # a fork, with a request that counted already
        self.keep("other/three.jsonl", self.request("c0", 20, 0, 90000), self.request("c1", 9, 0, 40000, 0), self.request("c2", 8, 40000, 1000, 0))
        spending = self.page()["agentSpending"]
        now = spending["project"]["now"]
        self.assertEqual((spending["files"], now["requests"], now["lost"]), (3, 2, 1))
        self.assertAlmostEqual(now["cost"], 100000 * 1.25 + 200 * 5 + 101000 * 1.25)
        self.assertAlmostEqual(now["again"], 100000 * 1.25)
        self.assertAlmostEqual(now["agents"], now["cost"])
        self.assertAlmostEqual(now["hourCache"], 101000 * 0.75 - 100000 * 1.2)
        self.assertEqual(now["outputs"][:2], [100, 100])
        self.assertEqual(now["bySize"][0], 0)
        self.assertEqual(spending["project"]["before"]["requests"], 0)
        self.assertEqual(spending["all"]["before"]["requests"], 2)
        self.assertEqual(spending["all"]["before"]["lost"], 0)
        self.page('click "Keep it for 1 hour in this project"', "wait 60")
        self.assertIs(json.loads((self.folder / ".nexteditor/settings.json").read_text(encoding="utf-8"))["agent.hour-cache"], True)


if __name__ == "__main__":
    unittest.main()
