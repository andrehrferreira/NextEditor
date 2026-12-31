"""Checks how the editor saves tokens of the agents, and the page that says where the tokens went. Build first (zig build),
then in this folder: python -m unittest test_thrift
"""
from datetime import UTC, datetime, timedelta
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import unittest
from unittest.mock import patch

from test_agent import ENDS, AgentTest, agent, say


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


class LongConversationTest(AgentTokensTest):
    LONG = "context 163000|say read"

    def settings(self):
        return json.loads(self.talk("settings", ENDS)[-1]["agentLast"])

    def journal(self, session, folder=None, **values):
        place = (folder or self.folder) / ".rulebook/sessions"
        place.mkdir(parents=True, exist_ok=True)
        (place / f"{session}.todo.json").write_text(json.dumps({"session": session, "open": [], "done": [], **values}), encoding="utf-8")

    def keeps(self, **asked):
        """What the hook of the editor prints, as Claude Code runs it."""
        keeper = Path(__file__).resolve().parent.parent / "python/nexteditor_keep.py"
        done = subprocess.run([sys.executable, "-B", "-X", "utf8", keeper], input=json.dumps(asked), capture_output=True, encoding="utf-8", timeout=30)
        self.assertEqual((done.returncode, done.stderr), (0, ""))
        return done.stdout.strip()

    def test_claude_gets_the_window_and_the_longest_output_and_the_person_can_leave_them_to_it(self):
        settings = self.settings()
        self.assertEqual((settings["autoCompactWindow"], settings["bashOutputMaxChars"]), (200000, 12000))
        self.choose(compact_at=50, longest_output=20)
        settings = self.settings()
        self.assertEqual((settings["autoCompactWindow"], settings["bashOutputMaxChars"]), (100000, 20000))
        self.choose(compact_at=0, longest_output=0)
        settings = self.settings()
        self.assertFalse({"autoCompactWindow", "bashOutputMaxChars"} & settings.keys())
        self.assertIn("PreCompact", settings["hooks"])

    def test_summary_is_told_what_is_open_in_the_journal(self):
        first = self.talk("say begun", ENDS)[-1]
        self.assertEqual(first["agentLast"], "begun")
        self.journal(first["agentSession"], open=[{"id": "r7", "text": "Paint the \u00e1rea of the castle", "typed": True, "now": "the walls are done"}])
        self.scripts(more="compact|kept")
        kept = self.panel(*say("do more"), ENDS)[-1]["agentLast"]
        self.assertIn("- r7: Paint the \u00e1rea of the castle | Now: the walls are done", kept)

    def test_keeper_is_short_and_silent_without_a_journal(self):
        asked = {"session_id": "11111111-2222-3333-4444-555555555555", "cwd": str(self.folder)}
        self.assertEqual(self.keeps(**asked), "")
        self.assertEqual(self.keeps(), "")
        self.journal(asked["session_id"], open=[])
        self.assertEqual(self.keeps(**asked), "")
        requests = [{"id": f"r{number}", "text": "word " * 300, "typed": number == 40, "now": "state " * 300} for number in range(1, 41)]
        self.journal(asked["session_id"], open=requests)
        inner = self.folder / "src/deep"
        inner.mkdir(parents=True, exist_ok=True)
        kept = self.keeps(**asked | {"cwd": str(inner)})
        self.assertLess(len(kept), 3500)
        self.assertRegex(kept, r"(?s)^These requests.*?\n- r40: word .*\n- and \d+ more in \S")
        self.assertEqual(self.keeps(**asked, agent_id="a1"), "")
        self.assertEqual(self.keeps(**asked | {"session_id": "../" + asked["session_id"]}), "")
        (self.folder / f".rulebook/sessions/{asked['session_id']}.todo.json").write_text("{broken", encoding="utf-8")
        self.assertEqual(self.keeps(**asked), "")

    def test_size_is_told_from_the_answers_and_a_summary_makes_it_small(self):
        read = self.talk(self.LONG, ENDS)[-1]
        self.assertEqual((read["agentSize"], read["agentIsLong"]), (163000, True))
        summed = self.talk(self.LONG + "|compact", ENDS)[-1]
        self.assertEqual((summed["agentSize"], summed["agentIsLong"]), (0, False))
        after = self.talk(self.LONG + "|compact|say done", ENDS)[-1]
        self.assertEqual((after["agentSize"], after["agentIsLong"]), (1100, False))

    AFRESH = ("see Begin afresh", "type the next task", "wait 5", 'click "Begin afresh"', "wait 10")
    STILL = "It stood still for more than an hour"
    DONE = "What was asked here is done."

    def age(self, session, hours=2):
        """The conversation of the file was so long ago."""
        file = next((self.home / ".claude").glob(f"projects/*/{session}.jsonl"))
        ago = (datetime.now(UTC) - timedelta(hours=hours)).strftime("%Y-%m-%dT%H:%M:%S.000Z")
        file.write_text(re.sub(r'"timestamp": ?"[^"]*"', f'"timestamp": "{ago}"', file.read_text(encoding="utf-8")), encoding="utf-8")

    def back(self, *steps):
        """The same conversation in an editor that starts again."""
        return self.panel('until "agentSize":1', "wait 5", *steps)[-1]

    def test_person_begins_afresh_with_a_note_and_what_is_typed(self):
        """Without a journal the note has the words of the conversation itself."""
        steps = {"todos": [{"content": "Paint the tower", "status": "in_progress"}, {"content": "Build the wall", "status": "completed"}]}
        words = "word \u00e1 " * 300
        fresh = self.talk(f"tool TodoWrite {json.dumps(steps)}|" + "context 163000|say " + words, ENDS, *self.AFRESH)[-1]
        self.assertEqual((fresh["agentSize"], fresh["agentAfresh"], fresh["agentTabs"], fresh["agentMessages"]), (0, "", 2, 0))
        draft = fresh["agentDraft"]
        self.assertRegex(draft, r"(?s)^This goes on from an earlier conversation\..*I asked first:\n- do t\nSteps still open:\n- Paint the tower\nThe last answer was:\n- word \u00e1 .*\.\.\.\nAll of it is in (?!//)\S.*\.jsonl: .*\n\nthe next task$")
        self.assertNotIn("Build the wall", draft)
        self.assertLess(len(draft), 4000)

    def test_note_is_short_for_a_conversation_with_many_words(self):
        words = "word \u00e1 " * 200
        self.scripts(t=self.LONG)
        many = [step for number in range(5) for step in (*say(f"say {number} {words}"), ENDS)]
        steps = {"todos": [{"content": f"{number} {words}", "status": "pending"} for number in range(20)]}
        deep = self.folder / ("deep/" * 18)
        deep.mkdir(parents=True)
        for number in range(20):
            (deep / f"{number}.txt").write_text("one", encoding="utf-8")
        files = "|".join("tool Read " + json.dumps({"file_path": str(deep / f"{number}.txt")}) for number in range(20))
        self.scripts(last=f"tool TodoWrite {json.dumps(steps)}|{files}|{self.LONG} {words}")
        draft = self.panel(*say("do t"), ENDS, *many, *say("do last"), ENDS, *self.AFRESH)[-1]["agentDraft"]
        self.assertLess(len(draft.encode()), 4500)
        self.assertIn("I asked first:\n- do t\nI said last:\n- say 3 word", draft)

    def test_note_names_the_journal(self):
        first = self.talk(self.LONG, ENDS)[-1]
        self.journal(first["agentSession"], open=[{"id": "r7", "text": "Paint"}])
        draft = self.back(*self.AFRESH)["agentDraft"]
        self.assertIn(f'What is open is in .rulebook/sessions/{first["agentSession"]}.todo.json, and the lines with "e":"keep" in {first["agentSession"]}.jsonl beside it', draft)
        self.assertTrue(draft.endswith("\n\nthe next task"), draft)
        self.assertLess(len(draft), 700)

    def test_long_pause_offers_it_once(self):
        said = self.talk("context 101000|say read", ENDS)[-1]
        self.assertEqual(said["agentAfresh"], "")
        self.age(said["agentSession"])
        rested = self.back("see Not now")["agentAfresh"]
        self.assertIn("has 101k tokens", rested)
        self.assertIn(self.STILL, rested)
        self.assertEqual(self.back('click "Not now"', "wait 5")["agentAfresh"], "")
        self.assertEqual(self.back()["agentAfresh"], "", "the person was asked about this pause")
        self.age(said["agentSession"], 5)
        self.assertIn(self.STILL, self.back()["agentAfresh"], "another pause costs again")
        self.choose(fresh_at=0)
        self.assertEqual(self.back()["agentAfresh"], "")

    def test_work_that_is_done_offers_it(self):
        def steps(state):
            return "tool TodoWrite " + json.dumps({"todos": [{"content": "Paint", "status": state}]})

        self.assertEqual(self.talk(steps("in_progress") + "|context 101000|say read", ENDS)[-1]["agentAfresh"], "")
        self.assertEqual(self.talk(steps("completed") + "|context 99000|say read", ENDS)[-1]["agentAfresh"], "")
        [working, done] = self.talk(steps("completed") + "|context 101000|say read|pause 4", 'until "agentLast":"read"', "wait 5", "state", ENDS)
        self.assertEqual(working["agentAfresh"], "")
        self.assertIn(self.DONE, done["agentAfresh"])
        self.assertNotIn(self.STILL, done["agentAfresh"])

    def test_journal_with_nothing_open_offers_it(self):
        said = self.talk("context 101000|say read", ENDS)[-1]
        for opened, closed, isDone in ([], [], False), ([{"id": "r2"}], [{"id": "r1"}], False), ([], [{"id": "r1"}], True):
            with self.subTest(opened=opened, closed=closed):
                self.journal(said["agentSession"], open=opened, done=closed)
                self.assertEqual(self.DONE in self.back()["agentAfresh"], isDone)

    def test_card_that_was_refused_comes_back_after_a_third_more_and_not_after_a_restart(self):
        self.scripts(t=self.LONG, more="context 200000|say read", most="context 220000|say read")
        refused = self.panel(*say("do t"), ENDS, "see Not now", 'click "Not now"', "wait 5")[-1]
        self.assertFalse(refused["agentIsLong"])
        again = self.panel('until "agentSize":163000', "wait 5")[-1]
        self.assertEqual((again["agentSize"], again["agentIsLong"]), (163000, False))
        self.assertFalse(self.panel(*say("do more"), ENDS)[-1]["agentIsLong"])
        self.assertTrue(self.panel(*say("do most"), ENDS)[-1]["agentIsLong"])

    def test_person_chooses_when_it_is_long(self):
        self.choose(warn_at=170)
        self.assertFalse(self.talk(self.LONG, ENDS)[-1]["agentIsLong"])
        self.choose(warn_at=0)
        self.assertFalse(self.talk(self.LONG, ENDS)[-1]["agentIsLong"])


class SpendingTest(AgentTokensTest):
    def request(self, id, days, read, written, output=100, thinking=0, content=(), model="claude-opus-5-6"):
        time = (datetime.now(UTC) - timedelta(days=days)).strftime("%Y-%m-%dT%H:%M:%S.000Z")
        usage = {"input_tokens": 0, "cache_read_input_tokens": read, "cache_creation_input_tokens": written, "output_tokens": output, "output_tokens_details": {"thinking_tokens": thinking}}
        return json.dumps({"type": "assistant", "timestamp": time, "message": {"id": id, "model": model, "role": "assistant", "content": list(content), "usage": usage}})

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

    def test_models_count_by_their_own_prices_and_the_largest_is_first(self):
        self.keep("<project>/one.jsonl", self.request("a1", 1, 0, 40000, 0), self.request("a2", 1, 40000, 0, 0, model="claude-opus-5-6[1m]"), self.request("a3", 9, 0, 50000, model="claude-fable-5-1"))
        self.keep("<project>/one/subagents/agent-a.jsonl", self.request("b1", 1, 0, 20000, 2000))
        self.keep("<project>/one/subagents/agent-b.jsonl", self.request("c1", 1, 10000, 20000, 1000, model="claude-haiku-4-5-20251001"), self.request("c2", 1, 90000, 20000, 0, model="claude-haiku-5-5"))
        self.keep("<project>/two.jsonl", self.request("d1", 1, 100000, 80000, 2000, model="claude-fable-5-1"), self.request("d2", 1, 0, 1000, 0, model="maker/other-1"))
        now = self.page()["agentSpending"]["project"]["now"]
        opus, fable = 60000 * 1.25 + 40000 * 0.05 + 2000 * 5, 2.5 * (80000 * 1.25 + 100000 * 0.025 + 2000 * 5)
        costs = {"Fable 5.1": fable, "Opus 5.6": opus, "Haiku 4.5": (20000 * 1.25 + 10000 * 0.1 + 1000 * 5) / 4, "Haiku 5.5": 0.125 * (20000 * 1.25 + 90000 * 0.1), "maker/other-1": 1250}
        self.assertEqual([each["name"] for each in now["models"]], list(costs))
        for each in now["models"]:
            self.assertAlmostEqual(each["cost"], costs[each["name"]], msg=each["name"])
            self.assertAlmostEqual(each["share"], each["cost"] / now["cost"])
            self.assertEqual(each["isKnown"], each["name"] != "maker/other-1")
        self.assertAlmostEqual(sum(costs.values()), now["cost"])
        self.assertEqual([now["models"][1][part] for part in ("input", "read", "output")], [60000, 40000, 2000])
        self.assertAlmostEqual(now["models"][1]["agents"], 20000 * 1.25 + 2000 * 5)
        self.assertEqual([each["agents"] > 0 for each in now["models"]], [False, True, True, True, False])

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
