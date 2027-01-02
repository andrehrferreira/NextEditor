"""The weekly ceiling of an account: no request begins at it, work stops between two requests, and both go on by themselves."""
import json
import os
from threading import Thread
import time
import unittest

from test_agent import ENDS, NEW, AgentTest, SeveralAccounts, say
from test_assistant import TalkBase
import test_plan_usage
from test_plan_usage import codex, kimi_old
from test_pull_requests import ReviewTest

STOPPED = 'until the work stopped here'
UNSENT = 'until this was not sent'
AGAIN = r'until \nagain'  # the answer of Codex repeats the message after a line about the open file


def write_ceilings(store, entries):
    """Writes the file as another window does."""
    file = store / "account-ceilings.json"
    store.mkdir(parents=True, exist_ok=True)
    file.with_suffix(".new").write_text(json.dumps(entries), encoding="utf-8")
    for _ in range(50):
        try:
            return os.replace(file.with_suffix(".new"), file)
        except PermissionError:  # the editor reads it
            time.sleep(0.05)
    raise AssertionError("the file of the ceilings stayed in use")


class CeilingTest(SeveralAccounts):
    def ceilings(self, ahead=1, **accounts):
        """{"claude/<folder>": [most, used, seconds until the week ends, kind]}. `ahead` makes
        the reading newer than any that the editor makes meanwhile."""
        now = time.time()
        entries = {}
        for name, (most, used, left, *kind) in accounts.items():
            folder = ".claude" if name == "main" else f".claude-accounts/{name}"
            limit = {"kind": kind[0] if kind else "seven_day", "used": used, "returns": int(now + left)}
            entries[f"claude/{self.path(folder)}"] = {"most": most, "since": 0, "read": int(now) + ahead, "limits": [limit]}
        write_ceilings(self.store, entries)

    def once(self, text, action, folder=".claude"):
        """Does it when a conversation of this account has the text."""
        def watch():
            for _ in range(600):
                if any(text in file.read_text(encoding="utf-8", errors="replace") for file in self.transcripts(folder)):
                    return action()
                time.sleep(0.1)
        thread = Thread(target=watch, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 70)

    def said(self, folder=".claude"):
        return [text for file in self.transcripts(folder) for text in self.texts(file.stem, folder)]

    def test_message_is_not_sent_at_the_ceiling(self):
        self.accounts(is_automatic=False, main={"week": 0.7, "small": False})
        self.ceilings(main=(60, 0.7, 5000))
        state = self.talk("say One.", UNSENT, "wait 60")[-1]
        self.assertEqual((state["agentAnswering"], state["agentBlocked"], self.transcripts(), self.asked("generate_session_title")), (False, True, {}, []))
        self.assertIn("Main reached the 60% that you allow for a week, so this was not sent", " ".join(state["agentLines"]))

    def test_it_goes_by_itself_when_the_week_is_new(self):
        self.accounts(is_automatic=False, main={"week": 0.7, "returns": time.time() + 25, "small": False})
        self.ceilings(main=(60, 0.7, 25))
        state = self.talk("say One.", UNSENT, 'until "agentLast":"One."', ENDS)[-1]
        self.assertEqual((self.said().count("do t"), [line for line in state["agentLines"] if line.startswith("person")], state["agentBlocked"]), (1, ["person: do t"], False))

    def reach(self, allows_more=0):
        """Another window reads in the middle of the answer that the week is at 70%, and the person allows 90% so many seconds later. That has
        to be after the work stopped, because a ceiling that is raised before then holds nothing back."""
        def act():
            self.account(".claude", used=0.1, week=0.7)
            self.ceilings(5, main=(60, 0.7, 5000))
            if allows_more:
                time.sleep(allows_more)
                self.ceilings(20, main=(90, 0.7, 5000))
        self.accounts(is_automatic=False, main={"week": 0.3, "small": False})
        self.ceilings(main=(60, 0.3, 5000))
        self.once("One.", act)

    TOOL = 'say One.|tool Grep {"pattern": "a", "seconds": 5, "answer": "x"}|pause 5|say Two.'

    def test_reached_in_the_middle_it_stops_after_the_tool(self):
        self.reach()
        stopped = self.talk(self.TOOL, STOPPED, "wait 30")[-1]
        self.assertEqual((stopped["agentAnswering"], stopped["agentBlocked"], "Two." in " ".join(self.said()), self.told_to_go_on(".claude")), (False, True, False, 0))
        self.assertIn("tool_result", [part["type"] for part in self.parts(stopped["agentSession"])], "the tool was not cut")

    def test_it_goes_on_with_one_request_when_the_person_allows_more(self):
        self.reach(allows_more=12)
        done = self.talk(self.TOOL, STOPPED, "until does not hold it back any more", "wait 60", ENDS)[-1]
        self.assertEqual((done["agentBlocked"], self.told_to_go_on(".claude"), self.said().count("do t")), (False, 1, 1))

    def test_an_agent_at_work_stops_too_and_is_taken_up_again(self):
        """The end of a tool of one agent is between two requests, and the other agent ends there with the answer."""
        self.reach(allows_more=20)
        short, long = json.dumps({"name": "pebble", "seconds": 8}), json.dumps({"name": "castle", "seconds": 90, "moves": 1})
        done = self.talk(f"agent {short}|agent {long}|say One.", STOPPED, "until does not hold it back any more", "wait 60", ENDS)[-1]
        self.assertEqual((done["agentRunning"], self.told_to_go_on(".claude")), ([], 1))
        self.assertIn('"castle"', " ".join(self.told_of_agents(done, ".claude")))

    def test_an_agent_in_a_long_tool_stops_after_a_minute(self):
        """Nothing says how long its request or its tool lasts. The clock of the editor goes on by half a minute twice, because a step waits for a minute at most."""
        self.reach()
        agent = json.dumps({"name": "castle", "seconds": 170, "moves": 1})
        working, done = self.talk(f"agent {agent}|say One.", 'until "agentLast":"One."', "wait 200", "later 30", "wait 200", "state", "later 30", STOPPED, "wait 10")
        self.assertEqual(len(working["agentRunning"]), 1)
        self.assertEqual((done["agentRunning"], done["agentAnswering"]), ([], False))

    def test_with_no_account_with_room_it_waits(self):
        self.accounts(main={"week": 0.7, "small": False}, studio={"week": 0.5, "small": False})
        self.ceilings(main=(60, 0.7, 5000), studio=(40, 0.5, 5000))
        state = self.talk("say One.", UNSENT, 'until "agentLimits":2', "wait 100")[-1]
        self.assertEqual((state["agentAccount"], state["agentBlocked"], self.transcripts(), self.sent("studio")), ("Main", True, {}, 0))

    def test_it_changes_to_the_account_with_room(self):
        self.accounts(main={"week": 0.7, "small": False}, studio={"small": False}, house={"week": 0.5, "small": False})
        self.ceilings(main=(60, 0.7, 5000), house=(40, 0.5, 5000))
        state = self.talk("say One.", 'until "agentLast":"One."', ENDS)[-1]
        self.assertEqual((state["agentAccount"], self.transcripts(), self.sent("house"), self.said(".claude-accounts/studio").count("do t")), ("Studio", {}, 0, 1))

    def test_week_of_one_model_counts_only_for_that_model(self):
        self.accounts(is_automatic=False, main={"week": 0.1, "opus": 0.7, "small": False})
        for model, is_sent in (("sonnet", True), ("opus", False)):
            with self.subTest(model=model):
                self.ceilings(main=(60, 0.7, 5000, "seven_day_opus"))
                state = self.talk("say One.", 'until "agentLast":"One."' if is_sent else UNSENT, "wait 20", extra=("--set", f"agent.model={model}"))[-1]
                self.assertEqual(state["agentBlocked"], not is_sent)

    def test_side_question_is_not_asked(self):
        self.accounts(is_automatic=False, main={"week": 0.7, "small": False})
        self.ceilings(main=(60, 0.7, 5000))
        self.panel(*say("/btw why"), 'until was not sent: why')
        self.assertEqual(self.asked("side_question"), [])

    def test_without_a_ceiling_all_is_as_before(self):
        self.accounts(is_automatic=False, main={"week": 0.99, "small": False})
        self.assertFalse(self.talk("say One.", 'until "agentLast":"One."', ENDS)[-1]["agentBlocked"])


class PlanCeilingTest(AgentTest):
    """Codex, Kimi and Grok say with no answer how much is used, so the editor looks before it sends and while they work."""
    use, use_codex, codex_asked, lines = (getattr(test_plan_usage.PlanUsageTest, name) for name in ("use", "use_codex", "codex_asked", "lines"))

    trusted = False

    def ceiling(self, used, old=0, most=60, key="codex/"):
        """What was read `old` seconds ago, or never with None."""
        limits = [] if old is None else [{"kind": "seven_day", "used": used, "returns": int(time.time()) + 5000}]
        write_ceilings(self.store, {key: {"most": most, "since": 0, "read": 0 if old is None else int(time.time()) - old, "limits": limits}})

    def told(self, percent):
        """What Codex says of its week from now on."""
        return codex((percent, 10080, int(time.time()) + 5000))

    def reached_at_work(self):
        """The plan of a Codex whose week is at 58% until it works, and at 70% then. The editor asks as soon as the panel is open, so on a slow
        computer 70% would come before the message, which is not sent then."""
        plan = self.use_codex(self.told(58))
        (self.place / "codex/usage-at-work").write_text(json.dumps(self.told(70)), encoding="utf-8")
        return plan

    def ask(self, *then, plan, provider="Codex", text="hello"):
        trusts = () if self.trusted else ("wait 10", 'click "Yes, I trust it"', "wait 5")
        self.trusted = True  # the editor asks once for a folder
        return self.panel(*trusts, *say(text), *then, extra=[*plan, "--set", f"agent.provider={provider}"])

    def answers(self, state):
        return [line for line in state["agentLines"] if "Codex reply" in line]

    def test_at_the_ceiling_nothing_is_sent(self):
        self.ceiling(0.7)
        state = self.ask(UNSENT, "wait 100", plan=self.use_codex(self.told(70)))[-1]
        self.assertEqual((state["agentAnswering"], self.answers(state)), (False, []))
        self.assertIn("Codex reached the 60% that you allow for a week, so this was not sent", " ".join(state["agentLines"]))

    def test_what_others_used_since_the_last_reading_counts(self):
        self.ceiling(0.3, old=3600)
        state = self.ask(UNSENT, "wait 50", plan=self.use_codex(self.told(70)))[-1]
        self.assertEqual((self.answers(state), len(self.codex_asked())), ([], 1))

    def test_below_the_ceiling_it_goes_once_and_the_next_needs_no_look(self):
        self.ceiling(0.1, old=3600)
        first, last = self.ask('until Codex reply', ENDS, "state", *say("again"), AGAIN, ENDS, plan=self.use_codex(self.told(30)))
        self.assertEqual((len(self.answers(first)), len(self.answers(last)), len(self.codex_asked())), (1, 2, 1))

    def test_without_an_answer_it_goes_by_the_last_reading(self):
        plan = self.use_codex()
        (self.place / "codex/usage-hangs").touch()
        for old in (3600, None):  # None: nobody ever read it, and the page says that a ceiling holds nothing then
            with self.subTest(old=old):
                self.ceiling(0.3, old=old)
                waiting, state = self.ask('until "agentWaitsForModel":true', "state", 'until Codex reply', ENDS, "wait 50", plan=plan)
                self.assertEqual((self.answers(waiting), len(self.answers(state)), state["agentWaitsForModel"]), ([], 1, False))

    def test_an_error_is_no_reason_to_wait_longer(self):
        self.ceiling(0.3, old=3600)
        state = self.ask('until Codex reply', ENDS, *say("again"), AGAIN, ENDS, plan=self.use_codex())[-1]
        self.assertEqual((len(self.answers(state)), len(self.codex_asked())), (2, 1))

    def test_waiting_changes_nothing_of_what_is_sent(self):
        said = []
        for old in (0, 3600):
            self.ceiling(0.1, old=old)
            state = self.ask('until PROMPT', ENDS, plan=self.use_codex(self.told(10)) if not said else self.plan, text="show_prompt")[-1]
            self.plan = ["--codex", str(test_plan_usage.ROOT / "tests/fake_codex.py")]
            said.append([line for line in state["agentLines"] if "PROMPT" in line])
        self.assertEqual(len(said[0]), 1)
        self.assertEqual(said[0], said[1])

    def test_reached_in_the_middle_it_stops(self):
        self.ceiling(0.58)
        plan = self.reached_at_work()
        working, state = self.ask('until Codex works on it', "state", 'until "text":"week 70%', "wait 20", "later 61", STOPPED, "wait 20", plan=plan, text="go_slow")
        self.assertEqual((working["agentAnswering"], state["agentAnswering"]), (True, False))

    def test_one_that_is_not_shown_stops_too(self):
        self.ceiling(0.58)
        plan = self.reached_at_work()
        state = self.ask('until Codex works on it', NEW, "wait 40", 'until "text":"week 70%', "wait 20", "later 61", "wait 100", 'click "go_slow"', "wait 20", STOPPED, plan=plan, text="go_slow")[-1]
        self.assertFalse(state["agentAnswering"])

    def test_kimi_is_read_before_it_sends(self):
        self.ceiling(0.3, old=3600, key="kimi/")
        state = self.ask(UNSENT, "wait 50", plan=self.use(kimi=kimi_old(week=70)), provider="Kimi")[-1]
        self.assertIn("reached the 60% that you allow for a week", " ".join(state["agentLines"]))
        self.assertEqual(len([line for line in self.lines("kimi-asked") if line.startswith("web ")]), 1)


class ReviewCeilingTest(ReviewTest):
    """A review of a pull request is a work of its own, with the account of the project."""
    HELD = "reached the 60% that you allow for a week, so it rests until "

    def ceiling(self, used, ahead=1):
        self.account({"pause": 30}, {"result": {"clean": True, "summary": "It adds a menu.", "problems": []}}, week=used)
        write_ceilings(self.store, {f"claude/{(self.home / '.claude').as_posix()}": {"most": 60, "since": 0, "read": int(time.time()) + ahead, "limits": [{"kind": "seven_day", "used": used, "returns": int(time.time()) + 5000}]}})

    def test_it_does_not_begin_at_the_ceiling_and_the_page_says_why(self):
        self.one()
        self.ceiling(0.7)
        *_, state, names = self.look(*self.REVIEW, "wait 30", "state", "names")
        self.assertEqual((state["pull"]["review"]["step"], self.reviews(), self.kept().get("reviews", {})), ("", [], {}))
        self.assertEqual(len([name for name in names["names"] if self.HELD in name[1]]), 1)

    def test_reached_in_the_middle_it_ends(self):
        self.one()
        self.ceiling(0.3)

        def reach():
            for _ in range(600):
                if self.reviews():
                    return self.ceiling(0.7, ahead=5)
                time.sleep(0.1)
        thread = Thread(target=reach, daemon=True)
        thread.start()
        self.addCleanup(thread.join, 70)
        self.assertIn(self.HELD, self.result("failed")["why"])


class TalkCeilingTest(TalkBase):
    """The host knows from the windows which account is held back."""
    HELD = "The account work reached the 60% that you allow for a week, so it rests until Mon 10:00, or until you allow more"

    def report(self, project, front=False, held="", **conversation):
        self.lines[project].call("report", folder=f"C:/Work/{project}", project=project, inFront=front, conversations=[],
                                 accounts=[{"name": "work", "folder": self.account.as_posix(), "isUsed": True, "held": held}])

    def test_it_sends_nothing_at_the_ceiling_and_goes_on_after_it(self):
        self.made_up_window(held=self.HELD)
        self.assertEqual((self.say("Oi | say Certo")["problem"], self.talks()), (self.HELD, []))
        self.report("Site", True)
        self.assertEqual(self.answered("Oi | say Certo"), "Certo")
        self.report("Site", True, held=self.HELD)
        self.assertEqual((self.say("Oi | say Outra")["problem"], len(self.talks()), self.talk_status()["isOpen"]), (self.HELD, 1, False))


DAY = 24 * 3600


class FirstToResetTest(SeveralAccounts):
    """At a change the account goes first whose week ends first, because what is left of that week is lost then."""
    def choice(self, **others):
        """The account that goes on after the end of Main, and what the conversation says about it."""
        self.accounts(**{name: {"small": False, **values} for name, values in others.items()})
        state = self.talk("say One.|limit|say Two.", "until I know", ENDS)[-1]
        return state["agentAccount"], next(line for line in state["agentLines"] if "this goes on with" in line)

    def week(self, used, days):
        """Used of the week, and in how many days it ends."""
        return {"used": 0.1, "week": used, "week_returns": int(time.time() + days * DAY) if days else 0}

    def test_the_week_that_ends_first_wins_over_more_room(self):
        account, line = self.choice(studio=self.week(0.1, 5), house=self.week(0.8, 2), attic=self.week(0.3, 4))
        self.assertEqual(account, "House")
        self.assertRegex(line, r"Main reached its limit, so this goes on with House, whose week resets first \(\w{3} \d\d:\d\d\)\. Going on")

    def test_week_that_ends_today_says_so(self):
        ends = int(time.time()) + 60
        if time.localtime(ends).tm_mday != time.localtime().tm_mday:
            self.skipTest("the day ends in this minute")
        line = self.choice(studio=self.week(0.1, 5), house={**self.week(0.8, 2), "week_returns": ends + 60})[1]
        self.assertIn(f"whose week resets first (today at {time.strftime('%H:%M', time.localtime(ends + 60))})", line)

    def test_at_its_ceiling_or_finished_it_is_passed_over(self):
        for name, values, most in (("finished", self.week(1, 1), 100), ("at its ceiling", self.week(0.5, 1), 40)):
            with self.subTest(name):
                file = self.store / "account-ceilings.json"
                self.store.mkdir(exist_ok=True)
                limit = {"kind": "seven_day", "used": values["week"], "returns": values["week_returns"]}
                file.write_text(json.dumps({f"claude/{self.path('.claude-accounts/studio')}": {"most": most, "since": 0, "read": int(time.time()), "limits": [limit]}}), encoding="utf-8")
                self.assertEqual(self.choice(studio=values, house=self.week(0.6, 3), attic=self.week(0.1, 6))[0], "House")

    def test_same_day_goes_by_the_room(self):
        account, line = self.choice(studio=self.week(0.7, 3), house=self.week(0.2, 3))
        self.assertEqual(account, "House")
        self.assertNotIn("week resets", line)

    def test_week_without_an_end_or_over_comes_after_a_known_one(self):
        account, _ = self.choice(studio=self.week(0.1, 0), house=self.week(0.1, -1), attic=self.week(0.9, 6))
        self.assertEqual(account, "Attic")


if __name__ == "__main__":
    unittest.main()
