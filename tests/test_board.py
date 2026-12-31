"""Checks the board: what waits for the person, and that only the person answers.

Build first (zig build), then in this folder: python -m unittest test_board
"""
import json
import subprocess
import unittest

from editor import PROGRAM, ROOT, nexteditor, on_windows, wait_until
from test_agent import (
    CLAUDE,
    ENDS,
    NEW,
    OPEN,
    SPIN,
    AgentTest,
    agent,
    background,
    own,
    say,
)

COLOUR = {"id": "colour", "text": "Which colour for the boat?", "detail": "Both are ready.", "options": ["Red", "Blue"]}
NAME = {"id": "name", "text": "What is the name of the harbour?"}
# The page takes no click for what came less than half a second before.
BOARD = ("run tools.board", "later 1", "wait 5")
SENT = ("later 5", "wait 20")
REFUSED = "The board is for the person"
OPEN_CHAT = ("run agent.focus", "wait 5")


def sent(item, answer):
    """Until the conversation has the answer and ended its turn. On a busy computer it is still read when the seconds are over, and then the answer waits."""
    return "later 5", f"until {item['text']}: {answer}", ENDS


def opens(item):
    return f'click "{item["text"]}"', "wait 5"


class BoardBase(AgentTest):
    def board(self, *then, extra=(), more="", **given):
        """One conversation puts this on the board, and then the steps run in front of it."""
        return self.talk(own("board", **given) + more + "|say put", ENDS, *BOARD, *then, extra=extra)

    def said(self):
        """What the person said to the conversation, without the script that began it."""
        return [text for file in self.transcripts() for text in self.texts(file.stem) if "on the board" in text]

    def kept(self):
        return json.loads(next((self.store / "boards").glob("*.json")).read_text(encoding="utf-8"))

    def answers(self):
        return [item["answer"] for item in self.kept()["parts"][0]["waiting"]]


class BoardTest(BoardBase):
    def test_it_shows_what_a_conversation_gives(self):
        state = self.board(waiting=[COLOUR, NAME], queue=["Paint the boat", "Open the harbour"], lines=[{"text": "Paint: 3 of 4 cans", "look": "warning"}])[-1]
        self.assertEqual((state["boardWaiting"], state["boardItems"], state["boardQueue"], state["agentLast"]), (2, 2, 2, "put"))

    def test_only_the_lists_that_are_given_change(self):
        state = self.board(waiting=[COLOUR], queue=["One"], more="|" + own("board", queue=["One", "Two"]))[-1]
        self.assertEqual((state["boardWaiting"], state["boardQueue"]), (1, 2))

    def test_mistake_changes_nothing(self):
        state = self.board(waiting=[COLOUR], queue=["One"], more="|" + own("board", queue=[], waiting=[COLOUR, COLOUR]))[-1]
        self.assertEqual((state["boardWaiting"], state["boardQueue"]), (1, 1))

    def test_agents_at_work_come_by_themselves(self):
        state = self.talk('agent {"name": "tide", "seconds": 60}|say begun', 'until "agentLast":"begun"', *BOARD, "names")
        self.assertEqual((state[-1]["boardAgents"], state[-1]["boardWork"]), (1, ["Checks the tide: Bash  Runs the tests"]), "what the agent is for, and not its name")
        self.assertIn("Checks the tide", [each[1] for each in state[0]["names"]])

    def test_answers_of_one_moment_go_as_one_message(self):
        state = self.board(*opens(COLOUR), 'click "Blue"', *opens(NAME), 'click "Answer"', "type Porto Azul", 'click "Send"', "wait 5", "state", *sent(NAME, "Porto Azul"), waiting=[COLOUR, NAME])
        self.assertEqual([each["boardWaiting"] for each in state], [0, 0])
        self.assertEqual(self.said(), [f"My answers on the board:\n- {COLOUR['text']}: Blue\n- {NAME['text']}: Porto Azul"])

    def test_enter_sends_an_own_text(self):
        self.board(*opens(NAME), 'click "Answer"', "type Porto Azul", "key enter", *sent(NAME, "Porto Azul"), waiting=[NAME])
        self.assertEqual(self.said(), [f"My answers on the board:\n- {NAME['text']}: Porto Azul"])

    def test_answer_can_be_changed(self):
        self.board(*opens(COLOUR), 'click "Blue"', *sent(COLOUR, "Blue"), *opens(COLOUR), 'click "Red"', *sent(COLOUR, "Red"), waiting=[COLOUR])
        self.assertEqual([text.rsplit(": ", 1)[1] for text in self.said()], ["Blue", "Red"])

    def test_changed_mind_before_it_goes_out_is_one_message(self):
        self.board(*opens(COLOUR), 'click "Blue"', *opens(COLOUR), 'click "Red"', *sent(COLOUR, "Red"), waiting=[COLOUR])
        self.assertEqual([text.rsplit(": ", 1)[1] for text in self.said()], ["Red"])

    def test_conversation_at_work_gets_the_answer_once(self):
        script = own("board", waiting=[COLOUR]) + "|say put|pause 4"
        sent, done = self.talk(script, 'until "agentLast":"put"', *BOARD, *opens(COLOUR), 'click "Blue"', *SENT, "state", 'until "agentQueue":0', ENDS)
        self.assertEqual((sent["agentAnswering"], sent["agentQueue"], done["agentQueue"]), (True, 1, 0))
        self.assertEqual(len(self.said()), 1)

    def test_same_question_again_keeps_the_answer(self):
        waiting = [COLOUR, NAME]
        self.scripts(again=own("board", waiting=waiting) + "|" + own("board", waiting=waiting) + "|say same", other=own("board", waiting=[{**COLOUR, "options": ["Green"]}, NAME]) + "|say other")
        same, other = self.board(*opens(COLOUR), 'click "Blue"', *sent(COLOUR, "Blue"), "run agent.focus", "wait 5", *say("do again"), 'until "agentLast":"same"', *BOARD, "state",
                                 "run agent.focus", "wait 5", *say("do other"), 'until "agentLast":"other"', *BOARD, waiting=waiting)
        self.assertEqual((same["boardWaiting"], other["boardWaiting"]), (1, 2))
        self.assertEqual(len(self.said()), 1)

    def test_removed_one_stays_away_and_costs_no_message(self):
        self.scripts(again=own("board", waiting=[COLOUR, NAME]) + "|say same", other=own("board", waiting=[{**COLOUR, "text": "Which colour for the sail?"}, NAME]) + "|say other")
        gone, same, other = self.board(*opens(COLOUR), "later 1", "wait 5", 'click "Remove"', "wait 5", "state", "run agent.focus", "wait 5", *say("do again"), 'until "agentLast":"same"', *BOARD, "state",
                                       "run agent.focus", "wait 5", *say("do other"), 'until "agentLast":"other"', *BOARD, waiting=[COLOUR, NAME])
        self.assertEqual([state["boardItems"] for state in (gone, same, other)], [1, 1, 2])
        self.assertEqual(self.said(), [])
        self.assertEqual(self.kept()["parts"][0]["removed"], [f"{COLOUR['id']}\n{COLOUR['text']}"])

    def test_it_comes_back_after_a_restart(self):
        self.board(*opens(COLOUR), 'click "Blue"', *sent(COLOUR, "Blue"), *opens(NAME), 'click "Answer"', "type Cape", "wait 1", waiting=[COLOUR, NAME], queue=["One"])
        self.assertEqual([(item["draft"], item["answer"], item["sent"]) for item in self.kept()["parts"][0]["waiting"]], [("", "Blue", True), ("Cape", "", False)])
        state = self.play(*BOARD, *opens(NAME), 'click "Send"', *sent(NAME, "Cape"), "state", extra=self.options())[-1]
        self.assertEqual((state["boardWaiting"], state["boardItems"], state["boardQueue"]), (0, 2, 1))
        self.assertEqual([text.split("\n- ")[1:] for text in self.said()], [[f"{COLOUR['text']}: Blue"], [f"{NAME['text']}: Cape"]])
        self.assertFalse(list(self.folder.rglob("boards")), "the board is not in the folder of the project")

    def test_answer_that_the_editor_closed_over_goes_out_later(self):
        self.board(*opens(COLOUR), 'click "Blue"', "wait 1", waiting=[COLOUR])
        self.assertEqual(self.said(), [])
        self.play(*sent(COLOUR, "Blue"), extra=self.options())
        self.assertEqual(len(self.said()), 1)

    def test_without_the_setting_there_is_no_board(self):
        state = self.talk(own("board", waiting=[COLOUR]) + "|say put", ENDS, f"open {SPIN}", "run tools.learning", "wait 20", "names", extra=("--set", "agent.board=false"))
        self.assertNotIn("Board", state[-1]["documents"])
        self.assertFalse([each[1] for each in state[0]["names"] if each[1].startswith("Board")])
        self.assertFalse((self.store / "boards").exists())

    def test_number_on_the_icon_says_how_many_wait(self):
        begun, one, none = (each["names"] for each in self.board("names", *opens(COLOUR), 'click "Blue"', "wait 5", "names", *opens(NAME), 'click "Answer"', "type Cape", "key enter", "wait 5", "names", waiting=[COLOUR, NAME])[:3])
        self.assertEqual([[each[1] for each in names if each[1].startswith("Board: ")] for names in (begun, one, none)], [["Board: 2"], ["Board: 1"], []])

    def test_it_opens_by_itself_only_the_first_time_and_not_while_the_person_types(self):
        script = own("board", waiting=[COLOUR]) + "|say put"
        types, beside, rests = self.talk(script, ENDS, "wait 30", "state", "run tools.learning", "wait 30", "state", *AWAY)
        self.assertNotIn("Board", types["documents"])
        self.assertNotIn("Board", beside["documents"], "the message box beside the page still has the keyboard")
        self.assertEqual(rests["document"], "Board")
        self.scripts(more=own("board", waiting=[COLOUR, NAME]) + "|say more")
        again = self.play(*OPEN_CHAT, *say("do more"), 'until "agentLast":"more"', "run tools.learning", "wait 5", *AWAY, "state", extra=self.options())[-1]
        self.assertEqual(again["document"], "Learning")

    @on_windows
    def test_button_of_a_mod(self):
        self.mod("import editor\neditor.command('boat.open', 'Open the boat', lambda: editor.log('the boat is open'), board=True)\neditor.command('boat.hide', 'Hide the boat', print)\n")
        names, done = self.board("names", 'click "Open the boat"', "wait 5", waiting=[COLOUR])
        self.assertNotIn("Hide the boat", [each[1] for each in names["names"]])
        self.assertIn("the boat is open", done["lines"])
        places = {each[1]: each[3] for each in names["names"]}
        self.assertLess(places["Open the boat"], places[COLOUR["text"]], "the buttons are at the top")

    def mod(self, code):
        (self.store / "mods").mkdir(parents=True)
        (self.store / "mods" / "boat.py").write_text(code, encoding="utf-8")


class WorkTest(BoardBase):
    """The work in progress, in words that a person understands."""
    def shown(self, state):
        self.assertEqual(state["boardAgents"], len(state["boardWork"]), "the first line counts the rows")
        return state["boardWork"]

    def test_agents_that_wait_for_their_job_are_work_in_progress(self):
        """The case of 28/12/2026: three agents at work, nine in the queue, and the board said "0 agents"."""
        jobs = {"harbour-high-2": ("Harbour in 3D", "making the lighthouse, ends near 22:10"), "boat-final-5": ("Boat on the water", "short test, then the pictures"), "rocks-3": ("Rocks of the bay", "second rock painted")}
        script = "|".join(agent(name, seconds=1, job={"description": f"Render {name}", "seconds": 90}) for name in jobs)
        work = [{"title": title, "text": text, "agent": name} for name, (title, text) in jobs.items()]
        waits = ",".join(f'"{name}: Waits for its job: Render {name}"' for name in jobs)
        state = self.talk(script + "|" + own("board", work=work, queue=[f"Step {number}" for number in range(1, 10)]) + "|say begun", f'until "agentRunning":[{waits}]', ENDS, *BOARD, "names")
        self.assertEqual(self.shown(state[-1]), [f"{title}: {text}" for title, text in jobs.values()])
        self.assertEqual((state[-1]["boardWaiting"], state[-1]["boardQueue"]), (0, 9))
        names = [each[1] for each in state[0]["names"] if each[0] == "center"]
        for name, (title, _) in jobs.items():
            self.assertEqual(names[names.index(title) + 1], name, "the technical name is only in the tooltip, which comes after the row")

    def test_work_without_an_agent_stays_until_the_conversation_takes_it_away(self):
        self.scripts(done=own("board", work=[]) + "|say done")
        stays, gone = self.board("state", "run agent.focus", "wait 5", *say("do done"), 'until "agentLast":"done"', ENDS, *BOARD, work=[{"title": "Print of the chart", "text": "at the printer until noon"}])
        self.assertEqual((self.shown(stays), self.shown(gone)), (["Print of the chart: at the printer until noon"], []))

    def test_work_goes_away_with_its_agent_or_command(self):
        for script in (agent("tide", seconds=4), background("tide", seconds=4)):
            with self.subTest(script=script):
                begun, ended = self.talk(script + "|" + own("board", work=[{"title": "Tides of June", "text": "checks each day", "agent": "tide"}]) + "|say put", 'until "agentLast":"put"', ENDS, *BOARD, "state", 'until "boardAgents":0')
                self.assertEqual((self.shown(begun), self.shown(ended)), (["Tides of June: checks each day"], []))
                self.assertNotIn("Hidden until", self.results())

    def test_the_conversation_hears_that_nobody_has_the_name(self):
        state = self.board(work=[{"title": "Tides", "text": "checks each day", "agent": "tied"}])[-1]
        self.assertEqual(self.shown(state), [])
        self.assertIn("Hidden until an agent or a background command with this name works: tied", self.results())

    def test_command_in_the_background_is_work_too(self):
        state = self.talk(background("Long check", seconds=60) + "|say begun", 'until "agentLast":"begun"', ENDS, *BOARD)[-1]
        self.assertEqual(self.shown(state), ["Long check: Working"])

    def test_conversation_at_work_shows_its_own_words_or_that_it_works(self):
        for work, rows in (([], ["About do t: Working"]), ([{"title": "The chart", "text": "draws the axis"}], ["The chart: draws the axis"])):
            with self.subTest(work=work):
                state = self.talk(own("board", work=work) + "|say put|pause 20", 'until "agentLast":"put"', *BOARD)[-1]
                self.assertEqual(self.shown(state), rows)

    def test_several_conversations_are_told_apart(self):
        self.scripts(two=agent("harbour", seconds=60) + "|" + own("board", work=[{"title": "Harbour in 3D", "text": "the roof", "agent": "harbour"}]) + "|say two")
        named, state = self.talk(own("board", work=[{"title": "Print", "text": "at the printer"}]) + "|say one", ENDS, NEW, "wait 5", *say("do two"), 'until "agentLast":"two"', ENDS, *BOARD, "names")
        self.assertEqual(self.shown(state), ["Print: at the printer", "Harbour in 3D: the roof"], "a heading is no work, so it does not count")
        places = {each[1]: each[3] for each in named["names"] if each[0] == "center"}
        rows = ["About do t", "Print", "About do two", "Harbour in 3D"]
        self.assertEqual(sorted(rows, key=lambda row: places[row]), rows)

    def test_work_comes_back_after_a_restart_and_a_board_of_before_opens(self):
        self.board(work=[{"title": "Print", "text": "at the printer"}], queue=["One"])
        state = self.play(*BOARD, "state", extra=self.options())[-1]
        self.assertEqual((self.shown(state), state["boardQueue"]), (["Print: at the printer"], 1))
        file, kept = next((self.store / "boards").glob("*.json")), self.kept()
        del kept["parts"][0]["work"]
        file.write_text(json.dumps(kept), encoding="utf-8")
        state = self.play(*BOARD, "state", extra=self.options())[-1]
        self.assertEqual((self.shown(state), state["boardQueue"]), ([], 1))

    def test_question_of_the_editor_is_not_in_the_hands_of_the_conversation(self):
        self.scripts(again=own("board", waiting=[COLOUR]) + "|" + own("board", waiting=[]) + "|" + own("board", waiting=[{**NAME, "id": "step:list"}]) + "|say again")
        self.board(waiting=[NAME])
        file, kept = next((self.store / "boards").glob("*.json")), self.kept()
        ask = {"id": "step:other|views", "text": "Are these right?", "detail": "", "options": ["Yes, go on", "No"], "look": "", "draft": "", "answer": "", "sent": False, "ofEditor": True}
        kept["parts"][0]["waiting"].insert(0, ask)
        file.write_text(json.dumps(kept), encoding="utf-8")
        typed = (*opens(ask), 'click "Answer"', "type Yes, go on", 'click "Send"', "wait 5", "state")
        state = self.play(*OPEN_CHAT, *say("do again"), 'until "agentLast":"again"', *BOARD, *typed, 'click "No"', *SENT, ENDS, extra=self.options())[-1]
        self.assertEqual((state["boardWaiting"], state["boardItems"]), (1, 1), "the conversation took away only its own")
        self.assertIn("Use the button for this answer", state["log"])
        self.assertIn("are of the editor", self.results())
        self.assertEqual(self.said(), [], "the answer is for the editor")

    def results(self):
        return str([part for file in self.transcripts() for part in self.parts(file.stem) if part["type"] == "tool_result"])


# An empty place of the page in front, so that no field has the keyboard.
AWAY = ("click 700 600", "wait 30")


class OnlyThePersonTest(BoardBase):
    """An answer is a word of the person, so nothing else can give one."""
    def setUp(self):
        super().setUp()
        self.board(*opens(COLOUR), waiting=[COLOUR])

    def open(self):
        """The same window again, with the question open as the person left it."""
        steps = (*BOARD, *opens(COLOUR), "wait 100000000")
        editor = self.start("--claude", str(CLAUDE), "--accounts", str(self.home), *(part for step in steps for part in ("--step", step)))
        wait_until(lambda: "Red" in [item[0] for item in editor.window()["panels"].get("center", [])] or "Red" in str(editor.window()["panels"]), 20, "the question never opened")
        return editor

    def test_window_input_presses_nothing_there(self):
        editor = self.open()
        for step in ('click "Red"', f'click "{COLOUR["text"]}"', 'click "Answer"'):
            with self.subTest(step=step), self.assertRaisesRegex(nexteditor.EditorError, REFUSED):
                editor.window_input(steps=[step])
        self.assertEqual(self.answers(), [""])

    def test_a_conversation_presses_nothing_there(self):
        self.scripts(press="pause 4|" + own("window_input", steps=['click "Red"']) + "|say tried")
        mode = 'click "What it can do by itself"', "wait 5", 'click "Bypass permissions"', "wait 5"
        state = self.panel(*mode, *say("do press"), *BOARD, *opens(COLOUR), 'until "agentLast":"tried"', extra=("--set", "agent.bypass=true"))[-1]
        self.assertEqual((state["boardWaiting"], state["boardOpen"]), (1, "agent:1/colour"))
        self.assertIn(REFUSED, str([part for file in self.transcripts() for part in self.parts(file.stem) if part["type"] == "tool_result"]))
        self.assertEqual(self.answers(), [""])

    @on_windows
    def test_a_mod_presses_nothing_there(self):
        (self.store / "mods").mkdir(parents=True)
        (self.store / "mods" / "presser.py").write_text("import editor\neditor.command('press', 'Press', lambda: editor.call('window_input', steps=['click \"Red\"']))\n", encoding="utf-8")
        editor = self.open()
        editor.command("press")
        wait_until(lambda: [line for line in editor.log(limit=500)["messages"] if REFUSED in line], 20, "the mod was not refused")
        self.assertEqual(self.answers(), [""])

    def test_steps_with_the_accounts_of_the_person_answer_nothing(self):
        state = self.play(*BOARD, *opens(COLOUR), 'click "Red"', "wait 5", "state", extra=["--claude", str(CLAUDE), "--settings", str(self.store)])[-1]
        self.assertEqual(state["boardWaiting"], 1)
        self.assertIn("Only the person answers on the board", state["log"])
        self.assertEqual(self.answers(), [""])

    def test_no_tool_gives_an_answer(self):
        tools = json.loads(subprocess.run([str(PROGRAM), "--operations"], capture_output=True, encoding="utf-8", timeout=60, check=True).stdout)
        board = next(tool for tool in tools if tool["name"] == "board")
        self.assertEqual(list(board["inputSchema"]["properties"]), ["work", "waiting", "queue", "lines"], "a conversation fills the first one first")
        self.assertEqual(set(board["inputSchema"]["properties"]["work"]["items"]["properties"]), {"title", "text", "agent"})
        self.assertEqual(set(board["inputSchema"]["properties"]["waiting"]["items"]["properties"]), {"id", "text", "detail", "options", "look"})
        self.assertEqual(self.board(waiting=[{**NAME, "answer": "Red", "sent": False}])[-1]["boardWaiting"], 1)
        self.assertEqual(self.answers(), [""])

    def test_an_agent_of_another_maker_fills_it_only_as_a_conversation(self):
        def board(kind):
            given = json.dumps({"queue": ["Paint the boat"], "lines": [{"text": "3 of 4 cans"}]})
            extra = ["--acp", str(ROOT / "tests/fake_acp.py"), "--accounts", str(self.home), "--settings", str(self.place / f"store-{kind.strip()}")]
            return self.play(*OPEN, 'click "Yes, I trust it"', "wait 5", *say(f"editor_tool {kind}board {given}"), ENDS, *BOARD, "state", extra=extra)[-1]

        shown, refused = board(""), board("silent ")
        self.assertEqual((shown["agentProvider"], shown["agentLast"], shown["boardQueue"]), ("opencode", "TOOL done: ok", 1))
        self.assertIn("Only a conversation of this window", refused["agentLast"])
        self.assertEqual(refused["boardQueue"], 0)

    def test_a_program_that_is_no_conversation_puts_nothing_on_it(self):
        with self.assertRaisesRegex(nexteditor.EditorError, "Only a conversation"):
            self.open().board(waiting=[])
        self.assertEqual(self.answers(), [""])


if __name__ == "__main__":
    unittest.main()
