"""Checks what the page AI Services shows of the services that others lend: a true window at the true host of Bia, and what the PCs of Rui
and Ivo say is from the test. All names here are invented. With NEXTEDITOR_PICTURES=folder each look leaves a picture there.

Build first (zig build), then: python scripts/test.py team_ask_page
"""
import os
from pathlib import Path

from editor import wait_until
from host import ON
from team import HIS
from test_team_ask_key import SaidTest
from test_team_borrow import SERVICE
from test_team_lend import IVOS

WIDE, NARROW = ("--size", "1280x1900"), ("--size", "620x1900", "--scale", "1.5")
GEMINI = SERVICE | {"kind": "gemini:image", "name": "Gemini"}
OF_RUI = "Rui's PC sees what you ask for. It writes down that you asked, and not what."
OF_BOTH = "The PCs of Ivo and Rui see what you ask for. They write down that you asked, and not what."


class AskPageTest(SaidTest):
    def setUp(self):
        super().setUp()
        self.home = self.place / "person"  # with the accounts of the person no step presses anything
        self.home.mkdir()

    def lends(self, *things, by=HIS):
        self.he_says({"say": "lends", "things": list(things)}, by)
        wait_until(lambda: [each["kind"] for each in self.lending()["services"] if each["id"] == by] == [each["kind"] for each in things], 20, lambda: f"it was not heard: {self.lending()['services']}")

    def page(self, *steps, size=WIDE):
        """What each `state` and `names` of the steps printed."""
        folder, name = os.environ.get("NEXTEDITOR_PICTURES"), self.id().rsplit(".", 1)[-1].removeprefix("test_")
        shot = (f"shot {Path(folder).resolve() / f'{name}-{size[1]}.png'}", "wait 5") if folder else ()
        return self.play("run tools.services", 'until "lentServices":{"', "wait 5", *steps, "state", "names", *shot, extra=("--settings", str(self.two.store), *ON, "--set", "team.enabled=true", "--accounts", str(self.home), *size))

    def lent(self, *steps, **options):
        """What the page says of them, as it was at the last `state`."""
        return [each["lentServices"] for each in self.page(*steps, **options) if "lentServices" in each][-1]

    def three(self):
        """One that is ready, one at its limit and one whose PC is off."""
        self.lends(SERVICE | {"day": [12, 20], "week": [40, 60]}, GEMINI | {"day": [20, 20], "week": [31, 60]})
        self.lends(SERVICE, by=IVOS)
        self.two.says("is-off", id=IVOS, why="closed")
        wait_until(lambda: not all(each["isOn"] for each in self.lending()["services"]), 20, "Ivo is still on")

    def test_ready_at_its_limit_and_off(self):
        self.three()
        for size in (WIDE, NARROW):
            with self.subTest(size=size):
                self.assertEqual(self.lent(size=size), {
                    "image GPT of Rui": {"state": "Ready", "left": "12 of 20 today, 40 of 60 this week"},
                    "image Gemini of Rui": {"state": "At your limit today", "left": "20 of 20 today, 31 of 60 this week"},
                    "image GPT of Ivo": {"state": "Their PC is off", "left": "2 of 20 today, 2 of 60 this week"},
                    "sees": OF_BOTH})

    def test_why_it_is_not_ready(self):
        self.lends(SERVICE | {"day": [3, 20], "week": [60, 60]}, GEMINI | {"isReady": False, "why": "No credit"}, SERVICE | {"kind": "openrouter:chat", "name": "OpenRouter", "takes": 0, "day": [1200, 1e5], "week": [45678, 3e6]})
        lent = self.lent()
        self.assertEqual((lent["image GPT of Rui"]["state"], lent["image Gemini of Rui"]["state"], lent["sees"]), ("At your limit until Monday", "Not ready now", OF_RUI))
        self.assertIn("No credit", lent["image Gemini of Rui"]["left"])
        self.assertEqual(lent["chat OpenRouter of Rui"], {"state": "Ready", "left": "1,200 of 100,000 today, 45,678 of 3M this week"})

    def test_a_long_name_is_not_cut(self):
        """It has the line for itself, and how it is goes below."""
        name = "Gemini with the second account of the studio"
        self.lends(SERVICE, GEMINI | {"name": name})
        for size in (WIDE, NARROW):
            printed = self.page(size=size)
            self.assertIn(f"image {name} of Rui", [item[1] for each in printed for item in each.get("names", [])])
            self.assertEqual(printed[-2]["lentServices"][f"image {name} of Rui"], {"state": "Ready", "left": "2 of 20 today, 2 of 60 this week"})

    def test_its_line_has_no_key_and_no_model(self):
        """Her own one has both, and his is behind it until she moves it."""
        self.two.page.call("services.order", kind="image", services=["openai"])
        printed = self.page()
        names = [name for panel, name, *_ in next(each["names"] for each in printed if "names" in each)]
        begin = names.index("image GPT of Rui")
        self.assertLess(names.index("image GPT"), begin)
        end = next(i for i in range(begin + 1, len(names)) if names[i].startswith(("image ", "model-3d ", "chat ", "judge ", "speech ", "sound ")))
        self.assertEqual(names[begin:end], ["image GPT of Rui", "##on", "Turn off for every kind of work", "Ask this one earlier", "What you used of it, in pictures. Rui set the limits.", "##row"])

    def test_she_turns_it_off_and_it_is_gone_when_he_lends_no_more(self):
        self.two.page.call("services.set", service=self.id_of(), isOn=False)
        self.assertEqual(self.lent()["image GPT of Rui"]["state"], "Off")
        self.he_says({"say": "lends", "things": []})
        wait_until(lambda: not self.lending()["services"], 20, "it is still lent")
        printed = self.play("run tools.services", 'until "programs":{', "wait 5", "state", extra=("--settings", str(self.two.store), *ON, "--set", "team.enabled=true", "--accounts", str(self.home), *WIDE))
        self.assertEqual([each["lentServices"] for each in printed if "lentServices" in each][-1], {})
