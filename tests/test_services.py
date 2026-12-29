"""Checks the AI services: what each answer of a service leads to, where a key may go, the page, the first image from end to end, and
that no value of a key is ever written. No real service and no real key take part.

Build first (zig build), then: python scripts/test.py services
"""
import base64
import json
import secrets
import shutil
import subprocess
import unittest

from editor import ROOT, command, nexteditor, on_windows, wait_until
from fake_services import FakeService, error, picture, png
from host import ON, HostTest
from test_rulebook import zig
from test_ssh import by_windows

PLACES = ROOT / "zig-out/tests/services-probe"
SOURCES = ["tests/services_probe.cpp", *(f"src/nexthost/services/{name}.cpp" for name in ("jobs", "choices", "catalogue", "router", "openai", "elevenlabs", "meshy", "tripo", "replies", "file_kinds")),
           *(f"src/platform/{name}.cpp" for name in ("web_send", "secret_text", "files", "json_text"))]
DONE = {"answer": "done"}


def new_key():
    """An invented key, another one each time, with a sign that JSON and addresses write in another way."""
    return "sk-" + secrets.token_hex(12) + "/" + secrets.token_hex(4)


@on_windows
class ProbeTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.place = PLACES / cls.__name__
        shutil.rmtree(cls.place, ignore_errors=True)
        cls.place.mkdir(parents=True)
        cls.probe = cls.place / "probe.exe"
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann",
                        *SOURCES, "-lwinhttp", "-lcrypt32", "-lbcrypt", "-o", cls.probe], cwd=ROOT, check=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.place, ignore_errors=True)

    def ask(self, command, scene):
        file = self.place / f"{self._testMethodName}.json"
        file.write_text(json.dumps(scene), encoding="utf-8")
        done = subprocess.run([self.probe, command, file], capture_output=True, encoding="utf-8", timeout=60, check=False)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)


class AnswerTest(ProbeTest):
    """Each line of the table of answers, with a clock that jumps."""

    def play(self, answers, **scene):
        self.choices = self.place / f"{self._testMethodName}-state.json"
        self.said = self.ask("play", {"file": self.choices.as_posix(), "answers": answers, **scene})
        self.asked = [each[0] for each in self.said["asked"]]
        self.events = [each[:2] for each in self.said["events"]]
        return self.said["jobs"][-1]

    def test_done(self):
        job = self.play({"first": [DONE]})
        self.assertEqual((job["state"], job["service"], job["files"], job["note"]), ("done", "first", ["file-1"], ""))
        self.assertEqual((self.asked, self.events), (["first"], [["job.ended", "first"]]))

    def test_working_is_looked_at_and_not_asked_for_again(self):
        job = self.play({"first": [{"answer": "working", "handle": "t7"}, {"answer": "working"}, {"answer": "broken", "mayBeMade": True}, DONE]})
        self.assertEqual((job["state"], job["service"]), ("done", "first"))
        self.assertEqual([each[1] for each in self.said["asked"]], ["begin", "look t7", "look t7", "look t7"])

    def test_empty_goes_to_the_next_one_and_is_told_once(self):
        job = self.play({"first": [{"answer": "empty", "in": 3600}], "second": [DONE, DONE]}, jobs=2)
        self.assertEqual((job["state"], job["service"], self.asked), ("done", "second", ["first", "second", "second"]), "the second job knows it")
        self.assertRegex(job["note"], r"^First has no credit until .*\d\d:\d\d, so Second makes it$")
        self.assertEqual(self.events, [["service.empty", "first"], ["service.changed", "second"], ["job.ended", "second"], ["job.ended", "second"]])

    def test_empty_without_a_time_is_tried_with_the_next_request(self):
        job = self.play({"first": [{"answer": "empty"}, {"answer": "empty"}, DONE], "second": [DONE, DONE]}, jobs=3)
        self.assertEqual((job["service"], self.asked), ("first", ["first", "second", "first", "second", "first"]))
        self.assertEqual(self.events.count(["service.empty", "first"]), 1)
        self.assertNotIn("mark", json.loads(self.choices.read_text(encoding="utf-8"))["services"]["first"])

    def test_slow_waits_and_never_changes_the_service(self):
        job = self.play({"first": [{"answer": "slow", "in": 30}, {"answer": "slow"}, DONE]})
        self.assertEqual((job["state"], self.asked), ("done", ["first"] * 3))
        self.assertGreaterEqual(job["seconds"], 40)

    def test_slow_for_too_long_is_an_error(self):
        for answers in ([{"answer": "slow", "in": 500}], [{"answer": "slow", "in": 1}] * 4):
            job = self.play({"first": answers})
            self.assertEqual((job["state"], self.asked), ("failed", ["first"] * len(answers)))
            self.assertIn("First is at its limit of the moment", job["problem"])

    def test_refused_goes_to_nobody_else(self):
        job = self.play({"first": [{"answer": "refused", "reason": "not that"}]})
        self.assertEqual((job["state"], job["problem"], self.asked), ("failed", "First refused it: not that", ["first"]))

    def test_bad_key_goes_to_the_next_one_and_waits_for_the_person(self):
        job = self.play({"first": [{"answer": "badKey"}], "second": [DONE, DONE]}, jobs=2)
        self.assertEqual((job["service"], self.asked, job["note"]), ("second", ["first", "second", "second"], "First did not take its key, so Second makes it"))

    def test_broken_is_asked_once_more_and_then_the_next_one(self):
        job = self.play({"first": [{"answer": "broken", "reason": "nobody there"}] * 2, "second": [DONE]})
        self.assertEqual((job["state"], self.asked), ("done", ["first", "first", "second"]))
        self.assertEqual(job["note"], "First did not answer: nobody there, so Second makes it")

    def test_broken_that_may_have_been_made_is_never_asked_for_again(self):
        job = self.play({"first": [{"answer": "broken", "mayBeMade": True}]})
        self.assertEqual((job["state"], self.asked), ("failed", ["first"]))
        self.assertIn("may have been made", job["problem"])

    def test_one_asked_for_by_name_is_the_only_one(self):
        job = self.play({"second": [{"answer": "empty"}]}, asked="second")
        self.assertEqual((job["state"], self.asked), ("failed", ["second"]))
        self.assertIn("No other service was used", job["problem"])

    def test_the_order_of_the_person_and_what_cannot_be_used(self):
        self.assertEqual(self.play({"third": [DONE]}, order=["third", "second"])["service"], "third")
        job = self.play({"third": [DONE]}, order=["first", "second", "third"], off=["first"], without=["second"])
        self.assertEqual((job["service"], job["note"]), ("third", ""))
        refused = self.play({}, off=["first", "third"], without=["second"])["refused"]
        self.assertIn("First is off; Second has no key; Third is off", refused)

    def test_several_from_a_service_that_makes_one_at_a_time(self):
        job = self.play({"first": [DONE, {"answer": "empty"}], "second": [{"answer": "done", "results": 5}]}, count=3)
        self.assertEqual((job["files"], self.asked), (["file-1", "file-2", "file-3"], ["first", "first", "second"]))

    def test_the_host_ends_while_a_service_goes_on(self):
        job = self.play({"first": [{"answer": "empty"}], "second": [{"answer": "working", "handle": "t7"}, {"answer": "end"}, {"answer": "working"}, {"answer": "end"}, DONE]})
        self.assertEqual((job["state"], job["service"], job["files"], job["note"]), ("done", "second", ["file-1"], "First has no credit, so Second makes it"))
        self.assertEqual([each[1] for each in self.said["asked"]], ["begin", "begin", *["look t7"] * 4], "nothing was begun twice")

    def test_the_host_ends_while_nobody_knows_if_it_was_made(self):
        job = self.play({"first": [DONE, {"answer": "end"}]}, count=2)
        self.assertEqual((job["state"], job["files"], self.asked), ("failed", ["file-1"], ["first", "first"]))
        self.assertIn("The editor ended while First was making it. It may have been made", job["problem"])
        self.assertEqual(self.events, [["job.failed", "first"]])

    def test_all_are_empty(self):
        job = self.play({each: [{"answer": "empty"}] for each in ("first", "second", "third")})
        self.assertEqual((job["state"], job["problem"]), ("failed", "First has no credit; Second has no credit; Third has no credit"))


class RouterTest(ProbeTest):
    """The adapter of the local router, with saved answers."""

    def read(self, status, message="", after=None, **more):
        headers = {"retry-after": str(after)} if after else {}
        return self.ask("read", {"status": status, "body": {"error": {"message": message}}, "headers": headers, **more})

    def test_what_each_answer_means(self):
        for given, answer, seconds, may_be_made in (
                ((429, "[cx/m] [429]: The usage limit has been reached (reset after 3h)", 10800), "empty", 10800, False),
                ((429, "Too many requests", 20), "slow", 20, False),
                ((429, "Too many requests"), "slow", 0, False),
                ((402, "Payment required"), "empty", 0, False),
                ((503, "All accounts rest", 7200), "empty", 7200, False),
                ((503, "Starting"), "broken", 0, False),
                ((401, "Invalid API key"), "badKey", 0, False),
                ((400, "Your request was rejected by the safety system"), "refused", 0, False),
                ((400, "No credentials for provider: codex"), "broken", 0, False),
                ((502, "Invalid response"), "broken", 0, True),
                ((500, ""), "broken", 0, True)):
            with self.subTest(given=given):
                said = self.read(*given)
                self.assertEqual((said["answer"], said["in"], said["mayBeMade"]), (answer, seconds, may_be_made))
        self.assertFalse(self.read(0, problem="Nothing answers")["mayBeMade"])
        self.assertTrue(self.read(0, problem="No answer in time", mayHaveArrived=True)["mayBeMade"])

    def test_pictures(self):
        for each in ({"b64_json": base64.b64encode(b"abc").decode()}, {"url": "data:image/png;base64," + base64.b64encode(b"abc").decode()}):
            said = self.ask("read", {"status": 200, "body": {"data": [each]}})
            self.assertEqual((said["answer"], said["results"]), ("done", [["abc", ""]]))
        self.assertEqual(self.ask("read", {"status": 200, "body": {"data": [{"url": "https://files.example/a.png"}]}})["results"], [["", "https://files.example/a.png"]])
        for body in ({"data": []}, {"data": [{}]}, [], "not JSON", {"data": "x"}):
            said = self.ask("read", {"status": 200, "body": body})
            self.assertEqual((said["answer"], said["mayBeMade"]), ("broken", True), body)

    def test_the_request(self):
        said = self.ask("write", {"prompt": "a door with {key}", "model": "cx/m", "from": ["abc"], "size": "1024x1024"})
        self.assertEqual(said["address"], "http://localhost:20128/v1/images/generations")
        self.assertIn(["Authorization", "Bearer {key}"], said["headers"])
        self.assertEqual(said["body"], {"model": "cx/m", "prompt": "a door with {key}", "size": "1024x1024", "images": ["data:image/png;base64,YWJj"]})


class SendTest(ProbeTest):
    """Where a key may go."""

    def setUp(self):
        self.service, self.elsewhere, self.key = FakeService(self), FakeService(self), new_key()
        self.service.answers = self.elsewhere.answers = [{"status": 200, "body": b"fine"}]

    def send(self, address, **more):
        return self.ask("send", {"address": address, "allowed": [self.service.address], "key": self.key, "headers": [["Authorization", "Bearer {key}"]], **more})

    def test_goes_in_the_header_and_nowhere_else(self):
        said = self.send(self.service.address + "a?b={key}", method="POST", body="say {key}")
        self.assertEqual((said["status"], said["body"], self.service.keys()), (200, "fine", [f"Bearer {self.key}"]))
        self.assertEqual((self.service.asked[0]["path"], self.service.asked[0]["body"]), ("/a?b=%7Bkey%7D", b"say {key}"))

    def test_goes_to_no_other_address(self):
        port = self.service.address.rsplit(":", 1)[1]
        for address in (self.elsewhere.address, f"http://service@127.0.0.1:{port}", f"http://127.0.0.1.example:{port}", self.service.address + "../a", self.service.address + "%2E%2e/a", self.service.address.replace("http", "https"), "file:///c:/a", "http://service.example/"):
            with self.subTest(address=address):
                said = self.send(address)
                self.assertEqual((said["status"], said["mayHaveArrived"]), (0, False))
        self.assertEqual(self.service.asked + self.elsewhere.asked, [])

    def test_only_with_https_to_another_computer(self):
        self.assertIn("only to its own addresses", self.send("http://service.example/a", allowed=["http://service.example/"])["problem"])

    def test_only_under_the_path_of_the_service(self):
        self.assertEqual(self.send(self.service.address + "other/a", allowed=[self.service.address + "own/"])["status"], 0)
        self.assertEqual(self.send(self.service.address + "own/a", allowed=[self.service.address + "own/"])["status"], 200)

    def test_does_not_follow_an_answer_to_another_place(self):
        self.service.answers = [{"status": 307, "headers": {"Location": self.elsewhere.address}}]
        self.assertEqual(self.send(self.service.address)["status"], 307)
        self.assertEqual(self.elsewhere.asked, [])

    def test_a_key_that_comes_back_is_hidden(self):
        web = self.key.replace("/", "%2F")
        self.service.answers = [{"status": 200, "headers": {"X-Said": self.key}, "body": f"{self.key} {json.dumps(self.key).replace('/', chr(92) + '/')} {web} end".encode()}]
        said = self.send(self.service.address)
        self.assertEqual((said["body"], said["headers"]["x-said"]), ('[key] "[key]" [key] end', "[key]"))

    def test_a_header_without_its_key_is_left_out(self):
        file = {"address": self.service.address, "allowed": [self.service.address], "headers": [["Authorization", "Bearer {key}"], ["X-Other", "a"]]}
        self.assertEqual(self.ask("send", file)["status"], 200)
        self.assertEqual((self.service.keys(), self.service.asked[0]["headers"]["x-other"]), ([None], "a"))

    def test_no_answer_and_too_much_of_one(self):
        self.assertTrue(self.send(self.service.address, largest=2)["isTooLarge"])
        self.service.answers = [{"status": 200, "body": b"late", "seconds": 12}]
        said = self.send(self.service.address, seconds=2)
        self.assertEqual((said["status"], said["mayHaveArrived"], said["problem"]), (0, True, "No answer in time"))
        self.service.server.shutdown()
        self.service.server.server_close()
        said = self.send(self.service.address)
        self.assertEqual((said["mayHaveArrived"], said["problem"]), (False, "Nothing answers at that address"))


class ServicesTest(HostTest):
    """The services in a host, with a stand-in for the router and one for a second service."""

    def setUp(self):
        super().setUp()
        self.router, self.other, self.key = FakeService(self), FakeService(self), new_key()
        self.services = self.store / "host/services"
        self.services.mkdir(parents=True)
        (self.services / "stand-ins.json").write_text(json.dumps({"router": self.router.address, "stand-in": self.other.address}), encoding="utf-8")
        self.trust(self.folder)

    def trust(self, *folders):
        (self.store / "assistant.json").write_text(json.dumps({"trusted": [folder.as_posix() for folder in folders]}), encoding="utf-8")

    def sealed(self, key):
        return by_windows("CryptProtectData", key.encode()).hex()

    def ready(self):
        """A host whose router has a key, with an end for the agent and one for the page."""
        self.agent = self.host()
        self.page = self.line("window")
        self.page.call("services.order", kind="image", services=["router", "stand-in"])
        self.page.call("services.key", service="router", sealed=self.sealed(self.key))
        return self.agent

    def call(self, method, **parameters):
        """As the MCP server asks: with the folder of the project."""
        self.agent.folder = self.folder
        return self.agent.call(method, **parameters)

    def standing(self, service, kind="image"):
        return next(each for each in self.agent.call("services")[kind] if each["service"] == service)

    def files_now(self):
        """Every file with its content. The host puts a new file in the place of an old one, so a look in which one went away begins again."""
        def look():
            try:
                return {path: path.read_bytes() for path in self.place.rglob("*") if path.is_file()}
            except FileNotFoundError:
                return None

        return wait_until(look, 30, "the files changed all the time")

    def assert_never_written(self, *said, keys=()):
        """No value of a key: not in a file of the store or of the project, not in what somebody was told, and not in the command line
        of a program that runs. As text of one byte and of two, in base64 and in hex."""
        for key in (self.key, *keys):
            raw = key.encode()
            forms = {raw, key.encode("utf-16-le"), raw.hex().encode(), json.dumps(key).strip('"').replace("/", "\\/").encode(), key.replace("/", "%2F").encode()}
            forms |= {base64.b64encode(b"\0" * shift + raw)[4 if shift else 0:-4] for shift in range(3)}
            files = self.files_now()
            self.assertTrue(any(path.name == "log.txt" for path in files), "the host kept nothing, so there is nothing to look at")
            self.assertEqual([path for path, content in files.items() if any(form in content for form in forms)], [])
            text = json.dumps(said, ensure_ascii=False).encode() + "\n".join(command_lines()).encode()
            self.assertEqual([form for form in forms if form in text], [])


def command_lines():
    """The command line of every program of this user."""
    ask = "Get-CimInstance Win32_Process | ForEach-Object { $_.CommandLine }"
    return subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", ask], capture_output=True, encoding="utf-8", errors="replace", timeout=60, check=True).stdout.splitlines()


class ImageTest(ServicesTest):
    def test_the_first_image_from_end_to_end(self):
        self.ready()
        self.assertEqual(self.standing("router")["state"], "ready")
        said = self.call("generate_image", prompt="a wooden door", to="assets/door.png")
        self.assertEqual((said["job"], said["state"], said["files"], said["service"]), ("j1", "done", ["assets/door.png"], "Local router"))
        self.assertEqual((self.folder / "assets/door.png").read_bytes(), png())
        self.assertEqual((self.router.asked[0]["path"], self.router.keys()), ("/v1/images/generations", [f"Bearer {self.key}"]))
        self.assertEqual(json.loads(self.router.asked[0]["body"]), {"model": "cx/gpt-image-2.6-sunburst", "prompt": "a wooden door"})
        self.assertNotIn("wooden", self.log())
        self.assert_never_written(said, self.call("job", id="j1"), self.call("services"))

    def test_the_credit_ends_and_the_next_one_makes_it(self):
        self.router.answers = [error(429, "The usage limit has been reached", 7200)]
        self.ready()
        bar = self.line("bar")
        for number in (1, 2):
            said = self.call("generate_image", prompt="a door", to=f"door-of-{number}.png")
            self.assertEqual((said["state"], said["service"]), ("done", "Stand-in"))
            self.assertRegex(said["note"], "^Local router has no credit until .*, so Stand-in makes it$")
        self.assertEqual((len(self.router.asked), len(self.other.asked)), (1, 2))
        self.assertEqual(self.other.keys(), [None, None], "the key of the router goes only to the router")
        kinds = [event["kind"] for event in bar.call("events", after=0, seconds=0)["events"]]
        self.assertEqual((kinds.count("service.empty"), kinds.count("job.ended")), (1, 2))
        self.assertEqual(self.standing("router")["state"], "no credit")
        self.page.call("services.retry", service="router")
        self.assertEqual(self.standing("router")["state"], "ready")

    def test_a_service_that_gives_the_key_back(self):
        for status in (400, 401, 500):
            self.router.answers = [error(status, f"You sent {self.key} and it is wrong")]
            self.other.answers = [error(400, "no")]
            if status == 400:
                self.ready()
            with self.assertRaises(nexteditor.EditorError) as raised:
                self.call("generate_image", prompt="a door", to=f"door-{status}.png", service="router")
            self.page.call("services.retry", service="router")
            self.assert_never_written(str(raised.exception), self.call("services"), self.page.call("services.list"))

    def test_it_goes_on_when_the_session_ends(self):
        self.router.answers = [picture(seconds=4)]
        self.ready()
        session = self.line()
        session.pipe.write(json.dumps({"method": "generate_image", "from": {"folder": self.folder.as_posix()}, "parameters": {"prompt": "a door", "to": "door.png"}}).encode() + b"\n")
        wait_until(lambda: self.page.call("status")["jobs"] == 1)
        session.disconnect()
        said = self.call("job", id="j1", seconds=0)
        self.assertEqual((said["state"], said["files"]), ("working", []))
        self.assertIn("Ask with job, id j1", said["note"])
        self.assertEqual(self.call("job", id="j1")["files"], ["door.png"])

    def test_several_and_from_pictures_of_the_project(self):
        (self.folder / "style.png").write_bytes(png(10))
        self.ready()
        said = self.call("generate_image", prompt="a door", to="door.png", count=2, **{"from": ["style.png"]})
        self.assertEqual(said["files"], ["door.png", "door-2.png"])
        self.assertEqual(json.loads(self.router.asked[1]["body"])["images"], ["data:image/png;base64," + base64.b64encode(png(10)).decode()])

    def test_the_name_follows_what_the_picture_is(self):
        self.router.answers = [picture(b"\xff\xd8\xff\xe0 a photo")]
        self.ready()
        self.assertEqual(self.call("generate_image", prompt="a door", to="door.png")["files"], ["door.jpg"])

    def test_only_the_project_of_who_asks(self):
        (self.place / "outside.png").write_bytes(png())
        (self.folder / "there.png").write_bytes(png())
        (self.folder / "notes.png").write_text("no picture", encoding="utf-8")
        self.ready()
        for reason, parameters in (("not a file inside of the project", {"to": "../door.png"}), ("not a file inside of the project", {"to": "C:/door.png"}), ("begins with a dot", {"to": ".git/door.png"}),
                                   ("is there already", {"to": "there.png"}), ("has to end in", {"to": "door.py"}), ("not a file inside of the project", {"to": "door.png", "from": ["../outside.png"]}),
                                   ("is not a picture", {"to": "door.png", "from": ["notes.png"]}), ("There is no file", {"to": "door.png", "from": ["none.png"]}), ("The size", {"to": "door.png", "size": "big"}),
                                   ("The count", {"to": "door.png", "count": 11}), ("There is no service", {"to": "door.png", "service": "nobody"}), ("is not here yet", {"to": "door.png", "service": "openai"})):
            with self.subTest(parameters=parameters):
                self.refuses(reason, self.call, "generate_image", prompt="a door", **parameters)
        self.trust()
        self.refuses("has to trust this folder", self.call, "generate_image", prompt="a door", to="door.png")
        self.agent.folder = None
        self.refuses("needs an open project", self.agent.call, "generate_image", prompt="a door", to="door.png")
        self.assertEqual(self.router.asked, [])

    def test_nothing_is_running_there(self):
        self.router.server.shutdown()
        self.router.server.server_close()
        self.ready()
        said = self.call("generate_image", prompt="a door", to="door.png")
        self.assertEqual((said["service"], said["note"]), ("Stand-in", "Local router did not answer: Nothing answers at that address, so Stand-in makes it"))

    def test_the_order_and_the_job_stay_after_a_restart(self):
        self.ready()
        self.call("generate_image", prompt="a door", to="door.png")
        self.page.call("services.set", service="router", isOn=False, models={"image": "cx/another"})
        for line in (self.agent, self.page):
            line.disconnect()
        self.end_host()
        self.agent, self.page = self.host(), self.line("window")
        self.assertEqual([each["service"] for each in self.call("services")["image"]][:2], ["router", "stand-in"])
        self.assertEqual(self.standing("router")["state"], "off")
        self.page.call("services.set", service="router", isOn=True)
        self.assertEqual(self.call("generate_image", prompt="a door", to="again.png")["job"], "j2")
        self.assertEqual((self.router.keys()[-1], json.loads(self.router.asked[-1]["body"])["model"]), (f"Bearer {self.key}", "cx/another"))

    def again(self):
        """The host is killed, and the next one opens."""
        self.agent.disconnect()
        self.end_host()
        self.agent = self.host()

    def test_a_job_that_waits_goes_on_in_the_next_host(self):
        self.router.answers = [error(429, "Too many requests", 20), picture()]
        (self.folder / "style.png").write_bytes(png(10))
        self.ready()
        self.ask_and_leave(**{"from": ["style.png"]})
        # The host has read the answer that says to wait. Before that, the picture may have been made, and it is not asked for again.
        wait_until(lambda: self.router.asked and '"mayBeMade": false' in self.jobs_file())
        self.assertIn("wooden", self.jobs_file())
        self.again()
        self.assertEqual(self.call("job", id="j1")["files"], ["door.png"])
        self.assertEqual((self.folder / "door.png").read_bytes(), png())
        self.assertEqual(self.router.keys(), [f"Bearer {self.key}"] * 2)
        self.assertEqual(self.router.asked[0]["body"], self.router.asked[1]["body"])
        self.assertNotIn("wooden", self.jobs_file(), "what was asked for is kept only while it is made")
        self.again()
        self.assertEqual(self.call("job", id="j1")["files"], ["door.png"], "who asks later still finds it")
        self.assertEqual([(each["job"], each["state"]) for each in self.call("job")["jobs"]], [("j1", "done")])
        self.agent.folder = self.place
        self.assertEqual(self.agent.call("job")["jobs"], [], "only those of the project")
        self.assert_never_written()

    def test_what_may_have_been_made_is_not_asked_for_again(self):
        self.router.answers = [picture(seconds=20)]
        self.ready()
        self.ask_and_leave()
        wait_until(lambda: self.router.asked)
        self.again()
        self.refuses("It may have been made and counted there", self.call, "job", id="j1")
        self.assertIn("may have been made", self.call("job")["jobs"][0]["note"])
        self.assertEqual((len(self.router.asked), self.other.asked), (1, []))
        self.assertEqual(self.call("generate_image", prompt="a door", to="other.png", service="stand-in")["job"], "j2")

    def test_a_file_of_jobs_that_is_broken(self):
        for text in ("not JSON", "{}", '[{"id": "j1"}]', "[3]", '[{"kind": "of later"}]'):
            (self.services / "jobs.json").write_text(text, encoding="utf-8")
            self.agent = self.host()
            self.assertEqual(self.call("generate_image", prompt="a door", to="door.png", service="stand-in")["state"], "done")
            (self.folder / "door.png").unlink()
            self.agent.disconnect()
            self.end_host()

    def ask_and_leave(self, **more):
        """A session that asks and ends at once."""
        session = self.line()
        session.pipe.write(json.dumps({"method": "generate_image", "from": {"folder": self.folder.as_posix()}, "parameters": {"prompt": "a wooden door", "to": "door.png", **more}}).encode() + b"\n")
        wait_until(lambda: self.page.call("status")["jobs"] == 1)
        session.disconnect()

    def jobs_file(self):
        return (self.services / "jobs.json").read_text(encoding="utf-8")


class KeyTest(ServicesTest):
    def test_only_the_person_touches_them(self):
        agent = self.ready()
        for method, parameters in (("services.key", {"service": "router"}), ("services.order", {"kind": "image", "services": ["stand-in"]}), ("services.set", {"service": "router"}), ("services.retry", {"service": "router"}), ("services.list", {})):
            self.refuses(f"may not ask for {method}", agent.call, method, **parameters)
        self.assertEqual(sorted(tool["name"] for tool in agent.call("describe")), ["generate_image", "job", "services", "windows"])

    def test_the_file_is_encrypted_and_forgets(self):
        self.ready()
        file = self.services / "keys.dat"
        self.assertEqual(by_windows("CryptUnprotectData", file.read_bytes()).decode(), f"keys 1\nrouter\n{self.key}\n")
        self.assert_never_written(self.page.call("services.list"))
        self.page.call("services.key", service="router")
        self.assertEqual(by_windows("CryptUnprotectData", file.read_bytes()).decode(), "keys 1\n")
        self.call("generate_image", prompt="a door", to="door.png")
        self.assertEqual(self.router.keys(), [None])

    def test_what_is_no_key(self):
        self.ready()
        for reason, sealed in (("not sealed by a window", self.key), ("not sealed by a window", "00ff"), ("without a space", self.sealed("two words")), ("without a space", self.sealed("line\r\nX-Other: a")), ("too short", self.sealed("short"))):
            self.refuses(reason, self.page.call, "services.key", service="router", sealed=sealed)
        self.refuses("is not here yet", self.page.call, "services.key", service="meshy", sealed=self.sealed(self.key))
        self.assertTrue(self.page.call("services.list")["services"]["router"]["hasKey"])

    def test_a_file_that_does_not_open_is_put_aside(self):
        (self.services / "keys.dat").write_bytes(b"of another user")
        self.host()
        wait_until(lambda: "have to be typed again" in self.log())  # the pipe opens before the parts do
        self.assertEqual((self.services / "keys.old.dat").read_bytes(), b"of another user")

    def test_a_check_reaches_no_real_service(self):
        for given in ("{}", json.dumps({"router": "http://service.example/"})):
            (self.services / "stand-ins.json").write_text(given, encoding="utf-8")
            self.agent = self.host()
            self.assertEqual({each["state"] for kind in self.call("services").values() for each in kind}, {"not here yet"})
            self.refuses("No service can make it now", self.call, "generate_image", prompt="a door", to="door.png")
            self.agent.disconnect()
            self.end_host()


class PageTest(ServicesTest):
    """The page in a window that nobody sees, with its host."""

    def open_page(self, *steps):
        steps = [part for step in ("wait 20", "run tools.services", *steps, "wait 1000000") for part in ("--step", step)]
        _, editor = self.window(None, *steps)
        return editor

    def test_a_key_typed_in_the_page_is_written_nowhere(self):
        (self.services / "state.json").write_text(json.dumps({"order": {"image": ["router", "stand-in"]}}), encoding="utf-8")
        printed = self.play_page('click "Add a key"', "wait 5", f"type {self.key}", "wait 5", "state", "names", 'click "Keep"', 'until "hasKey":true', "wait 5", "state", "names")
        self.assertTrue(json.loads(json.dumps(printed[-2]))["aiServices"]["services"]["router"]["hasKey"])
        page = json.dumps(printed)
        self.agent = self.line()
        self.agent.folder = self.folder
        said = self.agent.call("generate_image", prompt="a door", to="door.png")
        self.assertEqual((said["state"], self.router.keys()), ("done", [f"Bearer {self.key}"]))
        self.assert_never_written(page, said)

    def test_the_order_changes_by_dragging_and_by_the_arrow(self):
        (self.services / "state.json").write_text(json.dumps({"order": {"image": ["router", "stand-in"]}}), encoding="utf-8")
        first = {name: f'until "image":[{{"service":"{name}"' for name in ("stand-in", "router")}
        printed = self.play_page('drag "image Stand-in" "image Local router"', first["stand-in"], "wait 5", 'click "Ask this one earlier:2"', first["router"], "state")
        self.assertNotIn("error", printed[0], printed)
        self.assertEqual([each["service"] for each in printed[-1]["aiServices"]["order"]["image"]][:2], ["router", "stand-in"])

    def play_page(self, *steps):
        """The states that the page printed, from a window that ends. Its command line has the key, so it is gone before the look."""
        self.start_host()
        return self.play_remembering("run tools.services", "see Add a key", *steps, extra=ON)

    def test_an_agent_is_kept_out_while_a_key_is_typed(self):
        editor = self.open_page("see Add a key", "wait 30", 'click "Add a key"', "wait 5", f"type {self.key[:9]}")

        def is_refused():  # a picture, because input of an agent would meet the steps
            try:
                editor.call("screenshot", width=64)
            except nexteditor.EditorError as wrong:
                return "types the key of a service" in str(wrong)
            return False
        wait_until(is_refused, 40, "an agent could look at the window while the person types a key")
        self.refuses("types the key of a service", editor.window_input, steps=["wait 1"])

    def test_an_agent_does_not_use_the_page(self):
        editor = self.open_page("see Add a key")
        wait_until(lambda: "Add a key" in json.dumps(editor.window(search="Add a key")), 40)
        self.refuses("AI Services", editor.window_input, steps=['click "Add a key"'])


class BreakTest(ServicesTest):
    """The reports of a window or a host that broke while it had a key. This key does not look like one, so nothing hides it."""

    def setUp(self):
        super().setUp()
        self.key = "/".join((secrets.token_hex(9), secrets.token_hex(4)))

    def report(self):
        """The text of the only report, when it is whole."""
        crashes = self.store / "reports/crashes"
        wait_until(lambda: any(crashes.glob("*/editor.log")), 60, "the report never came")
        folder, = crashes.iterdir()
        self.assertLessEqual({"crash.txt", "crash.dmp"}, {file.name for file in folder.iterdir()})
        self.assertEqual((folder / "crash.dmp").read_bytes()[:4], b"MDMP")
        return (folder / "crash.txt").read_text(encoding="utf-8")

    def typing(self, *steps):
        """A window whose box has the key, and what it printed."""
        self.start_host()
        steps = ("wait 20", "run tools.services", "see Add a key", 'click "Add a key"', "wait 5", f"type {self.key}", "wait 5", "names", *steps)
        line = command(*steps, folder=self.folder, extra=["--settings", str(self.store), *ON])
        process = subprocess.Popen(line, stdout=subprocess.PIPE, encoding="utf-8")
        self.addCleanup(process.stdout.close)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        printed = process.stdout.readline()
        self.assertIn("##service-key", printed)
        return process, printed

    def test_a_window_breaks_while_a_key_is_typed(self):
        for kind in ("memory", "exception"):
            with self.subTest(kind=kind):
                shutil.rmtree(self.store / "reports", ignore_errors=True)
                process, printed = self.typing(f"break {kind}")
                self.assertNotEqual(process.wait(60), 0)
                self.assert_never_written(printed, self.report())
                self.end_host()

    def test_a_window_hangs_while_a_key_is_typed(self):
        process, printed = self.typing("hang 30", "wait 1000000")
        report = self.report()
        self.assertIn("The window stopped answering", report)
        process.kill()  # its command line has the steps, and so the key
        process.wait()
        self.assert_never_written(printed, report)

    def test_the_host_breaks_while_a_request_has_the_key(self):
        self.router.answers = [picture(seconds=20)]
        self.agent = self.host("--break", str(self.place / "break"))
        page = self.line("window")
        page.call("services.order", kind="image", services=["router"])
        page.call("services.key", service="router", sealed=self.sealed(self.key))
        self.agent.pipe.write(json.dumps({"method": "generate_image", "from": {"folder": self.folder.as_posix()}, "parameters": {"prompt": "a door", "to": "door.png"}}).encode() + b"\n")
        wait_until(lambda: self.router.asked)
        self.assertEqual(self.router.keys(), [f"Bearer {self.key}"])
        (self.place / "break").touch()
        report = self.report()
        self.assertIn("CrashOnPurpose", report)
        self.assert_never_written(report)
