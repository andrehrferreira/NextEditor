"""How much of the plan of Kimi, Codex and Grok is used: in the bar below, on the page of the accounts, and how often it is asked. The programs
of the tests stand for them, with a server for Kimi.

Build first (zig build), then: python scripts/test.py plan_usage
"""
from datetime import UTC, datetime, timedelta
import json
import os
import time
import unittest
from unittest import mock

from editor import ROOT
from fake_plan import TOKEN
from test_agent import ENDS, AgentTest, say
from test_ceiling import is_running
from test_plan_login import OPEN, OUT, use_plans

MENU = 'click "The model, and how much it thinks"', "wait 20"
DOT = "\u00b7"


def kimi_old(five=3, week=0):
    limits = [{"label": "5h limit", "used": five, "limit": 100, "reset_hint": "resets in 3h 8m"}]
    return {"code": 0, "msg": "success", "data": {"kind": "ok", "summary": {"label": "Weekly limit", "used": week, "limit": 100, "reset_hint": "resets in 6d 18h 8m"}, "limits": limits, "extra_usage": None}}


def later(**time_left):
    return (datetime.now(UTC) + timedelta(**time_left)).replace(microsecond=0)


def grok(percent, end):
    period = {"type": "USAGE_PERIOD_TYPE_WEEKLY", "start": "2026-12-23T20:00:05.129728+00:00", "end": end.strftime("%Y-%m-%dT%H:%M:%S.129728+00:00")}
    return {"config": {"creditUsagePercent": percent, "currentPeriod": period, "onDemandCap": {"val": 0}}, "subscription_tier": "Free"}


def codex(primary, secondary=None, plan="team"):
    """As version 0.180 tells it, with the numbers of a person who does not exist."""
    windows = [each and {"usedPercent": each[0], "windowDurationMins": each[1], "resetsAt": each[2]} for each in (primary, secondary)]
    return {"ordinaryUsageAllowed": True, "rateLimits": {"limitId": "codex", "primary": windows[0], "secondary": windows[1], "credits": {"balance": "0"}, "planType": plan}, "accountId": "invented-account"}


class PlanUsageTest(AgentTest):
    def use(self, **answers):
        """The options for stand-ins that are logged in and give these answers."""
        plans = use_plans(self, *answers, logged_in=answers)
        for name, answer in answers.items():
            if answer is not None:
                (self.place / f"plans/{name}-usage").write_text(json.dumps(answer), encoding="utf-8")
        return plans

    def page(self, *steps, extra):
        (self.folder / "notes.txt").write_text("alpha\n", encoding="utf-8")
        return self.play(*OPEN, *steps, "state", extra=self.options(*extra))[-1]

    def chat(self, name, *steps, extra, asks="hello"):
        """A conversation with the plan of that provider, after its first answer."""
        return self.panel(*MENU, f'until "agentPlansIn":["{name}/"]', "wait 5", 'click "Usual model"', "wait 5", 'click "Yes, I trust it"', "wait 5", *say(asks), ENDS, *steps, extra=extra)

    def lines(self, name):
        file = self.place / f"plans/{name}"
        return file.read_text(encoding="utf-8").splitlines() if file.is_file() else []

    def servers(self):
        return [line for line in self.lines("kimi-asked") if line.startswith("web ")]

    def about(self, time_left, returns):
        self.assertAlmostEqual(returns, time.time() + time_left, delta=130)

    def use_codex(self, answer=None):
        """The options for a Codex that is logged in and gives this answer, or an error."""
        home = self.place / "codex"
        home.mkdir()
        given = mock.patch.dict(os.environ, CODEX_HOME=str(home))
        given.start()
        self.addCleanup(given.stop)
        if answer is not None:
            (home / "usage").write_text(json.dumps(answer), encoding="utf-8")
        return ["--codex", str(ROOT / "tests/fake_codex.py")]

    def codex_asked(self):
        """The process of each question about the limits."""
        file = self.place / "codex/usage-asked"
        return [int(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.is_file() else []

    def test_kimi_tells_both_limits_in_the_bar(self):
        plans = self.use(kimi=kimi_old())
        said = self.chat("kimi", 'until "text":"5 h 3%', "wait 5", "names", extra=plans)
        use = said[-1]["agentPlanUse"]["kimi/"]
        self.assertEqual((use["text"], use["problem"], use["warns"]), (f"5 h 3% {DOT} week 0%", "", False))
        self.about(3 * 3600 + 8 * 60, use["returns"][0])
        self.about(6 * 86400 + 18 * 3600 + 8 * 60, use["returns"][1])
        tips = [name for each in said if "names" in each for _, name, *_ in each["names"]]
        self.assertIn("Account in use", tips)

    def test_the_other_form_of_kimi_is_read_too(self):
        five, month = later(hours=2), later(days=20)
        usages = {"limit5h": {"usedRatio": 0.125, "resetAt": five.isoformat()}, "limit7d": {"usedRatio": 0.95}, "monthTotal": {"usedRatio": 0.5, "resetAt": month.isoformat().replace("+00:00", "Z")}}
        use = self.page('until "text":"5 h 1', extra=self.use(kimi={"code": 0, "data": {"kind": "ok", "quota": {"usages": usages, "extraUsage": None}}}))["agentPlanUse"]["kimi/"]
        self.assertEqual((use["text"], use["warns"]), (f"5 h 12% {DOT} week 95% {DOT} month 50%", True))
        self.assertEqual(use["returns"], [int(five.timestamp()), 0, int(month.timestamp())])

    def test_grok_tells_its_week_and_its_plan(self):
        end = later(days=1)
        with mock.patch.dict(os.environ, XAI_API_KEY="xai-invented"):
            use = self.page('until "text":"week 2%', extra=self.use(grok=grok(2.0, end)))["agentPlanUse"]["grok/"]
        self.assertEqual((use["text"], use["plan"], use["returns"]), ("week 2%", "Free", [int(end.timestamp())]))
        self.assertEqual([json.loads(line)["XAI_API_KEY"] for line in self.lines("grok-usage-asked")], [""])

    def test_a_limit_that_has_started_again_counts_as_empty(self):
        use = self.page('until "text":"week 0%', extra=self.use(grok=grok(97, later(days=-1))))["agentPlanUse"]["grok/"]
        self.assertFalse(use["warns"])

    def test_without_a_login_nothing_is_asked(self):
        plans = self.use(kimi=kimi_old(), grok=grok(2, later(days=1)))
        for name in ("kimi", "grok"):
            (self.place / f"plans/{name}-in").unlink()
        said = self.page(f'until "kimi/":"{OUT}"', f'until "grok/":"{OUT}"', "wait 100", extra=plans)
        self.assertEqual((said["agentPlanUse"], self.servers(), self.lines("grok-usage-asked")), ({}, [], []))

    def test_a_conversation_with_claude_asks_neither(self):
        self.panel(*say("hello"), ENDS, "wait 100", extra=self.use(kimi=kimi_old(), grok=grok(2, later(days=1))))
        self.assertEqual((self.servers(), self.lines("grok-usage-asked")), ([], []))

    def test_a_server_that_does_not_come_up_shows_only_why(self):
        use = self.page('until "problem":"Kimi', extra=self.use(kimi=None))["agentPlanUse"]["kimi/"]
        self.assertEqual((use["text"], use["problem"]), ("", "Kimi did not say how much of the plan is used"))
        self.assertEqual(len(self.servers()), 1)

    def test_an_answer_of_another_form_shows_nothing(self):
        plans = self.use(kimi={"code": 0, "data": {"kind": "ok", "limits": "many", "summary": 7}}, grok={"config": {"creditUsagePercent": "much"}})
        use = self.page('until "problem":"Kimi', 'until "problem":"Grok', extra=plans)["agentPlanUse"]
        self.assertEqual([each["text"] for each in use.values()], ["", ""])

    def test_answers_that_follow_soon_do_not_ask_again(self):
        self.chat("kimi", 'until "text":"5 h 3%', *say("once more"), ENDS, *say("and again"), ENDS, "wait 100", *MENU, "wait 50", extra=self.use(kimi=kimi_old()))
        self.assertEqual(len(self.servers()), 1)

    def test_the_server_ends_with_the_answer_and_its_word_is_nowhere(self):
        said = self.chat("kimi", 'until "text":"5 h 3%', "names", "wait 1000", extra=self.use(kimi=kimi_old()))
        self.assertGreater(time.time() - (self.place / "plans/kimi-beat").stat().st_mtime, 1, "the server lived as long as the editor")
        self.assertNotIn(TOKEN, json.dumps(said))
        kept = [file for file in self.store.rglob("*") if file.is_file()]
        self.assertTrue(kept)
        self.assertEqual([file.name for file in kept if TOKEN.encode() in file.read_bytes()], [])

    def test_codex_tells_both_limits_and_its_plan(self):
        five, week = int(later(hours=2).timestamp()), int(later(days=4).timestamp())
        said = self.page('until "text":"5 h 68%', extra=self.use_codex(codex((68, 300, five), (11, 10080, week))))
        use = said["agentPlanUse"]["codex/"]
        self.assertEqual((use["text"], use["plan"], use["returns"], use["problem"], use["warns"]), (f"5 h 68% {DOT} week 11%", "Team", [five, week], "", False))
        self.assertNotIn("invented-account", json.dumps(said))
        asked = self.codex_asked()
        self.assertEqual([is_running(each) for each in asked], [False], "it is asked once, and ends with the answer")

    def test_codex_shows_in_the_bar_below_and_is_not_asked_after_each_answer(self):
        plan = [*self.use_codex(codex((93, 300, int(later(hours=1).timestamp())))), "--set", "agent.provider=Codex"]
        said = self.panel(*say("hello"), ENDS, 'until "text":"5 h 93%', *say("once more"), ENDS, "wait 100", extra=plan)[-1]
        self.assertEqual((said["agentProvider"], said["agentPlanUse"]["codex/"]["warns"]), ("codex", True))
        self.assertEqual(len(self.codex_asked()), 1)

    def test_a_plan_of_codex_with_other_limits_names_them_by_their_time(self):
        use = self.page('until "text":"month 5%', extra=self.use_codex(codex((5, 43200, None), (7, 180, None), "unknown")))["agentPlanUse"]["codex/"]
        self.assertEqual((use["text"], use["plan"], use["returns"]), (f"month 5% {DOT} 3 h 7%", "", [0, 0]))

    def test_a_codex_that_is_logged_out_is_not_asked(self):
        plan = self.use_codex(codex((68, 300, None)))
        (self.place / "codex/no-login").touch()
        said = self.page(f'until "codex/":"{OUT}"', "wait 100", extra=plan)
        self.assertEqual((said["agentPlanUse"], self.codex_asked()), ({}, []))

    def test_an_error_or_another_form_of_codex_shows_only_that_there_was_no_answer(self):
        plan = self.use_codex()
        for answer in (None, {"rateLimits": {"primary": {"usedPercent": "much"}, "secondary": 7, "planType": 3}}):
            with self.subTest(answer=answer):
                if answer:
                    (self.place / "codex/usage").write_text(json.dumps(answer), encoding="utf-8")
                use = self.page('until "problem":"Codex', extra=plan)["agentPlanUse"]["codex/"]
                self.assertEqual((use["text"], use["plan"], use["problem"]), ("", "", "Codex did not say how much of the plan is used"))

    def test_a_codex_that_does_not_answer_is_ended_and_the_page_goes_on(self):
        plan = self.use_codex()
        (self.place / "codex/usage-hangs").touch()
        said = self.page('until "codex/":"Logged in', "wait 100", "names", 'until "problem":"Codex', extra=plan)
        self.assertEqual((said["agentPage"], said["agentPlanUse"]["codex/"]["text"]), ("accounts", ""))
        self.assertEqual([is_running(each) for each in self.codex_asked()], [False])


if __name__ == "__main__":
    unittest.main()
