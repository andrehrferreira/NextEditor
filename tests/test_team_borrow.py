"""A 3D model that a PC of the team makes for another one: two true hosts on this computer, each with fake_nextlink.py, whose wires lead to the
other. The small program of test_own_script.py stands for the 3D script of Rui. See docs/specs/team-network.md, "Hardware of others".
"""
from concurrent.futures import ThreadPoolExecutor
import json

from editor import wait_until
from fake_services import FakeService, glb, picture, png
from team import HIS, Pc, sealed
from test_services import new_key
from test_team_lend import AWAY, HERE, IVOS, LIMIT, WORDS, LendTest, digest

SERVICE = {"kind": "openai:image", "name": "GPT", "takes": 4, "isReady": True, "why": "", "day": [2, 20], "week": [2, 60]}
THING = {"kind": "3d-script", "takes": [1, 2], "most": 5, "day": [0, 30], "week": [0, 60], "before": 0, "forAway": False}


class BorrowTest(LendTest):
    def setUp(self):
        super().setUp()
        self.project = self.place / "project"
        self.project.mkdir()
        for name, shade in (("door.png", 7), ("side.png", 9)):
            (self.project / name).write_bytes(png(shade))

    def both(self, **script):
        """Rui lends to Bia, and both are on."""
        self.one = Pc(self, "one")
        self.name_script(self.one, **script)
        self.begin(self.one)
        self.make(self.one)
        self.his = self.key_of(self.one, "Rui")
        self.her_pc()
        self.two.tell(change={"change": "make", "key": self.his, "person": "rui", "name": "Rui", "pc": "STUDIO-01"})
        self.two.tell(change={"change": "add", "key": "me", "person": "bia", "name": "Bia", "pc": "STUDIO-02"})
        self.board(self.two, lambda board: len(board["people"]) == 2)
        self.hers = self.key_of(self.two, "Bia")
        self.one.tell(change={"change": "add", "key": self.hers, "person": "bia", "name": "Bia", "pc": "STUDIO-02"})
        self.board(self.one, lambda board: len(board["people"]) == 2)
        for pc, other, key in ((self.one, self.two, self.hers), (self.two, self.one, self.his)):
            (pc.room / "wires.json").write_text(json.dumps({key: str(other.room)}), encoding="utf-8")
        self.meet()
        self.press(self.one, "team.lend", person="bia", **LIMIT)
        self.lent()

    def her_pc(self):
        """Bia has asked to enter, and has no list yet."""
        self.two = Pc(self, "two")
        self.trusts(self.two)
        self.begin(self.two)
        self.enter(self.two)

    def trusts(self, pc):
        """It has the project, and no service that costs money."""
        services = pc.store / "host/services"
        services.mkdir(parents=True)
        (services / "stand-ins.json").write_text("{}", encoding="utf-8")
        (pc.store / "assistant.json").write_text(json.dumps({"trusted": [self.project.as_posix()]}), encoding="utf-8")

    def begin(self, pc, *extra, **options):
        pc.start("--team-input", str(self.input), *extra, **options)

    def key_of(self, pc, person):
        """The id that its stand-in made for it."""
        def key():
            file = pc.room / "list.json"
            return next((each["pcs"][0]["id"] for each in json.loads(file.read_text(encoding="utf-8"))["persons"] if each["name"] == person), None) if file.exists() else None
        return wait_until(key, 10, f"{person} is not in the list")

    def meet(self):
        self.one.says("is-on", id=self.hers, way="direct", address=None)
        self.two.says("is-on", id=self.his, way="direct", address=None)

    def falls(self, pc):
        """Its host is gone, and the other PC sees that."""
        pc.end()
        other, key = (self.two, self.his) if pc is self.one else (self.one, self.hers)
        other.says("is-off", id=key, why="closed")
        self.settled(other)

    def back(self, pc, *extra, **options):
        self.begin(pc, *extra, **options)
        self.board(pc, lambda board: len(board["people"]) == 2)
        self.meet()
        self.lent()

    def lending(self):
        return self.two.page.call("team.lending")

    def lent(self):
        return wait_until(lambda: next((each for each in self.lending()["others"] if each["isOn"]), None), 20, "nothing is lent to her")

    # ─── A session of Bia ───────────────────────────────────────────────

    def session(self):
        line = self.two.line()
        line.folder = self.project
        return line

    def asks(self, to="door.glb", **more):
        """In the background. Gives what the session is told."""
        pool = ThreadPoolExecutor(1)
        self.addCleanup(pool.shutdown)
        return pool.submit(self.session().call, "generate_3d", to=to, **({"from": ["door.png"]} if not more else more))

    def job(self, to="door.glb"):
        """The newest job of the project."""
        jobs = self.session().call("job")["jobs"]
        return max(jobs, key=lambda each: int(each["job"][1:])) if jobs else None

    def ended(self):
        return wait_until(lambda: (now := self.job()) and now["state"] in ("done", "failed") and now, 60, lambda: f"it did not end: {self.job()}")

    def works(self, progress):
        """Her job goes on, and this is how far it is."""
        wait_until(lambda: any(progress in each["progress"] for each in self.lending()["asked"]), 30, lambda: f"never {progress}: {self.lending()['asked']} {self.job()}")
        self.assertEqual(self.job()["state"], "working")

    def done(self, runs=1, to="door.glb"):
        self.assertEqual(self.ended()["state"], "done", self.job())
        self.assertEqual((self.project / to).read_bytes(), glb())
        self.assertEqual(len(self.made()), runs)

    def fails(self, sentence):
        """With this in one line."""
        job = self.ended()
        self.assertEqual(job["state"], "failed", job)
        self.assertIn(sentence, job["note"])
        self.assertTrue(job["note"].isprintable(), job["note"])
        self.assertEqual(list(self.project.rglob("*.glb")), [])

    def by_settings(self):
        """The person of her PC has the network on in the settings, so they can turn it off."""
        self.falls(self.two)
        self.switch(True)
        self.back(self.two, on=False)

    def switch(self, is_on):
        (self.two.store / "settings.json").write_text(json.dumps({"team.enabled": is_on}), encoding="utf-8")

    def asked_before(self, seconds):
        """Her clock went on so far while her host was off."""
        file = self.two.network() / "asked.json"
        kept = json.loads(file.read_text(encoding="utf-8"))
        for each in kept["open"]:
            each["asked"] -= seconds
        file.write_text(json.dumps(kept), encoding="utf-8")

    def keeps_nothing(self):
        """No picture, model or request is left in the folder of the network, on either side."""
        def left():
            files = [each.as_posix() for pc in (self.one, self.two) for name in ("asked", "lent") for each in (pc.network() / name).glob("*")]
            kept = json.loads((self.two.network() / "asked.json").read_text(encoding="utf-8"))
            return files + kept["open"] + kept["overs"] + self.has_run(self.one)
        wait_until(lambda: not left(), 30, lambda: f"left: {left()}")


class Makes(BorrowTest):
    def test_by_pictures(self):
        self.both()
        made = self.asks(**{"from": ["door.png", "side.png"]}).result(60)
        self.assertEqual((made["state"], made["files"], made["service"], made["note"]), ("done", ["door.glb"], "Our 3D of the team", "Made by Our 3D on STUDIO-01"))
        self.assertEqual((self.project / "door.glb").read_bytes(), glb())
        self.assertEqual(len(self.made()), 1)
        # Only the other one may have each of them.
        self.assertEqual([(each["file"], each["to"]) for each in self.two.got("offer") if "asked" in each["path"]], [(digest(png(7)), [self.his]), (digest(png(9)), [self.his])])
        self.assertEqual([(each["file"], each["to"], each["from"]) for each in self.two.got("fetch")], [(digest(glb()), [], [self.his])])
        self.keeps_nothing()

    def test_by_words(self):
        self.both(arguments=["make.py", "--words", "{words-file}", "--out", "{out}"], number=None)
        made = self.asks(prompt=WORDS).result(60)
        self.assertEqual((made["state"], made["files"], made["note"]), ("done", ["door.glb"], "Made by Our 3D on STUDIO-01"))
        self.assertEqual((self.tools / "words.seen").read_text(encoding="utf-8"), WORDS)
        self.keeps_nothing()
        self.assertNotIn(WORDS, (self.two.network() / "asked.json").read_text(encoding="utf-8"))


class Falls(BorrowTest):
    STEPS = ("borrow-asked", "borrow-hashed", "borrow-said", "borrow-fetched", "borrow-made", "borrow-over")

    def test_her_host_falls_at_each_step(self):
        """It is made once for each, and she gets it."""
        self.both()
        for at, step in enumerate(self.STEPS, 1):
            with self.subTest(step):
                self.falls(self.two)
                self.back(self.two, "--team-dies", step)
                self.asks(to=f"door-{at}.glb", **{"from": ["door.png"]})
                wait_until(lambda: self.two.process.poll() == 9, 30, f"it did not fall at {step}")
                self.falls(self.two)
                self.back(self.two)
                self.assertEqual(self.ended()["state"], "done")
                self.assertEqual((self.project / f"door-{at}.glb").read_bytes(), glb())
                self.assertEqual(len(self.made()), at)
        self.keeps_nothing()


    def test_his_host_falls_at_each_step(self):
        self.both()
        for at, step in enumerate(("lend-taken", "lend-brought", "lend-began", "lend-started", "lend-ended", "lend-done", "lend-closed"), 1):
            with self.subTest(step):
                self.falls(self.one)
                self.back(self.one, "--team-dies", step)
                self.asks(to=f"door-{at}.glb", **{"from": ["door.png"]})
                wait_until(lambda: self.one.process.poll() == 9, 30, f"it did not fall at {step}")
                self.falls(self.one)
                self.back(self.one)
                self.done(at, f"door-{at}.glb")
        self.keeps_nothing()
        self.assertEqual([each["end"] for each in self.lines(self.one)], ["made"] * 7)

    def test_his_pc_is_off_in_each_state(self):
        self.both()
        off = "STUDIO-01 is off. It goes on when it is back"

        with self.subTest("asked"):
            self.one.end()  # nobody knows it yet
            self.asks("asked.glb")
            self.works("STUDIO-01 is asked")
            self.falls(self.one)
            self.works(off)
            self.back(self.one)
            self.done(1, "asked.glb")
        with self.subTest("brings"):
            self.one.tell(answers={"fetch": []})
            self.asks("brings.glb")
            self.works("Its pictures are on their way to STUDIO-01")
            self.falls(self.one)
            self.works(off)
            self.back(self.one)
            self.done(2, "brings.glb")
        with self.subTest("waits"):
            self.press(self.one, "team.lend-away", on=True)
            self.rests(HERE)
            self.asks("waits.glb")
            self.works("Waits until the person at STUDIO-01 is away")
            self.falls(self.one)
            self.works(off)
            self.rests(AWAY)
            self.back(self.one)
            self.done(3, "waits.glb")
        with self.subTest("fetches"):
            self.two.tell(answers={"fetch": []})
            before = len(self.two.got("fetch"))
            self.asks("fetches.glb")
            fetch = self.orders(self.two, "fetch", before + 1, 30)[-1]
            self.works("Its files are on their way from STUDIO-01")
            self.falls(self.one)
            self.two.tell(answers={"fetch": None})
            self.two.says("failed", what="fetch", file=fetch["file"], part=fetch["part"], why="nobody-has-it")
            self.works(off)
            self.back(self.one)
            self.done(4, "fetches.glb")
        with self.subTest("runs"):
            self.plan(waits=True)
            self.asks("runs.glb")
            self.works("On the card of STUDIO-01")
            self.falls(self.one)
            self.works(off)
            self.go()
            self.back(self.one)
            self.done(5, "runs.glb")
        self.keeps_nothing()

    def test_the_connection_program_falls(self):
        self.both()
        self.plan(waits=True)
        self.asks()
        self.works("On the card of STUDIO-01")
        for pc, other, key in ((self.two, self.one, self.hers), (self.one, self.two, self.his)):
            starts = pc.starts()
            pc.tell(fall=True)
            wait_until(lambda pc=pc, starts=starts: pc.starts() > starts, 20, "it was not started again")
            self.board(pc, lambda board: board["link"] == "on" and len(board["people"]) == 2)
            other.says("is-off", id=key, why="closed")
            self.settled(other)
            self.meet()
            self.lent()
            self.works("On the card of STUDIO-01")
        self.two.tell(answers={"fetch": []})
        self.go()
        self.orders(self.two, "fetch", 1, 30)
        starts = self.two.starts()
        self.two.tell(fall=True)  # while the model is on its way
        wait_until(lambda: self.two.starts() > starts, 20, "it was not started again")
        self.board(self.two, lambda board: board["link"] == "on" and len(board["people"]) == 2)
        self.meet()
        self.done()
        self.keeps_nothing()


class Ends(BorrowTest):
    """What was asked for ends without a model, and nothing of it stays on either side."""

    def runs_there(self):
        self.plan(waits=True)
        self.asks()
        self.works("On the card of STUDIO-01")

    def waits_there(self):
        self.press(self.one, "team.lend-away", on=True)
        self.rests(HERE)
        self.asks()
        self.works("Waits until the person at STUDIO-01 is away")

    def test_the_right_is_taken_away_while_it_waits(self):
        self.both()
        self.waits_there()
        self.press(self.one, "team.lend", person="bia", day=0, week=0)
        self.fails('STUDIO-01 said: "It is not lent to you any more"')
        self.keeps_nothing()
        self.assertEqual(self.made(), [])
        wait_until(lambda: self.lending()["others"] == [], 20, "it is still lent to her")

    def test_the_right_is_taken_away_while_it_runs(self):
        """What is on the card goes on, and she gets it. Nothing new is taken."""
        self.both()
        self.runs_there()
        self.press(self.one, "team.lend", person="bia", day=0, week=0)
        wait_until(lambda: self.lending()["others"] == [], 20, "it is still lent to her")
        self.go()
        self.done()
        self.keeps_nothing()

    def test_the_limit_is_reached(self):
        self.both()
        self.press(self.one, "team.lend", person="bia", day=5, week=60)
        wait_until(lambda: self.lent()["day"] == [0, 5], 20, "she does not know the limit")
        self.runs_there()
        wait_until(lambda: self.lent()["day"] == [5, 5], 20, "the run does not count")
        with self.assertRaisesRegex(Exception, "One run on STUDIO-01 can take 5 minutes, and 0 of 5 are left today"):
            self.asks("more.glb").result(30)
        self.go()
        wait_until(lambda: (self.project / "door.glb").exists(), 30, "the first one did not come")
        self.keeps_nothing()
        self.assertEqual(len(self.made()), 1)

    def test_she_is_taken_out_while_it_waits(self):
        self.both()
        self.waits_there()
        self.she_is_taken_out()

    def test_she_is_taken_out_while_it_runs(self):
        self.both()
        self.runs_there()
        self.she_is_taken_out()

    def she_is_taken_out(self):
        self.two.says("taken-out")
        self.one.tell(change={"change": "remove", "key": self.hers})
        self.fails("The network of the team is off")
        lent = self.one.network() / "lent"
        wait_until(lambda: not self.has_run(self.one) and not list(lent.glob("*")), 30, "his PC keeps something of it")
        self.assertEqual([each["end"] for each in self.lines(self.one)], ["taken-out"])
        self.assertIsNone(self.two.network())

    def test_he_is_taken_out(self):
        self.both()
        self.runs_there()
        self.two.tell(change={"change": "remove", "key": self.his})
        self.fails("STUDIO-01 is not in the team any more")
        kept = json.loads((self.two.network() / "asked.json").read_text(encoding="utf-8"))
        self.assertEqual((kept["open"], kept["overs"], kept["lends"]), ([], [], {}))

    def test_no_room(self):
        self.both()
        self.falls(self.two)
        self.back(self.two, "--team-room", "10")
        self.asks()
        self.fails("STUDIO-01 gave 1 MB, and the disk of this PC has no room for it")
        self.assertEqual(self.two.got("fetch"), [])
        self.keeps_nothing()

    def test_no_answer_for_ten_minutes(self):
        self.both()
        self.one.end()
        self.asks()
        self.works("STUDIO-01 is asked")
        self.two.end()
        self.asked_before(10 * 60 + 1)
        self.begin(self.two)
        self.fails("STUDIO-01 did not answer for 10 minutes")
        self.back(self.one)
        self.keeps_nothing()  # he made nothing that nobody waits for
        self.assertEqual(self.made(), [])

    def test_not_made_in_a_day(self):
        self.both()
        self.runs_there()
        for seconds in (10 * 60 + 1, 24 * 60 * 60):
            self.falls(self.two)
            self.asked_before(seconds)
            self.back(self.two)
            if seconds < 3600:  # he answered, so it goes on
                self.works("On the card of STUDIO-01")
        self.fails("STUDIO-01 did not make it in 24 hours")
        self.keeps_nothing()

    def test_the_network_is_turned_off(self):
        self.both()
        self.by_settings()
        self.runs_there()
        self.switch(False)
        self.fails("The network of the team is off")
        wait_until(lambda: not self.has_run(self.one), 30, "his card still works for her")
        self.assertEqual([each["end"] for each in self.lines(self.one)], ["given-up"])


class Kept(BorrowTest):
    """What was made and is here whole goes into the project, also when the network is turned off before."""

    def test_while_the_host_runs(self):
        self.both()
        self.by_settings()
        asked = self.two.network() / "asked.json"
        self.asks()
        wait_until(lambda: list(asked.with_name("asked").glob("*/model-1.glb")), 30, "it did not come")
        self.switch(False)
        self.board(self.two, lambda board: board["state"] == "off")
        self.done()
        wait_until(lambda: not list(asked.with_name("asked").glob("*")), 20, "its folder stayed")
        kept = json.loads(asked.read_text(encoding="utf-8"))
        self.assertEqual((kept["open"], list(kept["lends"])), ([], [self.his]))

    def test_at_the_next_start(self):
        self.falls_and_is_off("borrow-made")

    def test_at_the_next_start_when_it_was_not_written(self):
        self.falls_and_is_off("borrow-fetched")

    def falls_and_is_off(self, step):
        self.both()
        self.falls(self.two)
        self.back(self.two, "--team-dies", step)
        self.asks()
        wait_until(lambda: self.two.process.poll() == 9, 30, f"it did not fall at {step}")
        self.falls(self.two)
        self.begin(self.two, on=False)
        self.done()
        wait_until(lambda: not list((self.two.network() / "asked").glob("*")), 20, "its folder stayed")
        self.two.end()
        self.back(self.two)
        self.keeps_nothing()  # he hears that it is over once it is on again


class PlayedTest(BorrowTest):
    """One host, of Bia. What the PC of Rui says is from the test, and it can be anything."""

    def setUp(self):
        super().setUp()
        self.her_pc()
        self.his, self.there = HIS, self.place / "his"
        self.there.mkdir()
        (self.two.room / "wires.json").write_text(json.dumps({HIS: str(self.there), IVOS: str(self.there)}), encoding="utf-8")
        # At once, so that what he lends comes in one batch with the first list that she gets.
        lines = [{"change": {"change": "make", "key": HIS, "person": "rui", "name": "Rui", "pc": "STUDIO-01"}},
                 {"change": {"change": "add", "key": "me", "person": "bia", "name": "Bia", "pc": "STUDIO-02"}},
                 {"change": {"change": "add", "key": IVOS, "person": "ivo", "name": "Ivo", "pc": "STUDIO-03"}},
                 *({"say": {"is": "is-on", "id": each, "way": "direct", "address": None}} for each in (HIS, IVOS)), self.came({"say": "lends", "things": [THING]})]
        with open(self.two.room / "orders.jsonl", "a", encoding="utf-8") as file:
            file.write("".join(json.dumps(line) + "\n" for line in lines))
        self.board(self.two, lambda board: len(board["people"]) == 3)

    def came(self, line, by=HIS):
        return {"say": {"is": "came", "id": by, "line": line}}

    def he_says(self, line, by=HIS):
        self.two.tell(**self.came(line, by))

    def all_is_heard(self):
        """What was said before this is done: Ivo lends something else each time."""
        self.times = getattr(self, "times", 0) + 1
        self.he_says({"say": "lends", "things": [THING | {"before": self.times}]}, IVOS)
        wait_until(lambda: any(each["id"] == IVOS and each["before"] == self.times for each in self.lending()["others"]), 10, "Ivo was not heard")
        self.he_says({"say": "lends", "things": []}, IVOS)
        wait_until(lambda: all(each["id"] != IVOS for each in self.lending()["others"]), 10, "Ivo was not heard")

    def request(self, to="door.glb"):
        """She asks him. Gives the id."""
        def asked():
            return [each["line"]["id"] for each in self.two.got("send") if each["to"] == HIS and each["line"]["say"] == "lend-make"]
        before = set(asked())
        self.asks(to)
        return wait_until(lambda: next((each for each in asked() if each not in before), None), 20, "he was not asked")

    def state(self, number, state, by=HIS, **more):
        self.he_says({"say": "lend-state", "id": number, "state": state, **more}, by)

    def gives(self, data):
        """He truly has this file for her. What he has to say of it."""
        file = self.there / digest(data)
        file.write_bytes(data)
        with open(self.there / "offers.jsonl", "a", encoding="utf-8") as offers:
            offers.write(json.dumps({"do": "offer", "file": file.name, "path": file.as_posix()}) + "\n")
        return {"end": ".glb", "file": file.name, "size": len(data)}

    def nothing_came(self, fetches=0):
        self.assertEqual(len(self.two.got("fetch")), fetches)
        wait_until(lambda: not list((self.two.network() / "asked").glob("*")), 20, "a folder stayed")
        self.assertEqual([each for each in self.place.rglob("*") if each.name.startswith("evil") or each.suffix in (".exe", ".part")], [])


class Lies(PlayedTest):
    def test_lent_with_the_first_list(self):
        wait_until(lambda: [each["isOn"] for each in self.lending()["others"]] == [True], 3, "what he lends was not heard")

    def test_files_that_are_not_fetched(self):
        good = self.gives(glb())
        large = good | {"size": 600 << 20}
        no_model, many, much = "STUDIO-01 gave a file that is no 3D model", "STUDIO-01 gave no files, or more than 50", "STUDIO-01 gave more than 1 GB"
        for files, sentence in (
            ([], many), ([good] * 51, many), ({"0": good}, many), ("evil.glb", many),
            ([good | {"size": 0}], no_model), ([good | {"size": -1}], no_model), ([good | {"size": 1.5}], no_model), ([good | {"size": str(good["size"])}], no_model),
            ([large, large], much), ([good | {"size": (1 << 30) + 1}], much), ([good | {"size": (1 << 64) - 1}], much),
            ([good, good | {"end": ".exe"}], no_model), ([good | {"end": "/../../evil.glb"}], no_model), ([good | {"end": "\\..\\..\\evil.glb"}], no_model), ([good | {"end": ".glb:evil"}], no_model), ([good | {"end": ""}], no_model), ([good | {"end": 7}], no_model),
            ([good | {"file": "../evil"}], no_model), ([good | {"file": good["file"].upper()}], no_model), ([good | {"name": "evil.glb"}], no_model), ([{"end": ".glb"}], no_model), ([None], no_model),
        ):
            with self.subTest(files=str(files)[:150]):
                self.state(self.request(), "done", files=files)
                self.fails(sentence)
        self.nothing_came()

    def test_a_file_of_another_size(self):
        good = self.gives(glb())
        for at, size in enumerate((len(glb()) + 1, 1), 1):
            self.state(self.request(), "done", files=[good | {"size": size}])
            self.fails("The files of STUDIO-01 are not what it said of them")
            self.nothing_came(at)

    def test_states_that_are_not_for_it(self):
        good = self.gives(glb())
        number = self.request()
        self.state("9" * 32, "done", files=[good])
        self.state(number, "failed", by=IVOS, why="evil")
        self.state(number, "done", by=IVOS, files=[good])
        self.state(number, "over", by=IVOS)
        for wrong in ({"state": "made"}, {"state": 7}, {"state": "failed"}, {"state": "failed", "why": ["evil"]}, {"state": "waits", "before": -1, "forAway": False}, {"state": "waits", "before": 1, "forAway": "no"},
                      {"state": "runs", "minutes": 1e300, "most": 5}, {"state": "runs", "minutes": 1}, {"state": "brings", "path": "evil"}, {"state": "done"}):
            self.he_says({"say": "lend-state", "id": number, **wrong})
        for wrong in ({}, {"id": 7, "state": "over"}, {"id": number.upper(), "state": "over"}, {"id": number + "0", "state": "over"}):
            self.he_says({"say": "lend-state", **wrong})
        self.all_is_heard()
        self.works("STUDIO-01 is asked")
        self.assertEqual(self.two.got("fetch"), [])
        self.state(number, "done", files=[good])
        self.done(0)

    def test_a_long_reason(self):
        for state in ("failed", "no"):
            self.state(self.request(), state, why='bad"\r\n\x1b[31m\u202e\x00' + "x" * 100_000)
            self.fails("STUDIO-01 said: \"bad'")
            self.assertLess(len(self.job()["note"]), 500)
        self.state(self.request(), "failed", why="\x07\n")
        self.fails("STUDIO-01 did not make it and did not say why")
        self.nothing_came()

    def test_what_he_lends_is_wrong(self):
        before = self.lent()
        for wrong in ({"takes": []}, {"takes": [5]}, {"takes": [1] * 6}, {"takes": ["1"]}, {"takes": 1}, {"most": -1}, {"most": 1e9}, {"most": "5"}, {"day": [0]}, {"day": [0, 30, 1]}, {"day": [-1, 30]}, {"week": [0, 1e300]}, {"week": None},
                      {"before": -1}, {"before": 1.5}, {"before": 1 << 63}, {"forAway": 1}, {"path": "evil"}):
            self.he_says({"say": "lends", "things": [THING | wrong]})
        for things in ([THING] * 21, {"0": THING}, "3d-script", None):
            self.he_says({"say": "lends", "things": things})
        self.he_says({"say": "lends"})
        self.he_says({"say": "lends", "things": [], "path": "evil"})
        self.all_is_heard()
        self.assertEqual(self.lending()["others"], [before])

    def services(self, until, why):
        """What others lend of their services, once it is so."""
        return wait_until(lambda: until(found := self.lending()["services"]) and [found], 10, lambda: f"{why}: {self.lending()['services']}")[0]

    def test_a_service_that_he_lends(self):
        self.he_says({"say": "lends", "things": [THING, SERVICE, {"kind": "openrouter:chat", "name": "Open\nRouter", "takes": 0, "isReady": False, "why": "No\x1b key " + "x" * 9000, "day": [0, 2e5], "week": [9.5, 1e9]}]})
        image, answers = self.services(lambda all: len(all) == 2, "they were not heard")
        self.assertEqual(image, {"id": HIS, "pc": "STUDIO-01", "person": "rui", "name": "Rui", "isOn": True, "kind": "openai:image", "service": "openai", "serviceName": "GPT", "title": "Images", "unit": "pictures", "takes": 4, "isReady": True, "why": "", "day": [2, 20], "week": [2, 60]})
        self.assertEqual((answers["serviceName"], answers["unit"], answers["isReady"], answers["week"]), ("OpenRouter", "tokens", False, [9.5, 1e9]))
        self.assertTrue(answers["why"].startswith("No key x") and answers["why"].isprintable() and len(answers["why"]) == 200, answers["why"][:300])
        self.assertEqual([each["id"] for each in self.lending()["others"]], [HIS])  # the script is not among them
        # One of Ivo, who lends no script, and it goes with the next word of his.
        self.he_says({"say": "lends", "things": [SERVICE]}, IVOS)
        self.services(lambda all: [each["name"] for each in all] == ["Rui", "Rui", "Ivo"] or [each["name"] for each in all] == ["Ivo", "Rui", "Rui"], "Ivo was not heard")
        self.he_says({"say": "lends", "things": []}, IVOS)
        self.services(lambda all: {each["name"] for each in all} == {"Rui"}, "Ivo is still there")
        # Off he stays, and once he is back only what he says then counts.
        self.two.says("is-off", id=HIS, why="closed")
        self.services(lambda all: [each["isOn"] for each in all] == [False, False], "he is on")
        self.two.says("is-on", id=HIS, way="direct", address=None)
        self.services(lambda all: not all, "what he said before is still there")
        self.he_says({"say": "lends", "things": [SERVICE]})
        self.services(lambda all: [each["isOn"] for each in all] == [True], "he was not heard again")
        self.two.tell(change={"change": "remove", "key": HIS})
        self.services(lambda all: not all, "he is taken out and still there")

    def test_what_he_lends_of_a_service_is_wrong(self):
        self.he_says({"say": "lends", "things": [SERVICE]})
        before = self.services(lambda all: len(all) == 1, "it was not heard")
        for wrong in ({"name": 7}, {"takes": -1}, {"takes": 5}, {"takes": [1]}, {"isReady": 1}, {"why": None}, {"day": [0]}, {"day": [-1, 3]}, {"week": [0, 1e10]}, {"week": "9"}, {"model": "x"}):
            self.he_says({"say": "lends", "things": [SERVICE | wrong]})
        self.he_says({"say": "lends", "things": [SERVICE, SERVICE]})
        self.he_says({"say": "lends", "things": [{name: value for name, value in SERVICE.items() if name != "why"}]})
        self.all_is_heard()
        self.assertEqual(self.lending()["services"], before)
        # What a newer version lends is passed over, and the rest counts.
        self.he_says({"say": "lends", "things": [*(SERVICE | {"kind": kind} for kind in ("openai:video", "openai", ":image", "../a:image", "a" * 90 + ":image", 7, None)), "a", SERVICE | {"day": [3, 20]}]})
        self.services(lambda all: [(each["kind"], each["day"]) for each in all] == [("openai:image", [3, 20])], "the rest was not heard")

    def test_his_lines_of_services(self):
        line = {"time": 1_800_000_000, "pc": "STUDIO-02", "kind": "openrouter:chat", "minutes": 120_000, "end": "made"}
        script = {"time": 1_800_000_000, "pc": "STUDIO-02", "kind": "3d-script", "minutes": 4, "end": "made"}
        self.he_says({"say": "lends", "things": [SERVICE]})
        self.services(lambda all: len(all) == 1, "it was not heard")
        pool = ThreadPoolExecutor(1)
        self.addCleanup(pool.shutdown)
        uses = pool.submit(self.two.line("window", self.two.window.pid).call, "team.lend-uses", pc=HIS)
        asked = wait_until(lambda: [found] if len(found := [each["line"] for each in self.two.got("send") if each["line"]["say"] == "lend-uses"]) == 2 else None, 10, "he was not asked for both")[0]
        self.assertEqual(asked, [{"say": "lend-uses"}, {"say": "lend-uses", "of": "services"}])
        self.he_says({"say": "lend-uses", "lines": [script]})
        for wrong in ({"kind": "3d-script"}, {"kind": "evil"}, {"minutes": 1e10}, {"end": "evil"}, {"model": "x"}):
            self.he_says({"say": "lend-uses", "of": "services", "lines": [line | wrong]})
        self.he_says({"say": "lend-uses", "of": "evil", "lines": [line]})
        self.all_is_heard()
        self.assertFalse(uses.done())
        self.he_says({"say": "lend-uses", "of": "services", "lines": [line]})
        uses = uses.result(20)
        self.assertEqual([(each["kind"], each["minutes"]) for each in uses["lines"]], [("3d-script", 4)])
        self.assertEqual([(each["kind"], each["minutes"], each["person"], each["end"]) for each in uses["services"]["lines"]], [("openrouter:chat", 120_000, "bia", "made")])
        self.assertEqual((uses["sums"], uses["services"]["sums"]), ([], []))

    def test_his_lines_are_wrong(self):
        line = {"time": 1_800_000_000, "pc": "STUDIO-02", "kind": "3d-script", "minutes": 4, "end": "made"}
        self.he_says({"say": "lend-uses", "lines": [line | {"minutes": 1}]})  # nobody asked
        self.all_is_heard()
        pool = ThreadPoolExecutor(1)
        self.addCleanup(pool.shutdown)
        uses = pool.submit(self.two.line("window", self.two.window.pid).call, "team.lend-uses", pc=HIS)
        wait_until(lambda: any(each["line"]["say"] == "lend-uses" for each in self.two.got("send")), 10, "he was not asked")
        for wrong in ({"time": -1}, {"time": 1 << 50}, {"pc": 7}, {"kind": "evil"}, {"minutes": -1}, {"minutes": 1e9}, {"end": "evil"}, {"person": "rui"}):
            self.he_says({"say": "lend-uses", "lines": [line | wrong]})
        for lines in ([line] * 201, {"0": line}, None, [None]):
            self.he_says({"say": "lend-uses", "lines": lines})
        self.he_says({"say": "lend-uses", "lines": [line | {"pc": "S\n\x1b" + "x" * 100_000}]})
        lines = uses.result(20)["lines"]
        self.assertEqual([(each["minutes"], each["person"], each["end"]) for each in lines], [(4, "bia", "made")])
        self.assertTrue(lines[0]["pc"].isprintable() and len(lines[0]["pc"]) < 100, lines[0]["pc"][:200])


class Page(BorrowTest):
    def test_what_others_lend_and_how_she_ends_it(self):
        self.both()
        other = self.lent()
        self.assertEqual({name: other[name] for name in ("id", "pc", "person", "name", "takes", "most", "day", "week")}, {"id": self.his, "pc": "STUDIO-01", "person": "rui", "name": "Rui", "takes": [1, 2], "most": 5, "day": [0, 30], "week": [0, 60]})
        self.plan(waits=True)
        self.asks()
        asked = wait_until(lambda: next((each for each in self.lending()["asked"] if each["progress"].startswith("On the card of STUDIO-01")), None), 30, "it did not begin")
        wait_until(self.made, 20, "the script did not begin")
        with self.assertRaisesRegex(Exception, "Only the person"):
            self.two.page.call("team.lend-cancel", press="0" * 32, id=asked["id"])
        self.press(self.two, "team.lend-cancel", id=asked["id"])
        job = self.ended()
        self.assertEqual(job["state"], "failed")
        self.assertIn("You ended it", job["note"])
        self.keeps_nothing()
        lines = self.two.page.call("team.lend-uses", pc=self.his)
        self.assertEqual(([(each["person"], each["name"], each["pc"]) for each in lines["lines"]], lines["sums"]), ([("bia", "Bia", "STUDIO-02")], []))

    def test_what_she_used_of_a_service(self):
        """Two true hosts. She cannot ask for a service yet, so the test says it for her."""
        fake, key = FakeService(self), new_key()
        fake.answers = [picture()]
        services = self.place / "one/store/host/services"
        services.mkdir(parents=True, exist_ok=True)
        (services / "stand-ins.json").write_text(json.dumps({"openai": fake.address}), encoding="utf-8")
        self.both()
        self.one.page.call("services.key", service="openai", sealed=sealed(key))
        self.press(self.one, "team.lend", person="bia", kind="openai:image", day=3, week=9)

        def lent():
            return next((each for each in self.lending()["services"] if each["isReady"]), {})
        wait_until(lent, 20, "the service is not lent to her")
        self.assertEqual((lent()["name"], lent()["pc"], lent()["serviceName"], lent()["day"], lent()["week"]), ("Rui", "STUDIO-01", "GPT", [0, 3], [0, 9]))
        work = json.dumps({"prompt": WORDS, "format": "png"}).encode()
        file = self.two.room / digest(work)
        file.write_bytes(work)
        with open(self.two.room / "offers.jsonl", "a", encoding="utf-8") as offers:
            offers.write(json.dumps({"do": "offer", "file": file.name, "path": file.as_posix()}) + "\n")
        self.one.says("came", id=self.hers, line={"say": "lend-make", "id": "ab" * 16, "kind": "openai:image", "most": 1, "work": {"file": file.name, "size": len(work)}, "pictures": []})
        wait_until(lambda: lent().get("day") == [1, 3] and lent()["week"] == [1, 9], 20, lambda: f"it does not count: {self.lending()['services']}")
        wait_until(lambda: [each["state"] for each in self.one.page.call("team.lending")["mine"]["services"]["now"]] == ["done"], 20, "it was not made")
        self.one.says("came", id=self.hers, line={"say": "lend-over", "id": "ab" * 16})
        uses = wait_until(lambda: (said := self.two.page.call("team.lend-uses", pc=self.his))["services"]["lines"] and said, 20, "no line of it")
        self.assertEqual([(each["kind"], each["minutes"], each["end"], each["name"]) for each in uses["services"]["lines"]], [("openai:image", 1, "made", "Bia")])
        self.assertEqual(uses["lines"], [])
        self.assertNotIn(key[3:27], json.dumps([self.lending(), uses]))
