"""The services with a key that this PC lends to the team, such as GPT. One true host with fake_nextlink.py, which plays the PCs that ask, and
fake_services.py in the place of each service. The key is an invented one, and each test ends with a look for it in all that left the host.
See docs/specs/team-network.md, "AI services of others".
"""
import base64
import json
import uuid

from editor import wait_until
from fake_services import (
    MP3,
    FakeService,
    chat,
    decisions,
    elevenlabs,
    error,
    glb,
    meshy,
    picture,
    png,
)
from team import HERS, sealed
from test_services import new_key
from test_team_lend import IVOS, LendTest

ASKED, ANSWERED = "a copper kettle on a stove", "It is a kettle with a lid"
IMAGE, CHAT, SPEECH = "openai:image", "openrouter:chat", "elevenlabs:speech"


class KeyTest(LendTest):
    """`services` has the fake of each service, and `sent_keys` the key that the person gave it."""

    def setUp(self):
        super().setUp()
        self.services, self.own_keys = {}, {}

    def name_script(self, pc, **more):
        super().name_script(pc, **more)
        (pc.store / "host/services/stand-ins.json").write_text(json.dumps({name: fake.address for name, fake in self.services.items()}), encoding="utf-8")

    def lends(self, *more, **answers):
        """The PC of Rui with these services, each with a key. Bia has a right for what `right` gives her, and `more` are her other PCs."""
        for name, answer in answers.items():
            self.services[name] = FakeService(self)
            self.services[name].answers = answer if isinstance(answer, list) else [answer(self.services[name]) if answer == meshy else answer]
        pc = self.of_two()
        self.others = [HERS, *more]
        for other in more:
            pc.tell(change={"change": "add", "key": other, "person": "bia", "name": "Bia", "pc": "STUDIO-04"})
            self.board(pc, lambda board: any(len(each["pcs"]) == 2 for each in board["people"]))
        for other in self.others:
            (self.place / other[:4]).mkdir()
        (pc.room / "wires.json").write_text(json.dumps({other: str(self.place / other[:4]) for other in self.others}), encoding="utf-8")
        self.connect(pc)
        for name in answers:
            self.own_keys[name] = new_key()
            pc.page.call("services.key", service=name, sealed=sealed(self.own_keys[name]))
        return pc

    def right(self, pc, kind, day=3, week=9, person="bia"):
        self.press(pc, "team.lend", person=person, kind=kind, day=day, week=week)

    def work(self, text, by=HERS):
        """The file with what is asked for, offered by that PC."""
        file = self.picture(text if isinstance(text, bytes) else json.dumps(text).encode(), by, type="work")
        return {"file": file["file"], "size": file["size"]}

    def wants(self, pc, kind, by=HERS, number=None, most=1, pictures=(), line=None, **work):
        """A request for a service: `line` has other members of the message, and the rest is the work. Gives its id."""
        number = number or uuid.uuid4().hex
        if kind.endswith((":image", ":speech")):
            work = {"prompt": ASKED, "format": "mp3" if kind == SPEECH else "png", **work}
        given = {"say": "lend-make", "id": number, "kind": kind, "most": most, "work": self.work(work, by), "pictures": [self.picture(each, by) for each in pictures]}
        self.says_to(pc, given | (line or {}), by)
        return number

    def no(self, pc, why, kind=IMAGE, to=HERS, **more):
        """It is refused with these words, and the service heard nothing."""
        before = self.asked(pc)
        said = self.state(pc, self.wants(pc, kind, by=to, **more), "no", to)
        self.assertIn(why, said["why"])
        self.assertEqual(self.asked(pc), before)

    def asked(self, pc):
        return {name: len(fake.asked) for name, fake in self.services.items()}

    def things(self, pc, to=HERS):
        """What that PC was told last that it may use of a service."""
        return {each["kind"]: each for each in self.said(pc, "lends", to=to)[-1]["things"]}

    def hears(self, pc, kind, until, to=HERS):
        return wait_until(lambda: (thing := self.things(pc, to).get(kind)) and until(thing) and thing, 10, lambda: f"{kind}: {self.things(pc, to)}")

    def every_file(self, place):
        for file in place.rglob("*"):
            if file.is_file():
                try:
                    yield file, file.read_bytes()
                except OSError:
                    continue  # locked by the host: no file of this

    def no_key_anywhere(self, pc):
        """Neither in a file of this PC, nor in a message, nor in what the other PC could take. A piece of it counts too."""
        pieces = [key[3:27].encode() for key in self.own_keys.values()]
        self.assertTrue(pieces)
        for place in (pc.store, pc.room, *(self.place / other[:4] for other in self.others)):
            for file, data in self.every_file(place):
                self.assertFalse(any(piece in data for piece in pieces), file)
        for offer in pc.got("offer"):
            self.assertNotIn("keys", offer["path"])
        said = json.dumps([pc.page.call("team.lending"), pc.page.call("team.lend-uses"), pc.page.call("services.list")])
        self.assertFalse(any(piece.decode() in said for piece in pieces))

    def nothing_left(self, pc):
        """After `over`: no work, no result, no words, and no key."""
        places = (pc.network() / "lent", pc.store / "host/services/lent")

        def left():
            return [each.name for place in places for each in place.glob("*") if each.name != "jobs.json"]

        wait_until(lambda: not left(), 20, lambda: f"left: {left()}")
        for file, data in self.every_file(pc.store):
            for words in (ASKED.encode(), ANSWERED.encode(), png(33), MP3, glb()):
                self.assertNotIn(words, data, file)
        self.no_key_anywhere(pc)


class Makes(KeyTest):
    def test_a_picture(self):
        pc = self.lends(openai=picture(png(33)))
        self.assertNotIn(IMAGE, json.dumps(pc.got("send")))
        self.right(pc, IMAGE)
        thing = self.hears(pc, IMAGE, lambda thing: thing["isReady"])
        self.assertEqual((thing["day"], thing["week"], thing["name"], thing["why"]), ([0, 3], [0, 9], "GPT", ""))
        one = self.wants(pc, IMAGE)
        done = self.state(pc, one, "done")
        self.assertEqual(set(done), {"say", "id", "state", "files", "used", "model"})
        self.assertEqual((done["used"], done["files"][0]["end"], len(done["files"])), (1, ".png", 1))
        offered = next(each for each in pc.got("offer") if each["file"] == done["files"][0]["file"])
        self.assertEqual(offered["to"], [HERS])
        with open(offered["path"], "rb") as file:
            self.assertEqual(file.read(), png(33))
        service = self.services["openai"]
        self.assertEqual(service.keys(), [f"Bearer {self.own_keys['openai']}"])
        self.assertEqual(json.loads(service.asked[0]["body"])["prompt"], ASKED)
        self.hears(pc, IMAGE, lambda thing: thing["day"] == [1, 3] and thing["week"] == [1, 9])
        self.no_key_anywhere(pc)
        self.over(pc, one)
        self.state(pc, one, "over")
        self.nothing_left(pc)
        self.assertEqual(self.lines(pc), [])  # those are of the script
        # The same id again makes nothing.
        self.wants(pc, IMAGE, number=one)
        wait_until(lambda: [each["state"] for each in self.told(pc, one)][-2:] == ["over", "over"])
        self.assertEqual(len(service.asked), 1)

    def test_several_from_a_picture(self):
        pc = self.lends(openai=picture(png(33)))
        self.right(pc, IMAGE)
        done = self.state(pc, self.wants(pc, IMAGE, most=3, count=3, pictures=[png(7)]), "done")
        self.assertEqual((done["used"], len(done["files"])), (3, 3))
        self.assertTrue(all(base64.b64encode(png(7)) in each["body"] for each in self.services["openai"].asked))

    def test_an_answer(self):
        pc = self.lends(openrouter=chat(ANSWERED, cost=0.002))
        self.right(pc, CHAT, 100_000, 300_000)
        one = self.wants(pc, CHAT, most=20_000, prompt=ASKED)
        done = self.state(pc, one, "done")
        self.assertEqual((done["used"], [each["end"] for each in done["files"]]), (940, [".json"]))
        path = next(each["path"] for each in pc.got("offer") if each["file"] == done["files"][0]["file"])
        with open(path, encoding="utf-8") as file:
            self.assertEqual(json.load(file)["text"], ANSWERED)
        self.hears(pc, CHAT, lambda thing: thing["day"] == [940, 100_000])  # not the 20 000 that it could take
        self.over(pc, one)
        self.state(pc, one, "over")
        self.nothing_left(pc)

    def test_a_voice_a_model_and_decisions(self):
        pc = self.lends(elevenlabs=elevenlabs(), meshy=meshy, jev=decisions)
        for kind in (SPEECH, "meshy:model-3d", "jev:judge"):
            self.right(pc, kind)
        speech = self.state(pc, self.wants(pc, SPEECH, voice="abc123"), "done")
        self.assertEqual([each["end"] for each in speech["files"]], [".mp3"])
        self.assertTrue(any(path.split("?")[0].endswith("/abc123") for path in self.services["elevenlabs"].paths()))
        model = self.state(pc, self.wants(pc, "meshy:model-3d", pictures=[png(7)], format="glb"), "done", seconds=40)
        self.assertEqual(model["files"][0]["size"], len(glb()))
        judged = self.state(pc, self.wants(pc, "jev:judge", most=2, prompt=ASKED, questions=["Is it red?", "Is it old?"]), "done")
        self.assertEqual(judged["used"], 2)
        self.no_key_anywhere(pc)


class Refuses(KeyTest):
    def test_who_has_no_right(self):
        pc = self.lends(openai=picture(), openrouter=chat(ANSWERED))
        self.no(pc, "not lent to you")
        self.right(pc, IMAGE)
        self.no(pc, "not lent to you", CHAT, prompt=ASKED)
        self.state(pc, self.wants(pc, IMAGE), "done")
        self.right(pc, IMAGE, 0, 0)
        self.no(pc, "not lent to you")
        self.right(pc, IMAGE)
        pc.page.call("services.set", service="openai", isOn=False)
        self.hears(pc, IMAGE, lambda thing: not thing["isReady"] and thing["why"] == "GPT is off")
        self.no(pc, "GPT is off")

    def test_only_the_person_lends(self):
        pc = self.lends(openai=picture(), router=picture())
        right = {"person": "bia", "kind": IMAGE, "day": 3, "week": 9}
        for role in (None, "assistant", "bar"):
            self.refused("team.lend", pc.line(role).call, "team.lend", press=pc.press(), **right)
        self.refused("button", pc.page.call, "team.lend", press="00" * 16, **right)
        for kind in ("router:chat", "router:image", "own-script:model-3d", "openai:chat", "openai", "", "nobody:image"):
            self.refused("cannot be lent", self.press, pc, "team.lend", **(right | {"kind": kind}))
        for wrong in ({"day": 1.5}, {"day": -1}, {"day": 10}, {"day": 2e9, "week": 2e9}):
            self.refused("", self.press, pc, "team.lend", **(right | wrong))
        self.refused("not in the team", self.press, pc, "team.lend", **(right | {"person": "ivo"}))
        self.no(pc, "not lent to you")

    def test_what_is_no_request(self):
        pc = self.lends(openai=picture(), openrouter=chat(ANSWERED))
        self.right(pc, IMAGE, 20, 20), self.right(pc, CHAT, 100_000, 100_000)
        for most in (0, 1.5, "1", -1, None, 2_000_000_000):
            self.no(pc, "no request", most=most)
        work = self.work({"prompt": ASKED, "format": "png"})
        for line in ({"model": "x"}, {"work": {**work, "path": "a"}}, {"work": {**work, "size": (1 << 20) + 1}}, {"work": "a"}, {"pictures": [work]}, {"pictures": None}, {"words": ASKED}):
            self.no(pc, "no request", line=line)
        self.no(pc, "no request", pictures=[png(each) for each in range(5)])
        self.no(pc, "pictures", CHAT, most=20_000, pictures=[png(7)], prompt=ASKED)

    def test_what_is_no_work(self):
        pc = self.lends(openai=picture(), openrouter=chat(ANSWERED), elevenlabs=elevenlabs())
        self.right(pc, IMAGE, 20, 20), self.right(pc, SPEECH, 20, 20), self.right(pc, CHAT, 100_000, 100_000)
        for voice in ("../user", "a/b", "a?b", "..", "a%2Fb"):
            self.no(pc, "voice", SPEECH, voice=voice)
        self.no(pc, "more than what was asked for", count=3)
        for size in ("1024x1024/..", "big", "1x"):
            self.no(pc, "size", size=size)
        for more in ({"model": "x"}, {"address": "http://127.0.0.1/"}, {"headers": []}, {"voice": "a"}):
            self.no(pc, "not known here", **more)
        self.no(pc, "count", count="3"), self.no(pc, "count", count=-1)
        self.no(pc, "key", prompt=f"use {new_key()}")
        self.no(pc, "asked for", CHAT, most=100, prompt=ASKED)
        self.no(pc, "messages", CHAT, most=50_000, messages=[{"role": "tool", "text": ASKED}])
        self.no(pc, "cannot be read", line={"work": self.work(b"\xff{")})
        self.no(pc, "not what was said", line={"work": {**self.work({"prompt": ASKED, "format": "png"}), "size": 5}})
        # None of them counts.
        self.assertEqual([self.things(pc)[kind]["day"][0] for kind in (IMAGE, SPEECH, CHAT)], [0, 0, 0])
        self.state(pc, self.wants(pc, IMAGE), "done")

    def test_a_service_that_says_the_key(self):
        pc = self.lends(openai=picture())
        self.right(pc, IMAGE, 20, 20)
        mine = self.own_keys["openai"]
        plain = f"You sent {mine} and it is wrong"
        hidden = {"status": 400, "body": json.dumps({"error": {"message": plain}}).replace(mine, f"\\u{ord(mine[0]):04x}{mine[1:]}").encode()}
        for answer, state in ((error(400, plain), "failed"), (hidden, "failed"), (error(500, plain), "failed"), (error(401, plain), "no")):
            self.services["openai"].answers = [answer]
            self.state(pc, self.wants(pc, IMAGE), state)
            self.no_key_anywhere(pc)


class Limits(KeyTest):
    def test_of_a_day_with_all_her_computers(self):
        pc = self.lends(IVOS, openai=picture())
        self.right(pc, IMAGE, 3, 9)
        self.state(pc, self.wants(pc, IMAGE, most=2, count=2), "done")
        self.no(pc, "This can take 2, and 1 of 3 are left today", to=IVOS, most=2, count=2)
        self.state(pc, self.wants(pc, IMAGE, by=IVOS), "done", IVOS)
        for to in (HERS, IVOS):
            self.no(pc, "0 of 3 are left today", to=to)
            self.hears(pc, IMAGE, lambda thing: thing["day"] == [3, 3], to)
        # More of it, and she goes on. A smaller limit than what is used stops her.
        self.right(pc, IMAGE, 5, 9)
        self.state(pc, self.wants(pc, IMAGE), "done")
        self.right(pc, IMAGE, 1, 1)
        self.no(pc, "until Monday")

    def test_of_a_week(self):
        pc = self.lends(openai=picture())
        self.right(pc, IMAGE, 2, 2)
        self.state(pc, self.wants(pc, IMAGE, most=2, count=2), "done")
        self.right(pc, IMAGE, 3, 3)
        self.no(pc, "This can take 2, and 1 of 3 are left until Monday", most=2, count=2)

    def test_what_waits_counts(self):
        pc = self.lends(openai=picture(seconds=3))
        self.right(pc, IMAGE, 2, 9)
        first = self.wants(pc, IMAGE, most=2, count=2)
        self.state(pc, first, "runs")
        refused = self.state(pc, self.wants(pc, IMAGE), "no")
        self.assertIn("0 of 2 are left today", refused["why"])
        self.state(pc, first, "done")

    def test_the_week_of_the_person_themselves(self):
        """What the person set for this PC holds for a colleague too, who has a right for more."""
        pc = self.lends(openai=picture())
        self.press(pc, "services.limit", service="openai", kind="image", most=2)
        self.right(pc, IMAGE, 20, 20)
        self.state(pc, self.wants(pc, IMAGE, most=2, count=2), "done")
        self.no(pc, "GPT")

    def test_two_at_once_at_a_service(self):
        pc = self.lends(openai=picture(seconds=3), openrouter=chat(ANSWERED))
        self.right(pc, IMAGE, 9, 9), self.right(pc, CHAT, 100_000, 100_000)
        self.lend(pc)
        self.plan(waits=True)
        script = self.ask(pc, 7)
        self.state(pc, script, "runs")
        first, second, third = (self.wants(pc, IMAGE) for _ in range(3))
        self.state(pc, first, "runs"), self.state(pc, second, "runs")
        self.state(pc, third, "waits", before=0)
        # Another service waits for none of them, nor for the card.
        self.state(pc, self.wants(pc, CHAT, most=20_000, prompt=ASKED), "done", seconds=3)
        self.assertEqual(len(self.services["openai"].asked), 2)
        for each in (first, second, third):
            self.state(pc, each, "done")
        self.assertEqual(self.told(pc, script)[-1]["state"], "runs")
        self.go()
        self.state(pc, script, "done")


class Falls(KeyTest):
    STEPS = ("lend-taken", "lend-brought", "lend-began", "lend-started", "lend-ended", "lend-done", "lend-closed")

    def falls(self, pc, step, one):
        wait_until(lambda: pc.process.poll() == 9, 30, f"it did not fall at {step}")
        pc.end()
        self.again(pc)
        self.wants(pc, IMAGE, number=one)  # as the PC that asks does at each connection

    def line_of(self, pc, one):
        lines = [each for each in pc.page.call("team.lend-uses")["services"]["lines"] if each["id"] == one]
        self.assertEqual(len(lines), 1)
        return lines[0]

    def used_of(self, pc):
        return next(each["usedDay"] for each in self.mine(pc)["services"]["people"] if each["kind"] == IMAGE)

    def test_the_host_falls_at_each_step(self):
        """The service is asked once, so nothing is paid twice, it counts once, and she gets it."""
        pc = self.lends(openai=picture(png(33)))
        self.right(pc, IMAGE, 20, 20)
        service = self.services["openai"]
        for at, step in enumerate(self.STEPS, 1):
            with self.subTest(step):
                pc.end()
                self.again(pc, "--team-dies", step)
                one = self.wants(pc, IMAGE)
                if step == "lend-closed":
                    self.state(pc, one, "done")
                    self.over(pc, one)
                self.falls(pc, step, one)
                if step != "lend-closed":
                    self.state(pc, one, "done")
                    self.over(pc, one)
                self.state(pc, one, "over")
                self.assertEqual((len(service.asked), self.used_of(pc)), (at, at))
                self.assertEqual((self.line_of(pc, one)["end"], self.line_of(pc, one)["minutes"]), ("made", 1))
        self.nothing_left(pc)

    def test_the_host_is_killed_while_the_service_works(self):
        """Nobody knows if it was made, so it counts, and it is not asked for again."""
        pc = self.lends(openai=picture(png(33), seconds=3))
        self.right(pc, IMAGE, 20, 20)
        one = self.wants(pc, IMAGE, most=2, count=2)
        wait_until(lambda: self.services["openai"].asked, 20, "the service was not asked")
        pc.end()
        asked = len(self.services["openai"].asked)
        self.again(pc)
        self.wants(pc, IMAGE, number=one, most=2, count=2)
        self.assertIn("may have been made", self.state(pc, one, "failed")["why"])
        self.over(pc, one)
        self.state(pc, one, "over")
        self.assertEqual((self.line_of(pc, one)["end"], self.used_of(pc)), ("failed", 2))
        self.assertEqual(len(self.services["openai"].asked), asked)
        self.nothing_left(pc)

    def test_the_connection_program_falls(self):
        pc = self.lends(openai=picture(png(33)))
        self.right(pc, IMAGE)
        one = self.wants(pc, IMAGE)
        file = self.state(pc, one, "done")["files"][0]["file"]
        pc.tell(fall=True)
        self.orders(pc, "open", 2)
        self.board(pc, lambda board: board["link"] == "on")
        self.connect(pc)
        wait_until(lambda: [each["to"] for each in pc.got("offer") if each["file"] == file] == [[HERS]] * 2, 20, "it is not offered again")
        wait_until(lambda: [each["state"] for each in self.told(pc, one)].count("done") == 2, 20, "she is not told again")
        self.hears(pc, IMAGE, lambda thing: thing["day"] == [1, 3])
        self.assertEqual(len(self.services["openai"].asked), 1)


class Ends(KeyTest):
    def begins(self):
        pc = self.lends(openai=picture(png(33), seconds=3))
        self.right(pc, IMAGE, 20, 20)
        one = self.wants(pc, IMAGE)
        self.state(pc, one, "runs")
        wait_until(lambda: self.services["openai"].asked, 20, "the service was not asked")
        return pc, one

    def ended(self, pc, one, end):
        """It went out, so it counts with the most, and the answer that comes later goes to nobody."""
        line = wait_until(lambda: next((each for each in pc.page.call("team.lend-uses")["services"]["lines"] if each["id"] == one), None), 10, "it did not end")
        self.assertEqual((line["end"], line["minutes"]), (end, 1))
        self.nothing_left(pc)
        self.assertEqual(([each for each in pc.got("offer") if each["path"].endswith(".png")], len(self.services["openai"].asked)), ([], 1))

    def test_she_is_taken_out(self):
        pc, one = self.begins()
        pc.tell(change={"change": "remove", "key": HERS})
        self.ended(pc, one, "taken-out")
        self.assertEqual(self.mine(pc)["services"]["now"], [])

    def test_the_person_stops_it(self):
        pc, one = self.begins()
        self.press(pc, "team.lend-stop", id=one)
        self.assertTrue(self.state(pc, one, "failed")["why"])
        self.over(pc, one)
        self.state(pc, one, "over")
        self.ended(pc, one, "stopped")

    def test_she_gives_it_up(self):
        pc, one = self.begins()
        self.over(pc, one)
        self.state(pc, one, "over")
        self.ended(pc, one, "given-up")

    def test_the_network_is_turned_off(self):
        pc = self.lends(openai=picture(png(33), seconds=3))
        self.right(pc, IMAGE, 20, 20)
        pc.end()
        settings = pc.store / "settings.json"
        settings.write_text(json.dumps({"team.enabled": True}), encoding="utf-8")
        self.again(pc, on=False)
        self.board(pc, lambda board: len(board["people"]) > 1)
        self.connect(pc)
        one = self.wants(pc, IMAGE)
        wait_until(lambda: self.services["openai"].asked, 20, "the service was not asked")
        settings.write_text(json.dumps({"team.enabled": False}), encoding="utf-8")
        self.board(pc, lambda board: board["state"] == "off")
        self.nothing_left(pc)
        settings.write_text(json.dumps({"team.enabled": True}), encoding="utf-8")
        self.board(pc, lambda board: len(board["people"]) > 1)
        self.connect(pc)
        self.assertIn("turned it off", self.state(pc, one, "failed")["why"])
        self.over(pc, one)
        self.ended(pc, one, "stopped")


class Shows(KeyTest):
    def test_who_used_how_much_of_what(self):
        pc = self.lends(openai=picture(seconds=2), openrouter=chat(ANSWERED, cost=0.002))
        services = self.mine(pc)["services"]
        image = next(each for each in services["all"] if each["kind"] == IMAGE)
        self.assertEqual((image["service"], image["name"], image["title"], image["unit"], image["isReady"], image["beginDay"], image["beginWeek"]), ("openai", "GPT", "Images", "pictures", True, 20, 60))
        answers = next(each for each in services["all"] if each["kind"] == CHAT)
        self.assertEqual((answers["unit"], answers["beginDay"]), ("tokens", 200_000))
        self.assertEqual((services["people"], services["now"]), ([], []))
        self.assertFalse([each for each in services["all"] if each["service"] in ("router", "own-script", "team-script")])

        self.right(pc, IMAGE, 3, 9), self.right(pc, CHAT, 100_000, 300_000)
        one = self.wants(pc, IMAGE, most=2, count=2)
        self.state(pc, one, "runs")
        now = self.mine(pc)
        self.assertEqual([(each["id"], each["kind"], each["state"], each["most"]) for each in now["services"]["now"]], [(one, IMAGE, "runs", 2)])
        self.assertEqual((now["now"], now["people"][0]["usedDay"]), ([], 0))  # nothing of it is of the script
        two = self.wants(pc, CHAT, most=20_000, prompt=ASKED)
        for each in (one, two):
            self.state(pc, each, "done")
            self.over(pc, each)
            self.state(pc, each, "over")
        people = {each["kind"]: each for each in self.mine(pc)["services"]["people"]}
        self.assertEqual({kind: (each["name"], each["usedDay"], each["day"], each["usedWeek"], each["week"]) for kind, each in people.items()}, {IMAGE: ("Bia", 2, 3, 2, 9), CHAT: ("Bia", 940, 100_000, 940, 300_000)})
        history = pc.page.call("team.lend-uses")
        self.assertEqual((history["lines"], history["sums"]), ([], []))
        lines = {each["kind"]: each for each in history["services"]["lines"]}
        self.assertEqual({kind: (each["id"], each["minutes"], each["end"]) for kind, each in lines.items()}, {IMAGE: (one, 2, "made"), CHAT: (two, 940, "made")})
        self.assertEqual((lines[CHAT]["more"]["tokensIn"], lines[CHAT]["more"]["tokensOut"]), (900, 40))
        self.assertEqual({(each["kind"], each["day"], each["month"]) for each in history["services"]["sums"]}, {(IMAGE, 2, 2), (CHAT, 940, 940)})
        self.assertNotIn(ASKED, json.dumps(history))
        # Without a right she stays there while what she used counts.
        self.right(pc, IMAGE, 0, 0)
        self.assertIn((IMAGE, 0, 2), [(each["kind"], each["day"], each["usedWeek"]) for each in self.mine(pc)["services"]["people"]])
        # She asks for her own lines, and hears neither what it cost nor anything of the script.
        self.says_to(pc, {"say": "lend-uses", "of": "services"})
        said = self.said(pc, "lend-uses")[-1]
        self.assertEqual((said["of"], sorted((each["kind"], each["minutes"]) for each in said["lines"])), ("services", [(IMAGE, 2), (CHAT, 940)]))
        self.assertEqual(set(said["lines"][0]), {"time", "pc", "kind", "minutes", "end"})
        self.nothing_left(pc)
