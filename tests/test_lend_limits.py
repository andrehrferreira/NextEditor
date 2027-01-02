"""Checks what a PC writes down of the graphics card and of the services that it lends to the team: the limits of a day and a week, what counts while a run
goes on and after a fall, and the history. No network and no host: a small program asks src/nexthost/lend/uses.cpp, and the test says the time.

python scripts/test.py lend_limits
"""
from datetime import datetime
import json
import shutil
import subprocess
import unittest

from editor import ROOT
from test_rulebook import zig

PLACE = ROOT / "zig-out/tests/lend-probe"
SOURCES = ["tests/lend_probe.cpp", "src/nexthost/lend/uses.cpp", *(f"src/platform/{name}.cpp" for name in ("files", "json_text"))]


def at(day, hour=12, minute=0, month=3, year=2027):
    """In the time of this PC. 1 March 2027 is a Monday."""
    return int(datetime(year, month, day, hour, minute).timestamp())


class LimitsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(PLACE, ignore_errors=True)
        PLACE.mkdir(parents=True)
        cls.probe = PLACE / "probe.exe"
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann", *SOURCES, "-o", cls.probe], cwd=ROOT, check=True)

    def setUp(self):
        self.folder = PLACE / self._testMethodName
        self.folder.mkdir()

    def ask(self, *steps):
        file = PLACE / f"{self._testMethodName}.json"
        file.write_text(json.dumps({"folder": self.folder.as_posix(), "steps": steps}), encoding="utf-8")
        return json.loads(subprocess.run([self.probe, file], capture_output=True, check=True).stdout)

    def used(self, now, person="bia"):
        return self.ask(["read", now], ["used", person, now])[-1]

    def test_nothing_is_lent_to_begin_with(self):
        now = at(3)
        state, why = self.ask(["read", now], ["state"], ["why", "bia", 60, now])[1:]
        self.assertEqual(state, {"onlyAway": True, "people": []})
        self.assertEqual(why, "It is not lent to you")

    def test_what_is_no_limit(self):
        for day, week, why in ((30, 600, "One run can take 60 minutes"), (120, 60, "at least those of a day"), (1441, 5000, "at most"), (60, 10081, "at most"), (-1, 60, "at most"), (0, 60, "One run can take")):
            with self.subTest((day, week)):
                said, state = self.ask(["read", at(3)], ["limit", "bia", day, week, 60], ["state"])[1:]
                self.assertIn(why, said)
                self.assertEqual(state["people"], [])

    def test_the_most_counts_until_the_end_and_then_what_it_took(self):
        now = at(3)
        said = self.ask(
            ["read", now], ["limit", "bia", 120, 300, 60],
            ["take", "a", "bia", "pc-1", 60, now], ["used", "bia", now], ["why", "bia", 60, now],
            ["take", "b", "bia", "pc-2", 60, now], ["why", "bia", 60, now],
            ["begin", "a", now], ["close", "a", 7.04, "made"], ["used", "bia", now], ["why", "bia", 50, now], ["why", "bia", 60, now])
        self.assertEqual(said[3], [60, 60])
        self.assertEqual(said[4], "")
        self.assertEqual(said[6], "One run can take 60 minutes, and 0 of 120 are left today")  # the two PCs count together
        self.assertEqual(said[9:], [[67, 67], "", "One run can take 60 minutes, and 53 of 120 are left today"])

    def test_one_person_does_not_use_up_the_limit_of_another(self):
        now = at(3)
        said = self.ask(["read", now], ["limit", "bia", 60, 60, 60], ["limit", "leo", 60, 60, 60], ["take", "a", "bia", "pc-1", 60, now], ["why", "bia", 60, now], ["why", "leo", 60, now])
        self.assertIn("0 of 60 are left", said[-2])
        self.assertEqual(said[-1], "")

    def test_a_day_ends_at_midnight_and_a_week_on_monday(self):
        sunday = at(7, 23, 50)
        self.ask(["read", sunday], ["limit", "bia", 60, 100, 50], ["take", "a", "bia", "pc-1", 50, sunday], ["begin", "a", sunday], ["close", "a", 50, "made"])
        self.assertEqual(self.used(at(7, 23, 59)), [50, 50])
        self.assertEqual(self.used(at(8, 0, 0)), [0, 0])
        saturday = at(13, 23, 59)
        self.ask(["read", saturday], ["take", "b", "bia", "pc-1", 50, saturday], ["begin", "b", saturday], ["close", "b", 50, "made"])
        self.assertEqual(self.used(at(14, 0, 0)), [0, 50])
        self.assertIn("50 of 100 are left until Monday", self.ask(["read", at(14)], ["why", "bia", 51, at(14)])[-1])

    def test_a_run_over_midnight_counts_on_both_days_until_it_ends(self):
        before, after = at(3, 23, 50), at(4, 0, 10)
        said = self.ask(["read", before], ["limit", "bia", 60, 300, 60], ["take", "a", "bia", "pc-1", 60, before], ["begin", "a", before], ["why", "bia", 60, after], ["close", "a", 25, "made"], ["used", "bia", after])
        self.assertIn("0 of 60 are left today", said[4])
        self.assertEqual(said[6], [0, 25])

    def test_after_a_fall_the_larger_number_stays(self):
        now = at(3)
        self.ask(["read", now], ["limit", "bia", 120, 300, 60], ["take", "a", "bia", "pc-1", 60, now], ["begin", "a", now])
        said = self.ask(["read", now], ["open"], ["used", "bia", now], ["why", "bia", 61, now])
        self.assertEqual(said[1:3], [["a"], [60, 60]])
        self.assertIn("60 of 120 are left", said[3])

    def test_a_fall_between_the_line_and_the_end_counts_once(self):
        now = at(3)
        self.ask(["read", now], ["limit", "bia", 120, 300, 60], ["take", "a", "bia", "pc-1", 60, now], ["begin", "a", now])
        before = (self.folder / "lend.json").read_bytes()
        self.ask(["read", now], ["close", "a", 9, "made"])
        (self.folder / "lend.json").write_bytes(before)
        self.assertEqual(self.ask(["read", now], ["open"], ["used", "bia", now])[1:], [[], [9, 9]])

    def test_what_never_began_takes_no_minutes(self):
        now = at(3)
        said = self.ask(["read", now], ["limit", "bia", 120, 300, 60], ["take", "a", "bia", "pc-1", 60, now], ["close", "a", 60, "given-up"], ["used", "bia", now], ["newest", 9, ""])
        self.assertEqual(said[4], [0, 0])
        self.assertEqual([(line["minutes"], line["end"]) for line in said[5]], [(0, "given-up")])

    def test_a_right_that_was_taken_or_made_smaller_counts_before_the_start(self):
        now = at(3)
        said = self.ask(
            ["read", now], ["limit", "bia", 120, 300, 60], ["take", "a", "bia", "pc-1", 60, now], ["take", "b", "bia", "pc-1", 60, now],
            ["limit", "bia", 60, 60, 60], ["begin", "a", now], ["limit", "bia", 0, 0, 60], ["begin", "a", now], ["state"])
        self.assertIn("a smaller one now", said[5])
        self.assertIn("not lent to you any more", said[7])
        self.assertEqual(said[8]["people"], [])

    def test_who_left_has_no_right_and_a_few_requests_at_once_are_the_most(self):
        now = at(3)
        takes = [["take", str(each), "bia", "pc-1", 1, now] for each in range(4)]
        said = self.ask(["read", now], ["limit", "bia", 120, 300, 1], *takes[:3], ["why", "bia", 1, now], takes[3], ["why", "bia", 1, now], ["forget", "bia"], ["why", "bia", 1, now])
        self.assertEqual(said[5], "")
        self.assertIn("4 of your requests are there already", said[7])
        self.assertEqual(said[9], "It is not lent to you")
        self.assertEqual(self.ask(["read", now], ["state"])[1]["people"], [])

    def test_the_history_has_no_word_of_what_was_asked(self):
        now = at(3)
        self.ask(["read", now], ["limit", "bia", 120, 300, 60], ["take", "a", "bia", "pc-1", 60, now], ["begin", "a", now])
        self.assertIn(b"a red door", (self.folder / "lend.json").read_bytes())
        self.ask(["read", now], ["close", "a", 9, "made"])
        for file in self.folder.rglob("*.*"):
            self.assertNotIn(b"a red door", file.read_bytes(), file)
        line = json.loads((self.folder / "uses/2027-03.lines").read_text(encoding="utf-8"))
        self.assertEqual(line, {"time": now, "id": "a", "person": "bia", "name": "Bia", "pc": "pc-1", "kind": "3d-script", "minutes": 9, "end": "made"})

    def test_half_a_line_takes_no_other_with_it(self):
        now = at(3)
        lines = self.folder / "uses/2027-03.lines"
        lines.parent.mkdir()
        lines.write_text('{"time": 1, "id": "cut', encoding="utf-8")
        self.ask(["read", now], ["limit", "bia", 120, 300, 60], ["take", "a", "bia", "pc-1", 60, now], ["begin", "a", now], ["close", "a", 9, "made"])
        self.assertEqual(self.used(now), [9, 9])

    def test_twelve_months_are_kept_and_the_newest_come_first(self):
        folder = self.folder / "uses"
        folder.mkdir()
        for year, month in ((2026, 2), (2026, 3), (2026, 4), (2027, 2)):
            line = {"time": at(5, month=month, year=year), "id": f"{year}-{month}", "person": "leo" if month == 4 else "bia", "name": "N", "pc": "pc-1", "kind": "3d-script", "minutes": 5, "end": "made"}
            (folder / f"{year}-{month:02}.lines").write_text(json.dumps(line) + "\n", encoding="utf-8")
        (folder / "notes.txt").write_text("of the person", encoding="utf-8")
        said = self.ask(["read", at(3)], ["newest", 9, ""], ["newest", 9, "bia"], ["newest", 1, ""])
        self.assertEqual([[line["id"] for line in each] for each in said[1:]], [["2027-2", "2026-4", "2026-3"], ["2027-2", "2026-3"], ["2027-2"]])
        self.assertEqual(sorted(file.name for file in folder.iterdir()), ["2026-03.lines", "2026-04.lines", "2027-02.lines", "notes.txt"])

    def test_only_while_away_stays_as_the_person_chose(self):
        self.ask(["read", at(3)], ["away", False])
        self.assertFalse(self.ask(["read", at(3)], ["state"])[1]["onlyAway"])

    def test_a_file_that_cannot_be_read_lends_nothing(self):
        (self.folder / "lend.json").write_text('{"rights": {"bia"', encoding="utf-8")
        said = self.ask(["read", at(3)], ["why", "bia", 60, at(3)])
        self.assertIn("Nothing is lent", said[0])
        self.assertEqual(said[1], "It is not lent to you")

    def test_a_service_counts_things_and_says_so(self):
        now = at(3)
        said = self.ask(
            ["read", now], ["as", "openai:image"], ["why", "bia", 1, now], ["limit", "bia", 20, 60, 1],
            ["take", "a", "bia", "pc-1", 3, now], ["used", "bia", now], ["begin", "a", now], ["close", "a", 2, "made"], ["used", "bia", now],
            ["take", "b", "bia", "pc-2", 16, now], ["why", "bia", 3, now], ["why", "bia", 2, now])
        self.assertEqual(said[2], "It is not lent to you")
        self.assertEqual(said[5], [3, 3])
        self.assertEqual(said[8], [2, 2])
        self.assertEqual(said[10:], ["This can take 3, and 2 of 20 are left today", ""])

    def test_many_tokens_are_written_as_a_person_writes_them(self):
        now = at(3)
        said = self.ask(["read", now], ["as", "kimi:chat"], ["limit", "bia", 200000, 200000, 1], ["why", "bia", 300000, now], ["limit", "bia", 200000, 600000, 1], ["why", "bia", 300000, now])
        self.assertEqual([said[3], said[5]], ["This can take 300000, and 200000 of 200000 are left until Monday", "This can take 300000, and 200000 of 200000 are left today"])

    def test_what_is_no_limit_of_a_service(self):
        for day, week, why in ((0, 5, "at least 1"), (5, 4, "at least as much as a day"), (1.5, 4, "whole number"), (-1, 4, "whole number"), (1, 2e9, "at most 1000000000")):
            with self.subTest((day, week)):
                said, state = self.ask(["read", at(3)], ["as", "openai:image"], ["limit", "bia", day, week, 1], ["state"])[2:]
                self.assertIn(why, said)
                self.assertEqual(state["people"], [])

    def test_a_limit_of_a_service_is_read_as_it_was_written(self):
        now = at(3)
        self.ask(["read", now], ["as", "kimi:chat"], ["limit", "bia", 200000, 600000, 1])
        self.assertEqual(self.ask(["read", now], ["as", "kimi:chat"], ["why", "bia", 200000, now])[2], "")

    def test_each_kind_has_its_own_limit_and_the_script_its_own_queue(self):
        now = at(3)
        takes = [["take", str(each), "bia", "pc-1", 1, now] for each in range(4)]
        said = self.ask(
            ["read", now], ["limit", "bia", 60, 60, 1], *takes, ["why", "bia", 1, now],
            ["as", "openai:image"], ["limit", "bia", 5, 5, 1], ["why", "bia", 1, now], ["as", "openai:chat"], ["why", "bia", 1, now])
        self.assertIn("4 of your requests", said[6])
        self.assertEqual([said[9], said[11]], ["", "It is not lent to you"])

    def test_the_history_of_services_is_apart_and_has_the_model(self):
        now = at(3)
        self.ask(
            ["read", now], ["limit", "bia", 60, 60, 9], ["take", "a", "bia", "pc-1", 9, now], ["begin", "a", now], ["close", "a", 9, "made"],
            ["as", "openai:image"], ["limit", "bia", 5, 5, 1], ["take", "b", "bia", "pc-1", 2, now, {"model": "gpt-image"}], ["begin", "b", now], ["close", "b", 2, "made"],
            ["as", "kimi:chat"], ["limit", "bia", 500, 500, 1], ["take", "c", "bia", "pc-1", 300, now], ["begin", "c", now], ["close", "c", 120, "made"])
        said = self.ask(["read", now], ["newest", 9, ""], ["sums", now], ["as", "openai:image"], ["newest", 9, "bia"], ["sums", now])
        self.assertEqual([line["id"] for line in said[1]], ["a"])
        self.assertEqual(said[2], [["bia", "3d-script", 9, 9, 9]])
        self.assertEqual([(line["id"], line.get("more")) for line in said[4]], [("c", None), ("b", {"model": "gpt-image"})])
        self.assertEqual(said[5], [["bia", "kimi:chat", 120, 120, 120], ["bia", "openai:image", 2, 2, 2]])
        for file in self.folder.rglob("*.*"):
            self.assertNotIn(b"a red door", file.read_bytes(), file)


if __name__ == "__main__":
    unittest.main()
