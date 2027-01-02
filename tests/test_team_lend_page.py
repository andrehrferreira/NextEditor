"""Checks the graphics card on the page Team: what this PC lends and to whom, what is on its card for them, what others lend to it, the
history of both, and what the buttons ask of the host.

fake_team_host.py stands for the host. All names here are invented. With NEXTEDITOR_PICTURES=folder each state leaves a picture there.

Build first (zig build), then: python scripts/test.py team_lend_page
"""
import json
import os
from pathlib import Path
import time
import unittest

from editor import wait_until
from test_team_page import BIA, CAIO, NOW, OPEN, PEOPLE, RUI, TeamPageTest, last, member

NUMBER = {each["name"]: each["person"] for each in PEOPLE}
LONG = "Bia Inventada de Albuquerque Figueiredo Vasconcelos Sampaios"  # 60 letters, the most
LONG_PC = "DESKTOP-9F8A7B6C5D"
NO_SCRIPT = 'This PC has no 3D script, so it lends nothing. You name one in AI Services, at "Your own 3D script".'
SEES = "The PC that makes a model sees the words and pictures you send. It keeps when and how long, not what."
ONE_RUN = "One run can take 5 minutes, so a day needs at least that."
ENDS = {"made": "made", "failed": "failed", "by-time": "took too long", "stopped": "stopped on this PC", "given-up": "given up", "refused": "refused", "taken-out": "left the team", "cut-off": "cut off"}
NARROW = {"width": 620, "extra": ("--scale", "1.5")}
SENT = ("wait 5", 'until "isWaiting":false', "wait 5")
END = ('move "Share another folder..."', "wheel -99", "wait 20")  # the page is at its end


def when(moment):
    """As the page writes it: the day only when it is not today."""
    day = "%Y-%m-%d"
    is_today = time.strftime(day) == time.strftime(day, time.localtime(moment))
    return time.strftime("%H:%M" if is_today else f"{day} %H:%M", time.localtime(moment))


def may(name, day=0, week=0, usedDay=0, usedWeek=0):
    return {"person": NUMBER.get(name, "bia"), "name": name, "day": day, "week": week, "usedDay": usedDay, "usedWeek": usedWeek}


def on_card(number, state="waits", name=BIA, pc="STUDIO-02", before=0, began=0, asked=NOW - 600):
    return {"id": number, "person": NUMBER.get(name, "bia"), "name": name, "pc": pc, "state": state, "before": before, "minutes": 2, "asked": asked, "began": began}


def mine(*people, now=(), **more):
    return {"hasScript": True, "most": 5, "onlyAway": True, "isAway": False, "people": list(people) or [may(BIA, 60, 180, 11.2, 40), may(CAIO)], "now": list(now), **more}


def other(pc="STUDIO-02", name=BIA, **more):
    return {"id": pc.encode().hex(), "pc": pc, "person": NUMBER.get(name, "bia"), "name": name, "takes": [0, 1], "most": 5, "day": [12, 60], "week": [40, 180], "before": 0, "forAway": False, "isOn": True, **more}


def line(name=BIA, pc="STUDIO-02", minutes=4.2, end="made", time=NOW - 90000):
    return {"time": time, "person": NUMBER.get(name, "bia"), "name": name, "pc": pc, "kind": "3d-script", "minutes": minutes, "end": end}


class LendPageTest(TeamPageTest):
    def lends(self, own=None, others=(), asked=(), uses=None):
        for name, what in (("lending", {"mine": own or {"hasScript": False}, "others": list(others), "asked": list(asked)}), ("uses", uses or {})):
            (self.fake / f"{name}.json").write_text(json.dumps(what), encoding="utf-8")

    def page(self, *steps, own=None, others=(), asked=(), uses=None, width=1280, extra=(), people=PEOPLE, see="Graphics card"):
        """The lines of the section after the steps."""
        self.lends(own, others, asked, uses)
        folder, name = os.environ.get("NEXTEDITOR_PICTURES"), self.id().rsplit(".", 1)[-1].removeprefix("test_")
        shot = ("wait 5", f"shot {Path(folder).resolve() / f'{name}-{width}.png'}", "wait 5") if folder else ()
        printed = self.look(member(people=people), 'until "isListed":true', "wait 5", OPEN, "wait 5", *steps, "wait 5", "state", *shot, width=width, extra=extra)
        lines = last(printed, "team")["lines"]
        return lines[lines.index(see) + 1:lines.index("People")]

    def type_over(self, field, text):
        return f'click "{field}"', "key ctrl+a", f"type {text}", "wait 5"

    def change(self, *steps, own=None, **more):
        """Opens what the first person of the list gets, and does the steps there."""
        return self.page('click "Change..."', "wait 5", OPEN, "wait 5", *steps, own=own or mine(), **more)


class ListTest(LendPageTest):
    def test_without_a_script_nothing_is_lent(self):
        self.assertEqual(self.page(), [NO_SCRIPT])
        self.assertEqual(last(self.look(member(), 'until "isListed":true', "wait 5", OPEN, "wait 5", 'click "AI Services"', "wait 20", "state"), "document"), "AI Services")

    def test_each_person_with_what_they_used(self):
        lines = self.page(own=mine())
        self.assertEqual(lines[lines.index(BIA) + 1], "12 of 60 minutes today, 40 of 180 this week")
        self.assertEqual(lines[lines.index(CAIO) + 1], "Gets nothing")
        self.assertIn("A model for others begins after 10 minutes without mouse and keyboard.", lines)
        self.assertEqual(lines[-1], "Nothing now.")

    def test_what_is_on_the_card_and_what_waits(self):
        now = [on_card("r1", "runs", began=NOW - 120), on_card("r2", before=1), on_card("r6", name=CAIO, pc="CAIO-PC", asked=NOW - 60), on_card("r3", "brings", CAIO, "CAIO-PC"), on_card("r4", "made"), on_card("r5", "failed")]
        lines = self.page(own=mine(now=now))
        self.assertEqual(lines[lines.index("On this card for others") + 1:],
                         [f"{BIA}, on STUDIO-02", f"On the card since {when(NOW - 120)}", f"{BIA}, on STUDIO-02", f"Waits since {when(NOW - 600)}, 1 before it", f"{CAIO}, on CAIO-PC", f"Waits since {when(NOW - 60)}, and is the next one", f"{CAIO}, on CAIO-PC", "Its pictures are on their way here"])

    def test_what_others_lend(self):
        others = [other(), other("PC-2", before=2), other("PC-3", forAway=True), other("PC-4", isOn=False), other("PC-5", day=[56, 60]), other("PC-6", week=[170, 180])]
        lines = self.page(others=others, asked=[{"id": "q1", "pc": "STUDIO-02", "asked": NOW, "progress": "In the queue of STUDIO-02, 1 before it"}])
        left = "48 minutes left today, 140 this week."
        self.assertEqual(lines, [NO_SCRIPT, "Lent to you", SEES, f"STUDIO-02, of {BIA}", f"{left} Free", f"PC-2, of {BIA}", f"{left} 2 before you", f"PC-3, of {BIA}", f"{left} Waits until the person there is away",
                                 f"PC-4, of {BIA}", f"{left} Off", f"PC-5, of {BIA}", "4 minutes left today, 140 this week. Too little for a run, which can take 5 minutes", f"PC-6, of {BIA}", "10 minutes left today, 10 this week. Free",
                                 "You asked for", f"A 3D model, at {when(NOW)}", "In the queue of STUDIO-02, 1 before it"])

    def test_long_names_and_a_narrow_window(self):
        people = [PEOPLE[0], {**PEOPLE[1], "name": LONG}, PEOPLE[2]]
        own = mine(may(LONG, 60, 180, 12, 40), may(CAIO), now=[on_card("r1", "runs", LONG, LONG_PC, began=NOW - 120)])
        asked = [{"id": "q1", "pc": LONG_PC, "asked": NOW, "progress": f"On the card of {LONG_PC} for 3 of at most 5 minutes"}]
        for size in (NARROW, {"width": 1280}):
            with self.subTest(size=size):
                self.assertIn(f"{LONG}, on {LONG_PC}", self.page(*(END if size is NARROW else ()), own=own, others=[other(LONG_PC, LONG)], asked=asked, people=people, **size))


class PressTest(LendPageTest):
    def test_a_first_limit_is_60_and_180(self):
        self.assertIn(ONE_RUN, self.change(own=mine(may(BIA))))
        self.assertEqual(self.orders(), [])
        self.change('click "Save"', *SENT, own=mine(may(BIA)))
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "day": 60, "week": 180})])

    def test_it_begins_with_at_least_one_run(self):
        self.change('click "Save"', *SENT, own=mine(may(BIA), most=239.5))
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "day": 240, "week": 240})])

    def test_another_limit(self):
        self.change(*self.type_over("Each day", "30"), *self.type_over("Each week", "90"), 'click "Save"', *SENT)
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "day": 30, "week": 90})])

    def test_a_limit_that_cannot_be_is_not_sent(self):
        for day, week, why in (("4", "90", ONE_RUN), ("0", "0", ONE_RUN), ("60", "30", "A week needs at least the minutes of a day."), ("-5", "90", "Type whole minutes, such as 60."),
                               ("1441", "9000", "A day has 1440 minutes, and a week 10080.")):
            with self.subTest(day=day, week=week):
                self.assertIn(why, self.change(*self.type_over("Each day", day), *self.type_over("Each week", week), 'click "Save"', "wait 30"))
                self.assertEqual(self.orders(), [])

    def test_the_form_in_a_narrow_window(self):
        self.change(*self.type_over("Each day", "4"), **NARROW)

    def test_nothing_takes_it_away(self):
        self.change('click "Gets"', "wait 5", 'click "Nothing"', "wait 5", OPEN, "wait 5", 'click "Save"', *SENT)
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "day": 0, "week": 0})])

    def test_cancel_changes_nothing(self):
        self.assertIn("12 of 60 minutes today, 40 of 180 this week", self.change(*self.type_over("Each day", "30"), 'click "Cancel"', "wait 10"))
        self.assertEqual(self.orders(), [])

    def test_what_the_host_refuses_is_said(self):
        self.answers(team_lend={"problem": "This person is not in the team"})
        self.lends(mine())
        said = last(self.look(member(), 'until "isListed":true', "wait 5", OPEN, "wait 5", 'click "Change..."', "wait 5", OPEN, "wait 5", 'click "Save"', *SENT, "state"), "team")
        self.assertIn("This person is not in the team", said["lines"])
        self.assertEqual(said["lending"]["form"], "bia")

    def test_only_while_away(self):
        for is_on in (True, False):
            self.page('click "Only while I am away"', *SENT, own=mine(onlyAway=is_on))
            self.assertEqual(self.orders(), [("lend-away", {"on": not is_on})])

    def test_stop_asks_first(self):
        asked = {"id": "q1", "pc": "STUDIO-02", "asked": NOW, "progress": "STUDIO-02 is asked"}
        for given, operation, number in (({"own": mine(now=[on_card("r1", "runs", began=NOW)])}, "lend-stop", "r1"), ({"others": [other()], "asked": [asked]}, "lend-cancel", "q1")):
            with self.subTest(operation=operation):
                self.page('click "Stop..."', "wait 5", OPEN, "wait 5", 'click "No"', "wait 20", **given)
                self.assertEqual(self.orders(), [])
                self.page('click "Stop..."', "wait 5", OPEN, "wait 5", 'click "Stop it"', *SENT, **given)
                self.assertEqual(self.orders(), [(operation, {"id": number})])

    def test_an_agent_presses_nothing(self):
        self.lends(mine(now=[on_card("r1", "runs", began=NOW)]), [other()], [{"id": "q1", "pc": "STUDIO-02", "asked": NOW, "progress": "STUDIO-02 is asked"}])
        editor = self.keep_open(member(), 'until "isListed":true')
        wait_until(lambda: "names of other people" in self.reason(editor.call, "screenshot", width=64), 40)
        for button in ("Change...", "Only while I am away", "Stop...", "History..."):
            with self.subTest(button=button):
                self.assertNotEqual(self.reason(editor.window_input, steps=[f'click "{button}"']), "")
        self.assertEqual(self.orders(), [])


class HistoryTest(LendPageTest):
    OPENED = ('click "History..."', "wait 5", 'until "past":"known"', "wait 5", OPEN, "wait 5")

    def test_history_of_this_pc(self):
        lines = [line(end=end, time=NOW - 90000 - 60 * i) for i, end in enumerate(ENDS)] + [line(CAIO, "CAIO-PC", minutes, "given-up") for minutes in (0, 0.4, 1)] + [line(CAIO, "CAIO-PC", 0)]  # made, so it was on the card
        sums = [{"person": "bia", "name": BIA, "day": 0, "week": 12.3, "month": 33.6}]
        said = self.page(*self.OPENED, own=mine(), uses={"": {"lines": lines, "sums": sums}}, see="History of this PC")
        start = said.index(BIA)
        self.assertEqual(said[start:start + 4], [BIA, "0", "13", "34"])
        rows = said[start + 4:]
        self.assertEqual(rows[:4], [when(NOW - 90000), f"{BIA}, on STUDIO-02", "4 minutes", "made"])
        self.assertEqual(rows[3:4 * len(ENDS):4], list(ENDS.values()))
        self.assertEqual(rows[4 * len(ENDS) + 2::4], ["0 minutes", "under a minute", "1 minute", "under a minute"])

    def test_of_another_pc_only_the_own_use(self):
        uses = {other()["id"]: {"lines": [line(RUI, "STUDIO-01", end="stopped")], "sums": []}}
        said = self.page(*self.OPENED, others=[other()], uses=uses, see="What you used")
        self.assertEqual(said, ["On STUDIO-02. It keeps when and how long, not what.", when(NOW - 90000), f"{RUI}, on STUDIO-01", "4 minutes", "stopped on that PC"])

    def test_empty_history_and_back(self):
        uses = {"": {"lines": [], "sums": []}}
        self.assertIn("Nothing is over yet. A line comes here when a model is made or given up.", self.page(*self.OPENED, own=mine(), uses=uses, see="History of this PC"))
        self.assertIn(CAIO, self.page(*self.OPENED, 'click "Back"', "wait 10", own=mine(), uses=uses, width=960))

    def test_a_narrow_line_is_not_one_letter_wide(self):
        """It would push all that is under it out of the window."""
        self.lends(mine(), uses={"": {"lines": [line(LONG, LONG_PC)], "sums": []}})
        printed = self.look(member(), 'until "isListed":true', "wait 5", OPEN, "wait 5", *self.OPENED, "names", width=620)
        self.assertIn("Not second owner any more", [name for _, name, *_ in last(printed, "names")])

    def test_a_long_history(self):
        uses = {"": {"lines": [line(LONG, LONG_PC)] * 25, "sums": [{"person": "bia", "name": LONG, "day": 12, "week": 1234, "month": 12345}]}}
        few = self.page('move "Share another folder..."', "wheel -4", "wait 20", *self.OPENED, own=mine(), uses=uses, see="History of this PC", **NARROW)
        self.assertEqual(few.count(f"{LONG}, on {LONG_PC}"), 20)
        many = self.page(*self.OPENED, *END, "wait 5", OPEN, "wait 5", 'click "Show all 25"', "wait 10", own=mine(), uses=uses, see="History of this PC")
        self.assertEqual(many.count(f"{LONG}, on {LONG_PC}"), 25)


if __name__ == "__main__":
    unittest.main()
