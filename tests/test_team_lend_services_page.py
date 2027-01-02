"""Checks the AI services on the page Team: what each person may use of this PC and how much they did, what runs for them now, what
others lend to this PC, the history of both, and what the buttons ask of the host.

fake_team_host.py stands for the host. All names here are invented. With NEXTEDITOR_PICTURES=folder each state leaves a picture there.

Build first (zig build), then: python scripts/test.py team_lend_services_page
"""
import json
import os
from pathlib import Path
import unittest

from editor import wait_until
from test_team_lend_page import (
    END,
    LONG,
    LONG_PC,
    NARROW,
    NUMBER,
    SENT,
    LendPageTest,
    when,
)
from test_team_page import (
    BIA,
    CAIO,
    DUDA,
    NOW,
    OPEN,
    PEOPLE,
    RUI,
    last,
    member,
    pc,
    person,
)

ALL = [("openai:image", "OpenAI", "pictures", 20), ("meshy:model-3d", "Meshy", "3D models", 5), ("tripo:model-3d", "Tripo", "3D models", 5), ("elevenlabs:speech", "ElevenLabs", "recordings", 30),
       ("elevenlabs:sound", "ElevenLabs", "sounds", 30), ("openrouter:chat", "OpenRouter", "tokens", 200000), ("jev:judge", "Jev", "decisions", 200)]
UNIT = {kind: unit for kind, _, unit, _ in ALL}
NO_KEY = "It has no key"
INTRO = "How much each person may use of your AI services. The keys stay on this PC."
SEES = "Their PC sees what you ask for. It writes down that you asked, and not what."
EVA, LIA = "Eva Modelo", "Lia Amostra"
TEAM = [*PEOPLE, person(DUDA, "member", pc("DUDA-PC")), person(EVA, "member", pc("EVA-PC")), person(LIA, "member", pc("LIA-PC"))]
ID = {**NUMBER, **{each["name"]: each["person"] for each in TEAM}, LONG: "bia"}


def has(name):
    """A person to whom this PC can lend."""
    return {"person": ID[name], "name": name, "day": 0, "week": 0, "usedDay": 0, "usedWeek": 0}


def right(name, kind, usedDay=0, day=0, usedWeek=0, week=0):
    return {"person": ID[name], "name": name, "kind": kind, "day": day, "week": week, "usedDay": usedDay, "usedWeek": usedWeek}


def asked(number, name=BIA, kind="openai:image", most=1, state="runs", **more):
    return {"id": number, "person": ID[name], "name": name, "pc": "STUDIO-02", "kind": kind, "state": state, "before": 0, "minutes": most, "most": most, "asked": NOW - 120, "began": NOW - 60, **more}


def own(*rights, people=(BIA, CAIO), now=(), without=()):
    every = [{"kind": kind, "service": kind.split(":")[0], "name": name, "title": "", "unit": unit, "isReady": kind not in without, "why": NO_KEY if kind in without else "", "beginDay": day, "beginWeek": 3 * day}
             for kind, name, unit, day in ALL]
    return {"hasScript": False, "people": [has(name) for name in people], "services": {"all": every, "people": list(rights), "now": list(now)}}


def theirs(kind="openai:image", usedDay=12, usedWeek=40, pc="STUDIO-02", name=BIA, **more):
    service, unit, day = next(each[1:] for each in ALL if each[0] == kind)
    return {"id": pc.encode().hex(), "pc": pc, "person": ID[name], "name": name, "isOn": True, "kind": kind, "service": kind.split(":")[0], "serviceName": service, "title": "", "unit": unit, "takes": 4, "isReady": True, "why": "",
            "day": [usedDay, day], "week": [usedWeek, 3 * day], **more}


def line(name=BIA, kind="openai:image", amount=1, end="made", time=NOW - 90000, pc="STUDIO-02", **more):
    return {"time": time, "id": "x", "person": ID[name], "name": name, "pc": pc, "kind": kind, "minutes": amount, "end": end, **({"more": {"model": "", "cost": "", "seconds": 12, "tokensIn": 0, "tokensOut": 0, **more}} if more else {})}


def used(name, kind, day, week, month):
    return {"person": ID[name], "name": name, "kind": kind, "day": day, "week": week, "month": month}


FULL = [right(BIA, "openai:image", 12, 20, 40, 60), right(BIA, "meshy:model-3d", 1, 5, 4, 15), right(BIA, "openrouter:chat", 48211, 200000, 312040, 600000),
        right(CAIO, "openai:image", 20, 20, 31, 60), right(CAIO, "elevenlabs:speech", 0, 30, 12, 90), right(CAIO, "elevenlabs:sound", 3, 30, 3, 90),
        right(DUDA, "jev:judge", 88, 200, 410, 600), right(DUDA, "tripo:model-3d", 2, 5, 15, 15), right(EVA, "meshy:model-3d", 2, 0, 6, 0)]
FIVE = {"people": (BIA, CAIO, DUDA, EVA, LIA)}
BEFORE = NOW - 86400 * 2
USES = {"": {"lines": [], "sums": [], "services": {
    "sums": [used(BIA, "openai:image", 12, 40, 133), used(BIA, "meshy:model-3d", 1, 4, 9), used(BIA, "openrouter:chat", 48211, 312040, 1204377), used(CAIO, "openai:image", 20, 31, 31), used(CAIO, "elevenlabs:sound", 0, 3, 3)],
    "lines": [line(model="gpt-image-2", cost="$0.04", tokensIn=310, tokensOut=1056), line(CAIO, "elevenlabs:sound", 3, pc="CAIO-PC", cost="120 credits"), line(BIA, "openrouter:chat", 4811, model="vendor/model-large-3", cost="$0.0131", tokensIn=4200, tokensOut=611, time=BEFORE),
              line(CAIO, amount=0, end="refused", pc="CAIO-PC", time=BEFORE), line(BIA, "meshy:model-3d", 1, "stopped", BEFORE, model="meshy-6"), line(kind="gone:image", time=BEFORE)]}}}


class ServicesPageTest(LendPageTest):
    OPENED = ('click "History..."', "wait 5", 'until "past":"known"', "wait 5", OPEN, "wait 5")

    def section(self, *steps, mine=None, services=(), uses=None, width=1280, extra=(), people=PEOPLE, see="AI services", name=""):
        """The lines of the section after the steps."""
        self.lends(mine or own(), uses=uses)
        file = self.fake / "lending.json"
        file.write_text(json.dumps({**json.loads(file.read_text(encoding="utf-8")), "services": list(services)}), encoding="utf-8")
        folder = os.environ.get("NEXTEDITOR_PICTURES")
        file = (name or f"{self._testMethodName.removeprefix('test_')}-{width}") + ".png"
        shot = ("wait 5", f"shot {Path(folder).resolve() / file}", "wait 5") if folder else ()
        printed = self.look(member(people=people), 'until "isListed":true', "wait 5", OPEN, "wait 5", *steps, "wait 5", "state", *shot, width=width, extra=extra)
        lines = last(printed, "team")["lines"]
        return lines[lines.index(see) + 1:lines.index("Graphics card")]

    def form(self, *steps, button="Lend...", **more):
        return self.section(f'click "{button}"', "wait 5", OPEN, "wait 5", *steps, **more)


class ServicesListTest(ServicesPageTest):
    def test_nothing_is_ready(self):
        kinds = [each[0] for each in ALL]
        self.assertEqual(self.section(mine=own(without=kinds)), ["None of your AI services with a key is ready, so there is nothing to lend."])

    def test_a_host_of_an_older_version(self):
        self.assertEqual(self.section(mine={"hasScript": False}), ["None of your AI services with a key is ready, so there is nothing to lend."])

    def test_nothing_is_lent_to_begin_with(self):
        self.assertEqual(self.section(), [INTRO, BIA, "Gets nothing", CAIO, "Gets nothing", "Asked of your services now", "Nothing now."])

    def test_each_person_with_what_they_used(self):
        lines = self.section(mine=own(*FULL, **FIVE), people=TEAM, name="lender-wide")
        self.assertEqual(lines[1:lines.index(DUDA)], [BIA, "OpenAI", "12 of 20 pictures today, 40 of 60 this week", "Meshy", "1 of 5 3D models today, 4 of 15 this week", "OpenRouter", "48,211 of 200,000 tokens today, 312,040 of 600,000 this week",
                                                      CAIO, "OpenAI", "20 of 20 pictures today, 31 of 60 this week", "ElevenLabs", "0 of 30 recordings today, 12 of 90 this week", "ElevenLabs", "3 of 30 sounds today, 3 of 90 this week"])
        self.assertIn("2 of 5 3D models today, 15 of 15 this week", lines)
        self.assertEqual(lines[lines.index(EVA):lines.index(EVA) + 5], [EVA, "Meshy", "2 3D models today, 6 this week. Not lent any more", LIA, "Gets nothing"])

    def test_five_people_in_a_narrow_window(self):
        lines = self.section(mine=own(*FULL, now=[asked("r1")], **FIVE), people=TEAM, name="lender-narrow", width=620)
        self.assertIn(f"{BIA}, on STUDIO-02: OpenAI, 1 picture, since {when(NOW - 60)}", lines)

    def test_one_that_is_not_ready_says_why_once(self):
        lines = self.section(mine=own(right(BIA, "openai:image", 1, 20, 1, 60), right(CAIO, "openai:image", 1, 20, 1, 60), without=("openai:image", "meshy:model-3d")))
        self.assertEqual([each for each in lines if NO_KEY in each], [f"OpenAI, pictures gives nothing now: {NO_KEY}"])

    def test_what_runs_and_what_waits(self):
        now = [asked("r1"), asked("r2", CAIO, "openrouter:chat", 12000, "waits"), asked("r3", state="made")]
        lines = self.section(mine=own(right(BIA, "openai:image", 1, 20, 1, 60), now=now))
        self.assertEqual(lines[lines.index("Asked of your services now") + 1:],
                         [f"{BIA}, on STUDIO-02: OpenAI, 1 picture, since {when(NOW - 60)}", f"{CAIO}, on STUDIO-02: OpenRouter, up to 12,000 tokens, waits since {when(NOW - 120)}"])

    def test_what_others_lend(self):
        services = [theirs(), theirs("meshy:model-3d", 0, 0, isReady=False, why="Its credit ended"), theirs("jev:judge", 200, 410, pc="CAIO-PC", name=CAIO, isOn=False)]
        lines = self.section(services=services)
        self.assertEqual(lines[lines.index("Lent to you"):], ["Lent to you", SEES, f"{BIA}, on STUDIO-02", "OpenAI", "12 of 20 pictures today, 40 of 60 this week", "Meshy", "0 of 5 3D models today, 0 of 15 this week. Its credit ended",
                                                             f"{CAIO}, on CAIO-PC (off)", "Jev", "200 of 200 decisions today, 410 of 600 this week"])

    def test_long_names_and_a_narrow_window(self):
        people = [PEOPLE[0], {**PEOPLE[1], "name": LONG}, PEOPLE[2]]
        mine = own(right(LONG, "openrouter:chat", 99999999, 100000000, 499999999, 1000000000), people=(LONG, CAIO), now=[asked("r1", LONG, pc=LONG_PC)])
        for size in (NARROW, {"width": 1280}):
            with self.subTest(size=size):
                self.assertIn(f"{LONG}, on {LONG_PC}", self.section(*(END if size is NARROW else ()), mine=mine, services=[theirs(pc=LONG_PC, name=LONG)], people=people, **size))


class ServicesPressTest(ServicesPageTest):
    def test_lend_begins_with_the_usual_limits(self):
        self.assertIn("At most 20 pictures a day and 60 a week, which you pay.", self.form(name="lender-form", mine=own(*FULL[3:], **FIVE), people=TEAM))
        self.assertEqual(self.orders(), [])
        self.form('click "Lend"', *SENT)
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "kind": "openai:image", "day": 20, "week": 60})])

    def test_another_service_has_its_own_limits(self):
        self.form('click "Service"', "wait 5", 'click "OpenRouter, tokens"', "wait 5", OPEN, "wait 5", 'click "Lend"', *SENT)
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "kind": "openrouter:chat", "day": 200000, "week": 600000})])

    def test_only_what_is_not_lent_yet_and_first_what_is_ready(self):
        self.form('click "Lend"', *SENT, mine=own(FULL[0], without=("meshy:model-3d",)))
        self.assertEqual(self.orders(), [("lend", {"person": "bia", "kind": "tripo:model-3d", "day": 5, "week": 15})])

    def test_one_that_is_not_ready_says_why(self):
        self.assertIn(f"It gives nothing now: {NO_KEY}", self.form('click "Service"', "wait 5", 'click "Meshy, 3D models (not ready)"', "wait 5", mine=own(without=("meshy:model-3d",))))

    def test_change_and_take_away(self):
        change = "Change what they get of OpenAI, pictures"
        for steps, day, week in (((*self.type_over("Each day", "30"), *self.type_over("Each week", "90"), 'click "Save"'), 30, 90), (('click "Stop lending"',), 0, 0)):
            with self.subTest(day=day):
                self.form(*steps, *SENT, button=change, mine=own(FULL[0]))
                self.assertEqual(self.orders(), [("lend", {"person": "bia", "kind": "openai:image", "day": day, "week": week})])

    def test_a_limit_that_cannot_be_is_not_sent(self):
        whole = "Type whole numbers without a comma, such as 1500."
        for day, week, why in (("0", "0", "A day needs at least 1."), ("60", "30", "A week needs at least as much as a day."), ("1,500", "4500", whole), ("-5", "9", whole), ("1", "1000000001", "A week has at most 1,000,000,000.")):
            with self.subTest(day=day, week=week):
                self.assertIn(why, self.form(*self.type_over("Each day", day), *self.type_over("Each week", week), 'click "Lend"', "wait 30"))
                self.assertEqual(self.orders(), [])

    def test_cancel_changes_nothing(self):
        self.assertIn("Nothing now.", self.form(*self.type_over("Each day", "30"), 'click "Cancel"', "wait 10"))
        self.assertEqual(self.orders(), [])

    def test_the_form_in_a_narrow_window(self):
        self.form(*self.type_over("Each day", "x"), **NARROW)

    def test_what_the_host_refuses_is_said(self):
        self.answers(team_lend={"problem": "This cannot be lent"})
        self.lends(own())
        said = last(self.look(member(), 'until "isListed":true', "wait 5", OPEN, "wait 5", 'click "Lend..."', "wait 5", OPEN, "wait 5", 'click "Lend"', *SENT, "state"), "team")
        self.assertIn("This cannot be lent", said["lines"])
        self.assertEqual(said["lending"]["services"]["form"], "bia openai:image")

    def test_stop_asks_first(self):
        for answer, orders in (("No", []), ("Stop it", [("lend-stop", {"id": "r1"})])):
            self.section('click "Stop..."', "wait 5", OPEN, "wait 5", f'click "{answer}"', *(SENT if orders else ("wait 20",)), mine=own(now=[asked("r1")]))
            self.assertEqual(self.orders(), orders)

    def test_an_agent_presses_nothing(self):
        self.lends(own(FULL[0], now=[asked("r1")]))
        editor = self.keep_open(member(), 'until "isListed":true')
        wait_until(lambda: "names of other people" in self.reason(editor.call, "screenshot", width=64), 40)
        for button in ("Lend...", "Change what they get of OpenAI, pictures", "Stop...", "History..."):
            with self.subTest(button=button):
                self.assertNotEqual(self.reason(editor.window_input, steps=[f'click "{button}"']), "")
        self.assertEqual(self.orders(), [])


class ServicesHistoryTest(ServicesPageTest):
    def test_sums_and_lines_by_person_and_service(self):
        lines = self.section(*self.OPENED, mine=own(*FULL), uses=USES, see="History of your services", name="lender-history")
        start = lines.index("Used")
        self.assertEqual(lines[start:start + 17], ["Used", "Today", "Week", "Month", BIA, "OpenAI, pictures", "12", "40", "133", "Meshy, 3D models", "1", "4", "9", "OpenRouter, tokens", "48,211", "312,040", "1,204,377"])
        rows = lines[lines.index(when(NOW - 90000)):]
        self.assertEqual(rows[:12], [when(NOW - 90000), f"{BIA}, on STUDIO-02", "OpenAI, gpt-image-2", "1 picture, 310 tokens in, 1,056 out", "$0.04", "made", when(NOW - 90000), f"{CAIO}, on CAIO-PC", "ElevenLabs", "3 sounds", "120 credits", "made"])
        self.assertEqual(rows[14:16], ["OpenRouter, vendor/model-large-3", "4,200 tokens in, 611 out"])
        self.assertEqual(rows[23], "refused")
        self.assertEqual(rows[29], "stopped on this PC")
        self.assertEqual(rows[32], "gone")  # a service that this PC does not know any more

    def test_of_one_person(self):
        lines = self.section(*self.OPENED, 'click "Of"', "wait 5", f'click "{CAIO}"', "wait 10", mine=own(*FULL), uses=USES, see="History of your services")
        self.assertNotIn(BIA, lines)
        self.assertNotIn(f"{BIA}, on STUDIO-02", lines)
        self.assertEqual(lines.count(f"{CAIO}, on CAIO-PC"), 2)

    def test_the_own_use_of_what_others_lend(self):
        uses = {theirs()["id"]: {"lines": [], "sums": [], "services": {"lines": [line(RUI, pc="STUDIO-01", end="stopped", model="gpt-image-2")], "sums": []}}, "": {"lines": [], "sums": []}}
        lines = self.section(*self.OPENED, mine=own(without=[each[0] for each in ALL]), services=[theirs()], uses=uses, see="What you used")
        self.assertEqual(lines, ["On STUDIO-02: when and how much, not what for.", when(NOW - 90000), f"{RUI}, on STUDIO-01", "OpenAI, gpt-image-2", "1 picture", "", "stopped on that PC"])

    def test_empty_history_and_back(self):
        uses = {"": {"lines": [], "sums": [], "services": {"lines": [], "sums": []}}}
        self.assertIn("Nothing is over yet. A line comes here when something is made or given up.", self.section(*self.OPENED, uses=uses, see="History of your services"))
        self.assertIn(CAIO, self.section(*self.OPENED, 'click "Back"', "wait 10", uses=uses))

    def test_a_long_history_in_a_narrow_window(self):
        uses = {"": {"lines": [], "sums": [], "services": {"lines": [line(LONG, pc=LONG_PC, model="vendor/model-large-3", cost="$0.0131")] * 25, "sums": [used(LONG, "openrouter:chat", 99999999, 499999999, 999999999)]}}}
        few = self.section(*self.OPENED, uses=uses, see="History of your services", **NARROW)
        self.assertEqual(few.count(f"{LONG}, on {LONG_PC}"), 20)


if __name__ == "__main__":
    unittest.main()
