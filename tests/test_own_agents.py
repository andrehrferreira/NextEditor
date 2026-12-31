"""Agents that the editor runs for a model of another maker. See docs/specs/own-agents.md."""

import json
import os
import time
import unittest
from unittest import mock

from editor import connect, on_windows, wait_until
from test_agent import ACCOUNT_ROW, ASKS, ENDS, MARK, OPEN, PLAN, AgentTest, say
from test_other_models import FakeOpenRouter, write_key
from test_plan_login import use_plans
from test_providers import GO_ON, MODES, READY
from test_services import new_key
from test_steps_lock import STEPS
from test_workbench import pixels, place

TRUST = 'click "Yes, I trust it"', "wait 5"
EDIT = "ask Edit " + json.dumps({"file_path": "notes.txt", "old_string": "one", "new_string": "two"})
REPORTED = "until The report of an agent that you started"
STEP = {"step": "views", "work": "Creatures/Llama", "files": ["Creatures/Llama/notes.txt"]}


def tool(which, **given):
    # The stand-in looks for its words in the whole message, so those for the agent are hidden from it in the one for its parent.
    told = json.dumps(given)
    for text in (json.dumps(given[name]) for name in ("task", "text") if name in given):
        told = told.replace(text, text.replace("_", "\\u005f"))
    return f"editor_tool {which} {told}"


def write_steps(test):
    test.write("views.md", "Four views")
    test.write("Creatures/Llama/notes.txt", "wool")
    test.write(".nexteditor/steps.json", json.dumps(STEPS))


def relayed(state):
    return "\n".join(line for line in state["agentLines"] if line.startswith("relayed: "))


class OwnAgentsTest(AgentTest):
    MAKER = "Kimi"
    OF_GROK = {"now": "default", "all": ["default", "plan"], "unlisted": True}

    def setUp(self):
        super().setUp()
        self.plans = use_plans(self, "kimi", "grok", logged_in=["kimi", "grok"])

    def options(self, *extra):
        return super().options("--set", f"agent.provider={self.MAKER}", *self.plans, *extra)

    def talk(self, *steps, extra=(), **options):
        return self.play(*OPEN, *TRUST, *steps, extra=self.options(*extra), **options)

    def test_the_report_wakes_the_one_that_started_it(self):
        state = self.talk(*say(tool("agent_start", name="Count the boats", task="Say how many boats")), "until The report of an agent that you started", ENDS, "state")[-1]
        lines = "\n".join(state["agentLines"])
        self.assertEqual(state["agentProvider"], self.MAKER.lower())
        self.assertIn('"state":"waits"', lines.replace(" ", ""))
        report, = (line for line in state["agentLines"] if line.startswith("relayed: "))
        self.assertIn("Say how many boats", report)
        self.assertIn("The person did not write what follows", lines)
        self.assertNotIn("told it to go on", lines, "the parent is not asked for more while its agent works")
        self.assertEqual((state["agentTabs"], state["documents"]), (2, ["notes.txt"]), "the agent has no tab")

    def slow_agent(self, *then):
        return self.talk(*say(tool("agent_start", name="Count the boats", task="work_slow")), 'until "Count the boats: works', "wait 5", *then)

    @staticmethod
    def at_work(tokens, *tools):
        """The task of an agent that uses these tools and stays at work with the last one, and tells how full its context is as Kimi."""
        updates = [{"sessionUpdate": "usage_update", "used": tokens, "size": 262144}]
        for number, (title, given) in enumerate(tools):
            call = {"sessionUpdate": "tool_call_update", "toolCallId": f"its-{number}"}
            updates += [{**call, "sessionUpdate": "tool_call", "title": title}, {**call, "rawInput": given}, *([{**call, "status": "completed", "content": "ok"}] if number < len(tools) - 1 else [])]
        return "use_tools " + json.dumps([*updates, {"ends": "never"}])

    def test_its_row_moves_while_the_one_that_started_it_rests(self):
        shots = [self.folder / f"{name}.png" for name in ("early", "late")]
        state, names = self.talk(*say(tool("agent_start", name="Count the boats", task=self.at_work(18400, ("Bash", {"command": "make charts"})))), ENDS, 'until "Count the boats: Bash  make charts"', "wait 30", f"shot {shots[0]}", "wait 11", f"shot {shots[1]}", "wait 5", "state", "names", extra=("--size", "1000x500"))
        self.assertFalse(state["agentAnswering"])
        y = int(place(names, "center2/Count the boats")[1])
        early, late = (pixels(shot, y + 20)[1][y - 20:] for shot in shots)
        self.assertNotEqual(early, late, "the line around its face stands still")

    def test_its_row_opens_and_stops_it(self):
        shown, opened, back, stopped = self.slow_agent("state", 'click "Count the boats"', "wait 5", "state", "run file.close", "wait 5", "state", 'click "Stop this agent"', 'until "Count the boats: stopped', "wait 30", "state")
        self.assertEqual(len(shown["agentRows"]), 1)
        self.assertEqual((opened["agentTitle"], back["agentTitle"], back["agentTabs"]), ("Count the boats", shown["agentTitle"], 2), "closing its tab does not end it")
        self.assertEqual((stopped["agentRows"], stopped["agentWorkingTabs"]), (["Count the boats: ended"], 0), "it stays stopped")
        self.assertEqual(relayed(stopped), "", "the one that started it is not woken")

    def test_it_closes_and_comes_back_with_the_one_that_started_it(self):
        closed, back = self.slow_agent("run file.close", "wait 10", "state", "run agent.focus", "wait 5", "key ctrl+shift+t", "wait 10", "state")
        self.assertEqual((closed["agentTabs"], closed["agentOwn"]), (1, []))
        self.assertEqual(back["agentOwn"], ["Count the boats: stopped build asks 0"])
        self.assertNotEqual(back["agentTitle"], "Count the boats")

    def after(self, *steps, ready=True):
        """The next start, by itself or by the person, with what the program of each one says of before."""
        with mock.patch.dict(os.environ, FAKE_ACP_HISTORY="Old answer. ", FAKE_ACP_ASKED=GO_ON):
            return self.play("wait 5", "run agent.focus", *steps, "state", extra=self.options(*(READY if ready else ())))[-1]

    def test_one_at_work_goes_on_after_a_restart(self):
        self.slow_agent('until ["Count the boats: Writing"]', "wait 5")  # from here on it has a session
        state = self.after('until "Count the boats: done', REPORTED, ENDS, "wait 30")
        self.assertIn("ACP reply: " + GO_ON, relayed(state))
        self.assertEqual((relayed(state).count("relayed: "), state["agentOwnPrograms"]), (1, 0))

    def test_one_that_had_not_begun_begins_again_after_a_restart(self):
        self.slow_agent()
        store = self.stored()
        agent, = (each for project in store["projects"].values() for each in project["open"] if "agent" in each)
        agent["session"], agent["agent"]["next"] = "", "Say how many boats"
        self.settle(store)
        self.assertIn("Say how many boats", relayed(self.after('until "Count the boats: done', REPORTED, ENDS)))

    def test_one_is_stopped_when_the_person_closed_the_editor(self):
        self.slow_agent()
        state = self.after("until text: Old answer.", "wait 100", ready=False)
        self.assertEqual((state["agentOwn"], state["agentOwnPrograms"], state["agentAnswering"], relayed(state)), (["Count the boats: stopped build asks 0"], 0, False, ""), state["agentLines"])

    def test_one_that_is_over_starts_no_program_after_a_restart(self):
        self.slow_agent('until ["Count the boats: Writing"]', "wait 5", 'click "Stop this agent"', 'until "Count the boats: stopped', "wait 5")
        state = self.after("until text: Old answer.", "wait 100")
        self.assertEqual((state["agentOwn"], state["agentOwnPrograms"], state["agentWorkingTabs"]), (["Count the boats: stopped build asks 0"], 0, 0))

    def test_it_follows_the_one_that_started_it_to_a_plan_and_not_back(self):
        planned, back = self.slow_agent(*say("go_plan now"), 'until "Count the boats: works plan', "state", *say("go_build now"), 'until "agentMode":"build"', "wait 20", "state")
        self.assertEqual((planned["agentMode"], back["agentOwn"]), ("plan", ["Count the boats: works plan asks 0"]))

    def test_its_question_is_a_box_in_the_one_that_started_it(self):
        begun = [step for name in ("First", "Second") for step in (*say(tool("agent_start", name=name, task="ask_command")), f'until "{name}: works build asks 1"', ENDS)]
        first, second, done = self.talk(*begun, 'until "agentAsker":"First"', ASKS, "type 1 and 2", "wait 5", "state", 'click "Yes"', 'until "agentAsker":"Second"', ASKS, "state", 'click "Yes"', REPORTED, ENDS, "state")
        self.assertEqual((first["agentMore"], first["agentWaiting"], first["agentDraft"]), (1, 0, "1 and 2"), "the keys write the message and answer nothing")
        self.assertEqual((second["agentMore"], second["agentDraft"], second["agentTitle"]), (0, "1 and 2", first["agentTitle"]))
        self.assertEqual((relayed(done).count("CHOICE approve_once"), done["agentAsker"], done["agentHears"]), (2, "", False))

    def test_a_no_refuses_one_tool_and_the_agent_goes_on(self):
        done = self.talk(*say(tool("agent_start", name="Count", task="ask_command")), 'until "agentAsker":"Count"', ASKS, 'click "No"', REPORTED, ENDS, "state")[-1]
        self.assertEqual(done["agentOwn"], ["Count: done build asks 0"])
        self.assertIn("CHOICE reject. \n\nACP Done.", relayed(done), "it is not cancelled")

    def test_grok_has_the_menu_of_all_and_its_auto_asks_only_about_what_is_not_safe(self):
        self.MAKER = "Grok"
        safe = [{"title": "run_terminal_command", "kind": "execute", "rawInput": {"command": "git status"}}, {"title": "search_replace", "kind": "edit", "rawInput": {"file_path": "notes.txt", "old_string": "one", "new_string": "two"}}]
        push = [{"title": "run_terminal_command", "kind": "execute", "rawInput": {"command": "git push"}}]
        with mock.patch.dict(os.environ, FAKE_ACP_MODES=json.dumps(self.OF_GROK)):
            names, usual, free, asked, edits = self.talk(*say("hello"), ENDS, *MODES, "names", "key escape", "wait 5", "run agent.focus", "wait 3", *say("run_tools " + json.dumps(safe[:1])), ASKS, "state", 'click "Yes"', ENDS,
                                                         *MODES, 'click "Auto"', "wait 5", *say("run_tools " + json.dumps(safe)), ENDS, "state", *say("run_tools " + json.dumps(push)), ASKS, "state", 'click "No"', ENDS,
                                                         *MODES, 'click "Accept edits"', "wait 5", *say("run_tools " + json.dumps(safe)), ASKS, "state")
        shown = [each[1] for each in names["names"]]
        self.assertEqual([name for name in shown if name in ("Default", "Accept edits", "Auto", "Plan")][-4:], ["Default", "Accept edits", "Auto", "Plan"], shown)
        self.assertEqual((usual["agentMode"], usual["agentWaiting"]), ("default", 1))
        self.assertEqual((free["agentMode"], free["agentQuestion"], "\n".join(free["agentLines"]).count("CHOICE allow_once-0")), ("auto", "", 3))
        self.assertEqual((asked["agentMode"], asked["agentWaiting"]), ("auto", 1), "a push is for the person")
        self.assertEqual((edits["agentMode"], edits["agentWaiting"]), ("acceptEdits", 1), "the edit went, and the command asks")

    def test_an_agent_of_grok_has_the_auto_of_a_parent_of_another_maker(self):
        self.settle({"trusted": [self.folder.as_posix()]})
        order = tool("agent_start", name="Count", task='run_tools [{"title": "run_terminal_command", "kind": "execute", "rawInput": {"command": "git status"}}]', model="grok/large")
        with mock.patch.dict(os.environ, FAKE_ACP_MODES=json.dumps(self.OF_GROK)):
            done = self.play(*OPEN, *say("hello"), ENDS, *MODES, 'click "Auto"', "wait 5", *say(order), REPORTED, ENDS, "state", extra=self.options("--set", "agent.other-models=grok"))[-1]
        self.assertEqual((done["agentMode"], done["agentOwn"]), ("auto", ["Count: done auto asks 0"]))

    def test_a_question_that_outlives_the_turn_is_answered(self):
        self.MAKER = "Grok"
        with mock.patch.dict(os.environ, FAKE_ACP_MODES=json.dumps(self.OF_GROK)):
            asked, done = self.talk(*say("ask_after"), ENDS, "wait 20", ASKS, "state", 'click "Yes"', "until AFTER allow_once", "state")
        self.assertEqual((asked["agentAnswering"], asked["agentWaiting"]), (False, 1))
        self.assertEqual(done["agentWaiting"], 0)

    def test_the_one_that_started_it_waits_for_the_person_too(self):
        def use(editor, state):
            editor.agent_start(name="Count", task="ask_command")
            wait_until(lambda: [each["state"] for each in editor.windows()["this"]["conversations"]] == ["waits for the person"], 30, "nobody told that it waits")
            with self.assertRaisesRegex(Exception, "a question of the agent to answer first"):
                editor.window_input(steps=['click "Yes"'])
            editor.agent_start(name="Go", task="Say how many boats")  # from here on the person may answer

        state = self.beside(use, 'until "Go: done', ASKS, 'click "Yes"', 'until "Count: done', REPORTED, ENDS)
        self.assertIn("CHOICE approve_once", relayed(state))

    def test_those_above_the_most_wait_for_their_turn(self):
        for most in (1, 4):
            with self.subTest(most=most):
                self.forget()
                self.settle({"trusted": [self.folder.as_posix()]})
                begun = [step for number in range(most + 1) for step in (*say(tool("agent_start", name=f"Boat {number}", task="work_slow")), f'until "Boat {number}: ', ENDS)]
                full, then = self.play(*OPEN, *begun, f'until "Boat {most - 1}: works', "wait 30", "state", 'click "Stop this agent"', f'until "Boat {most}: works', "state", extra=self.options("--set", f"agent.most-agents={most}"))
                self.assertEqual([each.split()[2] for each in full["agentOwn"]], ["works"] * most + ["waits"])
                self.assertEqual(full["agentRows"][-1], f"Boat {most}: In the queue")
                self.assertEqual([each.split()[2] for each in then["agentOwn"]], ["stopped"] + ["works"] * most)

    def test_another_model_only_from_the_list_of_the_person(self):
        order = say(tool("agent_start", name="Count", task="show_mode", model="grok/large"))
        for others in ("", "claude, grok/small"):
            with self.subTest(others=others):
                self.forget()
                self.settle({"trusted": [self.folder.as_posix()]})
                state = self.play(*OPEN, *order, "until TOOL failed", ENDS, "state", extra=self.options("--set", f"agent.other-models={others}"))[-1]
                self.assertIn('add "grok/large" to "Other models for agents"', state["agentLast"].replace("\\", ""))
                self.assertEqual(state["agentOwn"], [])
        for others in ("grok/small, grok/large", "grok"):
            with self.subTest(others=others):
                self.forget()
                self.settle({"trusted": [self.folder.as_posix()]})
                state = self.play(*OPEN, *order, 'until "Count: done', "open agent:2", "wait 5", "state", extra=self.options("--set", f"agent.other-models={others}"))[-1]
                self.assertEqual((state["agentProvider"], state["agentModel"], state["agentTitle"]), ("grok", "large", "Count"))

    def test_none_starts_in_a_folder_without_trust(self):
        self.talk(*say("Hello"), ENDS, "wait 5")
        self.settle({**self.stored(), "trusted": []})
        editor = self.start(*self.options())
        editor.conversation = self.parent()
        with self.assertRaisesRegex(Exception, "only in a folder that the person trusts"):
            editor.agent_start(name="Count", task="Count the boats")
        self.assertEqual(editor.agent_status(), {"agents": []})

    def parent(self):
        project, = self.stored()["projects"].values()
        return project["open"][0]["id"]

    def beside(self, use, *steps, extra=()):
        """Gives "use" an editor that speaks as the conversation, and a wait for the state of one of its agents, while these steps are done."""
        self.talk(*say("Hello"), ENDS, "wait 5")
        faults = []

        def run(process):
            try:
                editor = connect(process.pid, self)
                editor.conversation = self.parent()

                def state(id, wanted):
                    wait_until(lambda: next(each["state"] for each in editor.agent_status()["agents"] if each["id"] == id) == wanted, 30, f"{id} was never {wanted}")

                use(editor, state)
            except Exception as fault:  # it is not in the thread of the test
                faults.append(fault)
                process.kill()

        try:
            return self.play("wait 5", "run agent.focus", *steps, "state", extra=self.options(*extra), beside=run)[-1]
        except AssertionError as ended:
            raise (faults[0] if faults else ended) from None

    def test_the_one_that_started_it_asks_tells_and_stops(self):
        def use(editor, state):
            wait_until(lambda: "working" in json.dumps(editor.windows()["this"]["conversations"]), 30, "the one that starts them never worked")
            count = editor.agent_start(name="Count", task="Say how many boats")["id"]
            state(count, "done")
            self.assertIn("Say how many boats", editor.agent_status(id=count)["report"])
            self.assertEqual(editor.agent_message(id=count, text="And the harbours")["state"], "waits")
            state(count, "done")
            report = editor.agent_status(id=count)["report"]
            self.assertIn("And the harbours", report)
            self.assertNotIn("how many boats", report)
            slow = [editor.agent_start(name=f"Slow {number}", task="work_slow")["id"] for number in range(3)]
            for id in slow:
                state(id, "works")
            self.assertEqual(len(editor.windows()["this"]["conversations"]), 1, "nobody else talks to them")
            wait_until(lambda: editor.agent_status(id=slow[0]).get("last") == "ACP works on it", 30, "it never said a word")
            self.assertEqual(editor.agent_message(id=slow[0], text="Look at the north too")["state"], "works")
            self.assertEqual([each["state"] for each in editor.agent_stop(id=slow[0])["agents"]], ["stopped"])
            self.assertEqual([each["id"] for each in editor.agent_stop(id="all")["agents"]], slow[1:])
            with self.assertRaisesRegex(Exception, "has no agent 12345678"):
                editor.agent_stop(id="12345678")

        state = self.beside(use, *say("work_slow"), 'until "Slow 2: stopped', "wait 5", "key escape", ENDS, "wait 100")
        self.assertEqual((relayed(state), state["agentWorkingTabs"]), ("", 0), "it knows of all of them already")

    def test_a_report_that_waits_for_others_is_not_read_twice(self):
        def use(editor, state):
            slow = editor.agent_start(name="Slow", task="work_slow")["id"]
            state(slow, "works")
            count = editor.agent_start(name="Count", task="Say how many boats")["id"]
            state(count, "done")
            self.assertIn("Say how many boats", editor.agent_status(id=count)["report"])
            time.sleep(7)
            editor.agent_stop(id=slow)

        state = self.beside(use, 'until "Slow: stopped', "wait 20", extra=("--set", "agent.join-messages=5"))
        self.assertEqual(relayed(state), "")

    def test_a_long_report_is_cut_and_says_so(self):
        reports = []

        def use(editor, state):
            for name, words in (("Long", 1500), ("Longest", 5000)):
                id = editor.agent_start(name=name, task="north " * words)["id"]
                state(id, "done")
                reports.append(editor.agent_status(id=id)["report"])

        state = self.beside(use, 'until "Longest: done', ENDS, "wait 20")
        self.assertIn("(It is longer. agent_status with this id gives all of it.)", relayed(state))
        self.assertLess(len(relayed(state).splitlines()[0]), 6100)
        self.assertGreater(len(reports[0]), 6000)
        self.assertNotIn("is not kept", reports[0])
        self.assertTrue(24000 < len(reports[1]) < 24100 and reports[1].endswith("(It was longer, and the rest is not kept.)"), (len(reports[1]), reports[1][-60:]))

    def test_the_keys_for_the_next_conversation_pass_over_agents(self):
        alone, *states = self.slow_agent("key ctrl+tab", "wait 5", "state", "run agent.new", "wait 5", "state", *["key ctrl+tab", "wait 5", "state"] * 3)
        self.assertEqual([each["agentTabs"] for each in states], [3] * 4)
        self.assertEqual(alone["agentActive"], 0)
        places = [each["agentActive"] for each in states]
        self.assertEqual((places[2:], len(set(places))), (places[:2], 2))
        self.assertNotIn("Count the boats", [each["agentTitle"] for each in states])

    def reads_only(self, **modes):
        with mock.patch.dict(os.environ, FAKE_ACP_MODES=json.dumps(modes)):
            return self.talk(*say(tool("agent_start", name="Count", task="show_mode", read_only=True)), REPORTED, ENDS, "state")[-1]

    def test_one_that_only_reads_works_in_the_mode_for_it(self):
        state = self.reads_only()
        self.assertEqual(state["agentOwn"], ["Count: done plan asks 0"])
        self.assertIn("MODE plan", relayed(state))

    def test_one_that_only_reads_ends_when_its_maker_does_not_take_the_mode(self):
        state = self.reads_only(refuses=["plan"])
        self.assertEqual(state["agentOwn"], ["Count: failed build asks 0"])
        self.assertIn("did not go to the mode that only reads", relayed(state))

    def report_with_steps(self, task):
        write_steps(self)
        return relayed(self.talk(*say(tool("agent_start", name="Count", task=task)), REPORTED, ENDS, "state")[-1])

    def test_an_agent_has_no_tool_to_hand_in_a_step(self):
        report = self.report_with_steps("show_tools")
        self.assertIn("send_message", report)
        self.assertNotIn("hand_in", report)

    def test_nobody_outside_uses_the_tools(self):
        ids = []
        for _ in range(2):  # the first is not of this window any more, and the second is a conversation of Claude itself in it
            self.forget()
            self.play(*OPEN, *say("say hi"), ENDS, "state", extra=super().options())
            project, = self.stored()["projects"].values()
            ids += [each["id"] for each in project["open"]]
        editor = self.start(*super().options())
        for id, why in (("", "not with a script"), ("invented", "not with a script"), (ids[0], "not with a script"), (ids[1], "has agents of its own")):
            editor.conversation = id
            for name, given in (("agent_start", {"name": "Count", "task": "Count the boats"}), ("agent_status", {}), ("agent_message", {"id": "12345678", "text": "Go on"}), ("agent_stop", {"id": "all"})):
                with self.subTest(id=id, name=name), self.assertRaisesRegex(Exception, why):
                    getattr(editor, name)(**given)


@on_windows  # Linux has no other models yet
class SmallModelTest(AgentTest):
    """The parent and its agent are a model of another company in Claude Code, which gives rules with its questions."""
    def setUp(self):
        super().setUp()
        self.service, self.key = FakeOpenRouter(self), new_key()
        write_key(self.store, self.key)
        self.settle({"trusted": [self.folder.as_posix()]})

    def options(self, *extra):
        return [*super().options(), "--host", f"--openrouter {self.service.address}", *extra]

    def run_agent(self, script, *then, **given):
        started = json.dumps({"name": "Count", "task": "do a", **given}).replace("do a", "do\\u0020a")  # the stand-in puts the script there wherever it reads this
        self.scripts(a=f"|{script}|", t="use agent_start " + started)
        return self.panel(ACCOUNT_ROW, 'until "agentOtherKey":true', "wait 20", 'click "MiniMax M3"', "wait 5", *say("do t"), *then)

    def test_a_yes_gives_an_agent_no_other_mode(self):
        for script in (EDIT, MARK):
            with self.subTest(script=script):
                self.settle({"trusted": [self.folder.as_posix()]})
                asked, names, done = self.run_agent(f"{script}|say end", 'until "Count: works default asks 1"', "open agent:2", "run agent.focus", "wait 5", "state", "names", 'click "Yes"', 'until "Count: done')
                self.assertEqual(asked["agentWaiting"], 1)
                self.assertEqual([each[1] for each in names["names"] if each[1].startswith("Yes, ")], [])
                self.assertEqual(done["agentOwn"], ["Count: done default asks 0"])

    def test_a_no_without_words_tells_it_to_go_on_in_another_way(self):
        done = self.run_agent(f"{MARK}|say end", 'until "Count: works default asks 1"', 'until "agentAsker":"Count"', ASKS, 'click "No"', 'until "Count: done', "open agent:2", "wait 20")[-1]
        self.assertEqual(done["agentOwn"], ["Count: done default asks 0"])
        self.assertIn("The person refused this. Go on in another way", "\n".join(done["agentLines"]))

    def test_it_has_no_agents_of_its_own_and_claude_keeps_them(self):
        state = self.run_agent("denied", "until relayed: without", ENDS, "wait 5", *say("denied"), ENDS)[-1]
        self.assertEqual((relayed(state), state["agentLast"]), ("relayed: without Agent", "without Agent"))
        self.forget()
        self.settle({"trusted": [self.folder.as_posix()]})
        self.assertEqual(self.panel(*say("denied"), ENDS)[-1]["agentLast"], "without nothing")

    def test_an_agent_that_hands_in_a_step_is_refused(self):
        write_steps(self)
        done = self.run_agent(f"use hand_in {json.dumps(STEP)}", "until relayed: It answered")[-1]
        self.assertIn("An agent hands in no step", relayed(done))

    def test_one_that_only_reads_does_not_ask_to_leave_its_plan(self):
        done = self.run_agent(f"{PLAN}|say end", 'until "Count: done', "open agent:2", "wait 20", read_only=True)[-1]
        self.assertIn("text: It answered: You only plan here", "\n".join(done["agentLines"]))
        self.assertEqual(done["agentOwn"], ["Count: done plan asks 0"])


if __name__ == "__main__":
    unittest.main()
