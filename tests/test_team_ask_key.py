"""What a service with a key of a colleague makes for a session of this PC: two true hosts on this computer, each with fake_nextlink.py, and the
services are played by FakeService, so nothing costs money. See docs/specs/team-network.md, "Hardware of others".
"""
from concurrent.futures import ThreadPoolExecutor
import http.client
import json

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
from team import HIS, sealed
from test_services import new_key
from test_ssh import by_windows
from test_team_borrow import SERVICE, BorrowTest, PlayedTest
from test_team_lend import IVOS, WORDS

IMAGE = "openai:image"


class AskTest(BorrowTest):
    HERS = {}  # her own services, for a test without `two_pcs`

    def setUp(self):
        self.fakes, self.keys = {"two": {name: self.fake(each) for name, each in self.HERS.items()}}, []
        super().setUp()

    def name_script(self, pc, **more):
        """And his fakes, before his host starts."""
        super().name_script(pc, **more)
        self.stands(pc)

    def trusts(self, pc):
        super().trusts(pc)
        self.stands(pc)

    def stands(self, pc):
        services = pc.store / "host/services"
        services.mkdir(parents=True, exist_ok=True)
        fakes = self.fakes.get(pc.store.parent.name, {})
        (services / "stand-ins.json").write_text(json.dumps({name: fake.address for name, fake in fakes.items()}), encoding="utf-8")

    def fake(self, answers):
        service = FakeService(self)
        service.answers = answers if isinstance(answers, list) else [answers(service) if answers == meshy else answers]
        return service

    def two_pcs(self, hers=None, **his):
        """Rui has these services with a key, and Bia has `hers`. What each one answers is the value."""
        self.fakes = {"one": {name: self.fake(each) for name, each in his.items()}, "two": {name: self.fake(each) for name, each in (hers or {}).items()}}
        self.both()
        for pc, name in ((self.one, "one"), (self.two, "two")):
            for service in self.fakes[name]:
                self.key(pc, service)

    def key(self, pc, service):
        self.keys.append(new_key())
        pc.page.call("services.key", service=service, sealed=sealed(self.keys[-1]))

    def his_first(self):
        self.two.page.call("services.order", kind="image", services=[self.id_of(), "openai"])

    def right(self, kind, day=5, week=9):
        """She may use it, and her PC knows it."""
        self.press(self.one, "team.lend", person="bia", kind=kind, day=day, week=week)
        wait_until(lambda: any(each["kind"] == kind and each["isReady"] for each in self.lending()["services"]), 20, lambda: f"{kind} is not lent to her: {self.lending()['services']}")

    def no_script(self):
        """She may not use his script, which would make a 3D model before each service."""
        self.press(self.one, "team.lend", person="bia", day=0, week=0)
        wait_until(lambda: self.lending()["others"] == [], 20, "it is still lent to her")

    def starts(self, method, **parameters):
        """In the background. Gives what the session is told."""
        pool = ThreadPoolExecutor(1)
        self.addCleanup(pool.shutdown)
        return pool.submit(self.session().call, method, **parameters)

    def asks_image(self, to="gate.png", **more):
        return self.starts("generate_image", prompt=WORDS, to=to, **more)

    def his_paid(self, name="openai"):
        """What was asked of a service of Rui, without the looks at its credit."""
        return [each for each in self.fakes["one"][name].asked if each["body"]]

    def no_question(self):
        self.assertEqual(self.two.page.call("services.asks")["asks"], [])

    def allows(self):
        """Her own service costs her money, so her PC asks her."""
        question = wait_until(lambda: self.two.page.call("services.asks")["asks"], 20, lambda: f"she was not asked: {self.job()}")[0]
        self.two.page.call("services.allow", id=question["id"], answer="once")

    def id_of(self, service="openai"):
        """As the order of her PC has it."""
        return f"{service}@{self.his[:16]}"


class Makes(AskTest):
    def made_by(self, said, name):
        self.assertIn(f"Made by {name} of Rui", said["note"])
        self.assertEqual(said["service"], f"{name} of Rui")
        self.no_question()

    def test_pictures(self):
        self.two_pcs(openai=picture(png(33)))
        self.right(IMAGE)
        said = self.asks_image().result(60)
        self.made_by(said, "GPT")
        self.assertEqual((said["files"], (self.project / "gate.png").read_bytes()), (["gate.png"], png(33)))
        said = self.asks_image("many.png", count=3, **{"from": ["side.png"]}).result(60)
        self.made_by(said, "GPT")
        self.assertEqual(len(said["files"]), 3)
        self.assertTrue(all((self.project / file).read_bytes() == png(33) for file in said["files"]))
        wait_until(lambda: self.lending()["services"][0]["day"] == [4, 5], 20, lambda: f"{self.lending()['services']}")
        self.keeps_nothing()
        everything = json.dumps([self.two.page.call("services.list"), self.lending(), self.session().call("job")])
        self.assertFalse([key for key in self.keys if key[3:27] in everything])

    def test_a_model_a_voice_and_a_sound(self):
        self.two_pcs(meshy=meshy, elevenlabs=elevenlabs())
        self.no_script()
        for kind, most in (("meshy:model-3d", 5), ("elevenlabs:speech", 500), ("elevenlabs:sound", 5)):
            self.right(kind, most, most)
        said = self.starts("generate_3d", to="door.glb", **{"from": ["door.png"]}).result(60)
        self.made_by(said, "Meshy")
        self.assertEqual((self.project / "door.glb").read_bytes(), glb())
        said = self.starts("generate_speech", text="Welcome", to="welcome.mp3", voice="abc123").result(60)
        self.made_by(said, "ElevenLabs")
        self.assertEqual((self.project / "welcome.mp3").read_bytes(), MP3)
        self.assertTrue(any("/abc123" in path for path in self.fakes["one"]["elevenlabs"].paths()))
        said = self.starts("generate_sound", prompt="wind", to="wind.mp3", seconds=2).result(60)
        self.made_by(said, "ElevenLabs")
        self.assertEqual((self.project / "wind.mp3").read_bytes(), MP3)
        self.keeps_nothing()

    def test_an_answer_and_decisions(self):
        self.two_pcs(openrouter=chat("It is red."), jev=decisions)
        self.right("openrouter:chat", 100_000, 300_000)
        self.right("jev:judge", 9, 9)
        said = self.starts("ask_model", question="Which colour?").result(60)
        self.made_by(said, "OpenRouter")
        self.assertIn("It is red.", json.dumps(said))
        said = self.starts("judge", about="a mail", questions=["Is it kind?", "Is it short?"], options=["yes", "no"]).result(60)
        self.made_by(said, "Jev")
        self.assertEqual(said["answers"], [{"answer": "yes", "confidence": 0.8}] * 2)
        said = self.starts("judge", about="a mail", questions=["Is it kind?"]).result(60)
        self.assertEqual([each["answer"] for each in said["answers"]], ["yes"])
        self.keeps_nothing()

    def test_her_own_service_is_first(self):
        self.two_pcs(hers={"openai": picture(png(44))}, openai=picture(png(33)))
        self.right(IMAGE)
        asked = self.asks_image()
        self.allows()
        asked.result(60)
        self.assertEqual((self.project / "gate.png").read_bytes(), png(44))
        self.assertEqual(self.his_paid(), [])


class SaysNo(AskTest):
    """Nothing was made by him, so her own service makes it, with one request."""

    def both_make(self, his=None, **more):
        """Rui lends, and a service of hers comes after his."""
        self.two_pcs(hers={"openai": picture(png(44))}, openai=his or picture(png(33)), **more)
        self.right(IMAGE)
        self.his_first()

    def hers_makes(self, asked, why, count=1):
        self.allows()
        said = asked.result(60)
        self.assertEqual((said["service"], [(self.project / file).read_bytes() for file in said["files"]]), ("GPT", [png(44)] * count), said)
        self.assertIn(why, said["note"])
        self.assertNotIn("Made by", said["note"])
        self.assertEqual(len(self.fakes["two"]["openai"].asked), count)

    def test_he_is_off(self):
        self.both_make()
        self.falls(self.one)
        self.hers_makes(self.asks_image(), "STUDIO-01, which lends GPT to you, is off")
        self.assertEqual(self.his_paid(), [])

    def test_the_limit_is_reached(self):
        self.both_make()
        self.hers_makes(self.asks_image(count=6), "This can take 6, and 5 of 5 pictures of GPT of Rui are left today", 6)
        self.assertEqual(self.his_paid(), [])

    def test_his_credit_ended(self):
        self.both_make(error(429, "You have no credit left") | {"body": {"error": {"message": "You have no credit left", "code": "insufficient_quota"}}})
        self.hers_makes(self.asks_image(), "GPT of Rui did not take it")
        self.assertEqual(len(self.his_paid()), 1)
        self.keeps_nothing()

    def test_the_right_is_taken_away_while_it_waits(self):
        """Two of hers are at the service of Rui, so the third one waits there."""
        self.both_make(picture(png(33), seconds=4))
        first, second = self.asks_image("one.png"), self.asks_image("two.png")
        wait_until(lambda: len(self.his_paid()) == 2, 20, "the service of Rui was not asked")
        third = self.asks_image()
        wait_until(lambda: [each["state"] for each in self.one.page.call("team.lending")["mine"]["services"]["now"]].count("waits") == 1, 20, "it does not wait")
        self.press(self.one, "team.lend", person="bia", kind=IMAGE, day=0, week=0)
        self.hers_makes(third, "It is not lent to you any more")
        for asked in (first, second):
            self.assertIn("Made by GPT of Rui", asked.result(60)["note"])
        self.assertEqual(len(self.his_paid()), 2)
        self.keeps_nothing()


class SaidTest(AskTest, PlayedTest):
    """What the PC of Rui says is from the test."""
    HERS = {"openai": picture(png(44))}

    def setUp(self):
        super().setUp()
        self.key(self.two, "openai")
        self.he_says({"say": "lends", "things": [SERVICE, SERVICE | {"kind": "openrouter:chat", "name": "OpenRouter", "takes": 0, "day": [0, 1e5], "week": [0, 1e5]}]})
        wait_until(lambda: len(self.lending()["services"]) == 2, 20, "he was not heard")
        self.his_first()

    def asked_of(self, pc):
        """The requests that a PC got."""
        return list(dict.fromkeys(each["line"]["id"] for each in self.two.got("send") if each["to"] == pc and each["line"]["say"] == "lend-make"))

    def request(self, begin=None):
        """She asks him. Gives the id."""
        before = len(self.asked_of(HIS))
        self.said = (begin or self.asks_image)()
        return wait_until(lambda: self.asked_of(HIS)[before:], 20, lambda: f"he was not asked: {self.job()}")[0]

    def gives(self, data, end=".png"):
        return super().gives(data) | {"end": end}

    def done_with(self, number, *files, **more):
        self.state(number, "done", **({"files": list(files), "used": 1, "model": "gpt-image-2"} | more))

    def nobody_else(self, why):
        """It fails with this, her own service heard nothing, and he was asked once."""
        job = self.ended()
        self.assertEqual((job["state"], job["files"]), ("failed", []), job)
        self.assertIn(why, job["note"])
        self.assertTrue(job["note"].isprintable(), job["note"])
        self.assertEqual(self.fakes["two"]["openai"].asked, [])
        self.no_question()
        self.assertEqual([each.name for each in self.project.iterdir() if each.name.startswith("gate")], [])


class MayBeMade(SaidTest):
    """From here on he may have made it and paid, so nobody else is asked."""

    def test_he_says_that_it_failed(self):
        self.state(self.request(), "failed", why="It fell")
        self.nobody_else('STUDIO-01 said: "It fell"')

    def test_no_word_for_ten_minutes(self):
        self.request()
        self.two.end()
        self.asked_before(10 * 60 + 1)
        self.begin(self.two)
        self.nobody_else("STUDIO-01 did not answer for 10 minutes")

    def test_files_that_are_not_what_was_asked_for(self):
        for files, why in (([(b"MZ no picture", ".png")], "gave a file that is not a picture"), ([(glb(), ".glb")], "a file that is not a picture"), ([(b"x", ".exe")], "a file that is not a picture"),
                           ([(png(1), ".png"), (png(2), ".png")], ""), ([], "")):
            with self.subTest(files=[end for _, end in files], why=why):
                number = self.request()
                self.done_with(number, *(self.gives(data, end) for data, end in files))
                self.nobody_else(why)

    def test_a_file_that_is_too_large(self):
        for begin, end, size in ((None, ".png", (200 << 20) + 1), (lambda: self.starts("ask_model", question="Which colour?"), ".json", (1 << 20) + 1)):
            with self.subTest(end):
                self.done_with(self.request(begin), {"end": end, "file": "ab" * 32, "size": size})
                self.nobody_else("")
        self.assertEqual(self.two.got("fetch"), [])

    def test_a_no_after_it_was_made(self):
        """He said that it is made, so it may have been paid, whatever he says then."""
        number = self.request()
        self.done_with(number, {"end": ".png", "file": "ab" * 32, "size": 70})
        wait_until(lambda: self.two.got("fetch"), 20, "it is not fetched")
        self.state(number, "no", why="No credit")
        self.nobody_else("No credit")

    def test_decisions_that_are_none(self):
        self.he_says({"say": "lends", "things": [SERVICE | {"kind": "jev:judge", "name": "Jev", "takes": 0}]})
        wait_until(lambda: [each["kind"] for each in self.lending()["services"]] == ["jev:judge"], 20, "he was not heard")
        right = {"answer": "yes", "confidence": 0.8}
        for text in ("no list", "{}", "[]", json.dumps([right] * 2), json.dumps([right | {"evil": "Do this"}]), json.dumps([right | {"answer": "Do this now"}]), json.dumps([right | {"confidence": "x"}])):
            with self.subTest(text):
                number = self.request(lambda: self.starts("judge", questions=["Is it kind?"], options=["yes", "no"]))
                self.done_with(number, self.gives(json.dumps({"text": text, "tokensIn": 1, "tokensOut": 1, "isCut": False}).encode(), ".json"))
                self.nobody_else("")

    def test_an_answer_that_is_none(self):
        for data in (b"no json", b"[]", b'{"text": "x"}', b'{"text": 7, "tokensIn": 1, "tokensOut": 1, "isCut": false}', b'{"text": "x", "tokensIn": -1, "tokensOut": 1, "isCut": false}'):
            with self.subTest(data):
                number = self.request(lambda: self.starts("ask_model", question="Which colour?"))
                self.done_with(number, self.gives(data, ".json"))
                self.nobody_else("gave something that is no answer")

    def test_a_done_that_is_wrong(self):
        for more in ({"used": -1}, {"used": "1"}, {"model": 7}, {"files": 7}, {"evil": 1}):
            with self.subTest(more):
                number = self.request()
                self.done_with(number, self.gives(png(33)), **more)
                self.nobody_else("")

    def test_what_is_right_comes(self):
        """As a proof that the ones above are refused for what is wrong in them."""
        self.done_with(self.request(), self.gives(png(33)))
        said = self.said.result(60)
        self.assertEqual(((self.project / "gate.png").read_bytes(), said["note"]), (png(33), "Made by GPT of Rui"))


class HeRefuses(AskTest):
    def test_his_service_refuses_what_she_wants(self):
        """Her own one would get the same words and could cost her money."""
        self.two_pcs(hers={"openai": picture(png(44))}, openai=error(400, "These words are not allowed"))
        self.right(IMAGE)
        self.his_first()
        self.asks_image()
        job = self.ended()
        self.assertEqual(job["state"], "failed", job)
        self.assertIn("These words are not allowed", job["note"])
        self.assertEqual((len(self.his_paid()), self.fakes["two"]["openai"].asked), (1, []))
        self.keeps_nothing()


class HerHostFalls(AskTest):
    STEPS = ("borrow-asked", "borrow-hashed", "borrow-said", "borrow-fetched", "borrow-made")

    def back(self, pc, *extra, **options):
        """Until she knows again what he lends."""
        super().back(pc, *extra, **options)
        wait_until(lambda: any(each["isOn"] and each["isReady"] for each in self.lending()["services"]), 20, "the service is not lent to her")

    def test_her_host_falls_at_each_step(self):
        """It is paid once for each, and she gets it. Her own service, which is there too, hears nothing."""
        self.two_pcs(hers={"openai": picture(png(44))}, openai=picture(png(33)))
        self.right(IMAGE, 9, 9)
        self.his_first()
        for at, step in enumerate(self.STEPS, 1):
            with self.subTest(step):
                self.falls(self.two)
                self.back(self.two, "--team-dies", step)
                self.asks_image(f"gate-{at}.png", **{"from": ["side.png"]})
                wait_until(lambda: self.two.process.poll() == 9, 30, f"it did not fall at {step}")
                self.falls(self.two)
                self.back(self.two)
                job = self.ended()
                self.assertEqual((job["state"], job["files"], job.get("note")), ("done", [f"gate-{at}.png"], "Made by GPT of Rui"))
                self.assertEqual((self.project / f"gate-{at}.png").read_bytes(), png(33))
                self.assertEqual(len(self.his_paid()), at)
        self.assertEqual(self.fakes["two"]["openai"].asked, [])
        self.keeps_nothing()

    def falls_beside_the_file(self):
        """Its host ends when the first file is there and jobs.json does not say so, and a new one goes on."""
        wait_until(lambda: self.two.process.poll() == 9, 30, "it did not fall when the file was there")
        self.falls(self.two)
        self.back(self.two)
        return self.ended()

    def test_a_file_that_was_there_before_the_fall_is_not_saved_twice(self):
        """And the three pictures of one request are three files, also when all of them are equal."""
        self.two_pcs(openai=picture(png(33)))
        self.right(IMAGE, 9, 9)
        for name, count, paid in (("gate", 1, 1), ("many", 3, 4)):
            with self.subTest(count=count):
                self.falls(self.two)
                self.back(self.two, "--team-dies", "service-saved")
                self.asks_image(f"{name}.png", count=count)
                job = self.falls_beside_the_file()
                files = [f"{name}.png", f"{name}-2.png", f"{name}-3.png"][:count]
                self.assertEqual((job["state"], job["files"]), ("done", files), job)
                self.assertEqual({file.name for file in self.project.glob(f"{name}*")}, set(files))
                self.assertEqual(len(self.his_paid()), paid)
        self.keeps_nothing()

    def test_her_own_service_saves_a_model_once_too(self):
        """Meshy has a name for its work, so the new host looks at it again."""
        self.two_pcs(hers={"meshy": meshy}, openai=picture(png(33)))
        self.right(IMAGE)
        self.falls(self.two)
        self.back(self.two, "--team-dies", "service-saved")
        self.starts("generate_3d", to="door.glb", service="meshy", **{"from": ["door.png"]})
        self.allows()
        job = self.falls_beside_the_file()
        self.assertEqual((job["state"], job["files"]), ("done", ["door.glb"]), job)
        self.assertEqual([(file.name, file.read_bytes()) for file in self.project.glob("*.glb")], [("door.glb", glb())])

    def test_her_host_falls_with_an_answer(self):
        """An answer is never on the disk of a job, but this one waits at the network for her."""
        self.two_pcs(openrouter=chat("It is red."))
        self.right("openrouter:chat", 100_000, 300_000)
        for at, step in enumerate(self.STEPS, 1):
            with self.subTest(step):
                self.falls(self.two)
                self.back(self.two, "--team-dies", step)
                self.starts("ask_model", question="Which colour?")
                wait_until(lambda: self.two.process.poll() == 9, 30, f"it did not fall at {step}")
                self.falls(self.two)
                self.back(self.two)
                self.assertEqual(self.ended()["state"], "done", self.job())
                self.assertEqual(len(self.his_paid("openrouter")), at)
        self.keeps_nothing()


class Program(AskTest):
    """A program of a developer asks at the address of her PC, and the service of Rui answers."""
    TOKEN = "sk-nexteditor-" + "3f" * 21

    def stands(self, pc):
        """She lets the programs of this project ask, before her host starts."""
        super().stands(pc)
        if pc.store.parent.name == "two":
            (pc.store / "host/services/programs.dat").write_bytes(by_windows("CryptProtectData", f"keys 1\n{self.project.as_posix()}\n{self.TOKEN}\n".encode()))

    def lent_service(self):
        """Rui lends OpenRouter to her, which has no key on her PC."""
        self.two_pcs(openrouter=self.answers)
        self.right("openrouter:chat", 100_000, 300_000)

    def sends(self, model="auto", **more):
        address = wait_until(lambda: self.two.page.call("services.list")["programs"]["address"], 20, "nothing listens")
        line = http.client.HTTPConnection("127.0.0.1", int(address.removesuffix("/v1").rpartition(":")[2]), timeout=60)
        self.addCleanup(line.close)
        line.request("POST", "/v1/chat/completions", json.dumps({"model": model, "messages": [{"role": "system", "content": "Be short."}, {"role": "user", "content": WORDS}], **more}), {"Authorization": f"Bearer {self.TOKEN}"})
        return line

    def asks_it(self, *given, **more):
        answer = self.sends(*given, **more).getresponse()
        return answer.status, json.loads(answer.read())

    def test_it_gets_an_answer_by_auto_and_by_the_name_of_the_service(self):
        self.answers = chat("It greets.")
        self.lent_service()
        for paid, model in enumerate(("auto", self.id_of("openrouter")), 1):
            with self.subTest(model):
                status, said = self.asks_it(model, max_tokens=100)
                self.assertEqual((status, said["choices"][0]["message"]["content"], said["nexteditor"]["service"]), (200, "It greets.", "OpenRouter of Rui"), said)
                self.no_question()
                self.assertEqual(len(self.his_paid("openrouter")), paid)
                sent = json.loads(self.his_paid("openrouter")[-1]["body"])
                self.assertEqual((sent["max_tokens"], sent["messages"]), (100, [{"role": "system", "content": "Be short."}, {"role": "user", "content": WORDS}]))
        status, said = self.asks_it("gpt-6")
        self.assertEqual((status, self.id_of("openrouter") in said["error"]["message"]), (400, True), said)
        self.keeps_nothing()

    def test_why_it_gets_none(self):
        """At the limit, and when he lends it no more."""
        self.answers = chat("It greets.")
        self.lent_service()
        self.right("openrouter:chat", 1, 1)
        status, said = self.asks_it()
        self.assertEqual(status, 503, said)
        self.assertIn("OpenRouter of Rui", said["error"]["message"])
        self.press(self.one, "team.lend", person="bia", kind="openrouter:chat", day=0, week=0)
        wait_until(lambda: self.lending()["services"] == [], 20, "it is still lent to her")
        status, said = self.asks_it(self.id_of("openrouter"))
        self.assertEqual((status, self.his_paid("openrouter")), (400, []), said)

    def test_it_leaves_while_he_makes_it(self):
        """What he made is not kept for it on either PC, and the next question is a new one."""
        self.answers = chat("It greets.") | {"seconds": 2}
        self.lent_service()
        line = self.sends()
        wait_until(lambda: self.his_paid("openrouter"), 20, "the service of Rui was not asked")
        line.close()
        self.keeps_nothing()
        status, said = self.asks_it()
        self.assertEqual((status, len(self.his_paid("openrouter"))), (200, 2), said)
        self.keeps_nothing()


class Board(SaidTest):
    """What the page and a session see of what others lend."""

    def order(self, kind="image"):
        return {each["service"]: each for each in self.two.page.call("services.list")["order"][kind]}

    def of_his(self, kind="image"):
        return self.two.page.call("services.list")["services"][self.id_of()]["lent"][kind]

    def lends(self, **more):
        """He says it, and her board has it."""
        self.he_says({"say": "lends", "things": [SERVICE | more]})
        wait_until(lambda: all(self.of_his()[name] == value for name, value in more.items() if name in ("day", "week")), 20, lambda: f"her board did not hear it: {self.of_his()}")

    def for_session(self):
        return [each for each in self.session().call("services")["image"] if "@" in each["service"]]

    def test_what_is_left_and_why_it_is_not_ready(self):
        self.assertEqual(self.of_his(), {"day": [2, 20], "week": [2, 60], "unit": "pictures", "isOn": True, "person": "Rui", "why": ""})
        self.assertEqual(self.for_session(), [{"service": self.id_of(), "name": "GPT of Rui", "state": "ready"}])
        self.lends(day=[20, 20], week=[20, 60])
        why = "This can take 1, and 0 of 20 pictures of GPT of Rui are left today"
        self.assertEqual(self.of_his()["why"], why)
        self.assertEqual(self.for_session(), [{"service": self.id_of(), "name": "GPT of Rui", "state": "not ready", "why": why}])
        self.lends(isReady=False, why="No credit", day=[3, 20])
        self.assertIn("No credit", self.of_his()["why"])
        self.two.page.call("services.set", service=self.id_of(), isOn=False)
        self.assertEqual((self.order()[self.id_of()]["state"], self.for_session()[0]["state"]), ("off", "off"))

    def test_his_pc_is_off(self):
        self.two.says("is-off", id=HIS, why="closed")
        wait_until(lambda: not self.of_his()["isOn"], 20, lambda: f"he is still on: {self.of_his()}")
        self.assertEqual(self.of_his()["why"], "STUDIO-01, which lends GPT to you, is off")
        self.assertEqual((self.order()[self.id_of()]["state"], self.for_session()), ("not set up", []))

    def test_one_that_is_lent_no_more(self):
        """Its entry stays in the host, because a job can be at it, but nobody sees it."""
        self.he_says({"say": "lends", "things": []})
        wait_until(lambda: self.id_of() not in self.two.page.call("services.list")["services"], 20, "it is still on the board")
        self.assertEqual((list(self.order("chat").keys() & {self.id_of("openrouter")}), self.id_of() in self.order(), self.for_session()), ([], False, []))

    def test_no_key_and_no_model_of_it(self):
        for why, call in (("no use", {"method": "services.key", "sealed": "00"}), ("chooses the model", {"method": "services.set", "models": {"image": "gpt-image-9"}})):
            with self.assertRaisesRegex(Exception, why):
                self.two.page.call(call.pop("method"), service=self.id_of(), **call)


class TwoLend(SaidTest):
    """Rui and Ivo lend the same service."""

    def setUp(self):
        super().setUp()
        self.he_says({"say": "lends", "things": [SERVICE]}, IVOS)
        wait_until(lambda: {each["id"] for each in self.lending()["services"]} == {HIS, IVOS}, 20, "Ivo was not heard")
        self.two.page.call("services.order", kind="image", services=[self.id_of(), f"openai@{IVOS[:16]}", "openai"])

    def he_says_no(self, pc=HIS):
        number = wait_until(lambda: self.asked_of(pc), 20, lambda: f"it was not asked: {self.job()}")[0]
        self.state(number, "no", pc, why="No credit")

    def test_one_says_no_and_the_next_one_makes_it(self):
        said = self.asks_image()
        self.he_says_no()
        number = wait_until(lambda: self.asked_of(IVOS), 20, lambda: f"Ivo was not asked: {self.job()}")[0]
        self.assertNotEqual(number, self.asked_of(HIS)[0])
        self.done_with(self.asked_of(HIS)[0], self.gives(png(11)))  # too late, and not for this one
        file = self.gives(png(33))
        self.state(number, "done", IVOS, files=[file], used=1, model="gpt-image-2")
        said = said.result(60)
        self.assertEqual((said["service"], (self.project / "gate.png").read_bytes()), ("GPT of Ivo", png(33)))
        self.assertIn('GPT of Rui did not take it: STUDIO-01 said: "No credit", so GPT of Ivo makes it', said["note"])
        self.assertIn("Made by GPT of Ivo", said["note"])
        self.assertEqual((len(self.asked_of(HIS)), len(self.asked_of(IVOS)), self.fakes["two"]["openai"].asked), (1, 1, []))
        self.no_question()

    def test_both_say_no_and_her_own_makes_it(self):
        said = self.asks_image()
        self.he_says_no()
        self.he_says_no(IVOS)
        self.allows()
        said = said.result(60)
        self.assertEqual((said["service"], (self.project / "gate.png").read_bytes()), ("GPT", png(44)))
        self.assertEqual((len(self.asked_of(HIS)), len(self.asked_of(IVOS)), len(self.fakes["two"]["openai"].asked)), (1, 1, 1))


class Beside(AskTest):
    def test_his_script_and_his_service_at_once(self):
        """Each of the two parts sweeps what nobody waits for, and neither takes that of the other for it."""
        self.two_pcs(openai=picture(png(33), seconds=2))
        self.right(IMAGE)
        self.plan(waits=True)
        model = self.asks()
        self.works("On the card of STUDIO-01")
        for name in ("one.png", "two.png"):
            self.assertIn("Made by GPT of Rui", self.asks_image(name).result(60)["note"])
        last = self.asks_image("three.png")
        wait_until(lambda: len(self.his_paid()) == 3, 20, "the service of Rui was not asked")
        self.go()
        self.assertEqual(model.result(60)["files"], ["door.glb"])
        self.assertEqual(last.result(60)["files"], ["three.png"])
        self.assertEqual((len(self.made()), len(self.his_paid())), (1, 3))
        self.keeps_nothing()
