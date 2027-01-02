"""How the person sets, sees and raises the part of the week that the editor may use of an account, and that nobody else does.

Build first (zig build), then: python scripts/test.py account_ceiling_page
The accounts are folders that each check makes, with the file fake.json of fake_claude.py, and Codex is fake_codex.py.
"""
import json
import os
import re
import time
import unittest

from editor import ROOT, nexteditor, wait_until
from test_agent import CLAUDE, ENDS, OPEN, AgentTest, say
from test_plan_usage import PlanUsageTest, codex

PAGE = 'click "Account"', "wait 5", 'click "Accounts and limits..."', 'until "agentLimits":1', "see Part of the week of Claude Code", "wait 20"  # the field comes with the answer about the login
FIELD = 'click "Part of the week of Claude Code"', "wait 5", "key ctrl+a"
NARROW = 'drag "##workbench/##group-edge" 1300 500', "wait 5", 'click "center2/agent:1:1"', "wait 5"
ONLY_OTHERS = "This holds nothing until the service tells how much of the week is used."
EVERYBODY = "Everybody who uses the account counts."


def picture(name):
    """Steps that save the window, in the folder that CEILING_PICTURES names."""
    folder = os.environ.get("CEILING_PICTURES")
    return ("wait 20", f"shot {folder}/page-{name}.png", "wait 5") if folder else ()


class AccountCeilingPageTest(AgentTest):
    use_codex = PlanUsageTest.use_codex

    def use_week(self, week, most=None):
        self.account(".claude", used=0.1, week=week)
        if most is not None:
            self.allow("claude/" + self.path(".claude"), most, week)

    def allow(self, key, most, week=None):
        """With what was read of the week before this start, or nothing."""
        limits = [] if week is None else [{"kind": "seven_day", "used": week, "returns": int(time.time()) + 5000}]
        self.store.mkdir(exist_ok=True)
        (self.store / "account-ceilings.json").write_text(json.dumps({key: {"most": most, "read": int(time.time()) if limits else 0, "limits": limits}}), encoding="utf-8")

    def allowed(self):
        """The part of the week of each account as the file has it."""
        def read():
            try:
                return (self.store / "account-ceilings.json").read_text(encoding="utf-8")
            except FileNotFoundError:
                return "{}"
            except PermissionError:
                return None

        return {key: each["most"] for key, each in json.loads(wait_until(read, 10, "the file cannot be read")).items()}

    def names(self, *steps, extra=()):
        return json.dumps(self.panel(*steps, "names", extra=extra)[-2], ensure_ascii=False)

    def live(self, *steps, then=()):
        """An editor that did these steps of the person and stays open, for an agent to use. The picture says that it did them: the operation window
        leaves the panel of the agent out, so a wait for a name there never ends."""
        ready = self.place / "ready.png"
        played = ("wait 20", *OPEN, *steps, "wait 5", f"shot {ready.as_posix()}", *then, "wait 100000000")
        editor = self.start("--claude", str(CLAUDE), "--accounts", str(self.home), *(part for step in played for part in ("--step", step)))
        wait_until(ready.exists, 60, "the steps of the person never ended")
        return editor

    def refuses(self, editor, *steps):
        with self.subTest(steps=steps), self.assertRaisesRegex(nexteditor.EditorError, "This is the panel of the agent, which only the person uses"):
            editor.window_input(steps=list(steps))

    def test_the_person_sets_it_changes_it_and_takes_it_away(self):
        self.use_week(0.41)
        said = self.names(*PAGE, *picture("none"))
        self.assertIn("Part of the week of Claude Code", said)
        self.assertNotIn(EVERYBODY, said)
        self.assertEqual(self.allowed(), {})
        self.assertIn(EVERYBODY, self.names(*PAGE, *FIELD, "type 60", "key enter", "wait 10", *picture("41of60")))
        self.assertEqual(self.allowed(), {"claude/" + self.path(".claude"): 60})
        self.names(*PAGE, *FIELD, "type 7x5", "key enter", "wait 10")
        self.assertEqual(list(self.allowed().values()), [75])
        self.assertNotIn(EVERYBODY, self.names(*PAGE, *FIELD, "type 100", "key enter", "wait 10"))
        self.assertEqual(self.allowed(), {})

    def test_escape_changes_nothing(self):
        self.use_week(0.41, most=60)
        self.names(*PAGE, *FIELD, "type 90", "key escape", "wait 10")
        self.assertEqual(list(self.allowed().values()), [60])

    def test_the_page_says_when_it_is_reached_and_when_it_holds_nothing(self):
        self.use_week(0.6, most=60)
        said = self.names(*PAGE, *picture("reached"))
        self.assertIn("Reached. It opens again at ", said)
        self.assertNotIn(ONLY_OTHERS, said)
        self.account(".claude")  # the service tells no limits
        self.allow("claude/" + self.path(".claude"), 60)
        self.assertIn(ONLY_OTHERS, self.names('click "Account"', "wait 5", 'click "Accounts and limits..."', f"see {ONLY_OTHERS}", *picture("unknown")))

    def test_the_card_raises_it_and_the_message_goes(self):
        self.use_week(0.61, most=60)
        held = self.names(*say("say hi"), "see Raise to 70%", *picture("card"))
        self.assertIn("Claude Code reached the 60% of the week that you allow. It opens again at ", held)
        self.assertIn("at your 60% until ", held, "the bar says it too")
        self.assertNotIn("Try again with this one", held)
        self.assertEqual(self.transcripts(), {}, "nothing was sent")
        self.forget()
        state = self.panel(*say("say hi"), "see Raise to 70%", "wait 5", 'click "Raise to 70%"', 'until "agentLast":"hi"', ENDS)[-1]
        self.assertEqual(state["agentLast"], "hi")
        self.assertEqual(list(self.allowed().values()), [70])

    def test_a_narrow_panel_cuts_nothing(self):
        self.use_week(0.61, most=60)
        said = self.names(*PAGE, NARROW[0], "wait 10", *picture("narrow"))
        self.assertIn("Reached. It opens again at ", said)
        self.assertIn("Part of the week of Claude Code", said)
        self.forget()
        cut = self.panel(*NARROW, *say("say hi"), "see Raise to 70%", *picture("card-narrow"), "cut")[-2]["cut"]
        self.assertNotIn("Raise to 70%", str(cut))

    def test_codex_has_one_too(self):
        now = int(time.time())
        program = self.use_codex(codex((3, 300, now + 9000), (41, 10080, now + 90000)))
        page = 'click "Account"', "wait 5", 'click "Accounts and limits..."', "see Part of the week of Codex", 'until "text":"5 h 3%', "wait 20"
        said = self.names(*page, 'click "Part of the week of Codex"', "wait 5", "key ctrl+a", "type 40", "key enter", "wait 10", extra=program)
        self.assertEqual(self.allowed(), {"codex/": 40})
        self.assertIn("Reached. It opens again at ", said)

    def test_an_agent_cannot_change_it_on_the_page(self):
        """Nor end what the person types there: a press somewhere else ends it, and that would set what is half written."""
        self.use_week(0.41, most=60)
        editor = self.live(*PAGE, *FIELD, "type 90")
        self.refuses(editor, "key enter")
        self.refuses(editor, 'click "Part of the week of Claude Code"', "type 90", "key enter")
        self.refuses(editor, 'double "Part of the week of Claude Code"', "type 90", "key tab")
        editor.window_input(steps=['click "Search"', "wait 20"])
        self.assertEqual(list(self.allowed().values()), [60])

    def test_an_agent_cannot_raise_it_in_the_card(self):
        """Nor does a press count while an agent has the mouse: nobody can say whose it is. The click of the steps comes in the middle of its turn."""
        self.use_week(0.61, most=60)
        pressed = self.place / "pressed.png"
        editor = self.live(*say("say hi"), "see Raise to 70%", then=('until "side":"search"', 'click "Raise to 70%"', "wait 5", f"shot {pressed.as_posix()}"))
        self.refuses(editor, 'click "Raise to 70%"')
        editor.window_input(steps=['click "Search"', "wait 300"])
        self.assertTrue(pressed.exists(), "the click came after the turn of the agent")
        self.assertEqual(list(self.allowed().values()), [60])
        self.assertEqual(self.transcripts(), {})

    def test_only_the_press_of_the_person_sets_it(self):
        """One place of the source calls Set, after it looked who presses, and only the page and the card use that place."""
        source = {file.relative_to(ROOT / "src").as_posix(): file.read_text(encoding="utf-8") for file in (ROOT / "src").rglob("*") if file.suffix in (".cpp", ".h")}
        sets = [(name, line.strip()) for name, text in source.items() for line in text.splitlines() if re.search(r"[cC]eilings?\w*(\(\))?(\.|->)Set\(", line)]
        self.assertEqual(sets, [("agent/accounts_page.cpp", "return IsOnlyPerson(app) ? kOnlyPerson : app.chat.shared.ceilings.Set(key, percent, limits, read);")])
        self.assertIn("bool IsOnlyPerson(const App& app) { return IsAgentInput() || app.board.IsDriven(); }", source["agent/accounts_page.cpp"])
        self.assertEqual({name for name, text in source.items() if re.search(r"\b(SetCeiling|DrawRaise)\(", text)}, {"agent/accounts_page.cpp", "agent/accounts_page.h", "agent/draw_account.cpp"})
        self.assertEqual({name for name, text in source.items() if "account-ceilings.json" in text}, {"agent/account_ceiling.cpp"})


del AgentTest, PlanUsageTest  # their own tests run in their modules

if __name__ == "__main__":
    unittest.main()
