"""Checks the board: what waits for the person, and that only the person answers.

Build first (zig build), then in this folder: python -m unittest test_board
"""
import json
import subprocess
import unittest

from editor import PROGRAM, nexteditor, on_windows, wait_until
from test_agent import CLAUDE, ENDS, SPIN, AgentTest, own, say

COLOUR = {"id": "colour", "text": "Which colour for the boat?", "detail": "Both are ready.", "options": ["Red", "Blue"]}
NAME = {"id": "name", "text": "What is the name of the harbour?"}
# The page takes no click for what came less than half a second before.
BOARD = ("run tools.board", "later 1", "wait 5")
SENT = ("later 5", "wait 20")
REFUSED = "The board is for the person"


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
        self.assertEqual(state[-1]["boardAgents"], 1)
        self.assertIn("tide", [each[1] for each in state[0]["names"]])

    def test_answers_of_one_moment_go_as_one_message(self):
        state = self.board(*opens(COLOUR), 'click "Blue"', *opens(NAME), 'click "Answer"', "type Porto Azul", 'click "Send"', "wait 5", "state", *SENT, waiting=[COLOUR, NAME])
        self.assertEqual([each["boardWaiting"] for each in state], [0, 0])
        self.assertEqual(self.said(), [f"My answers on the board:\n- {COLOUR['text']}: Blue\n- {NAME['text']}: Porto Azul"])

    def test_enter_sends_an_own_text(self):
        self.board(*opens(NAME), 'click "Answer"', "type Porto Azul", "key enter", *SENT, waiting=[NAME])
        self.assertEqual(self.said(), [f"My answers on the board:\n- {NAME['text']}: Porto Azul"])

    def test_answer_can_be_changed(self):
        self.board(*opens(COLOUR), 'click "Blue"', *SENT, ENDS, *opens(COLOUR), 'click "Red"', *SENT, waiting=[COLOUR])
        self.assertEqual([text.rsplit(": ", 1)[1] for text in self.said()], ["Blue", "Red"])

    def test_changed_mind_before_it_goes_out_is_one_message(self):
        self.board(*opens(COLOUR), 'click "Blue"', *opens(COLOUR), 'click "Red"', *SENT, waiting=[COLOUR])
        self.assertEqual([text.rsplit(": ", 1)[1] for text in self.said()], ["Red"])

    def test_conversation_at_work_gets_the_answer_once(self):
        script = own("board", waiting=[COLOUR]) + "|say put|pause 4"
        sent, done = self.talk(script, 'until "agentLast":"put"', *BOARD, *opens(COLOUR), 'click "Blue"', *SENT, "state", 'until "agentQueue":0', ENDS)
        self.assertEqual((sent["agentAnswering"], sent["agentQueue"], done["agentQueue"]), (True, 1, 0))
        self.assertEqual(len(self.said()), 1)

    def test_same_question_again_keeps_the_answer(self):
        waiting = [COLOUR, NAME]
        self.scripts(again=own("board", waiting=waiting) + "|" + own("board", waiting=waiting) + "|say same", other=own("board", waiting=[{**COLOUR, "options": ["Green"]}, NAME]) + "|say other")
        same, other = self.board(*opens(COLOUR), 'click "Blue"', *SENT, ENDS, "run agent.focus", "wait 5", *say("do again"), 'until "agentLast":"same"', *BOARD, "state",
                                 "run agent.focus", "wait 5", *say("do other"), 'until "agentLast":"other"', *BOARD, waiting=waiting)
        self.assertEqual((same["boardWaiting"], other["boardWaiting"]), (1, 2))
        self.assertEqual(len(self.said()), 1)

    def test_it_comes_back_after_a_restart(self):
        self.board(*opens(COLOUR), 'click "Blue"', *SENT, ENDS, *opens(NAME), 'click "Answer"', "type Cape", "wait 1", waiting=[COLOUR, NAME], queue=["One"])
        self.assertEqual([(item["draft"], item["answer"], item["sent"]) for item in self.kept()["parts"][0]["waiting"]], [("", "Blue", True), ("Cape", "", False)])
        state = self.play(*BOARD, *opens(NAME), 'click "Send"', *SENT, ENDS, "state", extra=self.options())[-1]
        self.assertEqual((state["boardWaiting"], state["boardItems"], state["boardQueue"]), (0, 2, 1))
        self.assertEqual([text.split("\n- ")[1:] for text in self.said()], [[f"{COLOUR['text']}: Blue"], [f"{NAME['text']}: Cape"]])
        self.assertFalse(list(self.folder.rglob("boards")), "the board is not in the folder of the project")

    def test_answer_that_the_editor_closed_over_goes_out_later(self):
        self.board(*opens(COLOUR), 'click "Blue"', "wait 1", waiting=[COLOUR])
        self.assertEqual(self.said(), [])
        self.play(*SENT, ENDS, extra=self.options())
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

    def mod(self, code):
        (self.store / "mods").mkdir(parents=True)
        (self.store / "mods" / "boat.py").write_text(code, encoding="utf-8")


OPEN_CHAT = ("run agent.focus", "wait 5")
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
        self.assertEqual(set(board["inputSchema"]["properties"]), {"waiting", "queue", "lines"})
        self.assertEqual(set(board["inputSchema"]["properties"]["waiting"]["items"]["properties"]), {"id", "text", "detail", "options", "look"})
        self.assertEqual(self.board(waiting=[{**NAME, "answer": "Red", "sent": False}])[-1]["boardWaiting"], 1)
        self.assertEqual(self.answers(), [""])

    def test_a_program_that_is_no_conversation_puts_nothing_on_it(self):
        with self.assertRaisesRegex(nexteditor.EditorError, "Only a conversation"):
            self.open().board(waiting=[])
        self.assertEqual(self.answers(), [""])


if __name__ == "__main__":
    unittest.main()
