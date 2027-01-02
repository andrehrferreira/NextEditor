"""The graphics card that this PC lends to the team. One true host with fake_nextlink.py, which plays the PCs that ask, and a small program in
Python in the place of the 3D script. Nothing uses the true graphics card, and a file says how long the person is away, so nothing looks at the
true mouse and keyboard. See docs/specs/team-network.md, "Hardware of others".
"""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import sys
import time
import unittest
import uuid

from editor import wait_until
from fake_services import glb, png
from team import HERS, Pc
from test_own_script import STAND_IN, is_alive
from test_team import TwoTest

IVOS = "12" * 32
WORDS = "a red door of an old inn"
PICTURES = ["make.py", "--front", "{front}", "--left", "{left}", "--again", "{number}", "--out", "{out}"]
AWAY, HERE = 3600, 5  # seconds since the last input
LIMIT = {"day": 30, "week": 60}


def digest(data):
    return hashlib.sha256(data).hexdigest()


class LendTest(TwoTest):
    def setUp(self):
        super().setUp()
        self.tools = self.place / "tools"
        self.tools.mkdir()
        (self.tools / "make.py").write_text(STAND_IN, encoding="utf-8")
        (self.tools / "model.glb").write_bytes(glb())
        self.input = self.place / "input.txt"
        self.rests(AWAY)
        self.plan()
        self.runs = self.place / "one/store/host/services/own"
        self.addCleanup(self.stop_all)

    def stop_all(self):
        """Nothing that a test left goes on after it."""
        for run in self.runs.glob("*/"):
            (run / "stop").write_text("")
        wait_until(lambda: not list(self.runs.glob("*/alive")), 20, "a keeper did not end")

    def plan(self, **plan):
        (self.tools / "plan.json").write_text(json.dumps(plan), encoding="utf-8")

    def rests(self, seconds):
        """So long ago the person used this computer."""
        self.input.write_text(str(seconds), encoding="utf-8")

    def go(self):
        (self.tools / "go").write_text("")

    def made(self):
        """The runs of the script that began."""
        file = self.tools / "runs.txt"
        return [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []

    def pc(self, name="one", *extra, **options):
        pc = Pc(self, name)
        self.name_script(pc)
        return pc.start("--team-input", str(self.input), *extra, **options)

    def name_script(self, pc, **more):
        entry = {"name": "Stand-in", "program": Path(sys.executable).as_posix(), "folder": self.tools.as_posix(), "arguments": PICTURES, "gives": [".glb"], "number": [0, 99], "minutes": 5, **more}
        services = pc.store / "host/services"
        services.mkdir(parents=True, exist_ok=True)
        (services / "own-script.json").write_text(json.dumps({name: value for name, value in entry.items() if value is not None}), encoding="utf-8")

    def takes_words(self, pc):
        """The same host with a script that takes words."""
        pc.end()
        self.name_script(pc, arguments=["make.py", "--words", "{words-file}", "--out", "{out}"], number=None)
        self.again(pc)

    def again(self, pc, *extra, **options):
        """Starts a host that ended. The other PCs are connected again."""
        pc.start("--team-input", str(self.input), *extra, **options)
        if options.get("on", True):
            self.board(pc, lambda board: len(board["people"]) > 1)
            self.connect(pc)

    def connect(self, pc):
        for other in self.others:
            pc.says("is-on", id=other, way="direct", address=None)

    def lender(self, *more, words=False):
        """The PC of Rui, who lends to Bia, and to Ivo when `more` has him. They are connected."""
        pc = self.of_two()
        self.others = [HERS, *more]
        if more:
            pc.tell(change={"change": "add", "key": IVOS, "person": "ivo", "name": "Ivo", "pc": "STUDIO-03"})
            self.board(pc, lambda board: len(board["people"]) == 3)
        for other in self.others:
            (self.place / other[:4]).mkdir()
        (pc.room / "wires.json").write_text(json.dumps({other: str(self.place / other[:4]) for other in self.others}), encoding="utf-8")
        self.connect(pc)
        for person in ("bia", *(["ivo"] if more else [])):
            self.lend(pc, person)
        if words:
            self.takes_words(pc)
        return pc

    def lend(self, pc, person="bia", **limit):
        self.press(pc, "team.lend", person=person, **(LIMIT | limit))

    # ─── The PC that asks ───────────────────────────────────────────────

    def says_to(self, pc, line, by=HERS):
        pc.says("came", id=by, line=line)

    def picture(self, data, by=HERS, type="image/png"):
        """Offered by that PC. What the request says of it."""
        file = self.place / by[:4] / digest(data)
        file.write_bytes(data)
        with open(file.parent / "offers.jsonl", "a", encoding="utf-8") as offers:
            offers.write(json.dumps({"do": "offer", "file": file.name, "path": file.as_posix()}) + "\n")
        return {"file": file.name, "size": len(data), "type": type}

    def ask(self, pc, *shades, by=HERS, number=None, **more):
        """A request with one picture for each shade, or with `words`. Gives its id."""
        number = number or uuid.uuid4().hex
        line = {"say": "lend-make", "id": number, "kind": "3d-script"} | more
        if "words" not in more and "pictures" not in more:
            line["pictures"] = [self.picture(png(shade), by) for shade in shades or (7,)]
        self.says_to(pc, line, by)
        return number

    def over(self, pc, number, by=HERS):
        self.says_to(pc, {"say": "lend-over", "id": number}, by)

    def told(self, pc, number, to=HERS):
        """All states of this request that this PC heard."""
        return [order["line"] for order in pc.got("send") if order["to"] == to and order["line"]["say"] == "lend-state" and order["line"]["id"] == number]

    def state(self, pc, number, wanted, to=HERS, seconds=20, **fields):
        """The last that it heard, when it is this one."""
        def is_so():
            told = self.told(pc, number, to)
            return told[-1] if told and told[-1]["state"] == wanted and all(told[-1].get(name) == value for name, value in fields.items()) else None
        return wait_until(is_so, seconds, lambda: f"{number} never came to {wanted} {fields}: {self.told(pc, number, to)[-3:]}")

    def mine(self, pc):
        return pc.page.call("team.lending")["mine"]

    def used(self, pc, person="bia"):
        return next((each["usedDay"], each["usedWeek"]) for each in self.mine(pc)["people"] if each["person"] == person)

    def lines(self, pc):
        return pc.page.call("team.lend-uses")["lines"]

    def has_run(self, pc):
        """The runs for others whose folder is there."""
        return [each.name for each in self.runs.glob("t*")]

    def leaves_nothing(self, pc):
        """No picture, no words, no result and no run for others is there."""
        lent = pc.network() / "lent"
        wait_until(lambda: not self.has_run(pc) and not list(lent.glob("*")), 20, lambda: f"left: {self.has_run(pc)} {list(lent.glob('*'))}")
        for file in pc.store.rglob("*"):
            if file.is_file():
                try:
                    data = file.read_bytes()
                except OSError:
                    continue  # locked by the host: no file of this
                for secret in (WORDS.encode(), png(7), glb(), digest(png(7)).encode(), digest(glb()).encode()):
                    self.assertNotIn(secret, data, file)


class Makes(LendTest):
    def test_only_who_asked_gets_the_model(self):
        pc = self.lender(IVOS)
        one = self.ask(pc, 7, 9)
        done = self.state(pc, one, "done")
        self.assertEqual(done["files"], [{"end": ".glb", "file": digest(glb()), "size": len(glb())}])
        self.assertEqual(set(done), {"say", "id", "state", "files"})
        fetched = pc.got("fetch")
        self.assertEqual([(each["to"], each["from"]) for each in fetched], [([], [HERS])] * 2)
        offered = [each for each in pc.got("offer") if each["file"] == digest(glb())]
        self.assertEqual([each["to"] for each in offered], [[HERS]])
        self.assertEqual(Path(offered[0]["path"]).read_bytes(), glb())
        self.assertEqual(len(self.made()), 1)
        # Ivo may have things made too, and knows the id. He learns nothing, and ends nothing.
        for asks in (self.ask, self.over):
            before = len(self.told(pc, one, IVOS))
            asks(pc, by=IVOS, number=one) if asks == self.ask else asks(pc, one, IVOS)
            wait_until(lambda before=before: len(self.told(pc, one, IVOS)) > before, 10, "Ivo got no answer")
        self.assertEqual({each["state"] for each in self.told(pc, one, IVOS)}, {"over"})
        self.assertEqual([each["state"] for each in self.mine(pc)["now"]], ["done"])
        self.assertEqual(self.lines(pc), [])
        self.over(pc, one)
        self.state(pc, one, "over")
        wait_until(lambda: [each["path"] for each in pc.got("withdraw") if each["file"] == digest(glb())] == [offered[0]["path"]], 10, "it is still offered")
        self.leaves_nothing(pc)
        self.assertEqual([(line["person"], line["pc"], line["end"]) for line in self.lines(pc)], [("bia", "STUDIO-02", "made")])
        # Also for her it is over, and not made again.
        before = len(self.told(pc, one))
        self.ask(pc, number=one)
        wait_until(lambda: len(self.told(pc, one)) > before, 10, "no answer")
        self.assertEqual((self.told(pc, one)[-1]["state"], len(self.made())), ("over", 1))

    def test_words(self):
        pc = self.lender(words=True)
        one = self.ask(pc, words=WORDS)
        self.state(pc, one, "done")
        self.assertEqual((self.tools / "words.seen").read_text(encoding="utf-8"), WORDS)
        self.over(pc, one)
        self.state(pc, one, "over")
        self.leaves_nothing(pc)

    def test_the_same_picture_in_two_requests(self):
        pc = self.lender(IVOS)
        self.plan(waits=True)
        one, two = self.ask(pc, 7), self.ask(pc, 7, by=IVOS)
        self.state(pc, one, "runs")
        self.state(pc, two, "waits", IVOS, before=1, forAway=False)
        self.go()
        self.state(pc, one, "done")
        self.state(pc, two, "done", IVOS)
        self.assertEqual([each["to"] for each in pc.got("offer") if each["file"] == digest(glb())], [[HERS], [IVOS]])
        self.over(pc, one)
        self.state(pc, one, "over")
        wait_until(lambda: len(self.has_run(pc)) == 1, 10, "hers stayed")
        self.settled(pc)
        self.assertEqual(len(self.has_run(pc)), 1)  # his stays

    def test_what_she_is_told_of_it(self):
        pc = self.lender()
        def things():
            return self.said(pc, "lends")[-1]["things"]
        wait_until(lambda: things() == [{"kind": "3d-script", "takes": [1, 2], "most": 5, "day": [0, 30], "week": [0, 60], "before": 0, "forAway": False}], 10, things)
        self.plan(waits=True)
        self.state(pc, self.ask(pc), "runs")
        wait_until(lambda: (things()[0]["day"], things()[0]["before"]) == ([5, 30], 1), 10, things)
        self.lend(pc, day=0, week=0)
        wait_until(lambda: things() == [], 10, things)

    def test_it_fails(self):
        """She hears why in our words, never in those of the script, which could name a path."""
        pc = self.lender()
        self.plan(code=3, says="No model in D:/secret/place")
        one = self.ask(pc)
        self.assertEqual(self.state(pc, one, "failed")["why"], "It ended with code 3")
        self.assertNotIn("secret", json.dumps(pc.got("send")))
        self.plan(files=["notes.txt"])
        self.assertIn("no file of the kinds", self.state(pc, self.ask(pc), "failed")["why"])
        wait_until(lambda: not self.has_run(pc), 10, "the folder of a run that failed stayed")


class Refuses(LendTest):
    def no(self, pc, why, *given, **more):
        self.assertIn(why, self.state(pc, self.ask(pc, *given, **more), "no", more.get("by", HERS)).get("why"))

    def test_who_has_no_right(self):
        pc = self.lender(IVOS)
        self.lend(pc, "ivo", day=0, week=0)
        self.no(pc, "not lent to you", by=IVOS)
        self.lend(pc, day=5, week=5)
        self.state(pc, self.ask(pc), "done")
        self.plan(seconds=7)  # a tenth of a minute, so the next one is over the limit
        self.state(pc, self.ask(pc), "done", seconds=30)
        self.no(pc, "of 5 are left", 8)
        self.press(pc, "services.own")
        self.no(pc, "not lent to you")
        self.assertEqual(pc.got("fetch")[2:], [])

    def test_what_is_no_request(self):
        pc = self.lender()
        good = self.picture(png(7))
        for more in (
            {"words": WORDS, "program": "D:/Tools/other.exe"},
            {"words": ""},
            {"words": "x" * 801},
            {"words": 5},
            {"kind": "image"},
            {"pictures": []},
            {"pictures": [good] * 5},
            {"pictures": "all"},
            {"pictures": [good | {"name": "../../door.png"}]},
            {"pictures": [good | {"size": 0}]},
            {"pictures": [good | {"size": (16 << 20) + 1}]},
            {"pictures": [good | {"size": -1}]},
            {"pictures": [good | {"file": "../" * 21 + "a"}]},
            {"pictures": [good | {"type": "image/../../x"}]},
        ):
            with self.subTest(str(more)[:80]):
                self.no(pc, "no request that this PC knows", **more)
        self.no(pc, "does not take words", words=WORDS)
        self.no(pc, "does not take 3 pictures", 1, 2, 3)
        before = len(pc.got("send"))
        for number in ("../../../up", "AB" * 16, 7, None, "ab"):
            self.says_to(pc, {"say": "lend-make", "id": number, "kind": "3d-script", "words": WORDS})
        self.says_to(pc, {"say": "lend-over"})
        self.settled(pc)
        self.assertEqual(len(pc.got("send")), before)
        self.assertEqual((pc.got("fetch"), self.mine(pc)["now"], self.lines(pc)), ([], [], []))

    def test_what_is_no_picture(self):
        """The bytes say it, and not what was said of them."""
        pc = self.lender()
        for given in (self.picture(b"MZ" + b"\0" * 400), self.picture(png(7), type="image/jpeg"), self.picture(png(8)) | {"size": 5}):
            with self.subTest(given["type"], size=given["size"]):
                self.no(pc, "not in PNG, JPEG or WebP", pictures=[given])
        self.assertEqual((self.made(), self.used(pc)), ([], (0, 0)))
        wait_until(lambda: not list((pc.network() / "lent").glob("*")), 20, "a picture stayed")

    def test_four_at_once(self):
        """Those that ended are none of the four, also while she did not take what was made."""
        pc = self.lender()
        ended = [self.ask(pc, shade) for shade in (1, 2)]
        for one in ended:
            self.state(pc, one, "done")
        self.rests(HERE)
        open = [self.ask(pc, shade) for shade in (3, 4, 5, 6)]
        for one in open:
            self.state(pc, one, "waits", forAway=True)
        self.no(pc, "4 of your requests are there already", 8)
        self.assertEqual(self.used(pc), (20, 20))

    def test_only_the_last_ones_that_ended_stay(self):
        pc = self.lender()
        bad = self.picture(b"MZ" + b"\0" * 400)
        ids = []
        for _ in range(23):
            ids.append(self.ask(pc, pictures=[bad]))
            self.state(pc, ids[-1], "no")
        self.assertEqual([each["id"] for each in self.mine(pc)["now"]], ids[2:])
        self.assertEqual([line["id"] for line in reversed(self.lines(pc))], ids[:2])

    def test_only_the_person_lends(self):
        pc = self.of_two()
        used = pc.press()
        pc.page.call("team.lend", press=used, person="bia", **LIMIT)
        for operation, fields in {"team.lend": {"person": "bia", "day": 60, "week": 60}, "team.lend-away": {"on": False}, "team.lend-stop": {"id": "a"}}.items():
            for press in ("", "made-up", used):
                self.refused("Only the person", pc.page.call, operation, press=press, **fields)
            for role in (None, "assistant", "bar"):
                self.refused("may not ask for", pc.line(role).call, operation, press=press, **fields)
        self.refused("so a day needs at least that many", self.press, pc, "team.lend", person="bia", day=4, week=60)
        self.refused("not in the team", self.press, pc, "team.lend", person="ivo", day=5, week=60)
        self.press(pc, "services.own")
        self.refused("no 3D script", self.press, pc, "team.lend", person="bia", **LIMIT)
        mine = self.mine(pc)
        self.assertEqual((mine["hasScript"], mine["onlyAway"], [(each["person"], each["day"], each["week"]) for each in mine["people"]]), (False, True, [("bia", 30, 60)]))


class Turns(LendTest):
    def own(self, pc, to):
        """The person here asks for a model too."""
        (self.folder / "door.png").write_bytes(png())
        (pc.store / "assistant.json").write_text(json.dumps({"trusted": [self.folder.as_posix()]}), encoding="utf-8")
        line, pool = pc.line(), ThreadPoolExecutor(1)
        line.folder = self.folder
        self.addCleanup(pool.shutdown)
        return pool.submit(line.call, "generate_3d", to=to, **{"from": ["door.png"]})

    def test_own_work_first(self):
        pc = self.lender()
        self.plan(waits=True)
        first = self.own(pc, "one.glb")
        wait_until(lambda: len(self.made()) == 1 or first.done() and first.result(), 20, "the own run did not begin")
        lent = self.ask(pc)
        self.state(pc, lent, "waits", before=1)
        self.own(pc, "two.glb")  # asked for after hers, and made before it
        self.state(pc, lent, "waits", before=2)
        self.go()
        self.state(pc, lent, "done", seconds=40)
        wait_until(lambda: len(self.made()) == 3, 20, "not all were made")
        places = [Path(each["arguments"][each["arguments"].index("--out") + 1]).parent.name for each in self.made()]
        self.assertEqual([name[0] for name in places], ["j", "j", "t"])
        ends = [json.loads(line)["ended"] for line in (self.tools / "ends.txt").read_text(encoding="utf-8").splitlines()]
        for before, after in zip(ends, self.made()[1:], strict=False):
            self.assertLessEqual(before, after["began"])  # never two at once

    def test_only_while_the_person_is_away(self):
        pc = self.lender()
        self.rests(HERE)
        self.plan(waits=True)
        began = int(time.time())
        one, two = self.ask(pc, 1), self.ask(pc, 2)
        self.state(pc, one, "waits", before=0, forAway=True)
        for each in self.mine(pc)["now"]:  # the page says since when it waits
            self.assertTrue(began <= each["asked"] <= time.time(), each)
        self.assertEqual(self.made(), [])
        self.rests(AWAY)
        self.state(pc, one, "runs")
        self.state(pc, two, "waits", before=1, forAway=False)
        self.rests(HERE)  # what is on the card goes on
        self.state(pc, two, "waits", before=1, forAway=True)
        self.go()
        self.state(pc, one, "done")
        self.state(pc, two, "waits", before=0, forAway=True)
        self.press(pc, "team.lend-away", on=False)
        self.state(pc, two, "done")

    def test_stop(self):
        pc = self.lender()
        self.plan(waits=True, child=True)
        runs, waits = self.ask(pc, 1), self.ask(pc, 2)
        self.state(pc, runs, "runs")
        self.state(pc, waits, "waits")
        wait_until((self.tools / "child.txt").exists, 20, "the script has no child")
        for one in (waits, runs):
            self.press(pc, "team.lend-stop", id=one)
            self.assertIn("The person of that PC ended it", self.state(pc, one, "failed")["why"])
            self.refused("It has ended already", self.press, pc, "team.lend-stop", id=one)
        self.refused("It has ended already", self.press, pc, "team.lend-stop", id="ab" * 16)
        for process in (self.made()[0]["id"], int((self.tools / "child.txt").read_text())):
            wait_until(lambda process=process: not is_alive(process), 20, "it goes on")
        self.assertEqual(len(self.made()), 1)
        self.assertLess(self.used(pc)[0], 1)  # the true minutes, and not the most of both
        for one in (waits, runs):
            self.over(pc, one)
            self.state(pc, one, "over")
        self.assertEqual(sorted((line["id"], line["end"]) for line in self.lines(pc)), sorted([(waits, "stopped"), (runs, "stopped")]))
        self.leaves_nothing(pc)

    def test_she_gives_up(self):
        pc = self.lender()
        self.plan(waits=True)
        one = self.ask(pc)
        self.state(pc, one, "runs")
        wait_until(lambda: len(self.made()) > 0, 20, "the script did not begin")
        self.over(pc, one)
        self.state(pc, one, "over")
        wait_until(lambda: not is_alive(self.made()[0]["id"]), 20, "it goes on")
        self.assertEqual([line["end"] for line in self.lines(pc)], ["given-up"])
        self.leaves_nothing(pc)


class Changes(LendTest):
    def test_the_right_is_taken_away(self):
        """What waits is refused, and what is on the card is finished."""
        pc = self.lender()
        self.plan(waits=True)
        runs, waits = self.ask(pc, 1), self.ask(pc, 2)
        self.state(pc, runs, "runs")
        self.state(pc, waits, "waits")
        self.lend(pc, day=5, week=5)
        self.assertIn("smaller", self.state(pc, waits, "no")["why"])
        other = self.ask(pc, 3)
        self.assertIn("are left", self.state(pc, other, "no")["why"])
        self.lend(pc, day=0, week=0)
        self.go()
        self.state(pc, runs, "done")
        self.assertEqual(len(self.made()), 1)

    def test_taken_out_while_it_runs(self):
        pc = self.lender()
        made = self.ask(pc, 1)
        self.state(pc, made, "done")
        self.plan(waits=True)
        runs, waits = self.ask(pc, 7), self.ask(pc, 2)
        self.state(pc, runs, "runs")
        wait_until(lambda: len(self.made()) > 1, 20, "the script did not begin")
        self.state(pc, waits, "waits")
        pc.tell(change={"change": "remove", "key": HERS})
        wait_until(lambda: not self.mine(pc)["now"], 10, "they are still there")
        wait_until(lambda: not is_alive(self.made()[1]["id"]), 20, "it goes on")
        self.assertEqual({line["id"]: line["end"] for line in self.lines(pc)}, {made: "taken-out", runs: "taken-out", waits: "taken-out"})
        self.leaves_nothing(pc)
        self.assertEqual(json.loads((pc.network() / "lend.json").read_text(encoding="utf-8"))["rights"], {})
        self.assertIn(digest(glb()), [each["file"] for each in pc.got("withdraw")])

    def test_the_script_is_turned_off(self):
        pc = self.lender()
        self.plan(waits=True)
        runs, waits = self.ask(pc, 1), self.ask(pc, 2)
        self.state(pc, runs, "runs")
        wait_until(lambda: len(self.made()) > 0, 20, "the script did not begin")
        self.state(pc, waits, "waits")
        self.press(pc, "services.own")
        self.assertIn("turned off", self.state(pc, runs, "failed")["why"])
        self.assertIn("Nothing is lent there", self.state(pc, waits, "no")["why"])
        wait_until(lambda: not is_alive(self.made()[0]["id"]), 20, "it goes on")


class Falls(LendTest):
    STEPS = ("lend-taken", "lend-brought", "lend-began", "lend-started", "lend-ended", "lend-done", "lend-closed")

    def test_the_host_falls_at_each_step(self):
        """It is made once, counted once, and she gets it."""
        pc = self.lender()
        for at, step in enumerate(self.STEPS, 1):
            with self.subTest(step):
                pc.end()
                self.again(pc, "--team-dies", step)
                one = self.ask(pc, at)
                if step == "lend-closed":
                    self.state(pc, one, "done")
                    self.over(pc, one)
                wait_until(lambda: pc.process.poll() == 9, 30, f"it did not fall at {step}")
                pc.end()
                self.again(pc)
                self.ask(pc, at, number=one)  # as the PC that asks does at each connection
                if step != "lend-closed":
                    self.state(pc, one, "done")
                    self.over(pc, one)
                self.state(pc, one, "over")
                self.assertEqual(len(self.made()), at)
                self.assertEqual([line["id"] for line in self.lines(pc)].count(one), 1)
        self.assertEqual({line["end"] for line in self.lines(pc)}, {"made"})
        self.assertLess(self.used(pc)[0], 2)
        self.leaves_nothing(pc)

    def test_a_run_goes_on_without_the_host(self):
        pc = self.lender()
        self.plan(waits=True)
        one = self.ask(pc)
        self.state(pc, one, "runs")
        wait_until(self.made, 20, "the script did not begin")
        pc.end()
        self.assertTrue(is_alive(self.made()[0]["id"]))
        self.again(pc)
        self.go()
        self.state(pc, one, "done")
        self.assertEqual(len(self.made()), 1)

    def test_the_connection_program_falls(self):
        pc = self.lender()
        one = self.ask(pc)
        self.state(pc, one, "done")
        pc.tell(fall=True)
        self.orders(pc, "open", 2)
        self.board(pc, lambda board: board["link"] == "on")
        self.connect(pc)
        wait_until(lambda: [each["to"] for each in pc.got("offer") if each["file"] == digest(glb())] == [[HERS]] * 2, 20, "it is not offered again")
        wait_until(lambda: [each["state"] for each in self.told(pc, one)].count("done") == 2, 20, "she is not told again")

    def test_a_picture_that_does_not_come(self):
        """Her PC was off for a moment, so it is asked for again."""
        pc = self.lender()
        pc.tell(answers={"fetch": []})
        one = self.ask(pc)
        self.state(pc, one, "brings")
        part = self.orders(pc, "fetch")[0]
        pc.tell(answers={"fetch": None})
        pc.says("failed", what="fetch", file=part["file"], part=part["part"], why="nobody-has-it")
        pc.says("is-off", id=HERS, why="closed")
        self.board(pc, lambda board: next(each["way"] for person in board["people"] for each in person["pcs"] if each["id"] == HERS) == "off")
        self.connect(pc)
        self.state(pc, one, "done")
        self.assertEqual(len(pc.got("fetch")), 2)

    def test_ends_while_her_pc_is_off(self):
        """She hears it when she is back, and nothing is said to a PC that is off."""
        pc = self.lender()
        self.plan(waits=True)
        one = self.ask(pc)
        self.state(pc, one, "runs")
        pc.says("is-off", id=HERS, why="closed")
        self.settled(pc)
        before = len(pc.got("send"))
        self.go()
        wait_until(lambda: self.mine(pc)["now"][0]["state"] == "done", 20, "it did not end")
        time.sleep(1.5)  # more than one turn of the host
        self.assertEqual(len(pc.got("send")), before)
        self.connect(pc)
        self.state(pc, one, "done")

    def test_nobody_takes_it_for_a_day(self):
        pc = self.lender()
        one = self.ask(pc)
        self.state(pc, one, "done")
        pc.end()
        file = pc.network() / "lend.json"
        kept = json.loads(file.read_text(encoding="utf-8"))
        kept["open"][0]["more"]["ended"] -= 24 * 60 * 60 + 1
        file.write_text(json.dumps(kept), encoding="utf-8")
        self.again(pc)
        wait_until(lambda: [line["end"] for line in self.lines(pc)] == ["made"], 20, "it is still there")
        self.leaves_nothing(pc)


class Off(LendTest):
    def run_ends(self, pc):
        """Of the one that was on the card when the network went off."""
        wait_until(lambda: not is_alive(self.made()[0]["id"]), 20, "it goes on without the network")
        wait_until(lambda: not self.has_run(pc), 20, "its folder stayed")

    def test_the_host_starts_without_the_network(self):
        pc = self.lender()
        made = self.ask(pc, 1)
        self.state(pc, made, "done")
        self.plan(waits=True)
        runs = self.ask(pc, 2)
        self.state(pc, runs, "runs")
        wait_until(lambda: len(self.made()) > 1, 20, "the script did not begin")
        pc.end()
        kept = self.has_run(pc)
        self.again(pc, on=False)
        wait_until(lambda: not is_alive(self.made()[1]["id"]), 20, "it goes on without the network")
        wait_until(lambda: len(self.has_run(pc)) == len(kept) - 1, 20, "its folder stayed")
        pc.end()
        self.again(pc)
        self.assertIn("turned it off", self.state(pc, runs, "failed")["why"])
        self.state(pc, made, "done")  # it was made already, so she gets it
        self.assertLess(self.used(pc)[0], 1)

    def test_the_network_is_turned_off(self):
        pc = self.lender()
        pc.end()
        settings = pc.store / "settings.json"
        settings.write_text(json.dumps({"team.enabled": True}), encoding="utf-8")
        pc.start("--team-input", str(self.input), on=False)
        self.board(pc, lambda board: len(board["people"]) > 1)
        self.connect(pc)
        self.plan(waits=True)
        one = self.ask(pc)
        self.state(pc, one, "runs")
        settings.write_text(json.dumps({"team.enabled": False}), encoding="utf-8")
        self.board(pc, lambda board: board["state"] == "off")
        self.run_ends(pc)

    def test_it_leaves_the_network(self):
        pc = self.lender()
        self.plan(waits=True)
        self.state(pc, self.ask(pc), "runs")
        pc.end()
        self.again(pc)
        self.press(pc, "team.leave")
        self.run_ends(pc)
        self.assertIsNone(pc.network())


if __name__ == "__main__":
    unittest.main()
