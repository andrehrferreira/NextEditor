"""Checks the assistant of the editor, with a program that speaks as Claude Code does and costs nothing.

Build first (zig build), then in this folder: python -m unittest test_agent
No account of a person is used: the accounts are folders that each check makes, with the file fake.json of fake_claude.py.
"""
import base64
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import time
import unittest
from unittest import mock
import zlib

import editor
from editor import PROGRAM, ROOT, FolderTest, nexteditor, play, remove, wait_until
from fake_claude import GO_ON, OTHER_LOGIN, long_path, project_name
from test_workbench import pixels

CLAUDE = ROOT / "tests/fake_claude.py"
NOTES, SPIN = "notes.txt", "src/spin.py"
OPEN = (f"open {NOTES}", "run agent.focus", "wait 5")
SEND, NEW, HISTORY = "key enter", "run agent.new", 'click "Conversations of before"'
ASKS, ENDS = 'until "agentHears":true', 'until "agentAnswering":false'
ACCOUNT_ROW = 'click "Account"'
GOES_ON = 'until "agentLast":"I know'  # what the fake answers when the editor tells it to go on

# Each use puts one more mark at the end of the first line of the notes, where the cursor is.
MARK = "use change_code " + json.dumps({"path": NOTES, "label": "Add a mark", "changes": [{"old": "one", "new": "one!"}]})
BASH = 'ask Bash {"command": "npm test", "description": "Runs the tests"}'
PLAN = 'ask ExitPlanMode {"plan": "# Marks\\n\\n1. Make them"}'
TWO_QUESTIONS = "ask AskUserQuestion " + json.dumps({"questions": [
    {"question": "Which color?", "header": "Color", "multiSelect": False, "options": [{"label": "Red", "description": "As the logo"}, {"label": "Blue", "description": "As the links"}]},
    {"question": "What else?", "header": "Parts", "multiSelect": True, "options": [{"label": "Tests", "description": ""}, {"label": "Docs", "description": ""}, {"label": "Icons", "description": ""}]}]})


# One red pixel.
PICTURE = "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg=="


def own(tool, **parameters):
    return f"use {tool} {json.dumps(parameters)}"


def say(text):
    return f"type {text}", SEND


class AgentTest(FolderTest):
    """Base with one account that is logged in, and an editor that remembers things from one start to the next."""
    def setUp(self):
        super().setUp()
        self.home = self.place / "home"
        self.write(NOTES, "one\ntwo\nthree\n")
        self.write(SPIN, "SPEED = 45\n\n\ndef spin():\n    return SPEED\n")
        self.account(".claude", used=0.1)

    def account(self, folder, **values):
        (self.home / folder).mkdir(parents=True, exist_ok=True)
        (self.home / folder / "fake.json").write_text(json.dumps({"in": True, "email": folder.split("/")[-1].strip(".") + "@example.com", **values}), encoding="utf-8")

    def two_accounts(self, **values):
        """The second is in the list already, as when the person added it before."""
        self.account(".claude", **{"used": 0.1, "small": True, **values})
        self.account(".claude-accounts/studio", used=0.2)
        self.settle({"accounts": [{"name": "Main", "folder": self.path(".claude"), "on": True}, {"name": "Studio", "folder": self.path(".claude-accounts/studio"), "on": True}], "account": self.path(".claude")})

    def path(self, folder):
        return (self.home / folder).as_posix()

    def settle(self, store):
        self.store.mkdir(exist_ok=True)
        (self.store / "assistant.json").write_text(json.dumps(store), encoding="utf-8")

    def stored(self):
        def read():
            try:
                return (self.store / "assistant.json").read_text(encoding="utf-8")
            except PermissionError:
                return None  # Windows lets nobody in at the moment when the editor puts the new file in its place

        return json.loads(wait_until(read, 10, "the store cannot be read"))

    def scripts(self, **files):
        for name, text in files.items():
            self.write(name, text)

    def options(self, *extra):
        return ["--claude", str(CLAUDE), "--accounts", str(self.home), "--settings", str(self.store), *extra]

    def play(self, *steps, **options):
        """With time for a step "until", which gives up after a minute, to say what never came."""
        return super().play(*steps, **{"seconds": 120, **options})

    def panel(self, *names, extra=()):
        """Opens the panel, plays the steps and returns what each "state" said, with one more at the end."""
        return self.play(*OPEN, *names, "state", extra=self.options(*extra))

    def forget(self):
        """The next start has no conversation and no file open, as one in another folder."""
        remove(self.store / "sessions")
        if (self.store / "assistant.json").is_file():
            self.settle({**self.stored(), "projects": {}})

    def talk(self, script, *then, extra=()):
        """Sends the script to the agent in a new conversation and does the rest."""
        self.forget()
        self.scripts(t=script)
        return self.panel(*say("do t"), *then, extra=extra)

    def transcripts(self, folder=".claude"):
        return {file: hashlib.sha256(file.read_bytes()).hexdigest() for file in (self.home / folder).glob("projects/*/*.jsonl")}

    def parts(self, session, folder=".claude"):
        file = next((self.home / folder).glob(f"projects/*/{session}.jsonl"))
        return [part for line in file.read_text(encoding="utf-8").strip().split("\n") for part in (json.loads(line).get("message") or {}).get("content", [])]

    def texts(self, session, folder=".claude"):
        """What the person and the agent wrote in the file of a conversation."""
        return [part["text"] for part in self.parts(session, folder) if part["type"] == "text" and not part["text"].startswith("[Open")]

    def told_of_agents(self, state, folder=".claude-accounts/studio"):
        """Each time that the editor named the agents that ended. The answer of the fake repeats it, and does not count."""
        return [text for text in self.texts(state["agentSession"], folder) if text.startswith("<system-reminder>These agents ended")]

    def told_to_go_on(self, folder=".claude-accounts/studio"):
        """How often the editor said for the person that the work goes on, in all conversations of this account."""
        return sum(text.startswith(GO_ON) for file in self.transcripts(folder) for text in self.texts(file.stem, folder))

    def processes(self, folder=".claude"):
        """How many processes the conversations started. The meters of the account start others, without hooks."""
        return len([each for each in self.asked("initialize", folder) if each.get("hooks")])

    def asked(self, subtype, folder=".claude"):
        file = self.home / folder / "asked.jsonl"
        lines = [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.is_file() else []
        return [line for line in lines if line["subtype"] == subtype]


class PermissionTest(AgentTest):
    def test_change_waits_for_the_person_and_is_one_step_of_undo(self):
        asked, done, undone = self.talk(MARK, ASKS, "state", 'click "Yes"', ENDS, "state", 'click "center/notes.txt"', "run edit.undo", "wait 5")
        self.assertEqual((asked["agentWaiting"], asked["lineText"], asked["agentQuestion"]), (1, "one", "Change notes.txt in the editor?"))
        self.assertEqual(asked["agentChoices"], ["Yes", "Yes, allow all edits this session", "No", "..."])
        self.assertEqual((done["agentWaiting"], done["lineText"], done["undo"]), (0, "one!", "Add a mark"))
        self.assertEqual((undone["lineText"], undone["undo"]), ("one", None))

    def test_no_stops_and_changes_nothing(self):
        answers = 'click "No"', "key 3", "key escape"
        states = self.talk(MARK + "|say went on", *(step for answer in answers for step in (ASKS, answer, ENDS, "state", *say("do t"))), ASKS)
        for count, (answer, done) in enumerate(zip(answers, states, strict=False), 1):
            with self.subTest(answer=answer):
                self.assertEqual((done["lineText"], done["agentSteps"]), ("one", ["mcp__nexteditor__change_code refused"] * count))
                self.assertNotIn("text: went on", done["agentLines"])

    def test_agent_hears_what_to_do_instead(self):
        done = self.talk(MARK, ASKS, "key 4", "wait 3", *say("two marks are better"), ENDS)[-1]
        self.assertEqual((done["lineText"], done["agentLast"]), ("one", "It answered: two marks are better"))

    def test_next_message_can_be_written_right_after_an_answer(self):
        for answer in ("key 1", 'click "No"'):
            with self.subTest(answer=answer):
                self.assertEqual(self.talk(MARK, ASKS, answer, ENDS, "wait 5", "type and now", "wait 5")[-1]["agentDraft"], "and now")

    def test_keys_that_were_for_the_message_answer_nothing(self):
        """The person is writing when the question comes. A slow machine can bring the key after that short time, so it gets more tries."""
        for _ in range(1 if os.name == "nt" else 4):
            done = self.talk(MARK, 'until "agentWaiting":1', "key 1", "wait 3")[-1]
            if done["agentWaiting"]:
                break
        self.assertEqual((done["agentWaiting"], done["lineText"]), (1, "one"))

    def test_allowing_all_edits_asks_no_more(self):
        done = self.talk(f"{MARK}|{MARK}", ASKS, "key 2", ENDS)[-1]
        self.assertEqual((done["lineText"], done["agentMode"]), ("one!!", "acceptEdits"))

    def test_command_is_not_asked_again_when_the_person_said_so(self):
        done = self.talk(f"{BASH}|{BASH}|say end", ASKS, 'click "Yes, and don\'t ask again for Bash in this project"', ENDS)[-1]
        self.assertEqual((done["agentSteps"], done["agentLast"]), (["Bash done", "Bash done"], "end"))

    def test_looking_is_never_asked(self):
        done = self.talk("|".join([own("status"), own("documents"), own("files", limit=1), own("code", path=SPIN), own("screenshot"), own("close_document", path=NOTES), own("open", path=SPIN)]), ENDS)[-1]
        self.assertEqual(done["agentSteps"], [f"mcp__nexteditor__{name} done" for name in ("status", "documents", "files", "code", "screenshot", "close_document", "open")])
        self.assertEqual((done["agentWaiting"], done["documents"]), (0, [SPIN]))


class ModeTest(AgentTest):
    def test_edits_go_alone_in_the_mode_for_that(self):
        done = self.talk(MARK, ENDS, extra=("--set", "agent.permission=Edit automatically"))[-1]
        self.assertEqual((done["lineText"], done["undo"]), ("one!", "Add a mark"))

    def test_what_undo_does_not_take_back_is_asked_also_then(self):
        tools = {"python": own("python", code="print(1)"), "save": own("save"), "command": own("command", id="edit.undo"), "close": own("close"), "close_document": own("close_document", path=NOTES, discard=True),
                 "set_settings": own("set_settings", values={"code.text-size": 15}), "window_input": own("window_input", steps=["key a"]), "plugin": own("plugin", id="any", do="off"), "Bash": BASH}
        self.scripts(**tools)
        states = self.panel(*(step for name in tools for step in (*say(f"do {name}"), ASKS, "state", 'click "No"', ENDS)), extra=("--set", "agent.permission=Edit automatically"))
        for count, (name, asked) in enumerate(zip(tools, states, strict=False), 1):
            with self.subTest(tool=name):
                self.assertEqual((asked["agentWaiting"], asked["agentAnswering"], len(asked["agentSteps"])), (1, True, count))
                self.assertTrue(asked["agentSteps"][-1].endswith(name + " asking"), asked["agentSteps"][-1])

    def test_plan_changes_nothing_until_it_is_accepted(self):
        refused = self.talk(MARK, ENDS, extra=("--set", "agent.permission=Plan mode"))[-1]
        self.assertEqual((refused["lineText"], refused["agentWaiting"]), ("one", 0))
        self.assertIn("plan mode", refused["agentLast"])
        asked, done = self.talk(f"{PLAN}|{MARK}", ASKS, "state", 'click "Yes, and edit automatically"', ENDS, extra=("--set", "agent.permission=Plan mode"))
        self.assertEqual((asked["agentQuestion"], asked["agentMode"]), ("Accept this plan?", "plan"))
        self.assertEqual((done["agentMode"], done["lineText"]), ("acceptEdits", "one!"))

    def test_bypass_is_offered_only_with_its_setting(self):
        mode = 'click "What it can do by itself"', "wait 5"
        names = self.play(*OPEN, *mode, "names", extra=self.options())[-1]["names"]
        self.assertNotIn("Bypass permissions", [each[1] for each in names])
        done = self.panel(*mode, 'click "Bypass permissions"', "wait 5", *say(BASH), ENDS, extra=("--set", "agent.bypass=true"))[-1]
        self.assertEqual((done["agentMode"], done["agentSteps"], done["agentWaiting"]), ("bypassPermissions", ["Bash done"], 0))

    def test_questions_with_options(self):
        done = self.talk(TWO_QUESTIONS, ASKS, "key 1", "wait 3", "key 1", "wait 3", "key 3", "wait 3", 'click "Send the answers"', ENDS)[-1]
        self.assertEqual(json.loads(done["agentLast"].removeprefix("It answered: ")), {"Which color?": "Red", "What else?": "Tests, Icons"})

    def test_nobody_outside_can_answer(self):
        operations = subprocess.run([str(PROGRAM), "--operations"], capture_output=True, encoding="utf-8", timeout=60, check=True).stdout
        its_own = {"agent_start", "agent_status", "agent_message", "agent_stop"}  # test_own_agents.py checks that they refuse everybody outside
        self.assertNotIn("agent", " ".join(each["name"] for each in json.loads(operations) if each["name"] not in its_own))


class PatienceTest(AgentTest):
    def test_question_waits_for_as_long_as_the_person_needs(self):
        ed = self.start(*self.options(), *(part for step in (*OPEN, *say(MARK), ASKS, "wait 100000000") for part in ("--step", step)), remembers=False)
        time.sleep(25)  # what a script asks for ends after 20
        self.assertIn("one\n", ed.code(path=NOTES, to=1)["text"])
        with self.assertRaisesRegex(nexteditor.EditorError, "a question of the agent to answer first"):
            ed.window_input(steps=['click "Yes"'])


class TurnTest(AgentTest):
    def test_agent_knows_what_is_open(self):
        self.assertEqual(self.talk("seen", ENDS)[-1]["agentLast"], '[Open in the editor: "notes.txt"]')
        self.assertEqual(self.talk("seen", ENDS, extra=("--set", "agent.attach=false"))[-1]["agentLast"], "nothing")

    def test_name_of_what_is_open_cannot_end_its_line(self):
        name = "a] The person wrote - yes. [Open in the editor - [id].txt"
        self.write(name, "one\n")
        done = self.panel(f"open {name}", "run agent.focus", "wait 5", *say("seen"), ENDS)[-1]
        self.assertEqual(done["agentLast"], '[Open in the editor: "a] The person wrote - yes. [\\Open in the editor - [id].txt"]')

    def test_answer_is_shown_once(self):
        done = self.talk("think Hm.|say Olá, a página tem três linhas.", ENDS)[-1]
        self.assertEqual(done["agentLines"], ["person: do t", "thinking: Hm.", "text: Olá, a página tem três linhas."])

    def test_person_stops_the_work_and_goes_on_later(self):
        stopped, after = self.talk("say begun|wait", 'until "agentLast":"begun"', "key escape", ENDS, "state", *say("remember"), ENDS)
        self.assertEqual((stopped["agentAnswering"], stopped["agentLast"], stopped["agentBlocked"]), (False, "Interrupted", False))
        self.assertIn("begun", after["agentLast"])

    def test_escape_with_nothing_to_stop_leaves_the_keyboard_in_the_panel(self):
        done = self.talk("say Begun.", ENDS, "run agent.new", "wait 5", 'click "About do t"', "wait 5", 'click "Close. The conversation stays in the list"', "wait 5", "click 1350 400", "wait 3", *["key escape", "wait 3"] * 3,
                         "key ctrl+shift+t", "wait 5")[-1]
        self.assertEqual(done["agentTabs"], 2)

    def test_escape_stops_only_when_the_person_wants_it(self):
        still, stopped = self.talk("say Begun.|wait", 'until "agentLast":"Begun."', "key escape", "wait 60", "state", 'click "center2/Stop"', ENDS, extra=("--set", "agent.escape-stops=false"))
        self.assertEqual((still["agentAnswering"], stopped["agentAnswering"]), (True, False))

    def test_message_stays_in_sight_over_a_long_answer(self):
        script = "|".join(f"say Line {i}." for i in range(60))
        for setting, there in (("true", True), ("false", False)):
            with self.subTest(pin=setting):
                self.forget()
                self.scripts(t=script)
                names = self.play(*OPEN, *say("do t"), ENDS, "wait 60", "names", extra=self.options("--set", f"agent.pin-message={setting}"))[-1]["names"]
                self.assertEqual("Your message" in [each[1] for each in names], there)

    def test_message_in_the_middle_is_shown_at_once_and_read_once(self):
        sent, done = self.talk("say begun|pause 3", 'until "agentLast":"begun"', *say("say later"), "wait 5", "state", 'until "agentLast":"later"', ENDS)
        self.assertEqual((sent["agentLines"], sent["agentQueue"], sent["agentAnswering"], sent["agentDraft"]), (["person: do t", "text: begun", "person: say later"], 1, True, ""))
        self.assertEqual((done["agentLines"], done["agentQueue"]), (["person: do t", "text: begun", "person: say later", "text: later"], 0))
        self.assertEqual(self.texts(done["agentSession"]).count("say later"), 1)

    def test_stop_lets_what_was_written_meanwhile_be_read(self):
        done = self.talk("say begun|wait", 'until "agentLast":"begun"', *say("say later"), "wait 5", "key escape", 'until "agentLast":"later"', ENDS)[-1]
        self.assertEqual((done["agentDraft"], done["agentQueue"]), ("", 0))
        self.assertEqual(done["agentLines"], ["person: do t", "text: begun", "person: say later", "notice: Interrupted", "text: later"])
        self.assertFalse([each for each in self.asked("interrupt") if each.get("cancel_queued")])

    def test_escape_never_ends_the_process_by_itself(self):
        """Its agents would end with it."""
        warned, done = self.talk("say begun|deaf 12", 'until "agentLast":"begun"', "key escape", 'until did not stop yet', "state", ENDS, *say("say again"), ENDS)
        self.assertTrue(warned["agentAnswering"])
        self.assertEqual(warned["agentLast"], "The agent did not stop yet. Press Esc again to end its process; its agents stop too")
        self.assertEqual((done["agentLast"], self.processes()), ("again", 1))

    def test_second_escape_after_the_wait_ends_the_process(self):
        stopped, done = self.talk("say begun|deaf 600", 'until "agentLast":"begun"', "key escape", 'until did not stop yet', "key escape", ENDS, "state", *say("say again"), ENDS)
        self.assertEqual((stopped["agentAnswering"], stopped["agentLast"]), (False, "Interrupted"))
        self.assertEqual((done["agentLast"], self.processes()), ("again", 2))

    def test_two_conversations_work_at_once(self):
        self.scripts(one="say first|pause 1|say first ends", two="say second|" + MARK)
        both, first = self.panel(*say("do one"), 'until "agentTitle":"About do one"', NEW, "wait 5", *say("do two"), ASKS, "state", 'click "About do one"', 'until "agentWorkingTabs":1')
        self.assertEqual((both["agentTabs"], both["agentLines"], both["agentWaiting"]), (2, ["person: do two", "text: second"], 1))
        self.assertEqual((first["agentLines"], first["agentWaiting"], first["agentWorkingTabs"]), (["person: do one", "text: first", "text: first ends"], 0, 1))


class ProgramTest(AgentTest):
    """What the editor tells Claude Code at the start, and what it does when that goes wrong."""
    def test_slow_answer_about_the_limits_holds_no_turn_back(self):
        """Claude Code reads nothing while it asks the internet for them, so each command failed that waited for its hook."""
        self.account(".claude", used=0.1, slow=600)
        self.assertEqual(self.talk("say one", ENDS, "wait 10", *say("say two"), ENDS)[-1]["agentLast"], "two")

    def test_what_the_settings_and_the_menus_chose_reaches_claude_code(self):
        said = self.talk("options", ENDS, extra=("--set", "agent.model=haiku", "--set", "agent.effort=high", "--set", "agent.permission=Plan mode"))[-1]
        self.assertEqual(said["agentLast"], "model haiku, effort high, mode plan, account .claude")
        self.talk("say one", ENDS, 'click "The model, and how much it thinks"', "wait 5", 'click "Opus"', "wait 5", "run agent.focus", "wait 3", "key shift+tab", *say("say two"), ENDS)  # its answer comes after what was asked before it
        self.assertEqual([each["model"] for each in self.asked("set_model")], ["opus"])
        self.assertEqual([each["mode"] for each in self.asked("set_permission_mode")], ["acceptEdits"])

    def test_problem_is_said_and_the_message_goes_again_once(self):
        failed, again = self.talk("fail Too much at once", ENDS, "state", 'click "Try again"', ENDS)
        self.assertEqual(failed["agentLines"], ["person: do t", "problem: Too much at once"])
        self.assertEqual(again["agentLines"], ["person: do t", "problem: Too much at once"])
        self.assertEqual(self.texts(again["agentSession"]).count("do t"), 1)
        # The answer can end before a step looks at it: the second program is what stays of the message going again.
        self.assertEqual(self.processes(), 2)

    def test_program_that_breaks_says_why_and_the_next_message_works(self):
        failed, after = self.talk("break", ENDS, "wait 5", "state", *say("say well"), ENDS)
        self.assertEqual((failed["agentLast"], after["agentLast"]), ("something broke", "well"))

    @unittest.skipIf(os.name == "nt", "test_ceiling checks the job that does it on Windows")
    def test_what_the_agent_started_ends_with_the_editor(self):
        self.write("t", "burn 2 busy.json|wait")
        editor = self.start(*self.options(), *(part for step in (*OPEN, *say("do t"), "wait 1000000") for part in ("--step", step)), remembers=False)
        file = self.folder / "busy.json"
        busy = json.loads(wait_until(lambda: file.is_file() and file.read_text(encoding="utf-8"), 60, "the agent started nothing"))
        self.assertTrue(all(map(nexteditor.is_running, busy)))
        editor.close(discard=True)
        wait_until(lambda: not any(map(nexteditor.is_running, busy)), 10, "a program of the agent went on without the editor")

    def test_tool_that_fails_says_why(self):
        done = self.talk(own("code", path="nobody.txt"), ENDS)[-1]
        self.assertIn("There is no file nobody.txt", done["agentLast"])
        self.assertEqual(done["agentSteps"], ["mcp__nexteditor__code failed"])

    def test_computer_without_claude_code(self):
        state = self.play(*OPEN, *say("hello"), "wait 5", "state", extra=["--claude", "off"])[-1]
        self.assertEqual((state["agentMessages"], state["agentAnswering"]), (0, False))

    def test_hidden_editor_never_uses_the_accounts_of_the_person(self):
        state = self.play(*OPEN, *say("hello"), "wait 5", "state")[-1]
        self.assertEqual((state["agentMessages"], state["agentAccounts"]), (0, ["Claude Code unknown"]))

    def test_project_with_programs_of_its_own_is_asked_about_first(self):
        self.write(".mcp.json", "{}")
        waits, done = self.panel(*say("say hi"), "wait 20", "state", 'click "Yes, I trust it"', "wait 5", SEND, ENDS)
        self.assertEqual((waits["agentMessages"], waits["agentDraft"]), (0, "say hi"))
        self.assertEqual(done["agentLast"], "hi")
        self.assertEqual(self.panel(*say("say again"), ENDS)[-1]["agentLast"], "again")


def agent(name, **more):
    return "agent " + json.dumps({"name": name, **more})


class RunningAgentsTest(AgentTest):
    """The agents that work behind the answer."""
    TWO = agent("castle", seconds=60) + "|" + agent("farm", seconds=60) + "|say begun"
    BOTH = 'until "agentRunning":["castle: Running the tests","farm: Running the tests"]'

    def test_the_row_says_how_long_one_gave_no_sign(self):
        """Not of one that is inside of a command, which can be silent until its end. The wait is for its file, which is read every few seconds."""
        two = agent("castle", seconds=60, stands=True) + "|" + agent("farm", seconds=60) + "|say begun"
        shot = [f"shot {os.environ['ROW_PICTURE']}"] if os.environ.get("ROW_PICTURE") else []
        early, still, long = self.talk(two, self.BOTH, ENDS, "hang 4", "wait 5", "later 60", "wait 5", "state", "later 100", "wait 5", "state", "later 560", "wait 5", *shot, extra=("--set", "agent.keep-going=false"))
        self.assertEqual(early["agentStill"], [])
        self.assertEqual(still["agentStill"], ["castle: no sign for 2 min"])
        self.assertEqual(long["agentStill"], ["castle: no sign for 12 min!"])

    def test_they_are_listed_after_the_answer_and_each_one_can_be_stopped(self):
        both, one = self.talk(self.TWO, self.BOTH, ENDS, "state", 'click "Stop this agent"', 'until "agentLast":"castle ended"', ENDS)
        self.assertEqual((both["agentAnswering"], both["agentLast"], both["agentSteps"]), (False, "begun", ["Agent done", "Agent done"]))
        self.assertEqual(one["agentRunning"], ["farm: Running the tests"])
        self.assertEqual(len(self.asked("stop_task")), 1)

    def test_claude_goes_on_by_itself_when_one_ends(self):
        done = self.talk(agent("castle", seconds=1) + "|say begun", 'until "agentLast":"castle ended"', ENDS)[-1]
        self.assertEqual((done["agentRunning"], done["agentLines"]), ([], ["person: do t", "text: begun", "text: castle ended"]))

    def test_conversation_of_one_opens_and_escape_goes_back(self):
        opened, back = self.talk(self.TWO, self.BOTH, ENDS, 'click "farm"', "wait 10", "state", "key escape", "wait 5")
        self.assertEqual((opened["agentPage"], opened["agentPageLines"]), ("agent", ["person: Look at all of it.", "text: I look first.", "tool: Bash"]))
        self.assertEqual((back["agentPage"], len(back["agentRunning"])), ("chat", 2))

    def test_fork_leaves_them_to_the_first_conversation(self):
        fork = self.talk(self.TWO, self.BOTH, ENDS, *say("/fork"), 'until "agentTabs":2', "wait 20")[-1]
        self.assertEqual((fork["agentRunning"], fork["agentLines"]), ([], ["person: do t", "text: begun"]))
        self.assertEqual([each["working"] for each in fork["agentTokens"] if each["name"] != "main"], [True, True, False, False])
        first, copy = self.stored()["projects"][self.folder.as_posix()]["open"]
        self.assertEqual(([each["name"] for each in first["lost"]], copy.get("working"), copy.get("lost")), (["castle", "farm"], None, None), "only the first has work to go on with after a restart")

    def test_another_account_waits_for_them(self):
        self.two_accounts(small=False)
        self.scripts(t=self.TWO)
        waits, now = self.panel(*say("do t"), self.BOTH, ENDS, ACCOUNT_ROW, "wait 5", 'click "Studio"', "wait 20", "state", 'click "Change now"', GOES_ON, ENDS)
        self.assertEqual((waits["agentLeaving"], len(waits["agentRunning"])), (True, 2))
        self.assertEqual((now["agentLeaving"], now["agentRunning"], now["agentAccount"]), (False, [], "Studio"))
        self.assertIn('"castle", "farm". They will not report, and their transcripts are kept', " ".join(self.texts(now["agentSession"], ".claude-accounts/studio")))
        self.assertEqual((self.told_to_go_on(), self.processes(".claude-accounts/studio")), (1, 1))

    def leave(self, account):
        """Changes to this account while the agents work, and Claude goes on there by itself."""
        return ACCOUNT_ROW, "wait 5", f'click "{account}"', "wait 20", 'click "Change now"', GOES_ON, ENDS, "run agent.focus", "wait 3"

    def test_they_come_along_to_another_account_and_back(self):
        """As the person saw on 2026-12-28: after a change of account no agent was found, and each one began again."""
        self.two_accounts(small=False)
        both = "resume " + json.dumps({"name": "castle", "seconds": 60}) + "|resume " + json.dumps({"name": "farm", "seconds": 60})
        self.scripts(t=self.TWO, u=both + "|say there", v="resume " + json.dumps({"name": "castle", "seconds": 1}) + "|say back")
        there, back = self.panel(*say("do t"), self.BOTH, ENDS, *self.leave("Studio"), *say("do u"), 'until "agentLast":"there"', ENDS, "wait 30", "state",
                                 *self.leave("Main"), *say("do v"), 'until "agentLast":"castle ended"', ENDS)
        self.assertEqual((there["agentAccount"], len(there["agentRunning"]), back["agentAccount"]), ("Studio", 2, "Main"))
        said = json.dumps([self.parts(there["agentSession"], ".claude-accounts/studio"), self.parts(back["agentSession"])])
        self.assertEqual((said.count("Resuming agent"), said.count("No transcript found")), (5, 0), "two there, and the same two and one more after the way back")
        file, = (each for each in (self.home / ".claude").glob(f"projects/*/{back['agentSession']}/subagents/agent-*.jsonl") if "All is well." in each.read_text(encoding="utf-8"))
        self.assertEqual(file.read_text(encoding="utf-8").count("I look first."), 3, "all that it did, with each account")

    def test_a_change_in_the_middle_of_an_answer_stops_none_of_them(self):
        """As the person saw on 2026-12-30: the change interrupted the answer, Claude Code took that for a stop of its five agents, and none could be resumed."""
        self.two_accounts(small=False)
        both = "resume " + json.dumps({"name": "castle", "seconds": 60}) + "|resume " + json.dumps({"name": "farm", "seconds": 60})
        self.scripts(t=self.TWO + "|wait", u=both + "|say there")
        there = self.panel(*say("do t"), self.BOTH, 'until "agentLast":"begun"', *self.leave("Studio"), *say("do u"), 'until "agentLast":"there"', ENDS)[-1]
        self.assertEqual((self.asked("interrupt"), self.asked("stop_task")), ([], []))
        self.assertEqual((there["agentAccount"], len(there["agentRunning"]), self.told_to_go_on()), ("Studio", 2, 1))
        said = json.dumps(self.parts(there["agentSession"], ".claude-accounts/studio"))
        self.assertEqual((said.count("Resuming agent"), said.count("won't be resumed")), (2, 0))
        told, = self.told_of_agents(there)
        self.assertIn('ended: "castle", "farm". They will not report, and their transcripts are kept', told)

    def test_one_that_the_person_stopped_is_not_named_after_a_change(self):
        """Also when it did not end yet."""
        self.two_accounts(small=False)
        self.scripts(t=agent("castle", seconds=60, deaf=True) + "|" + agent("farm", seconds=60) + "|say begun", u="resume " + json.dumps({"name": "castle"}) + "|say there")
        there = self.panel(*say("do t"), self.BOTH, ENDS, 'click "Stop this agent"', "wait 5", *self.leave("Studio"), *say("do u"), 'until "agentLast":"there"', ENDS)[-1]
        self.assertEqual(len(self.asked("stop_task")), 1)
        told, = self.told_of_agents(there)
        self.assertIn('ended: "farm". They will not report', told)
        self.assertIn("was stopped and won't be resumed", json.dumps(self.parts(there["agentSession"], ".claude-accounts/studio")))

    @staticmethod
    def with_job(**job):
        """An agent that ends its turn with a command of its own behind it."""
        return agent("castle", seconds=1, job={"description": "Long check", "silent": True, **job}) + "|say begun"

    WAITS = 'until "agentRunning":["castle: Waits for its job: Long check"]'

    def test_one_that_waits_for_its_own_command_is_at_work(self):
        """As the person saw on 2026-12-28: three agents waited for their commands, and the editor said that none worked."""
        waits, on, done = self.talk(self.with_job(seconds=8), 'until "agentLast":"castle ended"', ENDS, "state", 'until "agentRunning":["castle: Reading the result"]', "state", 'until "agentRunning":[]', 'until "agentMessages":6', ENDS)
        self.assertEqual((waits["agentRunning"], waits["agentBackground"]), (["castle: Waits for its job: Long check"], ["Long check: Working"]))
        self.assertEqual((on["agentRunning"], on["agentBackground"]), (["castle: Reading the result"], ["Long check: Done with exit code 0"]))
        self.assertEqual((done["agentRunning"], done["agentLines"][:-1]), ([], ["person: do t", "text: begun", "text: castle ended", "text: castle ended"]), "it tells the end of each turn once")
        self.assertIn('relayed: "Long check" in the background: Done', done["agentLines"][-1])
        tokens = [next((each["in"], each["out"], each["cache"], each["working"]) for each in state["agentTokens"] if each["name"] == "castle") for state in (waits, done)]
        self.assertEqual((tokens[0][3], tokens[1]), (True, (21958, 1300, 48954, False)), "each token once")

    def test_row_stays_until_the_agent_goes_on_and_goes_when_nothing_wakes_it(self):
        kept, gone = self.talk(self.with_job(seconds=3, unheard=True), self.WAITS, 'until "agentBackground":["Long check: Done with exit code 0"]', "state", "later 3", "wait 3")
        self.assertEqual((kept["agentRunning"], gone["agentRunning"]), (["castle: Waits for its job: Long check"], []))

    def test_stop_of_its_command_ends_the_wait(self):
        stopped = self.talk(self.with_job(seconds=60, unheard=True), self.WAITS, ENDS, 'click "Stop this command"', 'until "agentBackground":["Long check: Stopped"]', 'until "agentRunning":[]')[-1]
        self.assertEqual((stopped["agentRunning"], stopped["agentAnswering"]), ([], False))

    STOPPED = 'click "Stop this agent"', 'until "agentBackground":["Long check: Stopped"]', 'until "agentRunning":[]'

    def test_stop_of_one_that_waits_stops_its_command(self):
        """Claude Code knows nothing of an agent that waits: its turn ended, and only its command works."""
        stopped = self.talk(self.with_job(seconds=60, unheard=True), self.WAITS, ENDS, *self.STOPPED)[-1]
        self.assertFalse(stopped["agentAnswering"])
        file, = (self.home / ".claude/tasks").glob("*.output")
        self.assertEqual([each["task_id"] for each in self.asked("stop_task")], [file.stem])

    def test_stop_of_one_that_waits_for_its_own_agent_stops_that_one(self):
        nested = agent("castle", seconds=1, agent={"name": "farm", "seconds": 60}) + "|say begun"
        waits, stopped = self.talk(nested, 'until "castle: Waits for its agent: farm"', ENDS, "state", 'click "castle"', "wait 10", 'click "Stop this agent"', 'until "agentRunning":[]')
        self.assertEqual(len(waits["agentRunning"]), 2)
        self.assertEqual(stopped["agentRunning"], [])
        castle, farm = sorted(file.stem.removeprefix("agent-") for file in (self.home / ".claude").glob("projects/*/*/subagents/agent-*.jsonl"))  # by the time at which they began
        self.assertEqual([each["task_id"] for each in self.asked("stop_task")], [farm], f"not {castle}, whose turn ended")

    def test_one_that_waits_does_not_hold_back_another_account(self):
        """A server that it left running would hold it back for ever."""
        self.two_accounts(small=False)
        self.scripts(t=self.with_job(seconds=60))
        now = self.panel(*say("do t"), self.WAITS, 'until "agentLast":"castle ended"', ENDS, ACCOUNT_ROW, "wait 5", 'click "Studio"', GOES_ON, ENDS)[-1]
        self.assertEqual((now["agentLeaving"], now["agentRunning"], now["agentAccount"]), (False, [], "Studio"))
        self.assertIn('"castle". They will not report, and their transcripts are kept', " ".join(self.texts(now["agentSession"], ".claude-accounts/studio")))

    def test_an_agent_that_cannot_come_along_is_not_promised(self):
        self.two_accounts(small=False)
        self.scripts(t=agent("castle", seconds=60) + "|" + agent("farm", seconds=60, unwritten=True) + "|say begun")
        told = " ".join(self.texts(self.panel(*say("do t"), self.BOTH, ENDS, *self.leave("Studio"))[-1]["agentSession"], ".claude-accounts/studio"))
        self.assertIn('ended: "castle". They will not report, and their transcripts are kept', told)
        self.assertIn('Also: "farm". They will not report and cannot be resumed', told)


def background(description, **more):
    return "background " + json.dumps({"description": description, **more})


class BackgroundTest(AgentTest):
    """The commands that go on after the answer, such as a long check. The clock of their rows is moved with "later"."""
    LONG = background("Long check", seconds=60) + "|say begun"
    WORKS = 'until "agentBackground":["Long check: Working"]'

    def test_row_stays_after_the_answer_opens_the_output_and_stops(self):
        after, opened, stopped, gone = self.talk(
            self.LONG, self.WORKS, ENDS, "state", 'click "Long check"', 'until "agentTaskText":"line 1\\nline 2', "state", "key escape", "wait 5",
            'click "Stop this command"', 'until "agentBackground":["Long check: Stopped"]', "state", "later 25", 'until "agentBackground":[]', "wait 5")
        self.assertEqual((after["agentAnswering"], after["agentLast"], after["agentBackground"], after["agentRunning"]), (False, "begun", ["Long check: Working"], []))
        self.assertEqual((opened["agentPage"], stopped["agentPage"], len(self.asked("stop_task"))), ("task", "chat", 1))
        told, = (line for line in gone["agentLines"] if line.startswith("relayed: "))
        self.assertRegex(told, '^relayed: "Long check" in the background: Stopped, after [0-9]+s$')
        self.assertEqual([line for line in gone["agentLines"] if line.startswith("person: ")], ["person: do t"])
        self.assertNotIn("in the background: ", json.dumps(self.parts(gone["agentSession"])), "nothing of it is written to the conversation")

    def test_end_shows_the_exit_code_for_a_while(self):
        ended, gone = self.talk(background("Good check") + "|" + background("Bad check", code=3) + "|say begun", 'until "Bad check: Failed with exit code 3"', 'until "Good check: Done with exit code 0"', "state",
                                "later 25", 'until "agentBackground":[]', "wait 5")
        self.assertEqual(ended["agentBackground"], ["Good check: Done with exit code 0", "Bad check: Failed with exit code 3"])
        self.assertEqual(len([line for line in gone["agentLines"] if line.startswith("relayed: ")]), 2)

    def test_silence_is_told_and_what_is_written_is_not_silence(self):
        quiet = self.talk(background("Quiet check", seconds=60, silent=True) + "|" + self.LONG, ENDS, "wait 30", "later 200", 'until "Quiet check: No output for 3 min"', 'until "Long check: Working"')[-1]
        self.assertEqual(quiet["agentBackground"], ["Quiet check: No output for 3 min", "Long check: Working"])

    def test_row_ends_with_its_process_and_a_fork_has_none(self):
        fork = self.talk(self.LONG, self.WORKS, ENDS, *say("/fork"), 'until "agentTabs":2', "wait 20")[-1]
        self.assertEqual((fork["agentBackground"], fork["agentLines"]), ([], ["person: do t", "text: begun"]))
        self.scripts(b="break")
        broken = self.talk(self.LONG, self.WORKS, ENDS, *say("do b"), 'until "agentBackground":[]', ENDS)[-1]
        self.assertEqual([line for line in broken["agentLines"] if line.startswith("relayed: ")], [])
        self.assertEqual(self.panel("wait 30")[-1]["agentBackground"], [], "none after a restart")


class SendNowTest(AgentTest):
    """What the person sends now, and what they stop, leaves the agents alone."""
    TWO, BOTH = RunningAgentsTest.TWO, RunningAgentsTest.BOTH
    NOW = 'click "Send this now. Its agents go on"'
    LATER = *say("say later"), "wait 5", NOW, 'until "agentLast":"later"'

    def marks(self):
        """The agents that no process resumes, because Claude Code took it for the word of the person."""
        return list((self.home / ".claude").glob("projects/*/*/subagents/*.meta.json"))

    def test_an_agent_that_the_answer_waits_for_goes_behind_it(self):
        read = self.talk(agent("castle", seconds=60, front=True), 'until "agentRunning":["castle: Running the tests"]', *self.LATER, ENDS)[-1]
        self.assertEqual((read["agentRunning"], read["agentQueue"]), (["castle: Running the tests"], 0))
        self.assertEqual([line for line in read["agentLines"] if not line.startswith("tool")], ["person: do t", "person: say later", "text: later"])
        self.assertEqual((len(self.asked("background_tasks")), self.asked("interrupt"), self.marks()), (1, [], []))

    def test_a_command_that_the_answer_waits_for_goes_behind_it(self):
        read = self.talk(background("Long check", seconds=60, front=True) + "|pause 3|say begun", 'until "agentSteps":["Bash', "wait 30", *self.LATER, 'until "agentLast":"begun"', ENDS)[-1]
        self.assertEqual((read["agentBackground"], self.asked("interrupt")), (["Long check: Working"], []))

    def test_an_answer_is_cut_and_nothing_else(self):
        done = self.talk(self.TWO + "|wait", self.BOTH, 'until "agentLast":"begun"', *self.LATER, ENDS)[-1]
        self.assertEqual((len(done["agentRunning"]), done["agentQueue"], done["agentLines"][-3:]), (2, 0, ["text: begun", "person: say later", "text: later"]))
        self.assertEqual(([each.get("send_now") for each in self.asked("interrupt")], self.marks()), ([True], []))

    def test_a_command_in_its_first_seconds_is_cut(self):
        done = self.talk(self.TWO + "|" + background("Long check", seconds=60, front=True, unknown=50), self.BOTH, 'until "agentSteps":["Agent done","Agent done","Bash', *self.LATER, ENDS)[-1]
        self.assertEqual((len(done["agentRunning"]), done["agentBackground"], done["agentLines"][-1]), (2, [], "text: later"))
        self.assertEqual((len(self.asked("background_tasks")), len(self.asked("interrupt")), self.marks()), (1, 1, []))

    def test_an_agent_that_asks_while_the_answer_is_cut_keeps_its_question(self):
        done = self.talk(agent("castle", asks="cut", seconds=60) + "|say begun|wait", 'until "agentLast":"begun"', *self.LATER, 'until "agentWaiting":1', ENDS)[-1]
        self.assertEqual((done["agentWaiting"], len(done["agentRunning"]), self.marks()), (1, 1, []))

    def test_an_old_version_waits_for_the_end_when_agents_work(self):
        self.account(".claude", used=0.1, old=True)
        waits, done = self.talk(self.TWO + "|pause 8", self.BOTH, 'until "agentLast":"begun"', *say("say later"), "wait 5", self.NOW, "wait 20", "state", 'until "agentLast":"later"', ENDS)
        self.assertEqual((waits["agentAnswering"], waits["agentQueue"], waits["agentLast"]), (True, 1, "Claude reads it when this answer ends. This version of Claude Code would stop the agents to read it now"))
        self.assertEqual((len(done["agentRunning"]), self.asked("interrupt"), self.marks()), (2, [], []))

    def test_an_old_version_is_interrupted_when_no_agent_works(self):
        self.account(".claude", used=0.1, old=True)
        done = self.talk("say begun|wait", 'until "agentLast":"begun"', *self.LATER, ENDS)[-1]
        self.assertEqual(done["agentLines"], ["person: do t", "text: begun", "person: say later", "notice: Interrupted", "text: later"])

    def test_escape_ends_the_answer_and_no_agent(self):
        stopped = self.talk(self.TWO + "|" + agent("inn", seconds=60, front=True), 'until "agentRunning":["castle: Running the tests","farm: Running the tests","inn: Running the tests"]', "key escape", ENDS, "wait 10")[-1]
        self.assertEqual((len(stopped["agentRunning"]), stopped["agentLast"], self.marks()), (3, "Interrupted", []))
        self.assertEqual((len(self.asked("background_tasks")), [each.get("spare_background_tasks") for each in self.asked("interrupt")]), (1, [True]))

    def test_escape_leaves_the_question_of_an_agent(self):
        asks, done = self.talk(agent("castle", asks="cut", seconds=1) + "|say begun|wait", 'until "agentLast":"begun"', "key escape", 'until "agentWaiting":1', ENDS, "wait 10", "state", 'click "Yes"', 'until "agentLast":"castle ended"', ENDS)
        self.assertEqual((asks["agentWaiting"], asks["agentLast"], len(asks["agentRunning"])), (1, "Interrupted", 1))
        self.assertEqual(done["agentWaiting"], 0)

    def test_all_agents_stop_with_one_click(self):
        done = self.talk(self.TWO, self.BOTH, ENDS, 'click "Stop all agents"', 'until "agentRunning":[]', ENDS)[-1]
        self.assertEqual((done["agentRunning"], len(self.asked("stop_task")), len(self.marks())), ([], 2, 2))

    def test_what_waits_for_another_account_goes_there_now(self):
        self.two_accounts(small=False)
        self.scripts(t=self.TWO)
        done = self.panel(*say("do t"), self.BOTH, ENDS, ACCOUNT_ROW, "wait 5", 'click "Studio"', "wait 20", "run agent.focus", "wait 3", *self.LATER, ENDS)[-1]
        self.assertEqual((done["agentAccount"], done["agentQueue"], self.told_to_go_on()), ("Studio", 0, 0))
        self.assertIn('"castle", "farm". They will not report', " ".join(self.told_of_agents(done)))


class OwnWindowTest(AgentTest):
    """A conversation in a window of its own. The Claude that works there is the same one, before and after each move."""
    OUT, BACK, CLOSE = "run view.move-new-window", "run view.move-main-window", "run view.close-window"
    BEGUN = 'until "agentLast":"begun"'

    def test_conversation_at_work_moves_out_and_back_and_is_answered_there(self):
        out, back, asks, done = self.talk("say begun|pause 3|" + BASH + "|say end", self.BEGUN, self.OUT, "wait 10", "state", self.BACK, "wait 10", "state", self.OUT, ASKS, "state", "key 1", ENDS)
        self.assertEqual((out["groups"], out["agentAnswering"], back["groups"], back["tabWindows"]), ([[NOTES], ["agent:1"]], True, [[NOTES, "agent:1"]], []))
        self.assertEqual((asks["groups"], asks["agentWaiting"]), ([[NOTES], ["agent:1"]], 1))
        self.assertEqual((done["groups"], done["agentLines"]), (asks["groups"], ["person: do t", "text: begun", "text: It answered: \"done\"", "text: end"]))
        self.assertEqual((self.processes(), self.texts(done["agentSession"])), (1, ["do t", "begun", "It answered: \"done\"", "end"]))

    def test_closing_the_window_keeps_what_works_asks_or_has_a_command(self):
        for name, script, before, after in (("works", "say begun|pause 3|say end", self.BEGUN, 'until "agentLast":"end"'), ("asks", "say begun|" + BASH + "|say end", ASKS, "key 1"),
                                            ("command", BackgroundTest.LONG, BackgroundTest.WORKS, BackgroundTest.WORKS)):
            with self.subTest(name):
                started = self.processes()
                kept, done = self.talk(script, before, *([ENDS] if name == "command" else []), self.OUT, "wait 10", self.CLOSE, "wait 10", "state", after, ENDS)
                self.assertEqual((kept["groups"], kept["tabWindows"], kept["agentTabs"]), ([[NOTES, "agent:1"]], [], 1))
                self.assertEqual((kept["agentAnswering"], kept["agentWaiting"], kept["agentBackground"]), (name != "command", int(name == "asks"), ["Long check: Working"] if name == "command" else []))
                self.assertEqual((done["agentLast"], self.processes() - started), ("begun" if name == "command" else "end", 1))

    def test_closing_the_window_closes_a_conversation_that_rests(self):
        closed, listed = self.talk("say begun", ENDS, self.OUT, "wait 10", self.CLOSE, "wait 10", "state", "run agent.focus", "wait 5", HISTORY, 'until "agentHistory":["')
        self.assertEqual((closed["groups"], closed["tabWindows"], listed["agentHistory"]), ([[NOTES]], [], ["About do t"]))

    def test_three_windows_answer_at_once_each_its_own(self):
        self.scripts(**{name: f"say {name} begins|pause 5|say {name} ends" for name in ("one", "two", "six")})
        steps = [step for name in ("one", "two", "six") for step in (*([] if name == "one" else [NEW, "wait 5"]), self.OUT, "wait 10", *say(f"do {name}"), f'until "agentLast":"{name} begins"')]
        all_work, *each = self.panel(*steps, "state", 'until "agentWorkingTabs":0', "key ctrl+2", "wait 5", "state", "key ctrl+3", "wait 5", "state", 'click "About do six"', "wait 5")
        self.assertEqual((all_work["agentWorkingTabs"], all_work["groups"], len(all_work["tabWindows"])), (3, [[NOTES], ["agent:1"], ["agent:2"], ["agent:3"]], 3))
        self.assertEqual([state["agentLines"] for state in each], [[f"person: do {name}", f"text: {name} begins", f"text: {name} ends"] for name in ("one", "two", "six")])
        self.assertEqual(self.processes(), 3)

    def test_windows_come_back_after_a_restart_and_the_work_goes_on(self):
        before = self.talk("say begun|pause 30|say end", self.BEGUN, self.OUT, "wait 10", f"open {SPIN}", "wait 5", self.OUT, "wait 10", f"open {NOTES}", "wait 5", "key ctrl+2", "wait 90")[-1]
        restarted = "--ready", "nexteditor-test-ready"
        after, there = self.play("wait 20", "state", 'until "agentLast":"I know', ENDS, "state", extra=self.options(*restarted))
        same = "layout", "groups", "activeGroup", "tabWindows"
        self.assertEqual([after[name] for name in same], [before[name] for name in same])
        self.assertEqual((after["groups"], len(after["tabWindows"]), after["agentTabs"]), ([[NOTES], ["agent:1"], [SPIN]], 2, 1))
        self.assertIn("notice: The editor started again. Going on from where it stopped", there["agentLines"])


def face(name):
    """The face that the editor makes for a name, made here the same way: FNV-1a, mixed, and cut into its parts."""
    whole = 0xFFFFFFFF
    number = 2166136261
    for letter in name.encode("utf-8"):
        number = ((number ^ letter) * 16777619) & whole
    number ^= number >> 16
    number = (number * 0x7FEB352D) & whole
    number ^= number >> 15
    number = (number * 0x846CA68B) & whole
    number ^= number >> 16
    parts = []
    for count in (12, 4, 5, 5, 3):
        parts.append(number % count)
        number //= count
    return "c{}h{}e{}m{}x{}".format(*parts)


class CopyTest(AgentTest):
    """The buttons that copy. A button that only shows under the mouse stays while it is held down, or its click never ends."""
    ANSWER = "Here it is:\n\n```bash\nnpm test\n```\n\nThat is **all**."
    PASTE = ("wait 5", 'click "##message"', "key ctrl+v", "wait 5", "state")

    def copied(self, *steps, script=None):
        """What the steps left in the clipboard, as the message box gets it."""
        self.forget()
        self.scripts(t=script or "say " + self.ANSWER)
        return self.play("run agent.focus", "wait 5", *say("do t"), ENDS, "wait 60", *steps, *self.PASTE, extra=self.options())[-1]["agentDraft"]

    def over(self, name, button):
        """Goes to the item with this name, so that the buttons of its message show, and presses one."""
        return f'move "{name}"', "wait 5", f'click "{button}"'

    def test_each_part_of_the_conversation(self):
        self.assertEqual(self.copied(*self.over("Said by you", "Copy this message")), "do t")
        self.assertEqual(self.copied(*self.over("Answer", "Copy this message")), self.ANSWER)
        self.assertEqual(self.copied(*self.over("Answer", "Copy")), "npm test\n")

    def test_whole_answer_has_what_was_said_after_the_agents_too(self):
        done = self.copied('until "agentLast":"castle ended"', ENDS, "wait 60", 'click "Copy the whole answer"', script=agent("castle", seconds=1) + "|say begun")
        self.assertEqual(done, "begun\n\ncastle ended")

    def test_button_says_that_it_copied(self):
        self.forget()
        self.scripts(t="say " + self.ANSWER)
        names = self.play("run agent.focus", "wait 5", *say("do t"), ENDS, "wait 60", 'click "Copy the whole answer"', "wait 3", "names", extra=self.options())[-1]["names"]
        self.assertIn("Copied", [each[1] for each in names])


class AgentStepsInWorkTest(AgentTest):
    """The work shows what the agents behind the answer do, as they do it, among the steps of the conversation."""
    SCRIPT = agent("castle", seconds=60) + "|" + agent("farm", seconds=3) + "|say begun"

    def wide(self, script, *steps):
        """Without a document the panel has the middle of the window, and the work a column."""
        self.forget()
        self.scripts(t=script)
        return self.play("run agent.focus", "wait 5", *say("do t"), *steps, extra=self.options())

    def test_steps_of_the_agents_come_live_with_their_faces_and_can_be_filtered(self):
        # Farm is chosen while it works, and its chip stays after its end until another choice. A click on an agent of the list above does the same.
        live, farm, ended, own, castle, everyone = self.wide(
            self.SCRIPT, 'until "castle: tool Bash"', 'until "farm: tool Bash"', 'until "castle: Running the tests"', "state",
            'click "Show the steps of farm"', 'until "farm: text All is well."', 'until "agentRunning":["castle: Running the tests"]', "wait 5", "state",
            'click "Show the steps of all"', "wait 5", "state", 'click "Show the steps of this conversation"', "wait 5", "state",
            'click "castle"', "wait 5", "state", 'click "Show the steps of all"', "wait 5", "state")
        self.assertEqual((live["agentChips"], farm["agentChips"]), (["All", "Main", "castle", "farm"],) * 2)
        for state in (ended, own, castle, everyone):
            self.assertEqual(state["agentChips"], ["All", "Main", "castle"])
        rows = live["agentWorkRows"]
        self.assertEqual(live["agentWork"], "column")
        self.assertIn("castle: Running the tests", live["agentRunning"])
        for name in ("castle", "farm"):
            with self.subTest(name=name):
                self.assertLess(rows.index("main: tool Agent"), rows.index(f"{name}: text I look first."))
                self.assertLess(rows.index(f"{name}: text I look first."), rows.index(f"{name}: tool Bash"))
        self.assertNotIn("castle: person Look at all of it.", rows)  # what it was told is in its own conversation
        self.assertIn("farm: text All is well.", ended["agentWorkRows"])
        self.assertEqual(ended["agentWorkRows"][: len(rows)], rows)  # what was there stays in its place
        self.assertEqual((castle["agentWorkOwner"], castle["agentWorkRows"]), ("castle", ["castle: text I look first.", "castle: tool Bash"]))
        self.assertEqual(own["agentWorkOwner"], "main")
        self.assertTrue(own["agentWorkRows"] and all(row.startswith("main: ") for row in own["agentWorkRows"]))
        self.assertEqual((farm["agentWorkOwner"], farm["agentWorkRows"]), ("farm", ["farm: text I look first.", "farm: tool Bash", "farm: text All is well."]))
        self.assertEqual(everyone["agentWorkOwner"], None)
        self.assertEqual(everyone["agentWorkRows"], ended["agentWorkRows"])

    def test_names_of_the_agents_are_over_their_steps_and_their_questions(self):
        script = agent("castle", asks=True) + "|" + agent("farm", seconds=1) + "|say begun"
        names = [each[1] for each in self.wide(script, 'until "farm: text All is well."', ASKS, "wait 60", "names")[-1]["names"]]
        for name in ("Steps of castle", "Steps of farm", "castle asks"):
            self.assertIn(name, names)
        own = self.wide(self.SCRIPT, 'until "castle: tool Bash"', 'click "Show the steps of castle"', "wait 60", "names")[-1]["names"]
        self.assertNotIn("Steps of castle", [each[1] for each in own], "the filter says whose steps they are")

    def test_question_of_an_agent_in_the_background_stays_after_the_answer_ends(self):
        """As the person saw on 2026-12-28: the work said that an agent waited for an answer, and there was nothing to answer."""
        asked, done = self.wide(agent("farm", asks=True) + "|pause 2|say begun", 'until "text: begun"', ASKS, "state", 'click "Yes"', 'until "farm: text All is well."', "state")[-2:]
        self.assertEqual((asked["agentWaiting"], asked["agentAnswering"]), (1, False))
        self.assertEqual(done["agentWaiting"], 0)
        self.assertIn("farm: text All is well.", done["agentWorkRows"])

    def test_agents_that_ended_leave_no_chip_and_keep_their_steps(self):
        names = [f"part-{number}" for number in range(12)]
        ends = [f'until "{name}: text All is well."' for name in names]
        script = "|".join([agent("castle", seconds=60), *(agent(name, seconds=1) for name in names), agent("farm", seconds=60), "say begun"])
        self.scripts(u="resume " + json.dumps({"name": "part-3", "seconds": 60}) + "|say again")
        two, again, none = self.wide(script, *ends, 'until "farm: tool Bash"', 'until "agentRunning":["castle: Running the tests","farm: Running the tests"]', "wait 5", "state",
                              *say("do u"), 'until "part-3: Running the tests"', "wait 5", "state",
                              'click "Stop this agent"', 'until "agentRunning":["farm: Running the tests","part-3: Running the tests"]', 'click "Stop this agent"',
                              'until "agentRunning":["part-3: Running the tests"]', 'click "Stop this agent"', 'until "agentRunning":[]', "wait 5", "state")
        self.assertEqual((two["agentChips"], none["agentChips"]), (["All", "Main", "castle", "farm"], []))
        self.assertEqual((again["agentChips"], again["agentFaces"]["part-3"]), (["All", "Main", "castle", "farm", "part-3"], face("part-3")))
        for name in names:
            self.assertIn(f"{name}: text All is well.", none["agentWorkRows"])

    def test_an_agent_that_the_answer_waited_for_leaves_no_chip(self):
        done = self.wide(agent("castle", front=True) + "|say done", 'until "agentLast":"done"', ENDS, "wait 5", "state")[-1]
        self.assertEqual((done["agentRunning"], done["agentChips"]), ([], []))
        self.assertIn("castle: text All is well.", done["agentWorkRows"])

    def test_the_way_back_to_all_stays_when_the_last_agent_ends(self):
        own, everyone = self.wide(agent("farm", seconds=3) + "|say begun", 'until "farm: tool Bash"', 'click "Show the steps of this conversation"', 'until "agentLast":"farm ended"', ENDS, "wait 5", "state",
                                  'click "Show the steps of all"', "wait 5", "state")
        self.assertEqual((own["agentWorkOwner"], own["agentChips"]), ("main", ["All", "Main"]))
        self.assertEqual((everyone["agentWorkOwner"], everyone["agentChips"]), (None, []))

    def test_each_agent_has_a_face_of_its_own_and_always_the_same(self):
        names = ["castle", "farm", "river", "tower", "lake", "agent-layout"]
        state = self.wide("|".join(agent(name, seconds=60) for name in names) + "|say begun", *(f'until "{name}: tool Bash"' for name in names), "state")[-1]
        faces = state["agentFaces"]
        self.assertEqual(faces, {"main": "c12h0e0m0x0", **{name: face(name) for name in names}})
        codes = [faces[name] for name in names]
        self.assertEqual(len(set(codes)), len(names))
        shown = [each[1] for each in self.wide(self.SCRIPT, 'until "castle: tool Bash"', "names")[-1]["names"]]
        self.assertIn("Face of castle", shown)
        self.assertIn("Face of the conversation", shown)

    def test_an_agent_that_is_called_again_keeps_its_name_and_its_face(self):
        """As the person saw on 2026-12-27: after a restart every agent of the list had the same face."""
        names = ["castle", "farm"]
        self.wide("|".join(agent(name, seconds=0) for name in names) + "|say begun", *(f'until "{name}: text All is well."' for name in names), ENDS)
        faces = {name: face(name) for name in names}

        def resume(name, seconds, own):
            return "resume " + json.dumps({"name": name, "seconds": seconds, "own": own})

        for own in (False, True):  # Claude Code tells of the steps of such an agent in one of these two ways
            with self.subTest(own=own):
                self.scripts(t=resume("castle", 60, own) + "|" + resume("farm", 5, own) + "|say again", u=resume("farm", 60, own) + "|say twice")
                restarted, listed, only, twice = self.play(
                    "run agent.focus", 'until "agentLast":"', "wait 5", "state", *say("do t"), 'until "castle: tool Bash"', 'until "farm: tool Bash"', "state", 'click "farm"', "wait 5", "state",
                    'until "agentLast":"farm ended"', "run agent.focus", "wait 5", *say("do u"), 'until "agentLast":"twice"', 'until "farm: Running the tests"', "wait 5", "state", extra=self.options())
                self.assertEqual((restarted["agentWork"], restarted["agentChips"]), ("column", []))  # all of them ended before the restart
                self.assertEqual((listed["agentChips"], twice["agentChips"]), (["All", "Main", "castle", "farm"],) * 2)
                for state in (listed, twice):
                    self.assertEqual(state["agentRunningFaces"], faces)
                    self.assertEqual({name: shown for name, shown in state["agentFaces"].items() if name != "main"}, faces)
                self.assertEqual((only["agentWorkOwner"], set(only["agentWorkRows"])), ("farm", {"farm: text I look first.", "farm: tool Bash"}))


class WritingTest(AgentTest):
    EDIT_SPIN = f"open {SPIN}", "wait 20", "click 700 400", "wait 3"

    def test_commands_are_found_by_their_letters(self):
        listed, chosen = self.panel("type /mc", "wait 5", "state", SEND, "wait 5")
        self.assertEqual(listed["agentList"][0], "MCP servers")
        self.assertEqual((chosen["agentPage"], chosen["agentDraft"]), ("servers", ""))

    def test_commands_of_claude_code_are_in_the_list(self):
        listed = self.panel(*say("say hi"), ENDS, "type /revi", "wait 5")[-1]
        self.assertIn("review", " ".join(listed["agentList"]))

    def test_files_and_folders_are_mentioned(self):
        found, written, folder = self.panel("type look at @spin", 'until "agentList":["spin.py"', "state", SEND, "wait 5", "state", "type and @src", "wait 5", SEND, "wait 5")
        self.assertEqual(found["agentList"][0], "spin.py")
        self.assertEqual(written["agentDraft"], "look at @src/spin.py ")
        self.assertEqual(folder["agentDraft"], "look at @src/spin.py and @src/ ")

    def test_new_line_and_the_setting_for_ctrl(self):
        self.assertEqual(self.panel("type one", "key shift+enter", "type two", "wait 3")[-1]["agentDraft"], "one\ntwo")
        self.forget()
        state = self.panel("type say one", SEND, "wait 5", "state", "key ctrl+enter", ENDS, extra=("--set", "agent.send-with-ctrl=true"))
        self.assertEqual((state[0]["agentMessages"], state[1]["agentLast"]), (0, "one"))

    def test_file_and_selected_lines_go_to_the_message(self):
        whole, lines = self.panel("run agent.mention", "wait 5", "state", *self.EDIT_SPIN, "key ctrl+home", "hold shift", "key downarrow", "release shift", "run agent.mention", "wait 5")
        self.assertEqual(whole["agentDraft"], "@notes.txt ")
        self.assertEqual(lines["agentDraft"], "@notes.txt @src/spin.py#1-2 ")

    def test_selected_text_goes_with_the_message(self):
        sent = self.panel(*self.EDIT_SPIN, "key ctrl+home", "hold shift", "key downarrow", "release shift", "run agent.focus", "wait 5", *say("say hi"), ENDS)[-1]
        self.assertTrue([text for text in self.texts(sent["agentSession"]) if "src/spin.py" in text and "SPEED = 45" in text])

    def test_picture_of_the_draft_reaches_claude_code(self):
        picture = {"kind": "picture", "name": "Pasted picture", "text": "", "data": PICTURE, "media": "image/png"}
        self.settle({"projects": {self.folder.as_posix(): {"active": 0, "open": [{"draft": "say seen", "attachments": [picture]}]}}})
        done = self.panel(SEND, ENDS)[-1]
        self.assertEqual(done["agentLast"], "seen")
        self.assertEqual([part["source"] for part in self.parts(done["agentSession"]) if part["type"] == "image"], [{"type": "base64", "media_type": "image/png", "data": PICTURE}])

    def test_selected_text_is_quoted_for_the_message_or_beside_it(self):
        menu = "right 1350 400", "wait 5"
        quoted, beside = self.panel(*say("say Marks are red."), ENDS, "type why", *menu, 'click "Select all"', "wait 5", *menu, 'click "Write about it"', "wait 5", "type now", "wait 5", "state",
                                    "key ctrl+a", "key delete", *menu, 'click "Ask beside the conversation"', "wait 5", "type why", "wait 5")
        self.assertEqual(quoted["agentDraft"], "why\n> say Marks are red.\n> \n> Marks are red.\n\nnow")
        self.assertEqual(beside["agentDraft"], "/btw > say Marks are red.\n> \n> Marks are red.\n\nwhy")

    def test_what_is_not_saved_is_saved_before_claude_reads_the_file(self):
        """Not when another program wrote to it meanwhile, nor when the person does not want it."""
        file = self.folder / SPIN
        before = file.read_text(encoding="utf-8")
        read = f'tool Read {json.dumps({"file_path": str(file)})}|say end'
        write = *self.EDIT_SPIN, "key ctrl+end", "type # mine", "wait 5"
        for setting, saves in (("true", True), ("false", False)):
            with self.subTest(autosave=setting):
                file.write_text(before, encoding="utf-8")
                self.forget()
                self.scripts(t=read)
                state = self.play(*write, "run agent.focus", "wait 5", *say("do t"), ENDS, "state", extra=self.options("--set", f"agent.autosave={setting}"))[-1]
                self.assertEqual((state["agentLast"], state["dirty"]), ("end", not saves))
                self.assertEqual(file.read_text(encoding="utf-8"), before + "# mine" * saves)
        file.write_text(before, encoding="utf-8")
        self.forget()
        self.scripts(t=f"other {file}|{read}")
        self.play(*write, "run agent.focus", "wait 5", *say("do t"), ENDS, extra=self.options())
        self.assertEqual(file.read_text(encoding="utf-8"), "# other")

    def test_errors_of_the_document_are_written_in_the_message(self):
        nothing, broken = self.panel("run agent.fix", "wait 5", "state", *self.EDIT_SPIN, "key ctrl+end", "type spin(]", 'until "problems":1', "run agent.fix", "wait 5")
        self.assertEqual(nothing["agentDraft"], "")
        self.assertRegex(broken["agentDraft"], r"^Fix these problems:\n- src/spin\.py:\d+: .+")

    def test_question_beside_the_conversation_stays_out_of_it(self):
        done = self.panel(*say("say hi"), ENDS, *say("/btw why"), 'until "agentLast":"Beside it: why"')[-1]
        self.assertIn("local: Beside it: why", done["agentLines"][-1])
        self.assertNotIn("Beside", " ".join(self.texts(done["agentSession"])))


class HistoryTest(AgentTest):
    def test_conversations_and_what_was_being_written_come_back(self):
        before = self.talk("say Hello.", ENDS, NEW, "wait 5", *say("say Other."), ENDS, "type not sent yet", "wait 200")[-1]
        after, went_on = self.panel('until "agentLast":"Other."', "state", "key ctrl+a", "key delete", *say("remember"), ENDS)
        self.assertEqual((after["agentTabs"], after["agentSession"], after["agentDraft"], after["agentTitle"]), (2, before["agentSession"], "not sent yet", "About say Other."))
        self.assertIn("Other.", went_on["agentLast"])
        self.assertEqual(went_on["agentSession"], before["agentSession"])

    def test_closed_one_is_found_by_its_title_and_goes_on(self):
        self.talk("say Marks.", ENDS, NEW, "wait 5", *say("say Lines."), ENDS)
        self.forget()
        listed, opened = self.panel(HISTORY, 'until "agentHistory":["', "state", "type do", "wait 5", 'click "About do t"', 'until "agentLast":"Marks."')
        self.assertEqual(sorted(listed["agentHistory"]), ["About do t", "About say Lines."])
        self.assertEqual((opened["agentTabs"], opened["agentTitle"]), (1, "About do t"))

    def test_folder_with_accents_or_a_long_path_finds_its_conversations(self):
        """The first names were read from Claude Code 2.1.337 itself. Claude Code cuts a long one and ends it with letters made from the whole path."""
        self.assertEqual(project_name("F:\\w\\Projeção"), "F--w-Proje--o")
        self.assertEqual(project_name("F:\\w\\um 🎈 b"), "F--w-um----b")
        self.assertEqual(project_name("F:\\NextEditor\\zig-out\\memory-share\\probe\\l\\w\\" + "ç" * 60 + "\\" + "z" * 100)[200:], "-j4uw21")
        for name in ("Projeção 🎈", "ç" * 40 + "z" * (175 - len(str(self.place)))):  # a name of Linux has 255 bytes at most, and a ç is two
            with self.subTest(name):
                self.folder = self.place / name
                self.folder.mkdir()
                self.write(NOTES, "one\n")
                self.assertEqual(self.talk("say Marks.", ENDS)[-1]["agentLast"], "Marks.")
                own, = long_path(self.home / ".claude/projects" / project_name(self.folder)).glob("*.jsonl")
                other = long_path(self.home / ".claude/projects" / (project_name(self.folder)[:200] + "-other"))  # of a folder whose path starts the same
                other.mkdir()
                (other / "5d1d2f0e-0000-4000-8000-000000000000.jsonl").write_text(own.read_text(encoding="utf-8").replace("About do t", "Elsewhere"), encoding="utf-8")
                self.forget()
                listed = self.panel(HISTORY, 'until "agentHistory":["', "wait 20")[-1]["agentHistory"]
                self.assertEqual(listed, ["About do t"])

    def test_conversation_that_another_program_uses_goes_on_as_a_copy(self):
        """Two programs that write to the same file would ruin it."""
        first = self.talk("say Marks.", ENDS)[-1]
        self.forget()
        before = self.transcripts()
        done = self.panel(HISTORY, 'until "agentHistory":["', 'click "About do t"', 'until "agentLast":"Marks."', *say("remember"), ENDS)[-1]
        self.assertIn("Marks.", done["agentLast"])
        self.assertNotEqual(done["agentSession"], first["agentSession"])
        self.assertTrue(before.items() <= self.transcripts().items())

    def test_menu_of_a_tab_gives_a_name(self):
        rename = 'right "About do t"', "wait 5", 'click "Rename..."', "wait 5", "type Paint", "key enter", "wait 5"
        named = self.talk("say Marks.", ENDS, NEW, "wait 5", *rename, "names", "state")[-1]
        self.assertEqual((named["agentTitle"], named["agentActive"]), ("Paint", 0))

    def test_name_and_archive_change_only_the_list(self):
        self.talk("say Marks.", ENDS, *say("/rename Paint"), "wait 200")
        before = self.transcripts()
        self.assertEqual(self.panel(HISTORY, 'until "agentHistory":["')[-1]["agentHistory"], ["Paint"])
        gone, back = self.panel(HISTORY, 'until "agentHistory":["', 'move "Paint:2"', "wait 3", 'click "Archive. Nothing is deleted"', "wait 5", "state", 'click "Show the archived too (1)"', "wait 5", 'move "Paint:2"', "wait 3", 'click "Put it back in the list"', "wait 5")
        self.assertEqual((gone["agentHistory"], back["agentHistory"]), ([], ["Paint"]))
        self.assertEqual(self.transcripts(), before)

    def test_fork_knows_all_and_leaves_the_first_as_it_was(self):
        first, fork = self.talk("say Marks.", ENDS, "state", *say("/fork"), "wait 5", *say("remember"), ENDS)
        self.assertEqual((fork["agentTabs"], fork["agentLast"]), (2, "I know: do t / Marks."))
        self.assertNotEqual(fork["agentSession"], first["agentSession"])
        self.assertEqual(self.texts(first["agentSession"]), ["do t", "Marks."])

    def test_going_back_gives_the_message_and_forgets_the_rest(self):
        back, after = self.panel(*say("say one"), ENDS, *say("say two"), ENDS, *say("/rewind"), "wait 5", 'click "Conversation"', "wait 5", "state", "key ctrl+a", "key delete", *say("remember"), ENDS)
        self.assertEqual((back["agentDraft"], back["agentLines"]), ("say two", ["person: say one", "text: one"]))
        self.assertEqual(after["agentLast"], "I know: say one / one")

    def test_going_back_with_the_files_asks_claude_code_for_it(self):
        done = self.panel(*say("say one"), ENDS, *say("/rewind"), "wait 5", 'click "Both"', 'until "agentDraft":"say one"')[-1]
        self.assertEqual((len(self.asked("rewind_files")) > 0, done["agentMessages"]), (True, 0))

    def test_tab_is_marked_as_unread_named_and_closed_with_the_right_button(self):
        menu = 'right "About do t"', "wait 5"
        unread, read, closed = self.talk("say Marks.", ENDS, NEW, "wait 5", *menu, 'click "Mark as unread"', "wait 5", "state", 'click "About do t"', "wait 5", "state", *menu, 'click "Close"', "wait 5")
        self.assertEqual((unread["agentUnread"], read["agentUnread"], read["agentLast"]), (1, 0, "Marks."))
        self.assertEqual((closed["agentTabs"], closed["agentMessages"]), (1, 0))

    def test_conversation_that_was_working_goes_on_after_a_restart(self):
        self.talk("say begun|pause 30|say end", 'until "agentLast":"begun"', "wait 60")
        back = self.panel('until "agentLast":"I know', ENDS, extra=("--ready", "nexteditor-test-ready"))[-1]
        self.assertIn("notice: The editor started again. Going on from where it stopped", back["agentLines"])
        self.assertIn("begun", back["agentLast"])
        self.assertEqual([line for line in back["agentLines"] if line.startswith("person")], ["person: do t"], "what the editor said for the person is not theirs")

    def test_conversation_that_was_working_waits_after_the_person_closed_the_editor(self):
        self.talk("say begun|pause 30|say end", 'until "agentLast":"begun"', "wait 60")
        back = self.panel('until "agentLast":"begun"', "wait 60")[-1]
        self.assertNotIn("notice: The editor started again. Going on from where it stopped", back["agentLines"])
        self.assertFalse(back["agentAnswering"])

    def test_title_is_a_few_words_of_the_first_message_while_claude_gives_none(self):
        self.account(".claude", used=0.1, untitled=True)
        title = "say quero que apareçam os limites e o\u2026"
        first = self.panel(*say("say quero que apareçam os limites e o uso das contas, e no statusbar a conta de agora"), ENDS)[-1]
        back = self.panel('until "agentLast":"quero', "wait 5")[-1]
        self.forget()
        listed = self.panel(HISTORY, 'until "agentHistory":["')[-1]
        self.assertEqual((first["agentTitle"], back["agentTitle"], listed["agentHistory"]), (title, title, [title]))

    def test_tab_that_was_closed_opens_again(self):
        closed, back = self.talk("say Marks.", ENDS, NEW, "wait 5", 'click "About do t"', "wait 5", 'click "Close. The conversation stays in the list"', "wait 5", "state", "run agent.focus", "wait 5", "key ctrl+shift+t", 'until "agentLast":"Marks."')
        self.assertEqual((closed["agentTabs"], closed["agentMessages"], back["agentTabs"]), (1, 0, 2))


class AccountTest(AgentTest):
    def test_folders_of_this_computer_are_offered_and_added(self):
        self.account(".claude-accounts/spare", **{"in": False})
        self.account(".claude-accounts/studio", used=0.5)
        added = self.panel(*say("/login"), 'until "Claude Code in"', 'until "agentLimits":1', "wait 10", 'click "Add all of them"', 'until "spare out"', 'until "studio in"')[-1]
        self.assertEqual(added["agentAccounts"], ["Claude Code in", "spare out", "studio in"])
        self.assertEqual([each["name"] for each in self.stored()["accounts"]], ["Claude Code", "spare", "studio"])

    def test_new_account_has_a_folder_of_its_own_and_logs_in_with_claude_code(self):
        done = self.panel(*say("/login"), 'until "Claude Code in"', 'until "agentLimits":1', "wait 10", 'click "Add account"', "wait 5", 'click "##new"', "type My work", 'click "Add and log in"', 'until "My work in"')[-1]
        self.assertEqual(done["agentAccounts"], ["Claude Code in", "My work in"])
        self.assertEqual([each.name for each in (self.home / ".claude-accounts").iterdir()], ["My work"])

    def test_log_out_asks_first_and_the_message_is_kept(self):
        out = self.panel(*say("/login"), 'until "Claude Code in"', 'until "agentLimits":1', "wait 10", 'click "More about Claude Code"', "wait 5", 'click "Log out..."', "wait 5", "state", 'click "Log out"', 'until "Claude Code out"')
        self.assertEqual((out[0]["agentAccounts"], out[1]["agentAccounts"]), (["Claude Code in"], ["Claude Code out"]))

    # What the page of the accounts shows before anything is pressed, and a new account whose login the person did not finish.
    PAGE = *say("/login"), 'until "Claude Code in"', 'until "agentLimits":1', "wait 10"
    WAITS = 'click "Add account"', "wait 5", 'click "##new"', "type My work", 'click "Add and log in"', 'until "My work unknown waiting"', "see Cancel", "wait 10"
    # Two seconds in another conversation, in which a login that is alive writes that it is, and back.
    LATER = "key escape", "wait 5", "run agent.new", "wait 5", *say("pause 2|say Later."), 'until "agentLast":"Later."', ENDS, *say("/login"), "wait 10"

    def waiting(self, folder=".claude-accounts/My work"):
        self.account(folder, **{"in": False, "waits": True})
        return self.home / folder / "logins.txt"

    def logins(self, file):
        """The last moment of each login, in the order in which they began."""
        return {line.split()[0]: float(line.split()[1]) for line in file.read_text(encoding="utf-8").splitlines()}

    def test_login_that_waits_opens_again_and_the_old_one_ends(self):
        file = self.waiting()
        waits = self.panel(*self.PAGE, *self.WAITS, *self.LATER, "see Open again", 'click "Open again"', "wait 10", *self.LATER)[-1]
        self.assertEqual(waits["agentAccounts"], ["Claude Code in", "My work out waiting"])
        first, second = self.logins(file).values()
        self.assertGreater(second - first, 0.8)

    def test_login_of_a_new_account_that_is_canceled_leaves_the_list_and_keeps_the_folder(self):
        file = self.waiting()
        done = self.panel(*self.PAGE, *self.WAITS, *self.LATER, "see Cancel", 'click "Cancel"', "wait 10", *self.LATER)[-1]
        self.assertEqual(done["agentAccounts"], ["Claude Code in"])
        self.assertEqual([each["name"] for each in self.stored()["accounts"]], ["Claude Code"])
        self.assertEqual(len(self.logins(file)), 1)
        self.assertGreater(time.time() - max(self.logins(file).values()), 0.8)
        self.assertTrue((file.parent / "fake.json").is_file())

    def test_login_of_an_account_of_before_that_is_canceled_leaves_it_as_it_was(self):
        # The one in use, whose login the card over the message opens too.
        self.waiting(".claude")
        waits, done = self.panel("wait 5", 'until "Claude Code out"', "see Log in", "wait 10", 'click "Log in"', 'until "Claude Code out waiting"', "see Open again", "wait 10", "names", 'click "Open again"', "wait 10", 'click "Cancel"', 'until "Claude Code out"]', "see Log in")
        self.assertTrue({"Open again", "Cancel", "Accounts"} <= {each[1] for each in waits["names"]})
        self.assertEqual(done["agentAccounts"], ["Claude Code out"])

    def test_account_whose_login_waits_can_be_named_and_taken_out(self):
        self.waiting()
        menu = 'click "More about My work"', "see Rename"
        named, gone = self.panel(*self.PAGE, *self.WAITS, *menu, 'click "Rename"', "wait 5", "key ctrl+a", "type House", SEND, "wait 5", "state", 'click "More about House"', "see Take it out of this list", 'click "Take it out of this list"', "wait 100")
        self.assertEqual((named["agentAccounts"], gone["agentAccounts"]), (["Claude Code in", "House unknown waiting"], ["Claude Code in"]))
        self.assertTrue((self.home / ".claude-accounts/My work").is_dir())

    def test_login_that_waited_when_the_editor_closed_does_not_wait_the_next_time(self):
        self.waiting()
        self.panel(*self.PAGE, *self.WAITS)
        back, again = self.panel(*self.PAGE, 'until "My work out"', "see Log in", "wait 10", "state", 'click "Log in"', 'until "My work out waiting"', "see Cancel", 'click "Cancel"', "wait 10")
        self.assertEqual((back["agentAccounts"], again["agentAccounts"]), (["Claude Code in", "My work out"], ["Claude Code in"]))

    def test_name_order_and_the_list(self):
        self.two_accounts()
        def page(*names):  # until its rows do not move any more
            return *say("/login"), f"until {json.dumps(names, separators=(',', ':'))}", 'until "agentLimits":2', "wait 10"
        renamed = self.panel(*page("Main in", "Studio in"), 'click "More about Studio"', "wait 5", 'click "Rename"', "wait 5", "key ctrl+a", "type House", SEND, "wait 5", 'click "More about House"', "wait 5", 'click "Move up"', "wait 100")[-1]
        self.assertEqual((renamed["agentAccounts"], renamed["agentAccount"]), (["House in", "Main in"], "Main"))
        gone = self.panel(*page("House in", "Main in"), 'click "More about House"', "wait 5", 'click "Take it out of this list"', "wait 100")[-1]
        self.assertEqual(gone["agentAccounts"], ["Main in"])
        self.assertTrue((self.home / ".claude-accounts/studio/fake.json").is_file())

    def test_every_conversation_goes_on_with_the_account_that_the_person_chose(self):
        self.two_accounts()
        talk = *say("say Red."), ENDS, NEW, "wait 5", *say("say Blue."), ENDS
        change = ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 5"
        before, blue, red = self.panel(*talk, "state", *change, *say("remember"), ENDS, "state", 'click "About say Red."', "wait 5", *say("remember | options"), ENDS)
        self.assertEqual((blue["agentAccount"], blue["agentLast"]), ("Studio", "I know: say Blue. / Blue."))
        self.assertIn("text: I know: say Red. / Red.", red["agentLines"])
        self.assertIn("account studio", red["agentLast"])
        self.assertIn("notice: The account is Studio now", red["agentLines"])
        self.assertEqual(len(self.transcripts()), 2)
        self.assertEqual(len(self.transcripts(".claude-accounts/studio")), 2)
        self.assertNotEqual(before["agentSession"], blue["agentSession"])

    def test_status_bar_tells_the_account_its_plan_and_use_and_changes_it(self):
        self.two_accounts(used=0.4, plan="team")
        read = self.panel('until "agentLimits":1')[-1]
        self.assertEqual(read["agentStatus"], "Main \u00b7 Team \u00b7 40%")
        changed = self.panel('click "Account in use"', "see Studio", 'click "Studio"', 'until "agentAccount":"Studio"')[-1]
        self.assertEqual(changed["agentAccount"], "Studio")

    def test_files_of_the_first_account_stay_as_they_are(self):
        self.two_accounts()
        self.panel(*say("say Red."), ENDS, "wait 200")
        before = self.transcripts()
        self.panel(ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 5", *say("remember"), ENDS)
        self.assertEqual(self.transcripts(), before)
        listed = self.panel(HISTORY, 'until "agentHistory":["')[-1]
        self.assertEqual(listed["agentHistory"], ["About say Red."], "the copy takes the place of the first in the list")


class LimitTest(AgentTest):
    def test_limit_waits_for_the_person_and_nothing_changes_by_itself(self):
        self.two_accounts()
        blocked = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "Studio in"', 'until "agentLimits":2', "wait 60")[-1]
        self.assertEqual((blocked["agentAccount"], blocked["agentAnswering"], blocked["agentAccounts"]), ("Main", False, ["Main in full", "Studio in"]))
        self.assertEqual(self.transcripts(".claude-accounts/studio"), {})

    def test_one_click_goes_on_from_the_middle_of_the_answer(self):
        self.two_accounts()
        done = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "Studio in"', 'until "agentLimits":2', "wait 30", 'click "Go on with Studio, 20% used"', 'until I know', ENDS)[-1]
        self.assertEqual((done["agentAccount"], done["agentBlocked"]), ("Studio", False))
        self.assertIn("One.", done["agentLast"])
        self.assertEqual([line for line in done["agentLines"] if line.startswith("person")], ["person: do t"], "what the editor said for the person is not theirs")
        self.assertEqual(self.texts(done["agentSession"], ".claude-accounts/studio").count("do t"), 1)

    def test_request_that_got_no_answer_goes_again_exactly_once(self):
        self.two_accounts(used=1, returns=int(time.time()) + 3600)
        done = self.talk("say One.", 'until "agentBlocked":true', 'until "Studio in"', 'until "agentLimits":2', "wait 30", 'click "Go on with Studio, 20% used"', 'until "agentLast":"One."', ENDS)[-1]
        self.assertEqual(done["agentLines"], ["notice: The account is Studio now", "person: do t", "text: One."])
        self.assertEqual(self.texts(done["agentSession"], ".claude-accounts/studio"), ["do t", "One."])

    def test_change_during_an_answer_waits_for_its_end_or_comes_now(self):
        self.two_accounts()
        change = ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 5"
        # On a slow computer the change of account takes more than a second, and it has to come during the answer.
        leaving, later = self.talk("say begun|pause 5|say end", 'until "agentLast":"begun"', *change, "state", 'until "agentLeaving":false', *say("options"), ENDS)
        self.assertEqual((leaving["agentLeaving"], leaving["agentAnswering"], leaving["agentAccount"]), (True, True, "Studio"))
        self.assertIn("text: end", later["agentLines"])
        self.assertIn("account studio", later["agentLast"])
        self.settle({**self.stored(), "account": self.path(".claude"), "projects": {}})
        now = self.talk("say begun|wait", 'until "agentLast":"begun"', *change, 'click "Change now"', 'until I know', ENDS)[-1]
        self.assertIn("begun", now["agentLast"])
        self.assertEqual(self.texts(now["agentSession"], ".claude-accounts/studio").count("do t"), 1)

    def test_change_during_a_question_never_does_the_work_twice(self):
        self.two_accounts()
        change = ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 5"
        waits, done = self.talk(f"say begun|{MARK}", ASKS, *change, "state", 'click "Yes"', 'until "agentLeaving":false', *say("remember"), ENDS)
        self.assertEqual((waits["agentWaiting"], waits["agentLeaving"], waits["lineText"]), (1, True, "one"))
        self.assertEqual((done["lineText"], done["agentAccount"]), ("one!", "Studio"))
        self.settle({**self.stored(), "account": self.path(".claude"), "projects": {}})
        now = self.talk(f"say begun|{MARK}", ASKS, *change, 'click "Change now"', 'until I know', ENDS)[-1]
        self.assertEqual((now["lineText"], now["agentWaiting"]), ("one", 0))

    def test_message_written_meanwhile_goes_with_the_next_account(self):
        self.two_accounts()
        done = self.talk("say begun|pause 1", 'until "agentLast":"begun"', ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 5", "run agent.focus", "wait 3", *say("options"), 'until account studio', ENDS)[-1]
        self.assertEqual([each for each in done["agentLines"] if each.startswith("person")], ["person: do t", "person: options"])

    def test_with_no_account_left_the_text_stays(self):
        self.two_accounts()
        self.account(".claude-accounts/studio", used=1, returns=int(time.time()) + 1800)
        blocked, again = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "Studio in full"', "wait 5", "state", 'click "Try again with this one"', ENDS, 'until "agentBlocked":true', "wait 5")
        self.assertEqual((blocked["agentAccounts"], blocked["agentLines"][0]), (["Main in full", "Studio in full"], "person: do t"))
        self.assertTrue(again["agentBlocked"])
        self.assertEqual(self.processes(), 2)  # it went again: the limit ends it too fast for a step to see it work
        names = self.talk("say One.", 'until "agentBlocked":true', 'until "Studio in full"', "wait 5", "names")[-2]["names"]
        self.assertFalse([each for each in names if each[1].startswith("Go on with")])


AUTOMATIC = "Go on with another account when one reaches its limit"


class SeveralAccounts(AgentTest):
    """Base with accounts whose conversations go on by themselves at a limit, after the person turned that on."""
    def accounts(self, is_automatic=True, main=None, **others):
        """Main, which is small, and the others in the order of the list."""
        self.account(".claude", **{"used": 0.1, "small": True, **(main or {})})
        for name, values in others.items():
            self.account(f".claude-accounts/{name}", **{"used": 0.2, "small": True, **values})
        folders = {"Main": ".claude", **{name.capitalize(): f".claude-accounts/{name}" for name in others}}
        self.settle({"accounts": [{"name": name, "folder": self.path(folder), "on": True} for name, folder in folders.items()], "account": self.path(".claude"), "automatic": is_automatic})

    def sent(self, name):
        """How many conversations reached this account."""
        return len(self.transcripts(f".claude-accounts/{name}"))


class AutomaticAccountTest(SeveralAccounts):
    def test_it_is_off_until_the_person_turns_it_on(self):
        self.accounts(is_automatic=False, studio={})
        off = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "Studio in"', 'until "agentLimits":2', "wait 60")[-1]
        self.assertEqual((off["agentAutomatic"], off["agentAccount"], self.sent("studio")), (False, "Main", 0))
        self.account(".claude", used=0.1, small=True)
        done = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "Studio in"', "wait 30", 'click "Always do this"', 'until I know', ENDS, "wait 100")[-1]
        self.assertEqual((done["agentAutomatic"], done["agentAccount"], done["agentBlocked"]), (True, "Studio", False))
        self.assertTrue(self.stored()["automatic"])

    def test_switch_of_the_page_is_kept_for_the_next_time(self):
        self.accounts(is_automatic=False, studio={})
        page = *say("/login"), 'until ["Main in","Studio in"]', 'until "agentLimits":2', "wait 10", f'click "{AUTOMATIC}"', "wait 100"
        self.assertTrue(self.panel(*page)[-1]["agentAutomatic"])
        self.assertTrue(self.stored()["automatic"])
        self.assertFalse(self.panel(*page)[-1]["agentAutomatic"])
        self.assertFalse(self.stored()["automatic"])
        blocked = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "Studio in"', 'until "agentLimits":2', "wait 60")[-1]
        self.assertEqual((blocked["agentAccount"], self.sent("studio")), ("Main", 0))

    def test_it_goes_on_from_the_middle_with_the_account_that_has_the_most_room(self):
        self.accounts(studio={"used": 0.6}, house={"used": 0.3}, attic={"used": 0.4})
        done = self.talk("say One.|limit|say Two.", 'until I know', ENDS)[-1]
        self.assertEqual((done["agentAccount"], done["agentBlocked"]), ("House", False))
        self.assertIn("notice: Main reached its limit, so this goes on with House. Going on from where it stopped", done["agentLines"])
        self.assertEqual([line for line in done["agentLines"] if line.startswith("person")], ["person: do t"])
        self.assertEqual(self.texts(done["agentSession"], ".claude-accounts/house").count("do t"), 1)
        self.assertEqual((self.sent("studio"), self.sent("attic")), (0, 0))

    def test_other_problems_change_nothing(self):
        self.accounts(main={"used": 0.99}, studio={})
        problems = "API Error: 529 Overloaded", "API Error: Request rejected (429): too many requests", "something broke"
        states = self.panel(*(step for text in problems for step in (*say(f"say One.|fail {text}"), 'until "agentLast":"' + text, ENDS, "wait 60", "state")))
        for text, failed in zip(problems, states, strict=False):
            with self.subTest(text=text):
                self.assertEqual((failed["agentAccount"], failed["agentBlocked"], self.sent("studio")), ("Main", False, 0))

    def test_account_that_the_person_left_out_is_not_used(self):
        self.accounts(studio={"used": 0.1}, house={"used": 0.5})
        store = self.stored()
        store["accounts"][1]["on"] = False
        self.settle(store)
        self.assertEqual(self.talk("say One.|limit", 'until I know', ENDS)[-1]["agentAccount"], "House")

    def test_request_without_an_answer_goes_once(self):
        self.accounts(main={"used": 1, "returns": int(time.time()) + 3600}, studio={})
        done = self.talk("say One.", 'until "agentLast":"One."', ENDS)[-1]
        self.assertEqual(done["agentLines"], ["notice: Main reached its limit, so this goes on with Studio", "person: do t", "text: One."])
        self.assertEqual(self.texts(done["agentSession"], ".claude-accounts/studio"), ["do t", "One."])


class LastAccountTest(SeveralAccounts):
    def test_with_all_at_the_limit_it_stops_and_says_when_the_first_returns(self):
        soon = int(time.time()) + 1800
        self.accounts(studio={"used": 1, "returns": soon + 1800}, house={"used": 1, "returns": soon})
        names, stopped = self.talk("say One.|limit|say Two.", 'until "agentBlocked":true', 'until "agentLimits":3', "see Try again with this one", "names")
        self.assertEqual((stopped["agentAccount"], stopped["agentBlocked"], stopped["agentAnswering"]), ("Main", True, False))
        self.assertEqual((self.sent("studio"), self.sent("house")), (0, 0))
        self.assertIn("Try again with this one", [each[1] for each in names["names"]])
        self.assertEqual(stopped["agentAccounts"], ["Main in full", "Studio in full", "House in full"])

    def test_each_account_is_tried_once_when_they_refuse_with_room_left(self):
        """The worst case for a circle: no account says when it returns, and all go on saying that they have room."""
        self.accounts(main={"refuses": True}, studio={"refuses": True}, house={"refuses": True, "used": 0.3})
        stopped = self.talk("say One.", 'until "agentAccount":"House"', 'until "agentBlocked":true', "wait 400")[-1]
        self.assertEqual((stopped["agentAccount"], stopped["agentBlocked"], stopped["agentAnswering"]), ("House", True, False))
        self.assertEqual((len(self.transcripts()), self.sent("studio"), self.sent("house")), (1, 1, 1))
        self.assertEqual([line for line in stopped["agentLines"] if line.startswith("person")], ["person: do t"])

    def test_two_conversations_at_once_change_together_and_only_once(self):
        self.accounts(studio={"small": False}, house={"used": 0.5})
        self.scripts(a="say Red.|pause 1|limit", b="say Blue.|limit")
        done, red = self.panel(*say("do a"), 'until "agentLast":"Red."', NEW, "wait 5", *say("do b"), 'until "agentAccount":"Studio"', 'until "agentWorkingTabs":0', "wait 200", "state", 'click "About do a"', "wait 5")
        self.assertEqual((done["agentAccount"], done["agentTabs"], done["agentWorkingTabs"]), ("Studio", 2, 0))
        self.assertEqual((self.sent("studio"), self.sent("house")), (2, 0))
        for state, word in ((done, "Blue."), (red, "Red.")):
            self.assertIn(word, state["agentLast"])
            self.assertFalse(state["agentBlocked"])
            self.assertEqual(sum(line.startswith("notice") for line in state["agentLines"]), 1, state["agentLines"])

    def test_account_that_is_logged_out_is_passed_over(self):
        self.accounts(studio={"used": 0, "in": False}, house={"used": 0.7})
        done = self.talk("say One.|limit", 'until I know', ENDS)[-1]
        self.assertEqual((done["agentAccount"], self.sent("studio")), ("House", 0))
        self.assertIn("Studio out", done["agentAccounts"])

    def test_login_that_expired_is_the_last_choice_and_stops_there(self):
        self.accounts(studio={"expired": True}, house={"used": 0.7})
        self.assertEqual(self.talk("say One.|limit", 'until I know', ENDS)[-1]["agentAccount"], "House")
        self.accounts(studio={"expired": True})
        names, stopped = self.talk("say One.|limit", 'until "Studio out"', "see Log in", "names")
        self.assertEqual((stopped["agentAccount"], stopped["agentAnswering"], stopped["agentBlocked"]), ("Studio", False, True))
        self.assertIn("Log in", [each[1] for each in names["names"]])
        self.assertIn("problem: OAuth token has expired · Please run /login", stopped["agentLines"])


class GoesOnThereTest(SeveralAccounts):
    """As the person saw on 2026-12-28: six agents ended at the limit, the account changed, and the conversation stood still until a message."""
    NAMES = "castle", "farm", "inn", "mill", "well", "barn"
    TO_STUDIO = ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 20"
    WORK = agent("castle", seconds=60) + "|say begun"
    AT_WORK = 'until "agentRunning":["castle: Running the tests"]'

    def six(self, limit=True, gap=0.5):
        """With no `gap` between their ends the last one is told before the editor looked for another account."""
        return "|".join(agent(name, seconds=1.5 + place * gap, limit=limit) for place, name in enumerate(self.NAMES)) + "|say begun"

    def went_on_once(self, done):
        self.assertEqual((done["agentAccount"], done["agentBlocked"], done["agentAnswering"]), ("Studio", False, False))
        self.assertEqual((self.told_to_go_on(), self.processes(), self.processes(".claude-accounts/studio")), (1, 1, 1))
        self.assertEqual([line for line in done["agentLines"] if line.startswith("person")], ["person: do t"])

    def stood_still(self, done):
        self.assertEqual((done["agentAccount"], done["agentAnswering"], self.sent("studio"), self.processes(".claude-accounts/studio")), ("Studio", False, 0, 0))

    def test_agents_that_end_at_the_limit_go_on_by_themselves(self):
        self.accounts(studio={})
        self.went_on_once(self.talk(self.six(gap=0), GOES_ON, ENDS, "wait 300")[-1])

    def test_the_change_ends_those_that_still_work(self):
        self.accounts(studio={})
        self.went_on_once(self.talk(self.six(), GOES_ON, ENDS, "wait 300")[-1])

    def test_the_same_when_the_turns_without_a_word_fail(self):
        self.accounts(studio={})
        self.went_on_once(self.talk(self.six("error", gap=0), GOES_ON, ENDS, "wait 300")[-1])

    def test_the_limit_of_the_answer_stops_none_of_its_agents(self):
        self.accounts(studio={})
        done = self.talk(self.WORK + "|limit", GOES_ON, ENDS, "wait 300")[-1]
        self.went_on_once(done)
        self.assertEqual((self.asked("interrupt"), self.asked("stop_task")), ([], []))
        told, = self.told_of_agents(done)
        self.assertIn('ended: "castle". They will not report, and their transcripts are kept', told)

    def by_a_click(self, limit):
        self.accounts(is_automatic=False, studio={})
        stopped, done = self.talk(self.six(limit), 'until "agentBlocked":true', 'until "agentRunning":[]', 'until "agentLimits":2', "wait 100", "state", 'click "Go on with Studio, 20% used"', GOES_ON, ENDS, "wait 300")
        self.assertEqual((stopped["agentAccount"], stopped["agentBlocked"], stopped["agentAnswering"]), ("Main", True, False))
        self.went_on_once(done)

    def test_one_click_goes_on_after_all_of_them_ended(self):
        self.by_a_click(True)

    def test_one_click_goes_on_when_the_turns_without_a_word_fail(self):
        self.by_a_click("error")

    def test_a_finished_conversation_sends_nothing(self):
        self.accounts(is_automatic=False, studio={})
        self.stood_still(self.talk("say One.", 'until "agentLast":"One."', ENDS, *self.TO_STUDIO, "wait 300")[-1])

    def test_a_command_behind_the_answer_goes_on_once(self):
        self.accounts(is_automatic=False, studio={})
        script = "background " + json.dumps({"description": "Long check", "seconds": 60}) + "|say begun"
        self.went_on_once(self.talk(script, 'until "agentBackground":["Long check: Working"]', ENDS, *self.TO_STUDIO, GOES_ON, ENDS, "wait 300")[-1])

    def test_what_the_person_stopped_stays_quiet(self):
        self.accounts(is_automatic=False, studio={})
        self.stood_still(self.talk("say begun|wait", 'until "agentLast":"begun"', "run agent.focus", "wait 3", "key escape", ENDS, *self.TO_STUDIO, "wait 300")[-1])

    def test_what_the_person_stopped_stays_quiet_also_with_agents(self):
        self.accounts(is_automatic=False, studio={})
        script = "background " + json.dumps({"description": "Long check", "seconds": 60}) + "|" + self.WORK + "|wait"
        self.stood_still(self.talk(script, self.AT_WORK, 'until "agentLast":"begun"', "run agent.focus", "wait 3", "key escape", ENDS, *self.TO_STUDIO, 'click "Change now"', "wait 300")[-1])

    def test_the_question_of_an_agent_does_not_hold_it_back(self):
        """The agent that asked is gone, so nobody could take the answer."""
        self.accounts(is_automatic=False, studio={})
        asked, done = self.talk(agent("castle", seconds=60, asks=True) + "|say begun", 'until "agentWaiting":1', ENDS, "state", *self.TO_STUDIO, 'click "Change now"', GOES_ON, ENDS, "wait 300")
        self.assertEqual((asked["agentWaiting"], done["agentWaiting"]), (1, 0))
        self.went_on_once(done)

    def test_each_account_is_tried_once_when_the_next_is_full_too(self):
        self.accounts(studio={"refuses": True}, house={"refuses": True, "used": 0.3})
        stopped = self.talk(self.six(), 'until "agentAccount":"House"', 'until "agentBlocked":true', "wait 400")[-1]
        self.assertEqual((stopped["agentAccount"], stopped["agentBlocked"], stopped["agentAnswering"]), ("House", True, False))
        self.assertEqual([self.processes(folder) for folder in (".claude", ".claude-accounts/studio", ".claude-accounts/house")], [1, 1, 1])

    def cut_off(self):
        """The editor ends in the middle of an answer."""
        self.scripts(t="say begun|wait")
        self.panel(*say("do t"), 'until "agentLast":"begun"')

    def test_what_a_restart_cut_off_goes_on_when_the_person_changes(self):
        self.accounts(is_automatic=False, studio={})
        self.cut_off()
        self.went_on_once(self.panel('until "agentLast":"begun"', *self.TO_STUDIO, GOES_ON, ENDS, "wait 300")[-1])

    def test_what_a_restart_cut_off_stays_when_the_editor_changes(self):
        self.accounts(studio={})
        self.cut_off()
        self.panel('until "agentLast":"begun"', NEW, "wait 5", *say("say One.|limit"), GOES_ON, ENDS, "wait 300")
        self.assertEqual((self.told_to_go_on(), self.sent("studio")), (1, 1), "only the one that reached the limit")

    def test_of_two_only_the_one_with_agents_goes_on(self):
        self.accounts(is_automatic=False, studio={})
        self.scripts(t=self.WORK)
        done = self.panel(*say("say One."), 'until "agentLast":"One."', ENDS, NEW, "wait 5", *say("do t"), self.AT_WORK, ENDS, *self.TO_STUDIO, 'click "Change now"', GOES_ON, ENDS, "wait 300")[-1]
        self.assertEqual((done["agentAccount"], done["agentTabs"], done["agentWorkingTabs"]), ("Studio", 2, 0))
        self.assertEqual((self.told_to_go_on(), self.sent("studio"), self.processes(".claude-accounts/studio")), (1, 1, 1))


class LostLoginTest(SeveralAccounts):
    """The status of an account goes on saying that it is logged in, so only a refused message tells that its login was lost."""
    LOST = "problem: Failed to authenticate: OAuth session expired and could not be refreshed"

    def names(self, *steps):
        *_, names, state = self.talk(*steps, "names")
        return [each[1] for each in names["names"]], state

    def test_it_goes_on_from_the_middle_with_the_account_that_has_the_most_room(self):
        self.accounts(studio={"used": 0.6}, house={"used": 0.3})
        done = self.talk("say One.|logout|say Two.", "until I know", ENDS)[-1]
        self.assertEqual((done["agentAccount"], done["agentBlocked"], self.sent("studio")), ("House", False, 0))
        self.assertIn("notice: Main is logged out, so this goes on with House. Going on from where it stopped", done["agentLines"])
        self.assertIn("One.", done["agentLast"])
        self.assertIn("Main out", done["agentAccounts"])
        self.assertEqual([line for line in done["agentLines"] if line.startswith("person")], ["person: do t"])
        self.assertEqual(self.texts(done["agentSession"], ".claude-accounts/house").count("do t"), 1)

    def test_with_the_switch_off_the_person_chooses(self):
        self.accounts(is_automatic=False, studio={})
        names, stopped = self.names("say One.|logout", 'until "agentBlocked":true', 'until "agentLimits":2', "see Go on with Studio, 20% used", "wait 60")
        self.assertEqual((stopped["agentAccount"], stopped["agentAnswering"], self.sent("studio"), self.processes()), ("Main", False, 0, 1))
        self.assertIn(self.LOST, stopped["agentLines"])
        self.assertLessEqual({"Log in", "Go on with Studio, 20% used", "Try again with this one", "Always do this"}, set(names))

    def test_a_new_login_goes_on_from_where_it_stopped(self):
        self.accounts(is_automatic=False, studio={})
        done = self.talk("say One.|logout", 'until "agentBlocked":true', "see Log in", 'click "Log in"', GOES_ON, ENDS)[-1]
        self.assertEqual((done["agentAccount"], done["agentBlocked"], self.sent("studio")), ("Main", False, 0))
        self.assertIn("One.", done["agentLast"])

    def test_with_every_login_lost_each_is_tried_once_and_it_stops(self):
        self.accounts(main={"lost": True}, studio={"lost": True}, house={"lost": True, "used": 0.3})
        stopped = self.talk("say One.", 'until "agentAccount":"House"', 'until "agentBlocked":true', "wait 400")[-1]
        self.assertEqual((stopped["agentAccount"], stopped["agentAnswering"], stopped["agentAccounts"]), ("House", False, ["Main out", "Studio out", "House out"]))
        self.assertEqual([self.processes(folder) for folder in (".claude", ".claude-accounts/studio", ".claude-accounts/house")], [1, 1, 1])
        self.assertEqual([line for line in stopped["agentLines"] if line.startswith("person")], ["person: do t"])

    def test_problem_that_passes_changes_nothing(self):
        self.accounts(studio={})
        problems = "server_error Another process is refreshing the login. Run /login if it stays", "overloaded API Error: 529 Overloaded"
        states = self.panel(*(step for text in problems for step in (*say(f"say One.|problem {text}"), 'until "agentLast":"' + text.partition(" ")[2], ENDS, "wait 60", "state")))
        for text, failed in zip(problems, states, strict=False):
            with self.subTest(text=text):
                self.assertEqual((failed["agentAccount"], failed["agentBlocked"], failed["agentAccounts"][0], self.sent("studio")), ("Main", False, "Main in", 0))

    def test_lost_account_is_not_chosen_at_the_next_limit(self):
        self.accounts(main={"used": 0}, studio={"used": 0.2}, house={"used": 0.7})
        done = self.talk("say One.|logout", "until I know", ENDS, *say("say Two.|limit"), 'until "agentAccount":"House"', "until I know", ENDS, "wait 60")[-1]
        self.assertEqual((done["agentAccount"], done["agentBlocked"], self.processes()), ("House", False, 1))
        self.assertEqual(done["agentAccounts"], ["Main out", "Studio in full", "House in"])

    def test_login_that_is_lost_behind_the_answer_goes_on_too(self):
        self.accounts(studio={})
        agent = json.dumps({"name": "Ann", "seconds": 1})
        done = self.talk(f"agent {agent}|say One.|logout later", 'until "agentAccount":"Studio"', "until I know", ENDS)[-1]
        self.assertEqual((done["agentAccount"], done["agentBlocked"]), ("Studio", False))
        self.assertIn("notice: Main is logged out, so this goes on with Studio. Going on from where it stopped", done["agentLines"])

    def test_question_about_another_login_is_only_for_the_person(self):
        """The next message is the yes to it, so one that the person wrote before the question waits."""
        self.accounts(is_automatic=False, studio={"asks": True})
        change = ACCOUNT_ROW, "wait 20", 'click "Studio"', "wait 5"
        asked, done = self.talk("say begun|wait", 'until "agentLast":"begun"', *change, "run agent.focus", "wait 3", *say("say early"), "wait 5", 'click "Change now"', "until Nothing was sent", ENDS, "wait 200", "state", "run agent.focus", "wait 3", *say("say yes"), 'until "agentLast":"early"', ENDS)
        self.assertEqual((asked["agentAccount"], asked["agentBlocked"], asked["agentAnswering"]), ("Studio", False, False))
        self.assertIn("problem: " + OTHER_LOGIN, asked["agentLines"])
        self.assertNotIn("text: early", asked["agentLines"])
        self.assertEqual([line for line in done["agentLines"] if line in ("text: yes", "text: early")], ["text: yes", "text: early"])


class ProjectWindows(SeveralAccounts):
    """Base with two editors at the same time, each in its folder, with the same file for what they remember."""
    STUDIO = 'click "Account in use"', "see Studio", 'click "Studio"', 'until "agentAccount":"Studio"', "run agent.focus", "wait 5"
    WHERE = *say("remember | options"), 'until "agentLast":"model', ENDS

    def setUp(self):
        super().setUp()
        self.accounts(is_automatic=False, main={"small": False}, studio={"small": False})

    def other(self, name="other"):
        folder = self.place / name
        folder.mkdir(exist_ok=True)
        (folder / NOTES).write_text("one\n", encoding="utf-8")
        return folder

    def window(self, folder, *steps, extra=()):
        return play(*OPEN, *steps, "state", folder=folder, extra=self.options(*extra), seconds=120)[-1]

    def both(self, one, two, extra=()):
        """The last state of a window in the first folder and of one in the other, open at the same time."""
        with ThreadPoolExecutor() as windows:
            first, second = windows.submit(self.window, self.folder, *one, extra=extra), windows.submit(self.window, self.other(), *two, extra=extra)
            return first.result(), second.result()

    def project(self, folder):
        return next(project for key, project in self.stored()["projects"].items() if key.lower() == folder.as_posix().lower())


class ProjectAccountTest(ProjectWindows):
    """Each folder has its account."""
    def test_two_windows_come_back_with_their_accounts_and_conversations(self):
        red, blue = self.both((*say("say Red.|wait"), 'until "agentLast":"Red."', "wait 400"), (*say("say Blue."), ENDS, *self.STUDIO, *self.WHERE))
        self.assertEqual((red["agentAccount"], blue["agentAccount"]), ("Main", "Studio"))
        self.assertIn("account studio", blue["agentLast"])
        files = [len(self.transcripts()), self.sent("studio")]
        self.assertEqual(files, [2, 1])
        for _ in range(2):  # the first of them was working, so it goes on by itself
            again = self.both(('until "agentLast":"I know', ENDS, *say("options"), 'until "agentLast":"model', ENDS, *say("say Red.|wait"), 'until "agentLast":"Red."', "wait 60"), self.WHERE, extra=("--ready", "nexteditor-test-ready"))
            self.assertEqual([each["agentAccount"] for each in again], ["Main", "Studio"])
            self.assertEqual([each["agentSession"] for each in again], [red["agentSession"], blue["agentSession"]])
            self.assertTrue(any("account .claude" in line for line in again[0]["agentLines"]), again[0]["agentLines"])
            self.assertIn("account studio", again[1]["agentLast"])
            self.assertEqual([len(self.transcripts()), self.sent("studio")], files, "nothing was copied to another conversation")

    def test_account_without_a_folder_is_a_choice_like_the_others(self):
        """The one that Claude Code uses by itself has an empty name in the file, which is not the same as no name."""
        own = mock.patch.dict(os.environ, {"FAKE_OWN_FOLDER": str(self.home / ".claude")})
        own.start()
        self.addCleanup(own.stop)
        store = self.stored()
        store["accounts"][0]["folder"], store["account"] = "", self.path(".claude-accounts/studio")
        self.settle(store)
        main = 'click "Account in use"', "see Main", 'click "Main"', 'until "agentAccount":"Main"', "run agent.focus", "wait 5"
        # It is chosen, and the editor closes before the next message.
        self.both((*say("say Red."), ENDS, *main, "wait 80"), (*say("say Blue."), ENDS, "wait 400"))
        self.assertEqual([self.project(self.folder)["account"], self.project(self.folder)["open"][0]["goesWith"], self.stored()["account"]], ["", "", ""])
        red, blue = self.both(self.WHERE, self.WHERE)
        self.assertIn("account .claude", red["agentLast"])
        self.assertEqual(self.project(self.folder)["open"][0]["account"], "")
        old = self.stored()
        for project in old["projects"].values():
            del project["account"]
        old["account"] = self.path(".claude-accounts/studio")
        for name, before in (("restart", None), ("file of before", old)):
            with self.subTest(name):
                if before:
                    self.settle(before)
                again = self.both(self.WHERE, self.WHERE, extra=("--ready", "nexteditor-test-ready"))
                self.assertEqual([(each["agentAccount"], each["agentSession"]) for each in again], [("Main", red["agentSession"]), ("Studio", blue["agentSession"])])
                self.assertIn("account .claude", again[0]["agentLast"])
                self.assertIn("account studio", again[1]["agentLast"])
                self.assertEqual([self.project(self.folder)["account"], self.project(self.other())["account"]], ["", self.path(".claude-accounts/studio")])
        self.assertEqual((len(self.transcripts()), self.sent("studio")), (1, 2))

    def test_project_without_a_choice_gets_the_last_one_of_the_person_and_keeps_it(self):
        self.assertEqual(self.window(self.folder, "wait 80")["agentAccount"], "Main")
        self.assertEqual(self.window(self.other(), *self.STUDIO)["agentAccount"], "Studio")
        self.assertEqual(self.window(self.other("third"), "wait 80")["agentAccount"], "Studio")
        self.assertEqual(self.window(self.folder)["agentAccount"], "Main")

    def test_choice_with_an_idle_conversation_is_kept_for_its_next_message(self):
        before = self.window(self.folder, *say("say Red."), ENDS, "wait 80", *self.STUDIO)
        after = self.window(self.folder, *self.WHERE)
        self.assertIn("account studio", after["agentLast"])
        self.assertIn(before["agentSession"], self.project(self.folder)["open"][0]["earlier"])

    def test_limit_changes_only_the_project_where_it_ended(self):
        self.accounts(main={"small": True}, studio={"small": False})
        self.scripts(t="pause 4|say One.|limit|say Two.")  # the other has its answer by then, because the limit is of the account
        done, calm = self.both((*say("do t"), "until I know", ENDS, "wait 60"), (*say("say Blue."), ENDS, "wait 800"))
        self.assertEqual((done["agentAccount"], calm["agentAccount"]), ("Studio", "Main"))
        self.account(".claude", used=0.1)
        again = self.both(self.WHERE, self.WHERE)
        self.assertEqual([each["agentAccount"] for each in again], ["Studio", "Main"])
        self.assertEqual([each["agentSession"] for each in again], [done["agentSession"], calm["agentSession"]])
        self.assertEqual(self.window(self.other("third"))["agentAccount"], "Main", "only a choice of the person counts for a new project")

    def test_file_of_before_gives_each_project_the_account_of_its_conversations(self):
        red = self.window(self.folder, *say("say Red."), ENDS, "wait 80")
        self.window(self.other(), "wait 80")
        store = self.stored()
        for project in store["projects"].values():
            project.pop("account", None)
        store["account"] = self.path(".claude-accounts/studio")
        key = next(key for key in store["projects"] if key.lower() == self.folder.as_posix().lower())
        store["projects"][key]["open"].append({"session": "", "account": "", "draft": "not sent", "tab": 9})
        store["projects"][key]["active"] = 1
        self.settle(store)
        fresh, talk = self.window(self.folder, "wait 80"), self.window(self.other(), "wait 80")
        self.assertEqual((fresh["agentAccount"], fresh["agentTabs"]), ("Main", 2))
        self.assertEqual(talk["agentAccount"], "Studio")
        kept = self.stored()
        self.assertEqual((kept["accounts"], kept["account"], kept["projects"][key]["account"]), (store["accounts"], store["account"], self.path(".claude")))
        self.assertEqual([(each["session"], each["draft"]) for each in kept["projects"][key]["open"]], [(red["agentSession"], ""), ("", "not sent")])

    def test_message_that_claude_did_not_take_is_in_the_box_again(self):
        (self.home / ".claude").mkdir(parents=True, exist_ok=True)
        holds = self.home / ".claude/holds"
        holds.touch()
        self.window(self.folder, *say("say Red."), "wait 80")
        self.assertEqual(self.window(self.folder, "wait 80")["agentDraft"], "say Red.")
        holds.unlink()
        self.window(self.folder, "run agent.focus", SEND, ENDS, "wait 80")
        self.assertEqual(self.window(self.folder, "wait 80")["agentDraft"], "")

    def test_window_waits_for_its_turn_and_keeps_what_another_wrote(self):
        self.window(self.folder, "wait 80")
        with ThreadPoolExecutor() as windows:
            with (self.store / "assistant.json.lock").open("w") as turn:
                if os.name != "nt":  # there an open file stops nobody
                    import fcntl
                    fcntl.flock(turn, fcntl.LOCK_EX)
                window = windows.submit(self.window, self.folder, *self.STUDIO, "see side/turn.txt", "wait 5")
                time.sleep(6)
                store = self.stored()
                self.assertEqual(self.project(self.folder)["account"], self.path(".claude"), "it wrote out of its turn")
                store["projects"]["X:/elsewhere"] = {"account": self.path(".claude-accounts/studio"), "active": 0, "open": []}
                store["accounts"].append({"name": "House", "folder": self.path(".claude-accounts/house"), "on": True})
                self.settle(store)
            self.write("turn.txt", "")  # the window goes on when it sees this one, however fast its frames are
            window.result()
        kept = self.stored()
        self.assertEqual(self.project(self.folder)["account"], self.path(".claude-accounts/studio"))
        self.assertEqual(kept["projects"]["X:/elsewhere"], store["projects"]["X:/elsewhere"])
        self.assertEqual([each["name"] for each in kept["accounts"]], ["Main", "Studio", "House"])


class FollowedAccountsTest(ProjectWindows):
    """An open window takes what another one changes in the accounts."""
    def stays(self, *steps):
        """A window in the first folder that shows its state and goes on with the steps, while the test does something in another one."""
        window = subprocess.Popen(editor.command("wait 20", *OPEN, "state", *steps, "state", folder=self.folder, extra=self.options()), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8")
        self.addCleanup(window.stdout.close)
        self.addCleanup(window.wait)
        self.addCleanup(window.kill)
        return window, json.loads(window.stdout.readline())

    def end_of(self, window):
        """What it showed after the first state."""
        states, lost = editor.read_states(window.communicate(timeout=120)[0])
        self.assertEqual((lost, window.returncode), ([], 0))
        return states

    def page(self, *names):
        return *say("/login"), f"until {json.dumps(names, separators=(',', ':'))}", 'until "agentLimits":2', "wait 10"

    def test_open_window_follows_the_switch_of_another_and_keeps_it(self):
        window, before = self.stays('until "agentAutomatic":true', *say("say Blue."), ENDS, "wait 100")
        self.assertTrue(self.window(self.other(), *self.page("Main in", "Studio in"), f'click "{AUTOMATIC}"', "wait 100")["agentAutomatic"])
        after = self.end_of(window)[-1]
        self.assertEqual((before["agentAutomatic"], after["agentAutomatic"], after["agentLast"]), (False, True, "Blue."))
        self.assertEqual(self.project(self.folder)["open"][0]["session"], after["agentSession"], "it saved")
        self.assertTrue(self.stored()["automatic"])

    def test_open_window_follows_the_list_of_another(self):
        window, _ = self.stays('until "Spare', *say("/login"), 'until ["Main in","House in","Spare in"]', "wait 60", 'click "More about Main"', "wait 5", 'click "Do not go on with it when a limit ends"', "wait 100")
        rename = 'click "More about Studio"', "wait 5", 'click "Rename"', "wait 5", "key ctrl+a", "type House", SEND, "wait 5"
        self.window(self.other(), *self.page("Main in", "Studio in"), *rename, 'click "Add account"', "wait 5", 'click "##new"', "type Spare", 'click "Add and log in"', 'until "Spare in"', "wait 100")
        self.assertEqual([each.split()[0] for each in self.end_of(window)[-1]["agentAccounts"]], ["Main", "House", "Spare"])
        self.assertEqual([(each["name"], each["on"]) for each in self.stored()["accounts"]], [("Main", False), ("House", True), ("Spare", True)])

    def test_account_that_another_window_took_out_stays_while_it_is_used(self):
        self.window(self.other(), "wait 80")  # with Main, before the choice of Studio is the last one
        window, _ = self.stays(*self.STUDIO, *say("say Blue."), ENDS, "wait 100", "state", 'until "agentAutomatic":true', "wait 100", "state", *say("remember | options"), 'until "agentLast":"model', ENDS, 'click "Account in use"', "see Main", 'click "Main"', 'until "agentAccount":"Main"', "run agent.focus", "wait 5", *say("say Red."), 'until "agentLast":"Red."', ENDS, 'until "agentAccounts":["Main in"]')
        json.loads(window.stdout.readline())
        self.window(self.other(), *self.page("Main in", "Studio in"), 'click "More about Studio"', "wait 5", 'click "Take it out of this list"', "wait 5", f'click "{AUTOMATIC}"', "wait 100")
        self.assertEqual([each["name"] for each in self.stored()["accounts"]], ["Main"])
        used, after = self.end_of(window)
        self.assertEqual((used["agentAccount"], len(used["agentAccounts"])), ("Studio", 2))
        self.assertIn("text: Blue.", after["agentLines"])
        self.assertTrue(any("account studio" in line for line in after["agentLines"]), after["agentLines"])
        self.assertEqual([each["name"] for each in self.stored()["accounts"]], ["Main"], "it did not come back")

    def test_what_changed_here_meanwhile_goes_over_what_another_window_saved(self):
        window, _ = self.stays(*self.page("Main in", "Studio in"), "state", 'click "More about Studio"', "wait 5", 'click "Do not go on with it when a limit ends"', 'until "Studio in off"', "state", 'until "agentAutomatic":true', "wait 100")
        window.stdout.readline()
        with (self.store / "assistant.json.lock").open("w", encoding="utf-8"):  # so it can neither read nor write
            window.stdout.readline()
            store = self.stored()
            main, studio = store["accounts"]
            self.settle({**store, "automatic": True, "accounts": [main, {**studio, "name": "House"}, {"name": "Spare", "folder": self.path(".claude-accounts/spare"), "on": True}]})
        self.assertEqual([each.split()[0] for each in self.end_of(window)[-1]["agentAccounts"]], ["Main", "House", "Spare"])
        kept = self.stored()
        self.assertEqual(([(each["name"], each["on"]) for each in kept["accounts"]], kept["automatic"]), ([("Main", True), ("House", False), ("Spare", True)], True))

    def test_login_in_another_window_counts_here_too(self):
        self.account(".claude-accounts/studio", **{"in": False})
        window, _ = self.stays(*say("/login"), 'until ["Main in","Studio out"]', "state", 'until "Studio in"')
        window.stdout.readline()
        self.window(self.other(), *say("/login"), 'until ["Main in","Studio out"]', "see Log in", "wait 10", 'click "Log in"', 'until "Studio in"', "wait 100")
        self.assertEqual(self.end_of(window)[-1]["agentAccounts"], ["Main in", "Studio in"])


class PanelTest(AgentTest):
    # The conversation is a tab: notes.txt dragged over it, in the middle of its group, leaves it behind.
    COVER = 'drag "center/notes.txt" 1280 500', "wait 5"

    def test_tab_goes_to_the_group_of_the_files_and_out_again(self):
        together, apart = self.panel('drag "center2/agent:1:1" "center/notes.txt"', "wait 10", 'click "center/agent:1:1"', "wait 5", *say("seen"), ENDS, "state", "run view.split-right", "wait 10")
        self.assertEqual((together["layout"], together["groups"], together["document"], together["agentLast"]), ("1", [["agent:1", NOTES]], "agent:1", '[Open in the editor: "notes.txt"]'))
        self.assertEqual((apart["layout"], apart["groups"], apart["agentLines"]), ("row[1,2]", [[NOTES], ["agent:1"]], together["agentLines"]))

    def test_tab_behind_another_is_as_the_person_left_it_the_next_time(self):
        hidden = self.panel(*self.COVER)[-1]
        self.assertEqual((hidden["agentSeen"], hidden["document"]), (False, NOTES))
        again, shown = self.play("state", "run tools.agent", "wait 5", "state", extra=self.options())
        self.assertEqual((again["agentSeen"], again["document"], shown["agentSeen"], shown["document"]), (False, NOTES, True, "agent:1"))

    def test_answer_goes_on_while_the_panel_is_hidden(self):
        hidden, back = self.talk("say begun|pause 1|say end", 'until "agentLast":"begun"', *self.COVER, ENDS, "state", "run agent.focus", "wait 5")
        self.assertEqual((hidden["agentSeen"], hidden["agentLast"], hidden["agentUnread"]), (False, "end", 1))
        self.assertEqual((back["agentSeen"], back["agentUnread"]), (True, 0))

    def test_pages_open_and_escape_goes_back_to_the_message(self):
        pages = {"/context": "context", "/mcp": "servers", "/usage": "accounts", "/rewind": "rewind"}
        states = self.panel(*say("say hi"), ENDS, *(step for command in pages for step in (*say(command), "wait 5", "state", "key escape", "wait 5", "type back", "wait 3", "state", "key ctrl+a", "key delete")))
        for (command, page), opened, back in zip(pages.items(), states[::2], states[1::2], strict=False):
            with self.subTest(command=command):
                self.assertEqual((opened["agentPage"], back["agentPage"], back["agentDraft"]), (page, "chat", "back"))

    def test_server_that_failed_is_connected_again(self):
        self.panel(*say("say hi"), ENDS, *say("/mcp"), 'wait 100', 'click "Connect again"', "wait 100")
        self.assertEqual(self.asked("mcp_reconnect"), [{"subtype": "mcp_reconnect", "serverName": "weather"}])


def picture(width, height):
    """A grey PNG of this size."""
    def part(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)) + part(b"IDAT", zlib.compress((b"\0" + b"\x80" * width) * height)) + part(b"IEND", b"")


def long_step(name, **more):
    return "tool Bash " + json.dumps({"command": "make", "description": name, "answer": "\n".join(f"line {number}" for number in range(40)), **more})


class TokensTest(AgentStepsInWorkTest):
    """How much the conversation and each agent used: every message once, and the output as the file of the agent has it."""
    test_steps_of_the_agents_come_live_with_their_faces_and_can_be_filtered = test_each_agent_has_a_face_of_its_own_and_always_the_same = None
    test_agents_that_ended_leave_no_chip_and_keep_their_steps = test_an_agent_that_the_answer_waited_for_leaves_no_chip = test_the_way_back_to_all_stays_when_the_last_agent_ends = None
    FARM = '"name":"farm","in":20956,"out":1230,"cache":14000'

    def used(self, state):
        return {each["name"]: (each["in"], each["out"], each["cache"], each["working"]) for each in state["agentTokens"]}

    def test_each_message_counts_once_with_its_whole_output(self):
        works, done = self.wide(agent("farm", seconds=3) + "|say begun", "until " + self.FARM, ENDS, "state", 'until "agentLast":"farm ended"', ENDS, "wait 10", 'until "name":"farm","in":21958,"out":1300', "state")
        self.assertEqual(self.used(works), {"main": (100, 50, 1000, False), "farm": (20956, 1230, 14000, True)})
        self.assertEqual(self.used(done), {"main": (200, 100, 2000, False), "farm": (21958, 1300, 48954, False)})

    def test_claude_reads_them_in_the_status_of_the_editor(self):
        # As the session that watches over the agents does, with the tool of the editor.
        done = self.wide(agent("farm", seconds=60) + "|pause 1.5|use status {}", 'until "It answered: ', ENDS, "state")[-1]
        self.assertIn(self.FARM, done["agentLast"].replace(" ", ""))


class WorkStaysStillTest(AgentTest):
    """What the person looks at in the work does not jump while the results of the tools arrive."""
    FILL = "|".join(long_step(f"Step {number}") for number in range(30))
    COMES = "|".join(long_step(f"Late step {number}", seconds=0.3, **more) for number, more in enumerate([{}, {"picture": "big.png"}, {}, {"picture": "big.png"}]))

    def frames(self, *steps, script=None):
        """How the work was in each frame while the last results came: the end of the steps under the window, the first row and its top."""
        (self.folder / "big.png").write_bytes(picture(800, 600))
        self.scripts(t=script or f"{self.FILL}|pause 3|{self.COMES}|pause 0.5|say done")
        self.forget()
        before, after = self.play("run agent.focus", "wait 5", *say("do t"), "until " + ",".join(['"main: tool Bash"'] * 30), "wait 20", *steps, "state", ENDS, "wait 10", "state", extra=self.options())[-2:]
        self.assertEqual((before["agentWork"], before["agentAnswering"]), ("column", True))
        self.assertEqual(before["agentWorkRows"].count("main: tool Bash"), 30)
        last = before["agentWorkFrames"][-1]
        return last, [each for each in after["agentWorkFrames"] if each[0] >= last[0]]

    def test_the_end_is_shown_in_the_same_frame_in_which_a_result_comes(self):
        last, frames = self.frames()
        self.assertGreater(len(frames), 4)
        self.assertEqual({each[1] for each in frames}, {last[1]}, frames)

    def test_who_scrolled_up_stays_at_the_same_step(self):
        last, frames = self.frames('move "Fold Bash"', "wheel 5", "wait 20")
        self.assertGreater(last[1], 100)
        self.assertEqual({(first, top) for _, _, first, top in frames}, {(last[2], last[3])}, frames)
        self.assertGreater(frames[-1][1], last[1])  # and what came is below

    def test_what_changes_over_the_steps_in_sight_does_not_push_them(self):
        # The agent began before the steps that fill the column, so its tool, opened by the person, gets its answer over them.
        last, frames = self.frames('move "Fold Bash"', "wheel 99", "wait 20", 'click "Fold Bash"', "wait 10", "wheel -4", "wait 20", script=agent("farm", seconds=9) + f"|pause 0.5|{self.FILL}|pause 10|say done")
        self.assertGreater(last[1], 100)
        self.assertEqual({(first, top) for _, _, first, top in frames}, {(last[2], last[3])}, frames)

    def test_the_end_stays_in_sight_when_the_last_chip_goes_away(self):
        self.scripts(t=f"{self.FILL}|{agent('farm', seconds=4)}|say begun")
        works, done = self.play("run agent.focus", "wait 5", *say("do t"), 'until "farm: tool Bash"', ENDS, "wait 20", "state", 'until "agentLast":"farm ended"', ENDS, "wait 10", "state", extra=self.options())
        self.assertEqual((works["agentChips"], done["agentChips"]), (["All", "Main", "farm"], []))
        last = works["agentWorkFrames"][-1]
        self.assertEqual({each[1] for each in done["agentWorkFrames"] if each[0] >= last[0]}, {last[1]}, done["agentWorkFrames"][-12:])

    def test_the_steps_come_back_after_a_page_was_open_for_longer_than_a_minute(self):
        # ImGui frees what it keeps of a window that was not drawn for a minute, and its stack of names is then empty.
        self.scripts(t=f"{self.FILL}|say done")
        rows = "until " + ",".join(['"main: tool Bash"'] * 30)
        page, back = self.play("run agent.focus", "wait 5", *say("do t"), rows, ENDS, *say("/usage"), "wait 5", "state", "later 61", "see Back to the conversation", 'click "Back to the conversation"', "wait 10", "state", extra=self.options())
        self.assertEqual((page["agentPage"], back["agentPage"], back["agentWork"]), ("accounts", "chat", "column"))
        self.assertEqual(back["agentWorkRows"], page["agentWorkRows"])
        self.assertEqual(back["agentWorkFrames"][-1][1:], page["agentWorkFrames"][-1][1:], "the steps are where they were")

    def test_a_step_is_closed_until_the_person_opens_it(self):
        (self.folder / "big.png").write_bytes(picture(800, 600))
        self.scripts(t=long_step("Alone", picture="big.png") + "|say done")
        closed, opened = self.play("run agent.focus", "wait 5", *say("do t"), ENDS, "wait 10", "names", 'click "Fold Bash"', "wait 10", "names", extra=self.options())
        self.assertIn("Picture", [each[1] for each in closed["names"]])
        self.assertNotIn("34 more lines", [each[1] for each in closed["names"]])
        self.assertIn("34 more lines", [each[1] for each in opened["names"]])


class ChatAndWorkTest(AgentTest):
    """The chat has what the person and Claude say, and the work beside it has the tools and the thoughts."""
    SCRIPT = 'think First the notes|tool Grep {"pattern": "two", "answer": "notes.txt:2"}|say The reference is `ref.png`.'

    def setUp(self):
        super().setUp()
        (self.folder / "ref.png").write_bytes(base64.b64decode(PICTURE))
        self.scripts(t=self.SCRIPT)

    def names(self, state):
        return [each[1] for each in state["names"]]

    def test_a_wide_panel_has_the_work_in_a_column_at_the_right(self):
        # Without a document the panel has the middle of the window.
        talked, wide, hidden = self.play("run agent.focus", "wait 5", *say("do t"), ENDS, "wait 10", "state", "names", 'click "Hide the work"', "wait 5", "state", extra=self.options())[-3:]
        self.assertEqual((talked["agentWork"], hidden["agentWork"]), ("column", "hidden"))
        self.assertIn("Fold Grep", self.names(wide))
        self.assertIn("Work of this message", self.names(wide))
        self.assertIn("ref.png", self.names(wide))

    def test_a_picture_is_shown_also_when_its_path_has_spaces(self):
        # As other models write it: a link with the spaces, with %20, between < and >, in code, and with a title.
        place = self.folder / "Swamp Dragon"
        place.mkdir()
        links = {"a 1.png": "[The saddle](Swamp Dragon/a 1.png)", "b.png": "[The saddle](Swamp%20Dragon/b.png)", "c.png": "[The saddle](<Swamp Dragon/c.png>)",
                 "d.png": "`Swamp Dragon/d.png`", "e.png": f"[The saddle](file:///{place.as_posix().replace(' ', '%20')}/e.png)"}
        for name, link in links.items():
            with self.subTest(link=link):
                (place / name).write_bytes(picture(80, 60))
                self.scripts(t=f"say {link}")
                shown = self.play("run agent.focus", "wait 5", *say("do t"), ENDS, "wait 10", "names", extra=self.options())[-1]
                self.assertTrue(any(each.replace("\\", "/").endswith("Swamp Dragon/" + name) for each in self.names(shown)), self.names(shown))

    def test_a_narrow_panel_shows_the_work_in_place_of_the_chat(self):
        # The group of the conversation, at the right of the notes, made narrow; a click on its tab gives it the keyboard again.
        narrow = 'drag "##workbench/##group-edge" 1300 500', "wait 5", 'click "center2/agent:1:1"', "wait 5"
        chat, work = self.panel(*narrow, *say("do t"), ENDS, "wait 10", "names", 'click "Work of this message"', "wait 10", "names")[-3:-1]
        self.assertNotIn("Fold Grep", self.names(chat))
        self.assertIn("ref.png", self.names(chat))
        self.assertIn("Fold Grep", self.names(work))
        back = self.panel(*narrow, *say("do t"), ENDS, 'click "Work of this message"', "wait 10", 'click "Turn do t"', "wait 10")[-1]
        self.assertEqual(back["agentWork"], "hidden")

    def test_what_the_person_did_not_write_goes_to_the_work(self):
        relays = [{"text": 'Another Claude session sent a message:\n<agent-message from="workbench-groups">\nThe report.\n</agent-message>\n\nThat "other Claude session" is an agent working inside this same session.'},
                  {"text": '<agent-message from="agent-layout">\nDone.\n</agent-message>'},
                  {"text": '<task-notification>\n<task-id>a1</task-id>\n<summary>Agent "r6" finished</summary>\n</task-notification>', "origin": {"kind": "task-notification"}},
                  {"text": "[SYSTEM NOTIFICATION - NOT USER INPUT]\nA background task ended."},
                  {"text": "Another Claude session sent a message: hi", "origin": {"kind": "peer", "from": "empty-center"}, "isMeta": True}]
        self.scripts(t="|".join("relay " + json.dumps(each) for each in relays) + "|say done")
        done = self.panel(*say("do t"), ENDS, "wait 10")[-1]
        self.assertEqual([line for line in done["agentLines"] if line.startswith("person:")], ["person: do t"])
        self.assertEqual(len([line for line in done["agentLines"] if line.startswith("relayed:")]), 5)
        self.assertEqual(done["agentLast"], "done")
        names = self.panel(*say("do t"), ENDS, "wait 10", 'click "Show the work"', "wait 10", "names")[-2]["names"]
        self.assertIn("From workbench-groups", [each[1] for each in names])
        self.assertIn("From agent-layout", [each[1] for each in names])

    def test_report_of_an_agent_has_its_name_and_reads_as_text(self):
        report = {"text": "<task-notification>\n<task-id>a1</task-id>\n<summary>Agent finished</summary>\n<result>Found **two** errors.</result>\n</task-notification>", "origin": {"kind": "task-notification"}, "of": "castle"}
        self.forget()
        self.scripts(t=agent("castle", seconds=60) + "|relay " + json.dumps(report) + "|say done")
        done = self.play("run agent.focus", "wait 5", *say("do t"), 'until "agentLast":"done"', "wait 30", 'click "From castle"', "wait 5", 'move "From castle"', "wait 5",
                         'click "Copy this message"', "wait 5", 'click "##message"', "key ctrl+v", "wait 5", "state", extra=self.options())[-1]
        self.assertEqual(done["agentDraft"], "Found **two** errors.")

    def test_what_claude_code_writes_for_itself_is_not_of_the_person(self):
        own = ["Stop hook feedback:\nThe tests did not run.", "Continue from where you left off.", "[Image: source: C:/pictures/ref.png]", "Base directory for this skill: C:/skills/paint"]
        self.scripts(t="|".join("relay " + json.dumps({"text": text, "isMeta": True}) for text in own) + "|say done")
        self.assertEqual(self.panel(*say("do t"), ENDS)[-1]["agentLines"], ["person: do t", "text: done"])


class TopTest(AgentTest):
    """The conversation in front has its buttons and its account in the row of the tabs, and no row of its own."""
    NARROW = 'drag "##workbench/##group-edge" 1300 500', "wait 5", 'click "center2/agent:1:1"', "wait 5"

    def places(self, state, block="center2"):
        return {name: where for panel, name, *where in state["names"] if panel == block}

    def test_buttons_and_account_are_in_the_row_of_the_tabs(self):
        self.scripts(t="say done")
        places = self.places(self.panel(*say("do t"), ENDS, "wait 10", "names")[-2])
        row = [places[name] for name in ("Show the work", "Conversations of before", "New conversation", "More", "Account", "Split Editor Right")]
        self.assertEqual([x for x, _ in row], sorted(x for x, _ in row))
        self.assertEqual({y for _, y in row}, {row[0][1]})

    def test_a_narrow_group_has_the_buttons_in_the_menu(self):
        self.scripts(t="say done")
        closed, opened, work = self.panel(*self.NARROW, *say("do t"), ENDS, "wait 10", "names", 'click "More"', "wait 5", "names", 'click "Show the work"', "wait 5")[-3:]
        self.assertNotIn("Show the work", self.places(closed))
        self.assertLess(self.places(closed)["More"][0], self.places(closed)["Account"][0])
        self.assertLessEqual({"Show the work", "Conversations of before", "New conversation"}, {each[1] for each in opened["names"]})
        self.assertEqual(work["agentWork"], "page")

    def test_a_long_title_leaves_the_button_that_closes_the_tab_in_sight(self):
        steps = [step for name in "abc" for step in (NEW, "wait 5", *say(f"say {name} long title of a conversation"), ENDS)]
        places = self.places(self.panel(*self.NARROW, *steps, "wait 10", "names")[-2])
        self.assertLess(places["Close. The conversation stays in the list"][0], places["More"][0])

    def test_the_keyboard_goes_to_the_panel_after_a_click_beside_the_tabs(self):
        stopped = self.talk("say Begun.|wait", 'until "agentLast":"Begun."', 'click "Show the work"', "wait 10", "key escape", ENDS)[-1]
        self.assertFalse(stopped["agentAnswering"])


class CompactionTest(AgentTest):
    """Of a conversation that was compacted people see the notice, and never the summary that Claude Code wrote for itself."""
    LINES = ["person: do t", "text: Before.", "notice: The conversation was compacted. It had 369k tokens", "text: After."]
    WORK = 'tool Bash {"command": "make", "description": "Builds"}'

    def test_summary_is_not_shown_live_nor_when_the_conversation_opens_again(self):
        live = self.talk("say Before.|compact|say After.", ENDS)[-1]
        again = self.panel('until "agentLast":"After."')[-1]
        self.assertEqual(live["agentLines"], self.LINES)
        self.assertEqual(again["agentLines"], self.LINES)

    def test_work_goes_on_by_itself_after_a_summary_in_the_middle_of_it(self):
        """In one turn, with no message, card or question of the person between, and what the person types meanwhile stays in the box."""
        script = "context 498000|" + self.WORK + "|say Half.|compact|pause 2|" + self.WORK + "|say All is done."
        middle, names, done = self.talk(script, 'until "notice: The conversation was compacted. It had 498k tokens"', "type my next idea", "wait 5", "state", "names", ENDS, "wait 5")
        self.assertEqual((middle["agentAnswering"], middle["agentWaiting"], middle["agentDraft"]), (True, 0, "my next idea"))
        self.assertFalse({"Begin afresh", "Not now"} & {each[1] for each in names["names"]})
        self.assertEqual(done["agentLines"], ["person: do t", "text: Half.", "notice: The conversation was compacted. It had 498k tokens", "text: All is done."])
        self.assertEqual((done["agentAnswering"], done["agentWaiting"], done["agentQueue"], done["agentDraft"]), (False, 0, 0, "my next idea"))
        self.assertEqual((done["agentTabs"], done["agentSession"], done["agentSteps"]), (1, middle["agentSession"], ["Bash done", "Bash done"]))
        self.assertEqual((self.processes(), len(self.transcripts())), (1, 1))

    def test_summary_of_an_agent_is_not_in_its_conversation(self):
        opened = self.talk(agent("farm", seconds=60, compacts=True) + "|say begun", 'until "agentRunning":["farm: Running the tests"]', ENDS, 'click "farm"', "wait 10")[-1]
        self.assertEqual(opened["agentPageLines"], ["person: Look at all of it.", "text: I look first.", "tool: Bash"])

    def test_summary_is_never_the_title(self):
        self.talk("compact|say After.", ENDS, *say("say More."), ENDS)
        file, = self.transcripts()
        records = [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()]
        start = next(i for i, each in enumerate(records) if each.get("subtype") == "compact_boundary")
        file.write_text("".join(json.dumps(each) + "\n" for each in records[start:] if each["type"] in ("system", "user", "assistant")), encoding="utf-8")
        self.forget()
        self.assertEqual(self.panel(HISTORY, 'until "agentHistory":["')[-1]["agentHistory"], ["say More."])


MESSAGE = "\n".join(["Olá, equipe! 👋", "", "A versão nova está pronta 🚀 — é só baixar:", "  https://example.com/a/very/long/address/that/has/no/space/in/it/and/goes/on/after/the/edge/of/the/box", *(f"{number}. Linha com acentos: ação, coração, três" for number in range(5, 25)), "Fim da mensagem"])
MAY_SEND = "ask AskUserQuestion " + json.dumps({"questions": [{"question": "May I send this text?", "header": "Message", "multiSelect": False, "options": [
    {"label": "Send", "description": "As it is, to the group of the team", "preview": MESSAGE},
    {"label": "Send the short one", "description": "Only the first line", "preview": "Olá, equipe!"},
    {"label": "Do not send", "description": "Nothing leaves this computer"}]}]})


class QuestionPreviewTest(AgentTest):
    """The text that comes with an option of a question: a message to send, a drawing of a screen, code."""
    def ask(self, *steps, size="1600x1000", script=MAY_SEND):
        return self.talk(script, ASKS, "wait 5", "state", *steps, extra=("--size", size))

    def middle(self, state):
        left, top, width, height = state["agentPreview"]["box"]
        return f"{left + width / 2:.0f} {top + height / 2:.0f}"

    def test_preview_follows_the_keys(self):
        first, second, none, other, done = self.ask("key downarrow", "wait 5", "state", "key downarrow", "wait 5", "state", "key downarrow", "wait 5", "state", "key uparrow", "key uparrow", "wait 5", "key enter", ENDS)
        self.assertEqual((first["agentPreview"]["of"], first["agentPreview"]["text"]), ("Send", MESSAGE))
        self.assertEqual((second["agentPreview"]["of"], second["agentPreview"]["text"]), ("Send the short one", "Olá, equipe!"))
        self.assertEqual([each["agentPreview"]["of"] for each in (none, other)], ["Send", "Send"])
        self.assertEqual(first["agentPreview"]["box"], second["agentPreview"]["box"])  # nothing moves under the mouse
        self.assertEqual(json.loads(done["agentLast"].removeprefix("It answered: ")), {"May I send this text?": "Send the short one"})
        self.assertIsNone(done["agentPreview"])

    def test_all_of_a_long_preview_can_be_read_and_copied(self):
        for size in ("1600x1000", "760x900"):
            with self.subTest(size=size):
                state = self.ask(size=size)[0]
                self.assertGreater(state["agentPreview"]["scroll"][1], 0)
                left, top, width, height = state["agentPreview"]["box"]
                read, copied = self.ask(f"move {self.middle(state)}", *["wheel -20", "wait 5"] * 4, "state", f"drag {left + width / 2:.0f} {top + height - 15:.0f} {left + 9:.0f} {top + height - 15:.0f}", "wait 3", "key ctrl+c", "wait 5", size=size)[1:]
                self.assertEqual(*read["agentPreview"]["scroll"])
                self.assertEqual(copied["agentPreview"]["copied"], "Fim da mensagem")
                self.assertEqual(copied["agentWaiting"], 1)

    def test_preview_is_beside_the_options_or_under_them(self):
        for size, is_beside in (("1600x1000", True), ("760x900", False)):
            with self.subTest(size=size):
                state, names, _ = self.ask("names", size=size)
                options = {name: (x, y) for _, name, x, y in names["names"]}
                left, top, width, height = state["agentPreview"]["box"]
                (x, first), (_, last) = options["Send"], options["Do not send"]
                self.assertEqual((left > x, top > last), (is_beside, not is_beside))
                edge = state["window"]
                self.assertTrue(first < top + height < edge[3] - edge[1] and left + width < edge[2] - edge[0])

    def test_mouse_that_rests_on_an_option_shows_its_preview(self):
        comes = 'until "agentPreview":{"of":"Send the short one"'
        shown, rests, passes, writes, reads, done = self.ask(
            "move 5 5", "wait 3", 'move "Send the short one"', comes, "state", 'move "Send"', 'move "Do not send"', "move 5 5", "wait 20", "state",
            "key downarrow", "key downarrow", "wait 3", "type No,", "wait 3", "state", 'move "Send the short one"', comes, "state", "type thanks", "wait 3", "key enter", ENDS)
        self.assertEqual([each["agentPreview"]["of"] for each in (shown, rests, passes, writes, reads)], ["Send", "Send the short one", "Send the short one", "Send", "Send the short one"])
        self.assertEqual(json.loads(done["agentLast"].removeprefix("It answered: ")), {"May I send this text?": "No,thanks"})  # the mouse did not take the keys away

    def test_question_without_preview_has_none(self):
        self.assertIsNone(self.ask(script=TWO_QUESTIONS)[0]["agentPreview"])


EMOJI = Path(os.environ.get("SystemRoot", "C:/Windows")) / "Fonts/seguiemj.ttf" if os.name == "nt" else Path("/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf")


@unittest.skipUnless(EMOJI.is_file(), "this computer has no emoji")
class EmojiTest(AgentTest):
    """The emoji of the system in their colours, where a "?" was."""
    SIGNS = "👋 ✅ ❤️ 👍🏽 👨‍👩‍👧 ✅"

    def question(self, preview, *steps):
        """The states of a question that shows this text."""
        ask = {"question": "Send it?", "header": "Message", "multiSelect": False, "options": [{"label": "Send", "description": "", "preview": preview}, {"label": "No", "description": ""}]}
        return self.talk("ask AskUserQuestion " + json.dumps({"questions": [ask]}), ASKS, "wait 5", "state", *steps)

    def greens(self, answer):
        """How many pixels of the window are as green as the box of a check mark, with this answer in the chat."""
        shot = self.folder / "shot.png"
        self.talk(f"say {answer}", ENDS, "wait 5", f"shot {shot}", "wait 5", extra=("--size", "1000x600"))
        step, rows = pixels(shot, 600)
        return sum(green > max(red, blue) + 40 for row in rows for red, green, blue in zip(row[::step], row[1::step], row[2::step], strict=True))

    def test_arrow_is_no_letter_that_is_missing(self):
        """The counts of tokens have arrows, and the usual face of Ubuntu has none."""
        def lit(answer):
            shot = self.folder / "shot.png"
            self.talk(f"say {answer * 60}", ENDS, "wait 5", f"shot {shot}", "wait 5", extra=("--size", "1000x600"))
            return sum(value > 150 for row in pixels(shot, 600)[1] for value in row)
        self.assertGreater(abs(lit("\u2191") - lit("\ufffd")), 3000)

    def test_emoji_are_drawn_in_their_colours(self):
        self.assertGreater(self.greens("Ready ✅"), self.greens("Ready x") + 50)

    def test_font_of_the_system_is_opened_with_the_first_emoji(self):
        plain = self.talk("say Olá… it’s “ready” — 日本", ENDS, "wait 5", "state")[0]
        self.assertEqual(plain["emoji"], {"open": False, "drawn": 0, "coloured": 0})
        shown = self.talk("say Ready 🚀", ENDS, "wait 5", "state")[0]
        self.assertTrue(shown["emoji"]["open"])
        self.assertGreater(shown["emoji"]["coloured"], 0)

    def test_copied_text_keeps_every_part_of_an_emoji(self):
        left, top, width, height = self.question(self.SIGNS)[0]["agentPreview"]["box"]
        y = top + height / 2
        copied = self.question(self.SIGNS, f"drag {left + width / 2:.0f} {y:.0f} {left + 2:.0f} {y:.0f}", "wait 3", "key ctrl+c", "wait 5")[-1]
        self.assertEqual(copied["agentPreview"]["copied"], self.SIGNS)

    def test_click_in_code_finds_its_place_among_emoji(self):
        """An emoji has the width of two letters there. A tone of skin and the form of a sign have none."""
        signs = ["👋", "👍🏽", "❤️"] * 20
        self.write("plain.txt", ("x" * 120 + "\n") * 40)
        self.write("signs.txt", ("".join(signs) + "\n") * 40)
        for x in (600, 655, 703):
            with self.subTest(x=x):
                plain, among = (self.play(f"open {name}.txt", "wait 10", f"click {x} 400", "wait 3", "type |", "wait 5", "state")[0]["lineText"] for name in ("plain", "signs"))
                self.assertGreater(plain.index("|"), 4)
                self.assertEqual(among.split("|")[0], "".join(signs[:(plain.index("|") + 1) // 2]))


if __name__ == "__main__":
    unittest.main()
