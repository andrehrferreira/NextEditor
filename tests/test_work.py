"""Checks that the editor keeps the work of a conversation and lets no model stop before it is done, and that it never talks for nothing
(docs/specs/work.md).

Build first (zig build), then in this folder: python -m unittest test_work
Each message of the editor is one turn that the person pays, so what counts is the file of the conversation, and not only the screen.
"""
import json
import os
import time
from unittest import mock

from editor import wait_until
from fake_claude import GO_ON, WORK_LEFT
from test_agent import ASKS, BASH, ENDS, NOTES, OPEN, AgentTest, own, say
from test_messages import MessageTest
from test_plan_login import use_plans
from test_supervisor import SupervisorBase

STILL = "--set", "agent.keep-going-still=0.05"  # minutes
READY = "--ready", "nexteditor-test-ready"
QUIET = ("later 4", "wait 40") * 4  # so long that the editor would have spoken
DOES = 'tool Bash {"command": "npm run build"}'
GAVE_UP = "problem: Stopped with work left"


def rests(why):
    return f'until "rests":"{why}'


def told(times):
    return f'until "told":{times},'


def todo(*open_ones, done=()):
    return "tool TodoWrite " + json.dumps({"todos": [*({"content": each, "status": "pending"} for each in open_ones), *({"content": each, "status": "completed"} for each in done)]})


def turns_in(file):
    """All that came to the model as a message, from the person or from the editor: each one was a turn that is paid. Its answers are not in it."""
    records = [json.loads(line) for line in file.read_text(encoding="utf-8").split("\n") if line]
    turns = [[part["text"] for part in record["message"]["content"] if part["type"] == "text"] for record in records if record["type"] == "user"]
    return [" ".join(part for part in turn if not part.startswith("[Open")) for turn in turns if turn]


def command(**values):
    return "background " + json.dumps({"description": "Castle", **values})


def agent(name, **values):
    return "agent " + json.dumps({"name": name, "seconds": 90, **values})


class WorkTest(AgentTest):
    def options(self, *extra):
        return super().options(*STILL, *extra)

    def asked_to(self, state, folder=".claude"):
        return turns_in(next((self.home / folder).glob(f"projects/*/{state['agentSession']}.jsonl")))

    def is_told(self, state, times, rest):
        """It rests for this reason, and the editor made this many turns."""
        asked = self.asked_to(state)
        self.assertEqual((state["agentKept"]["rests"], state["agentKept"]["told"], sum(each.startswith(WORK_LEFT) for each in asked), state["agentAnswering"]), (rest, times, times, False), (state["agentLines"], asked))
        return [each for each in asked if each.startswith(WORK_LEFT)]

    def one_by_one(self, last):
        """The clock goes on, so that no message waits for its seconds."""
        return [step for count in range(1, last + 1) for step in ("later 4", told(count), ENDS)]


class RestTest(WorkTest):
    """What may rest costs nothing."""
    def test_question_and_its_answer_are_one_turn(self):
        for script in "say 42", f'tool Read {{"file_path": "{NOTES}"}}|say 42':
            with self.subTest(script):
                done = self.talk(script, ENDS, *QUIET)[-1]
                self.is_told(done, 0, "done")
                self.assertEqual(len(self.asked_to(done)), 1)

    def test_work_without_a_list_that_ended_is_left_alone(self):
        done = self.talk(f"{DOES}|say It is built.", ENDS, *QUIET)[-1]
        self.is_told(done, 0, "done")
        self.assertEqual(len(self.asked_to(done)), 1)

    def test_what_the_person_stopped_stays_so(self):
        done = self.talk(f"{todo('Walls', 'Roof')}|say begun|wait", 'until "agentLast":"begun"', "key escape", ENDS, *QUIET)[-1]
        self.is_told(done, 0, "stopped by the person")
        self.assertEqual((len(self.asked_to(done)), done["agentKept"]["open"]), (1, 2))

    def test_question_to_the_person_is_not_talked_over(self):
        done = self.talk(f"{todo('Walls')}|say Which color is right?", ENDS, *QUIET)[-1]
        self.is_told(done, 0, "asks the person in its text")
        waits, done = self.talk(f"{todo('Walls')}|{BASH}|{todo(done=['Walls'])}|say done", ASKS, *QUIET, "state", "key 1", 'until "agentLast":"done"', ENDS, *QUIET)
        self.assertEqual((waits["agentWaiting"], waits["agentKept"]["told"]), (1, 0))
        self.is_told(done, 0, "done")

    def test_nothing_is_said_while_something_of_its_own_moves(self):
        """A sign counts, for longer than one that is silent has here: 12 s."""
        for script in agent("Castle", moves=4, seconds=25), command(seconds=25):
            with self.subTest(script):
                done = self.talk(f"{todo('Walls')}|{script}|say begun", 'until "agentLast":"begun"', ENDS, 'until "agentLast":"Castle ended', ENDS, extra=("--set", "agent.keep-going-still=0.0334"))[-1]
                self.is_told(done, 0, "waits for what it started")

    def test_silent_build_costs_no_turn_in_half_an_hour(self):
        # The clock jumps only after the editor read the file of the agent, which counts as a sign: only there it has all of its tokens.
        for script, seen in (agent("Castle", seconds=600), ('until "agentRunning":["Castle: Running the tests', 'until "out":1230')), (command(silent=True, seconds=600), ('until "agentBackground":["Castle',)):
            with self.subTest(script):
                quiet, done = self.talk(f"{todo('Walls')}|{script}|say begun", 'until "agentLast":"begun"', ENDS, *seen, "later 1500", "wait 200", "state", "later 400", told(1), ENDS, "later 1900", "wait 200", extra=("--set", "agent.keep-going-still=5"))
                self.assertEqual((quiet["agentKept"]["rests"], quiet["agentKept"]["told"]), ("waits for what it started", 0))
                self.assertRegex(self.is_told(done, 1, "waits for what it started")[0], r"\n- Castle: no sign for 3\d min, does it wait for you\?")

    def test_switch_turns_it_off(self):
        done = self.talk(f"{todo('Walls')}|say DONE", ENDS, *QUIET, extra=("--set", "agent.keep-going=false"))[-1]
        self.assertEqual((done["agentKept"]["told"], len(self.asked_to(done))), (0, 1))


class EndTest(WorkTest):
    """It never loops, whatever the model does."""
    def test_after_three_for_nothing_it_says_that_work_is_left(self):
        done = self.talk(f"{todo('Walls', 'Roof')}|say DONE", rests("stands still with work left"), *QUIET)[-1]
        self.is_told(done, 3, "stands still with work left")
        self.assertEqual(len(self.asked_to(done)), 4)
        self.assertEqual(sum(line.startswith(GAVE_UP) for line in done["agentLines"]), 1, done["agentLines"])

    def test_tool_each_time_without_an_entry_less_ends(self):
        self.account(".claude", used=0.1, goes_on=[f"{DOES}|say I go on."])
        done = self.talk(f"{todo('Walls')}|say DONE", ENDS, *self.one_by_one(10), rests("stands still with work left"), *QUIET)[-1]
        self.is_told(done, 10, "stands still with work left")

    def test_one_that_adds_an_entry_for_each_that_it_closes_ends(self):
        def create(number):
            return "tool TaskCreate " + json.dumps({"subject": f"Part {number}", "answer": f"Task #{number} created"})

        self.account(".claude", used=0.1, goes_on=["tool TaskUpdate " + json.dumps({"taskId": str(number), "status": "completed"}) + f"|pause 0.2|{create(number + 1)}|say I go on." for number in range(1, 60)])
        done = self.talk(f"{create(1)}|say DONE", ENDS, *self.one_by_one(50), rests("stands still with work left"), *QUIET)[-1]
        self.is_told(done, 50, "stands still with work left")

    def test_request_that_fails_goes_again_and_not_for_ever(self):
        done = self.talk(f"{DOES}|problem server_error Overloaded", ENDS, "later 4", 'until "agentLast":"I know', ENDS, *QUIET)[-1]
        self.assertEqual((done["agentKept"]["rests"], sum(each.startswith(GO_ON) for each in self.asked_to(done))), ("done", 1))


class StuckTest(SupervisorBase):
    """When nothing moves, one question to a larger model, and after that the person sees it in red."""
    ADVICE = {"result": {"cause": "It waits for nobody", "act": "Build the walls with the script", "person": False}}
    RED = 'until "boardStuck":["'

    def options(self, *extra):
        # The advice would wait half a minute for other messages, and with that the red came just before a step gives up.
        return super().options(*STILL, "--set", "agent.join-messages=0", *extra)

    def setUp(self):
        super().setUp()
        self.accept()

    def stuck(self, *then, script=None, extra=(), looks=(ADVICE,)):
        """A smaller model that answers DONE to all, with two entries open."""
        self.supervisor(*([look] for look in looks))
        self.scripts(t=script or f"{todo('Walls', 'Roof')}|say DONE")
        return self.panel("run tools.board", "wait 5", "run agent.focus", "wait 5", *self.choose(), *say("do t"), *then, extra=extra)

    def turns(self, folder=".claude-openrouter"):
        """How many messages reached the model, how many of them say that work is left, and how often the advice came."""
        said = [turn for file in self.transcripts(folder) for turn in turns_in(file)]
        return len(said), sum(each.startswith(WORK_LEFT) for each in said), sum("Build the walls with the script" in each for each in said)

    def test_advice_comes_once_and_then_the_board_is_red(self):
        done = self.stuck(self.RED, *QUIET)[-1]
        self.assertEqual((self.turns(), len(self.looks()), self.count()), ((8, 6, 1), 1, 1), done["agentLines"])
        self.assertRegex(done["boardStuck"][0], r": Since \d\d:\d\d\. 2 open in its list: Walls, Roof$")
        self.assertEqual((done["agentKept"]["rests"], done["agentKept"]["needs"]), ("stands still with work left", "2 open in its list: Walls, Roof"))

    def test_advice_that_helps_leaves_nothing_in_red(self):
        act = f"Build them|{todo(done=['Walls', 'Roof'])}|say They stand.|"
        done = self.stuck('until "agentLast":"They stand', ENDS, *QUIET, looks=[{"result": {**self.ADVICE["result"], "act": act}}])[-1]
        self.assertEqual((self.turns()[:2], self.count(), done["boardStuck"], done["agentKept"]["rests"]), ((5, 3), 1, [], "done"), done["agentLines"])

    def test_tool_each_time_has_three_messages_after_the_advice(self):
        self.account(".claude-openrouter", goes_on=[f"{DOES}|say I go on."])
        self.stuck(*(step for count in range(1, 14) for step in ("later 4", told(count), ENDS)), self.RED, *QUIET)
        self.assertEqual((self.turns(), self.count()), ((15, 13, 1), 1))

    def test_let_it_rest_holds_until_the_person_writes(self):
        self.scripts(u="say Hello")
        rested, done = self.stuck(self.RED, "wait 10", 'click "Let it rest"', *QUIET, "state", "run agent.focus", "wait 5", *say("do u"), 'until "agentLast":"Hello"', ENDS, *QUIET)
        self.assertEqual((rested["boardStuck"], rested["agentKept"]["rests"]), ([], "stopped by the person"))
        self.assertEqual((done["boardStuck"], self.turns()[1]), ([], 6))

    def test_without_a_check_left_it_is_red_at_once(self):
        (self.store / "steps").mkdir(exist_ok=True)
        (self.store / "steps/day.json").write_text(json.dumps({"day": time.strftime("%Y-%m-%d"), "count": 40}), encoding="utf-8")
        self.stuck(self.RED, *QUIET)
        self.assertEqual((self.turns(), self.looks(), self.count()), ((4, 3, 0), [], 40))

    def test_what_only_the_person_can_do_costs_no_turn(self):
        done = self.stuck(self.RED, *QUIET, looks=[{"result": {"cause": "No login", "act": "Log in to the shop", "person": True}}])[-1]
        self.assertIn("Only you can do this: Log in to the shop", done["boardStuck"][0])
        self.assertEqual((self.turns(), self.count()), ((4, 3, 0), 1))

    def test_a_large_model_asks_no_other(self):
        self.supervisor([self.ADVICE])
        self.scripts(t=f"{todo('Walls')}|say DONE")
        self.panel("run tools.board", "wait 5", "run agent.focus", "wait 5", *say("do t"), self.RED, *QUIET)
        self.assertEqual((self.looks(), self.count(), self.turns(".claude")), ([], 0, (4, 3, 0)))


class LeftTest(WorkTest):
    """Work that is left goes on."""
    def test_done_with_an_open_list_goes_on(self):
        self.account(".claude", used=0.1, goes_on=[f"{todo(done=['Walls', 'Roof'])}|say All of it is done."])
        done = self.talk(f"{todo('Walls', 'Roof')}|say DONE", 'until "agentLast":"All of it', ENDS, *QUIET)[-1]
        words, = self.is_told(done, 1, "done")
        self.assertIn("\n- Walls\n- Roof\n", words)
        self.assertLess(len(words) / 4, 120, "it is a long message")
        self.assertIn("notice: The editor told it to go on: 2 open in its list", done["agentLines"])
        self.assertEqual([line for line in done["agentLines"] if line.startswith("person")], ["person: do t"])

    def test_report_in_the_middle_that_was_read_over_is_named_once(self):
        done = self.talk(f"{DOES}|say I wait for both.|report Review of the walls|say Nothing new.", told(1), ENDS, *QUIET)[-1]
        words, = self.is_told(done, 1, "done")
        self.assertIn('\n- Agent "Review of the walls" handed back: finished\n', words)

    def test_report_that_was_taken_up_is_not_named(self):
        done = self.talk(f"{DOES}|say I wait.|report Review of the walls|{DOES}|say It is in.", 'until "agentLast":"It is in', ENDS, *QUIET)[-1]
        self.is_told(done, 0, "done")

    def test_agent_that_stands_still_is_told_and_the_wait_doubles(self):
        """As on 30/12 at 12:34: one handed back in the middle of the turn, and the other waited for the conversation that waited for it."""
        script = f"{agent('Castle', stands=True)}|say I wait for both.|report Review of the walls|say Nothing new."
        first, done = self.talk(script, told(1), ENDS, "state", told(2), ENDS)
        self.assertEqual(first["agentKept"]["told"], 1)
        named, again = [each for each in self.asked_to(done) if each.startswith(WORK_LEFT)]
        self.assertIn("handed back: finished", named)
        self.assertRegex(named, r"\n- Castle: no sign for \d+ s, does it wait for you\?")
        self.assertNotIn("handed back", again)
        self.assertEqual(done["agentRunning"][0].split(":")[0], "Castle", "it was stopped")


class LimitTest(WorkTest):
    """The time of the plan is the only clock, and nobody has to write."""
    SCRIPT = f"{DOES}|say begun|limit"
    AT_LIMIT = rests("waits for the limit of its model")

    def fill(self, seconds):
        self.account(".claude", used=0.1, small=True, refills=True, returns=int(time.time()) + seconds)

    def went_on(self, state):
        self.assertEqual((state["agentKept"]["rests"], [each.startswith(GO_ON) for each in self.asked_to(state)], state["agentBlocked"]), ("done", [False, True], False), state["agentLines"])

    def test_it_goes_on_when_the_limit_returns(self):
        self.fill(12)
        waits, done = self.talk(self.SCRIPT, self.AT_LIMIT, "state", 'until "agentLast":"I know', ENDS, *QUIET)
        self.assertEqual(len([line for line in waits["agentLines"] if line.startswith("notice: At the limit of its model. The editor goes on by itself at ")]), 1)
        self.went_on(done)

    def test_it_goes_on_after_a_restart_too(self):
        for seconds, there in ((25, ()), (15, ("wait 5",))):  # it returns after the restart, or while no editor runs
            with self.subTest(seconds):
                self.fill(seconds)
                self.talk(self.SCRIPT, self.AT_LIMIT, "wait 90")
                if there:
                    time.sleep(15)
                done = self.play("wait 20", 'until "agentLast":"I know', ENDS, *QUIET, "state", extra=self.options(*READY))[-1]
                self.went_on(done)

    def test_person_who_closes_the_window_ends_the_wait(self):
        self.fill(15)
        waited = self.talk(self.SCRIPT, self.AT_LIMIT, "wait 90")[-1]
        time.sleep(15)
        done = self.play("wait 20", 'until "agentLines":["person', *QUIET, "state", extra=self.options())[-1]
        self.assertEqual((done["agentKept"]["rests"], self.asked_to(done)), ("stopped by the person", self.asked_to(waited)))


class RestartTest(WorkTest):
    def test_work_that_was_cut_goes_on_with_its_list(self):
        self.account(".claude", used=0.1, goes_on=[f"{todo(done=['Walls', 'Roof'])}|say All of it is done."])
        before = self.talk(f"{todo('Walls', 'Roof')}|say begun|wait", 'until "agentLast":"begun"', "wait 90")[-1]
        self.assertEqual(before["agentKept"]["open"], 2)
        done = self.play("wait 20", 'until "agentLast":"All of it', ENDS, *QUIET, "state", extra=self.options(*READY))[-1]
        self.is_told(done, 1, "done")
        self.assertEqual([each.startswith(GO_ON) for each in self.asked_to(done)], [False, True, False])

    def test_count_goes_on_after_the_restart(self):
        self.talk(f"{todo('Walls')}|say DONE", told(2), ENDS, "wait 90")
        done = self.play("wait 20", rests("stands still with work left"), *QUIET, "state", extra=self.options(*READY))[-1]
        self.is_told(done, 3, "stands still with work left")

    def test_one_that_stands_still_beside_an_agent_stays_so_until_the_person_writes(self):
        before = self.talk(f"{todo('Walls')}|{agent('Castle', stands=True, seconds=600)}|say DONE", *(step for count in (1, 2, 3) for step in ("later 40", told(count), ENDS)), "later 40", rests("stands still with work left"), "wait 90")[-1]
        turns = len(self.asked_to(before))
        rested, done = self.play("wait 20", "run tools.board", 'until "boardStuck":["', *QUIET, "state", "run agent.focus", "wait 5", *say("say Hello"), 'until "agentLast":"Hello', ENDS, *QUIET, "state", extra=self.options(*READY))
        self.assertEqual((rested["agentKept"]["rests"], rested["agentKept"]["told"]), ("stands still with work left", 3))
        self.assertEqual(len(self.asked_to(done)), turns + 1, "the editor woke it")
        self.assertEqual((done["agentKept"]["rests"], len(self.told_of_agents(done, ".claude"))), ("done", 1), "it is told then which agent ended")

    def test_nothing_goes_on_when_the_person_closed_the_window(self):
        self.talk(f"{todo('Walls')}|say begun|wait", 'until "agentLast":"begun"', "wait 90")
        done = self.play("wait 20", 'until "agentLines":["person', *QUIET, "state", extra=self.options())[-1]
        self.is_told(done, 0, "stopped by the person")
        self.assertEqual(len(self.asked_to(done)), 1)


class WindowsTest(WorkTest, MessageTest):
    """With another window that writes to it."""
    def test_message_that_waits_does_not_hold_up_the_end_of_the_limit(self):
        self.account(".claude", used=0.1, small=True, refills=True, returns=int(time.time()) + 25)
        self.join(8)  # it waits for others when the limit comes
        (self.other / "t").write_text(LimitTest.SCRIPT.replace("|limit", "|pause 4|limit"), encoding="utf-8")
        here, _ = self.window(self.folder), self.window(self.other, "open notes.txt", "run agent.focus", "wait 5", *say("do t"))
        wait_until(lambda: self.state(here) == "working")
        here.send_message(folder=str(self.other), text="say theirs")
        wait_until(lambda: "limit" in self.state(here))
        self.refuses("stopped at the limit of its account", here.send_message, folder=str(self.other), text="say too late")
        session = self.described(here)["conversations"][0]["session"]
        self.has_message(session, "say theirs")
        asked = self.asked_to({"agentSession": session})
        self.assertEqual([each.startswith(GO_ON) for each in asked], [False, True, False], asked)

    def test_message_to_one_that_stands_still_wakes_it_once(self):
        self.join(0)
        (self.other / "t").write_text(f"{todo('Walls')}|say DONE", encoding="utf-8")
        here, _ = self.window(self.folder), self.window(self.other, "open notes.txt", "run agent.focus", "wait 5", *say("do t"))
        wait_until(lambda: self.state(here) == "stands still with work left", 40)
        session = self.described(here)["conversations"][0]["session"]
        self.assertEqual(len(self.asked_to({"agentSession": session})), 4)
        here.send_message(folder=str(self.other), text="say theirs")
        self.has_message(session, "say theirs")
        wait_until(lambda: self.state(here) == "stands still with work left", 40)
        time.sleep(8)  # the editor would have spoken after 3
        self.assertEqual((len(self.asked_to({"agentSession": session})), self.state(here)), (5, "stands still with work left"))

    def test_two_that_answer_each_other_end(self):
        """The editor tells the first, that one asks the second, and the answer of the second is no new work of the person."""
        (self.store / "settings.json").write_text(json.dumps({"agent.join-messages": 0, "agent.bypass": True}), encoding="utf-8")
        never_asks = 'click "What it can do by itself"', "wait 5", 'click "Bypass permissions"', "wait 5"
        answer = "use send_message " + json.dumps({"folder": str(self.folder), "text": "Thank you."})
        ask = "use send_message " + json.dumps({"folder": str(self.other), "text": f"Hello.|{answer}|Bye."}).replace("|", "\\u007c")  # it is one step here, and three there
        self.account(".claude", used=0.1, goes_on=[f"{ask}|say I asked."])
        self.scripts(t=f"{todo('Walls')}|say DONE")
        self.window(self.other, "run agent.focus", "wait 5", *never_asks, *say("say here"))
        done = self.panel(*never_asks, *say("do t"), ENDS, *self.one_by_one(10), rests("stands still with work left"), *QUIET)[-1]
        self.is_told(done, 10, "stands still with work left")
        self.assertIn(sum("Thank you." in each for each in self.asked_to(done)), range(1, 11), "at most one answer for each time that it was told, and those that come together are one turn")


def work(**given):
    return {"editor": "work", "input": given}


BUILDS = {"do": "Bash", "input": {"command": "python tools/parts.py"}}
PICTURE = {"question": "Is this head right?", "options": ["Yes, go on", "Make it longer"], "look": "head.png"}
BOARD = ("run tools.board", "later 1", "wait 5")
TRUST = 'click "Yes, I trust it"', "wait 5"


class ReasonTest(WorkTest):
    """A model of another maker rests as done only when it said so with the tool of the editor. Its text is no reason."""
    LEFT = [BUILDS, {"say": "The wings stand. The sheet of the parts is not made yet."}]
    MAKES_IT = [BUILDS, work(rest="done"), {"say": "The sheet is made."}]
    RED = 'until "boardStuck":["'

    def others(self, *then, maker="Grok", opens=None, extra=(), **plays):
        """What it does for each message is in `plays`, see FAKE_ACP_PLAY."""
        self.plays = self.place / "plays.json"
        if opens is None:
            opens = *OPEN, *TRUST, *say("Make the dragon")
            self.plans = use_plans(self, maker.lower(), logged_in=[maker.lower()])
        if plays:
            self.plays.write_text(json.dumps(plays), encoding="utf-8")
        with mock.patch.dict(os.environ, FAKE_ACP_PLAY=str(self.plays)):
            return self.play(*opens, *then, "state", extra=[*self.options("--set", f"agent.provider={maker}", *self.plans), *extra])

    def seen(self, kind="message"):
        lines = (self.place / "plays.json-seen").read_text(encoding="utf-8").splitlines()
        return [text for each, text in map(json.loads, lines) if each == kind]

    def is_at_rest(self, state, why, told, turns):
        kept, messages = state["agentKept"], self.seen()
        self.assertEqual((kept["rests"], kept["told"], len(messages), state["agentAnswering"]), (why, told, turns, False), (state["agentLines"], messages, self.seen("answer"), self.seen("failed")))

    def goes_on(self, maker):
        done = self.others('until "agentLast":"The sheet is made', ENDS, *QUIET, maker=maker, begins=self.LEFT, goes_on=[self.LEFT, self.MAKES_IT])[-1]
        self.is_at_rest(done, "done", 2, 3)
        words = next(each for each in self.seen() if WORK_LEFT in each)
        self.assertLess(len(words) / 4, 120, "it is a long message")

    def test_grok_with_a_next_step_in_its_text_goes_on(self):
        """As on 30/12 at 18:39: it named what was not made yet, ended its turn and stood still for an hour."""
        self.goes_on("Grok")

    def test_kimi_with_a_next_step_in_its_text_goes_on(self):
        self.goes_on("Kimi")

    def test_done_that_it_said_with_the_tool_costs_no_turn(self):
        done = self.others('until "agentLast":"The sheet is made', ENDS, *QUIET, begins=self.MAKES_IT)[-1]
        self.is_at_rest(done, "done", 0, 1)
        self.assertLess(max(len(each) for each in self.seen("answer")) / 4, 30)

    def test_work_after_that_needs_the_word_again(self):
        done = self.others('until "agentLast":"The sheet is made', ENDS, *QUIET, begins=[BUILDS, work(rest="done"), *self.LEFT], goes_on=[self.MAKES_IT])[-1]
        self.is_at_rest(done, "done", 1, 2)

    def test_done_with_something_open_is_answered_with_it(self):
        closes = [BUILDS, work(done=["sheet of the parts", "Colours"], rest="done"), {"say": "All of it stands."}]
        done = self.others('until "agentLast":"All of it', ENDS, *QUIET, begins=[BUILDS, work(open=["Sheet of the parts", "Colours"]), work(rest="done"), {"say": "Done."}], goes_on=[closes])[-1]
        self.is_at_rest(done, "done", 1, 2)
        self.assertIn("Sheet of the parts, Colours", self.seen("answer")[1])
        self.assertIn("\n- Sheet of the parts\n- Colours\n", self.seen()[1])
        self.assertEqual(done["agentKept"]["open"], 0)

    def test_a_question_and_its_answer_stay_free(self):
        done = self.others('until "agentLast":"42', ENDS, *QUIET, begins=[{"do": "Read", "input": {}}, {"say": "42"}])[-1]
        self.is_at_rest(done, "done", 0, 1)

    def test_three_without_a_reason_are_red(self):
        done = self.others("run tools.board", "wait 5", self.RED, *QUIET, begins=self.LEFT, goes_on=[[{"say": "The sheet is not made yet."}]])[-1]
        self.is_at_rest(done, "stands still with work left", 3, 4)

    def test_what_runs_out_of_sight_is_waited_for(self):
        waits, done = self.others('until "agentLast":"It renders', ENDS, *QUIET, "state", "later 1900", told(1), ENDS, rests("done"), extra=("--set", "agent.keep-going-still=5"),
                                  begins=[BUILDS, work(rest="own", question="the render"), {"say": "It renders."}], goes_on=[self.MAKES_IT])
        self.assertEqual((waits["agentKept"]["rests"], waits["agentKept"]["told"]), ("waits for what it started", 0))
        self.is_at_rest(done, "done", 1, 2)

    # ─── What only the person decides ────────────────────────────────────

    ASKS_PERSON = [BUILDS, work(rest="person", **PICTURE), {"say": "I wait for your word."}]
    ANSWERS = f'click "{PICTURE["question"]}"', "wait 5", "later 1", "wait 5", 'click "Yes, go on"', "wait 5"

    def test_question_with_a_picture_is_on_the_board_and_a_click_goes_on(self):
        self.write("head.png", "")
        waits, done = self.others('until "agentLast":"I wait', ENDS, *BOARD, *QUIET, "later 7200", "wait 40", "state", *self.ANSWERS, 'until "agentLast":"The sheet', ENDS, *QUIET, begins=self.ASKS_PERSON, answered=self.MAKES_IT)
        self.assertEqual((waits["boardWaiting"], waits["agentKept"]["rests"], waits["agentKept"]["told"]), (1, "waits for the person on the Board", 0))
        self.is_at_rest(done, "done", 0, 2)
        self.assertIn("Is this head right?: Yes, go on", self.seen()[1])
        self.assertEqual(done["boardItems"], 0)

    def test_what_needs_no_answer_is_asked_for_once(self):
        waits = self.others('until "agentLast":"The rest waits', ENDS, *BOARD, *QUIET, begins=[work(open=["Colours", "Head"]), *self.ASKS_PERSON], goes_on=[[BUILDS, work(done=["Colours"]), {"say": "The rest waits."}]])[-1]
        self.is_at_rest(waits, "waits for the person on the Board", 1, 2)
        self.assertEqual((waits["boardWaiting"], waits["agentKept"]["open"]), (1, 1))

    def test_question_lives_through_a_restart(self):
        self.others('until "agentLast":"I wait', ENDS, *BOARD, "wait 90", begins=self.ASKS_PERSON, answered=self.MAKES_IT)
        # The first one closes before the editor looked at the end of the turn, so the second says why it rests only when Grok is there again.
        waits, done = self.others("wait 20", *BOARD, rests("waits for the person on the Board"), *QUIET, "state", *self.ANSWERS, 'until "agentLast":"The sheet', ENDS, *QUIET, opens=(), extra=READY)
        self.assertEqual((waits["boardWaiting"], waits["agentKept"]["rests"]), (1, "waits for the person on the Board"))
        self.is_at_rest(done, "done", 0, 2)

    def test_question_that_it_asked_with_the_board_too_is_there_once(self):
        """As Grok on 30/12 at 23:49: the short question with one tool and the long one with the other, with the same options."""
        short = {"id": "head", "text": "Is it right?", "options": PICTURE["options"]}
        begins = [BUILDS, {"editor": "board", "input": {"waiting": [short]}}, work(rest="person", **PICTURE), {"say": "I wait for your word."}]
        answers = f'click "{short["text"]}"', "wait 5", "later 1", "wait 5", 'click "Yes, go on"', "wait 5"
        waits, done = self.others('until "agentLast":"I wait', ENDS, *BOARD, *QUIET, "state", *answers, 'until "agentLast":"The sheet', ENDS, *QUIET, begins=begins, answered=self.MAKES_IT)
        self.assertEqual((waits["boardItems"], waits["boardWaiting"], waits["agentKept"]["rests"]), (1, 1, "waits for the person on the Board"))
        self.assertIn(f"stands for it: {short['text']}", str(self.seen("answer")))
        self.is_at_rest(done, "done", 0, 2)
        self.assertIn(f"{short['text']}: Yes, go on", self.seen()[1])

    def test_question_with_other_options_or_words_is_another_one(self):
        tail = {"id": "tail", "text": "Is the tail right?", "options": ["Yes", "No"]}
        begins = [{"editor": "board", "input": {"waiting": [tail]}}, work(rest="person", **PICTURE), work(rest="person", question="Which name?"), work(rest="person", question="Is the head right?", options=tail["options"]), {"say": "I wait."}]
        waits = self.others('until "agentLast":"I wait', ENDS, *BOARD, begins=begins)[-1]
        self.assertEqual(waits["boardWaiting"], 4)

    def test_words_of_the_person_answer_it_too(self):
        done = self.others('until "agentLast":"I wait', ENDS, *BOARD, "run agent.focus", "wait 5", *say("It is right"), "wait 20", ENDS, *BOARD, begins=self.ASKS_PERSON)[-1]
        self.assertIn("It is right", self.seen()[1])
        self.assertEqual((len(self.seen("answer")), done["boardWaiting"]), (2, 1), "it asked again, and the first one is gone")

    def test_question_in_its_text_is_on_the_board_without_a_turn(self):
        waits = self.others('until "agentLast":"The head is ready', ENDS, *BOARD, *QUIET, begins=[BUILDS, {"say": "The head is ready.\n\nIs it right?"}])[-1]
        self.is_at_rest(waits, "waits for the person on the Board", 0, 1)
        self.assertEqual(waits["boardWaiting"], 1)


class ReasonOfClaudeTest(WorkTest):
    def test_it_uses_the_same_tool(self):
        self.account(".claude", used=0.1, goes_on=[own("work", done=["Walls"], rest="done") + "|say They stand."])
        done = self.talk(f"{own('work', open=['Walls'])}|say DONE", 'until "agentLast":"They stand', ENDS, *QUIET)[-1]
        words, = self.is_told(done, 1, "done")
        self.assertIn("\n- Walls\n", words)
