"""Checks the 3D script of the person: what they may write about it, the arguments of a run, what keeps it, its place in the queue,
that it goes on when the host is killed, and the box of the page where it is named. A small program in Python stands for the script, and nothing uses the graphics card.

Build first (zig build), then: python scripts/test.py own_script
"""
import _winapi
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import unittest
from unittest import mock

from editor import ROOT, wait_until
from fake_services import glb, meshy, png
from host import HOST, ON
from test_rulebook import zig
from test_services import ServicesTest

PLACE = ROOT / "zig-out/tests/own-script-probe"
SOURCES = ["tests/own_script_probe.cpp", "src/nexthost/services/own_script.cpp", *(f"src/platform/{name}.cpp" for name in ("files", "json_text"))]

# Writes what it was given beside itself, and then does what the file `plan` says.
STAND_IN = r"""
import json, os, pathlib, subprocess, sys, time
here = pathlib.Path(__file__).parent
arguments = sys.argv[1:]
out = pathlib.Path(arguments[arguments.index("--out") + 1])
plan = json.loads((here / "plan.json").read_text(encoding="utf-8"))
if "--words" in arguments:
    (here / "words.seen").write_bytes(pathlib.Path(arguments[arguments.index("--words") + 1]).read_bytes())
with open(here / "runs.txt", "a", encoding="utf-8") as log:
    log.write(json.dumps({"began": time.time(), "arguments": arguments, "id": os.getpid()}) + "\n")
if plan.get("child"):
    child = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
    (here / "child.txt").write_text(str(child.pid))
for _ in range(6000):
    if not plan.get("waits") or (here / "go").exists():
        break
    time.sleep(0.05)
time.sleep(plan.get("seconds", 0))
print(plan.get("says", "made it"), flush=True)
for name in plan.get("files", ["made.glb"]):
    (out / name).write_bytes((here / "model.glb").read_bytes() if name.endswith(".glb") else b"o door\n")
with open(here / "ends.txt", "a", encoding="utf-8") as log:
    log.write(json.dumps({"ended": time.time()}) + "\n")
sys.exit(plan.get("code", 0))
"""


def is_alive(process):
    listed = subprocess.run(["tasklist", "/FI", f"PID eq {process}", "/NH", "/FO", "CSV"], capture_output=True, text=True, errors="replace", encoding="ascii", creationflags=subprocess.CREATE_NO_WINDOW)
    return f'"{process}"' in listed.stdout


def entry(**more):
    return {"name": "Our generator", "program": "D:/Tools/python/python.exe", "folder": "D:/Tools", "arguments": ["make.py", "{front}", "--left", "{left}", "--back", "{back}", "--again", "{number}", "--out", "{out}"],
            "gives": [".glb"], "number": [0, 99], "minutes": 60, **more}


class EntryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(PLACE, ignore_errors=True)
        PLACE.mkdir(parents=True)
        cls.probe = PLACE / "probe.exe"
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann", *SOURCES, "-o", cls.probe], cwd=ROOT, check=True)

    def ask(self, entry, **more):
        file = PLACE / f"{self._testMethodName}.json"
        file.write_text(json.dumps({"entry": entry, **more}), encoding="utf-8")
        return json.loads(subprocess.run([self.probe, file], capture_output=True, check=True).stdout)

    def test_an_entry_comes_back_as_it_was(self):
        self.assertEqual(self.ask(entry(), pictures=1)["entry"], entry())

    def test_what_is_no_entry(self):
        for more, why in (
            ({"program": "python.exe"}, "whole path of an .exe"),
            ({"program": "D:/Tools/make.cmd"}, "whole path of an .exe"),
            ({"folder": "Tools"}, "whole path"),
            ({"name": "two\nlines"}, "one line"),
            ({"arguments": ["{front}"]}, "needs {out}"),
            ({"arguments": ["{out}"]}, "needs {front}"),
            ({"arguments": ["{words-file}", "{left}", "{out}"], "number": None}, "only together with {front}"),
            ({"arguments": ["{front}", "{out}", "{prompt}"]}, "no place {prompt}"),
            ({"arguments": ["{front}", "{out}"]}, "without {number}"),
            ({"number": None}, "from where to where"),
            ({"number": [5, 4]}, "from a smaller one"),
            ({"gives": []}, "what the script gives"),
            ({"gives": [".exe"]}, "can give .glb"),
            ({"minutes": 601}, "from 1 to 600"),
            ({"minutes": 0}, "from 1 to 600"),
        ):
            with self.subTest(more):
                self.assertIn(why, self.ask(entry(**more)).get("problem", "no problem"))

    def test_the_arguments_of_a_run(self):
        run = self.ask(entry(), pictures=2, number=7)
        self.assertEqual(run["arguments"], ["make.py", "C:/run/0.png", "--left", "C:/run/1.png", "--again", "7", "--out", "C:/run/out"])
        self.assertEqual(run["whyNot"], "")
        # Only the option right before it goes too, and braces that are no place stay.
        other = entry(arguments=["--fast", "--side={left}", "{front}", '{"a": 1}', "x", "{back}", "to {out}"], number=None)
        self.assertEqual(self.ask(other, pictures=1)["arguments"], ["C:/run/0.png", '{"a": 1}', "x", "to C:/run/out"])

    def test_what_it_cannot_make(self):
        for asked, why in (({"words": True}, "takes only pictures, 1 to 4"), ({"pictures": 4}, "does not take 4 pictures")):
            with self.subTest(asked):
                self.assertIn(why, self.ask(entry(), **asked)["whyNot"])
        words = entry(arguments=["{words-file}", "{out}"], number=None)
        self.assertEqual(self.ask(words, words=True)["arguments"], ["C:/run/words.txt", "C:/run/out"])
        self.assertIn("only words", self.ask(words, pictures=1)["whyNot"])


class StandInTest(ServicesTest):
    """A stand-in for the script, in a folder of its own."""

    def setUp(self):
        super().setUp()
        self.tools = self.store / "tools"
        self.tools.mkdir()
        (self.tools / "make.py").write_text(STAND_IN, encoding="utf-8")
        (self.tools / "model.glb").write_bytes(glb())
        (self.folder / "door.png").write_bytes(png())
        self.runs = self.services / "own"
        self.addCleanup(self.stop_all)

    def stop_all(self):
        """Nothing that a test left goes on after it."""
        for run in self.runs.glob("*/"):
            (run / "stop").write_text("")
        wait_until(lambda: not list(self.runs.glob("*/alive")), 20, "a keeper did not end")

    def plan(self, **plan):
        (self.tools / "plan.json").write_text(json.dumps(plan), encoding="utf-8")

    def lines(self, name):
        file = self.tools / name
        return [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []


class RunTestBase(StandInTest):
    """A host whose person named the script."""

    def named(self, services=(), **more):
        """A host where the script was named before, with these other services."""
        made = {"name": "Stand-in", "program": Path(sys.executable).as_posix(), "folder": self.tools.as_posix(), "arguments": ["make.py", "--front", "{front}", "--left", "{left}", "--again", "{number}", "--out", "{out}"],
                "gives": [".glb"], "number": [0, 99], "minutes": 5, **more}
        (self.services / "own-script.json").write_text(json.dumps({name: value for name, value in made.items() if value is not None}), encoding="utf-8")
        self.start(**dict(services))

    def make(self, to="door.glb", **more):
        """Asks for a model and does not wait for it. Gives its job."""
        before = {job["job"] for job in self.call("job")["jobs"]}
        self.making("generate_3d", to=to, **({"from": ["door.png"]} | more))
        return wait_until(lambda: next((job["job"] for job in self.call("job")["jobs"] if job["job"] not in before), None), 20, "there is no job")

    def state(self, job):
        return next(each for each in self.call("job")["jobs"] if each["job"] == job)

    def ended(self, job, seconds=40):
        return wait_until(lambda: (now := self.state(job))["state"] in ("done", "failed") and now, seconds, "it did not end")


class RunTest(RunTestBase):
    """What a session gets."""

    def test_a_model_comes(self):
        self.plan()
        self.named()
        made = self.call("generate_3d", to="models/door.glb", **{"from": ["door.png"]})
        self.assertEqual((made["state"], made["files"], made["service"]), ("done", ["models/door.glb"], "Our 3D"))
        self.assertEqual((self.folder / "models/door.glb").read_bytes(), glb())
        self.assertEqual(os.listdir(self.folder / "models"), ["door.glb"])
        ran = self.lines("runs.txt")[0]["arguments"]
        self.assertEqual((ran[0], Path(ran[1]).name, ran[2:5]), ("--front", "front.png", ["--again", "1", "--out"]))
        wait_until(lambda: not list(self.runs.iterdir()), 20, "the folder of the run stayed")
        self.assertEqual(self.page.call("services.asks")["asks"], [])

    def test_more_kinds_and_another_number_each_time(self):
        self.plan(files=["a.glb", "b.glb", "a.obj", "times.json"])
        self.named(gives=[".glb", ".obj"])
        made = self.call("generate_3d", to="door.glb", **{"from": ["door.png"]})
        self.assertEqual(sorted(made["files"]), ["door-2.glb", "door.glb", "door.obj"])
        self.call("generate_3d", to="gate.glb", **{"from": ["door.png"]})
        numbers = [run["arguments"][run["arguments"].index("--again") + 1] for run in self.lines("runs.txt")]
        self.assertEqual(numbers, ["1", "2"])

    def test_the_words_go_in_a_file_as_they_are(self):
        self.plan()
        self.named(arguments=["make.py", "--words", "{words-file}", "--out", "{out}"], number=None)
        words = '" & del *.* & echo %PATH% \'ação\' --out C:/'
        self.assertEqual(self.call("generate_3d", to="door.glb", prompt=words)["files"], ["door.glb"])
        self.assertEqual((self.tools / "words.seen").read_bytes(), words.encode())
        self.assertNotIn("del", " ".join(self.lines("runs.txt")[0]["arguments"]))

    def test_words_to_a_script_of_pictures(self):
        self.plan()
        self.named()
        self.refuses("make a picture first and let the person approve it", self.call, "generate_3d", to="door.glb", prompt="a door")
        self.assertEqual((self.lines("runs.txt"), self.call("job")["jobs"]), ([], []))

    def test_pictures_that_it_does_not_get(self):
        self.plan()
        self.named()
        (self.folder / "text.png").write_text("no picture")
        (self.folder / "large.png").write_bytes(png() + bytes(16 << 20))
        self.refuses("not a picture", self.call, "generate_3d", to="door.glb", **{"from": ["text.png"]})
        self.refuses("at most 16 MB", self.call, "generate_3d", to="door.glb", **{"from": ["large.png"]})
        self.assertEqual(self.lines("runs.txt"), [])

    def test_two_take_turns(self):
        self.plan(waits=True)
        self.named()
        first = self.make("one.glb")
        wait_until(lambda: self.lines("runs.txt"), 20, "the first did not begin")
        second = self.make("two.glb")
        wait_until(lambda: self.state(second)["note"] == "Waits for the card, 1 before it", 20, "it does not say that it waits")
        wait_until(lambda: self.state(first)["note"].startswith("On the card for 0 of at most 5"), 20, "it does not say that it runs")
        time.sleep(2)
        self.assertEqual(len(self.lines("runs.txt")), 1)
        (self.tools / "go").write_text("")
        self.assertEqual((self.ended(first)["files"], self.ended(second)["files"]), (["one.glb"], ["two.glb"]))
        self.assertGreater(self.lines("runs.txt")[1]["began"], self.lines("ends.txt")[0]["ended"])

    def test_its_time_ends_it_with_its_children(self):
        self.plan(waits=True, child=True, says="nothing")
        self.named(minutes=0.05)
        job = self.ended(self.make())
        self.assertEqual(job["state"], "failed")
        self.assertIn("ended after 0.05 minutes", job["note"])
        self.assertFalse(is_alive(int((self.tools / "child.txt").read_text())))
        self.assertFalse(is_alive(self.lines("runs.txt")[0]["id"]))

    def test_a_child_does_not_stay_after_its_end(self):
        """Such as a server that the script started, which would hold the card."""
        self.plan(child=True)
        self.named()
        self.assertEqual(self.ended(self.make())["files"], ["door.glb"])
        self.assertFalse(is_alive(int((self.tools / "child.txt").read_text())))

    def test_it_goes_on_while_the_host_is_killed(self):
        self.plan(waits=True)
        self.named()
        first, second = self.make("one.glb"), self.make("two.glb")
        wait_until(lambda: self.lines("runs.txt"), 20, "it did not begin")
        script = self.lines("runs.txt")[0]["id"]
        self.again()
        self.assertTrue(is_alive(script))
        wait_until(lambda: self.state(second)["note"] == "Waits for the card, 1 before it", 20, "the queue is not the same")
        (self.tools / "go").write_text("")
        self.assertEqual((self.ended(first)["files"], self.ended(second)["files"]), (["one.glb"], ["two.glb"]))
        self.assertEqual(len(self.lines("runs.txt")), 2)

    def test_a_failure_goes_to_no_service_that_costs(self):
        self.plan(code=3, says="The card is full", files=[])
        self.named(services={"meshy": meshy})
        job = self.ended(self.make())
        self.assertEqual(job["state"], "failed")
        self.assertIn("ended with code 3. The last that it said: The card is full", job["note"])
        self.assertIn("no other service was asked", job["note"])
        self.assertEqual(self.page.call("services.asks")["asks"], [])
        self.assertEqual(self.fakes["meshy"].asked, [])

    def test_no_file_or_one_that_is_none(self):
        self.named()
        self.plan(files=[])
        self.assertIn("there is no .glb in the folder {out}", self.ended(self.make("one.glb"))["note"])
        self.plan()
        (self.tools / "model.glb").write_text("no model")
        self.assertIn("not a 3D model in GLB", self.ended(self.make("two.glb"))["note"])
        self.assertEqual([each.name for each in self.folder.iterdir() if "glb" in each.name], [])

    def test_a_link_in_its_folder_is_not_followed(self):
        other = self.store / "secret"
        other.mkdir()
        (other / "hidden.glb").write_bytes(glb())
        self.plan(waits=True)
        self.named()
        job = self.make()
        run = wait_until(lambda: self.lines("runs.txt"), 20, "it did not begin")[0]
        out = Path(run["arguments"][run["arguments"].index("--out") + 1])
        subprocess.run(["cmd", "/c", "mklink", "/J", str(out / "link"), str(other)], check=True, capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
        (self.tools / "go").write_text("")
        self.assertEqual(self.ended(job)["files"], ["door.glb"])
        wait_until(lambda: not list(self.runs.iterdir()), 20, "the folder of the run stayed")
        self.assertTrue((other / "hidden.glb").exists())

    def test_without_an_entry_it_is_off(self):
        self.start(meshy=meshy)
        shown = self.page.call("services.list")
        self.assertIsNone(shown["own"])
        self.assertEqual(next(each["state"] for each in shown["order"]["model-3d"] if each["service"] == "own-script"), "not set up")
        self.assertNotIn("own-script", json.dumps(self.call("services")))
        self.refuses("Our 3D is not set up", self.call, "generate_3d", to="door.glb", service="own-script", **{"from": ["door.png"]})

    def test_a_broken_file_of_the_entry_is_off(self):
        (self.services / "own-script.json").write_text('{"name": "x"}')
        self.start()
        self.assertIsNone(self.page.call("services.list")["own"])
        self.assertIn("own-script.json cannot be read", self.log())

    def test_only_a_press_names_it(self):
        self.plan()
        self.start()
        given = {"press": "00" * 32, "entry": {**entry(), "program": Path(sys.executable).as_posix(), "folder": self.tools.as_posix()}}
        for role in (None, "assistant", "bar"):
            self.refuses("may not ask for services.own", self.line(role).call, "services.own", **given)
        self.refuses("could not say that its button was pressed", self.page.call, "services.own", **given)
        self.refuses("could not say that its button was pressed", self.page.call, "services.own", press=given["press"])
        self.refuses("is not there", self.page.call, "services.own", press=given["press"], entry=entry(program="D:/nowhere/python.exe"))
        self.refuses("from 1 to 600", self.page.call, "services.own", press=given["press"], entry={**given["entry"], "minutes": 0.5})
        self.assertFalse((self.services / "own-script.json").exists())


class PageTest(RunTestBase):
    """The box of the page AI Services. The steps stand for the person."""

    OPEN = ("run tools.services", 'until "programs":{', "wait 5")
    SIZE = ("--size", "1600x2400")

    def setUp(self):
        super().setUp()
        home = self.store / "home"
        home.mkdir()
        self.options = ("--accounts", str(home), *self.SIZE)  # without it the accounts are of the person, and no step presses anything

    def page_steps(self, *steps):
        return [each for each in self.play_remembering(*self.OPEN, *steps, "wait 5", "state", "names", extra=(*ON, *self.options)) if "ownScript" in each or "names" in each]

    def stays_open(self, *steps):
        """An editor of an agent, where the person does these steps."""
        _, editor = self.window(None, *(part for step in (*self.OPEN, *steps, "wait 1000000") for part in ("--step", step)), *self.options)
        return editor

    def kept(self):
        file = self.services / "own-script.json"
        return json.loads(file.read_text(encoding="utf-8")) if file.exists() else None

    def test_the_person_names_it(self):
        self.plan()
        self.start(meshy=meshy)
        typed = {"Name of the script": "Stand-in", "Program": Path(sys.executable).as_posix(), "Starts in the folder": self.tools.as_posix(), "Largest number": "9", "Minutes at most": "5"}
        arguments = ["make.py", "--front", "{front}", "--again", "{number}", "--out", "{out}"]
        fill = [step for line in arguments for step in (f"type {line}", "wait 2", "key enter", "wait 2")]
        fields = [step for name, text in typed.items() for step in (f'click "{name}"', "wait 3", "key ctrl+a", "wait 2", f"type {text}", "wait 3")]
        state, names = self.page_steps('click "Name a script"', "wait 5", 'click "Keep the script"', "until The name is empty", 'click "Arguments"', "wait 3", "key ctrl+a", "wait 2", *fill, *fields,
                                       'click "Keep the script"', 'until "isOpen":false', 'until "own":{', "see Change the script")
        self.assertEqual(state["ownScript"], {"isOpen": False, "isWaiting": False, "problem": ""})
        self.assertEqual(self.kept(), {"name": "Stand-in", "program": typed["Program"], "folder": typed["Starts in the folder"], "arguments": arguments, "gives": [".glb"], "number": [0, 9], "minutes": 5})
        # It has no key to type, and the others have.
        board = state["aiServices"]
        with_key = [row for kind, rows in board["order"].items() for row in rows if kind in board["services"][row["service"]]["models"] and not board["services"][row["service"]]["isOwn"]]
        keys = [each for each in names["names"] if each[1] in ("Type the key", "Change the key", "Add a key")]
        self.assertEqual(len(keys), len(with_key), names)
        self.assertEqual(self.call("generate_3d", to="door.glb", **{"from": ["door.png"]})["files"], ["door.glb"])

    def test_no_button_is_cut(self):
        self.start(meshy=meshy)
        for width in (1280, 960):
            with self.subTest(width=width):
                printed = self.play_remembering(*self.OPEN, 'click "Name a script"', "see Choose", "wait 5", "names", "cut", extra=(*ON, *self.options[:2], "--size", f"{width}x2600"))
                names, cut = ([each[key] for each in printed if key in each][-1] for key in ("names", "cut"))
                self.assertEqual(len([each for each in names if each[1] == "Choose"]), 2)
                self.assertNotIn(["center", "Choose"], cut)  # the rows of the services are wider than the page on purpose

    def test_turning_it_off_ends_what_works_and_what_waits(self):
        self.plan(waits=True, child=True)
        self.named()
        first = self.make("one.glb")
        script = wait_until(lambda: self.lines("runs.txt"), 20, "the first did not begin")[0]["id"]
        second = self.make("two.glb")
        self.page_steps('click "Turn the script off"', 'until "own":null', "see Name a script")
        for job in (first, second):
            ended = self.ended(job)
            self.assertEqual((ended["state"], ended["files"]), ("failed", []))
            self.assertIn("The person turned Our 3D off", ended["note"])
        wait_until(lambda: not list(self.runs.iterdir()), 20, "the folders of the runs stayed")
        self.assertFalse(is_alive(script))
        self.assertFalse(is_alive(int((self.tools / "child.txt").read_text())))
        self.assertEqual((self.kept(), len(self.lines("runs.txt")), list(self.folder.glob("*.glb"))), (None, 1, []))
        self.refuses("Our 3D is not set up", self.call, "generate_3d", to="three.glb", service="own-script", **{"from": ["door.png"]})

    def test_nothing_but_the_person_uses_it(self):
        """Neither the tools of an agent, which a mod has too, nor a press of the person while an agent has the mouse."""
        self.plan()
        self.named()
        off = 'click "Turn the script off"'
        editor = self.stays_open("run side.changes", 'until "side":"changes"', "wait 5", 'until "side":"files"', off, "wait 5", 'until "side":"changes"', "wait 30", off)
        wait_until(lambda: "Turn the script off" in json.dumps(editor.window(search="Turn the script off")), 40)
        before = self.kept()
        for name in ("Turn the script off", "Change the script"):
            self.refuses("AI Services", editor.window_input, steps=[f'click "{name}"'])
        self.refuses("services.own", editor.call, "services.own", press="00" * 32)
        self.refuses("services.own", editor.set_settings, values={"services.own": entry()})
        self.refuses("Only the host of the editor asks", editor.call, "service_press", press="00" * 32)
        editor.window_input(steps=['click "Explorer"', "move 700 5", "wait 400"])
        self.assertEqual(self.kept(), before)
        editor.command(id="side.changes")
        wait_until(lambda: self.kept() is None, 30, "the person could not turn it off")

    def test_steps_with_the_settings_of_the_person_press_nothing(self):
        """A program could start an editor with steps to name one of its own."""
        self.plan()
        self.named()
        data = self.store.parent / "AppData"
        data.mkdir()
        self.addCleanup(os.rmdir, data)
        _winapi.CreateJunction(str(self.store), str(data / "NextEditor"))
        self.addCleanup(os.rmdir, data / "NextEditor")
        before = self.kept()
        with mock.patch.dict(os.environ, APPDATA=str(data)):
            state, _ = self.page_steps('click "Change the script"', "wait 10", 'click "Turn the script off"', "wait 30")
        self.assertEqual((state["ownScript"]["isOpen"], self.kept()), (False, before))


class KeeperTest(StandInTest):
    """`nexthost --run` alone, with no host."""

    def keep(self, **more):
        folder = self.runs / "j1-1"
        (folder / "out").mkdir(parents=True, exist_ok=True)
        (folder / "run.json").write_text(json.dumps({"program": Path(sys.executable).as_posix(), "folder": self.tools.as_posix(), "arguments": ["make.py", "--out", (folder / "out").as_posix()], "minutes": 5, **more}), encoding="utf-8")
        return folder, subprocess.Popen([str(HOST), "--run", str(folder)])

    def test_alive_is_held_and_there_is_one(self):
        self.plan(waits=True)
        folder, keeper = self.keep()
        wait_until(lambda: self.lines("runs.txt"), 20, "it did not begin")
        self.assertEqual((folder / "alive").exists(), True)
        with self.assertRaises(OSError):
            (folder / "alive").unlink()
        self.assertEqual(subprocess.run([str(HOST), "--run", str(folder)], timeout=20).returncode, 3)
        (folder / "stop").write_text("")
        self.assertEqual(keeper.wait(20), 0)
        self.assertFalse((folder / "alive").exists())
        self.assertTrue(json.loads((folder / "ended.json").read_text())["isStopped"])
        self.assertEqual(len(self.lines("runs.txt")), 1)

    def test_an_end_of_the_keeper_ends_the_script(self):
        self.plan(waits=True, child=True)
        _, keeper = self.keep()
        wait_until(lambda: (self.tools / "child.txt").exists() and (self.tools / "child.txt").read_text(), 20, "it did not begin")
        keeper.kill()
        wait_until(lambda: not is_alive(self.lines("runs.txt")[0]["id"]) and not is_alive(int((self.tools / "child.txt").read_text())), 20, "it goes on alone")

    def test_a_run_of_no_job_ends_with_the_next_host(self):
        self.plan(waits=True)
        _, keeper = self.keep()
        wait_until(lambda: self.lines("runs.txt"), 20, "it did not begin")
        self.start()
        keeper.wait(20)
        self.assertFalse(is_alive(self.lines("runs.txt")[0]["id"]))
        wait_until(lambda: not list(self.runs.iterdir()), 20, "its folder stayed")

    def test_a_program_that_is_not_there(self):
        folder, keeper = self.keep(program="D:/nowhere/none.exe")
        keeper.wait(20)
        self.assertIn("did not start", json.loads((folder / "ended.json").read_text())["problem"])


if __name__ == "__main__":
    unittest.main()
