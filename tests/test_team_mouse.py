"""The network of a team as two people use it: two editors, each with its own settings and host, the true nextlink, nextdoor and iroh-relay,
and only the mouse and the keys. No operation of a host is called here. Skipped without those programs; TEAM_NET=1 makes that an error.

With NEXTEDITOR_PICTURES=folder each step of the story leaves a picture of both windows there. All names here are invented.

    NEXTLINK=<nextlink.exe> NEXTDOOR=<nextdoor.exe> IROH_RELAY=<iroh-relay.exe> python scripts/test.py team_mouse
"""
import base64
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import threading
import time
import unittest

from editor import HIDDEN, LOST, PROGRAM, nexteditor, wait_until
from fake_services import FakeService, glb, picture, png
from host import HostLine, HostTest, is_open
from team import Door, Relay, programs
from test_own_script import STAND_IN
from test_services import new_key
from test_team_assets_view import ANSWERED
from test_team_lend import HERE, WORDS
from test_team_net import setUpModule  # noqa: F401 (skips this module too)
from test_team_page import ANSWERED as PAGE_ANSWERED
from test_team_page import OPEN

RUI, BIA = "Rui Inventado", "Bia Inventada"
IGNORED = "# NextEditor assets: shared by the network of the team\n*.png\n*.wav\n# NextEditor assets end\n"
# What was just drawn may be pressed after 0.7 s: this moves the clock of the window.
SETTLED = ("wait 10", OPEN, "wait 10")
ASSETS = "click 26 234"  # the button at the left, whose only name is its icon
FILES = "click 26 66"  # the first one there
SERVICES = ("run tools.services", "wait 20", *SETTLED)
LENT = "image GPT of " + RUI
# The true nextlink, with each word between it and the host kept in two files beside this.
HEARS = """import os, subprocess, sys, threading
from pathlib import Path

run = subprocess.Popen([{link!r}, *sys.argv[1:]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW)


def passes(source, into, name):
    with open(Path(__file__).with_name(name), "ab", 0) as kept:
        while said := os.read(source.fileno(), 65536):
            kept.write(said)
            into.write(said)
            into.flush()
    into.close()


threading.Thread(target=passes, args=(sys.stdin.buffer, run.stdin, "from-host.txt"), daemon=True).start()
passes(run.stdout, sys.stdout.buffer, "to-host.txt")
os._exit(run.wait())
"""
TEAM = ('click "Tools"', *SETTLED, 'click "Team"')


class Person:
    """Somebody at a PC of their own: one window at a time, whose hands this test moves."""

    def __init__(self, test, name):
        self.test, self.name = test, name
        self.room = test.place / name
        self.store, self.game, self.bin = self.room / "store", self.room / "game", self.room / "bin"
        self.store.mkdir(parents=True)
        (self.store / "settings.json").write_text(json.dumps({"host.enabled": True, "team.enabled": True}), encoding="utf-8")
        self.window, self.count = None, 0
        self.host_words = ""  # what a story adds to the command of the host
        self.link = programs()["NEXTLINK"]
        test.addCleanup(self.end_host)

    def open(self, folder=None):
        """The editor, as they start it. The one of before closes, and the host goes on."""
        self.close()
        self.count += 1
        self.steps, self.printed = self.room / f"steps-{self.count}.txt", []
        self.steps.write_bytes(b"")
        host = f"--hidden --owner {os.getpid()} --idle 60 --nextlink {self.link} --team-relay {self.test.relay.url} --team-rest 0.5 --team-bin {self.bin}{self.host_words}"
        line = [str(PROGRAM), str(folder) if folder else "--empty", *HIDDEN, "--size", "1280x900", "--settings", str(self.store), "--accounts", str(self.room / "person"),
                "--host", host, "--step", f"follow {self.steps}"]
        self.window = subprocess.Popen(line, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8")
        self.reader = threading.Thread(target=self.read, args=(self.window.stdout, self.printed), daemon=True)
        self.reader.start()
        self.test.addCleanup(self.close)

    @staticmethod
    def read(said, printed):
        for line in said:
            if line.startswith("{"):
                printed.append(json.loads(line))

    def close(self):
        if self.window:
            with open(self.steps, "ab") as file:
                file.write(b"follow\n")
            try:
                self.window.wait(20)
            except subprocess.TimeoutExpired:
                self.window.kill()
                self.window.wait()
            self.reader.join()
            self.window.stdout.close()
            self.window = None

    def end_host(self):
        try:
            process = json.loads((self.store / "host/running.json").read_text(encoding="utf-8"))["process"]
        except (OSError, ValueError):
            return
        if is_open(self.store):
            os.kill(process, signal.SIGTERM)
            wait_until(lambda: not is_open(self.store), 10, "the host did not end")

    def do(self, *steps, seconds=90):
        """Plays these steps now, and gives the state after them."""
        before, states = len(self.printed), 1 + steps.count("state")
        with open(self.steps, "ab") as file:
            file.write("".join(f"{step}\n" for step in (*steps, "state")).encode())

        def new():
            return list(self.printed[before:])
        wait_until(lambda: sum("folder" in each for each in new()) == states or self.window.poll() is not None, seconds, lambda: f"{self.name} never did {steps}: {new()}")
        if lost := [each["error"] for each in new() if each.get("error", "").startswith(LOST)]:
            last = ([each for each in new() if "folder" in each] or [{}])[-1]
            self.test.fail(f"{self.name}: {lost}, at {last.get('team')}, {last.get('assets')}, {last.get('lines')}")
        self.test.assertIsNone(self.window.poll(), f"The window of {self.name} ended at {steps}")
        return new()[-1]

    def names(self):
        """The names on the window now."""
        self.do("names")
        return [name for _, name, *_ in next(each["names"] for each in reversed(self.printed) if "names" in each)]

    def until(self, place, done, seconds=40):
        """The state of the page Team or of the view Assets, when it is as the test wants it."""
        kept = {}

        def look():
            kept.update(now=self.do("wait 5")[place])
            return done(kept["now"])
        wait_until(look, seconds, lambda: f"{self.name} never came to that: {kept['now']}")
        return kept["now"]

    def groups(self, newer=0, missing=0, both=0, deleted=0):
        """Waits until the view Assets has so many lines of each kind, and nothing comes any more."""
        return self.until("assets", lambda assets: assets["groups"][:4] == [newer, missing, both, deleted], 60)

    def says(self, words):
        """A line of the view Assets begins with this."""
        return any(line.startswith(words) for line in self.do("wait 5")["assets"]["lines"])

    def in_bin(self):
        return [hashlib.sha256(file.read_bytes()).hexdigest() for file in sorted(self.bin.rglob("*")) if file.is_file()]

    def hashes(self):
        return {file.relative_to(self.game).as_posix(): hashlib.sha256(file.read_bytes()).hexdigest() for file in sorted(self.game.rglob("*")) if file.suffix in (".png", ".wav")}


class MouseTest(HostTest):
    def setUp(self):
        super().setUp()
        self.door = Door(self)
        self.relay = Relay(self, self.door)

    def picture(self, name, *people):
        """Both windows, as they are now."""
        if folder := os.environ.get("NEXTEDITOR_PICTURES"):
            for person in people:
                person.do("wait 5", f"shot {Path(folder).resolve() / f'{name}-{person.name}.png'}", "wait 10")

    def git(self, folder, *words):
        subprocess.run(["git", "-C", str(folder), "-c", "user.name=Rui", "-c", "user.email=rui@example.com", *words], check=True, capture_output=True)

    def test_two_people(self):
        rui, bia = Person(self, "rui"), Person(self, "bia")
        code = self.makes_the_network(rui)
        self.lets_her_in(rui, bia, code)
        self.share(rui, bia)
        self.downloads_all(rui, bia)
        self.gets_the_newer_one(rui, bia)
        self.gets_both(rui, bia)
        self.deletes_too(rui, bia)
        self.deletes_in_the_explorer(rui, bia)
        self.is_taken_out(rui, bia)

    def test_a_folder_without_git(self):
        """Rui shares a folder of models on the page, Bia picks an empty folder for it and brings one model."""
        rui, bia = Person(self, "rui"), Person(self, "bia")
        self.lets_her_in(rui, bia, self.makes_the_network(rui))
        his, hers = rui.room / "models", bia.room / "my models"
        for name in ("castle.fbx", "dragon.fbx"):
            (his / name).parent.mkdir(exist_ok=True)
            (his / name).write_bytes(os.urandom(100_000))
        hers.mkdir()
        rui.do("see Share another folder...", *SETTLED, 'click "Share another folder..."', "wait 20", *SETTLED, f"place {his}", 'click "Pick a folder..."', "wait 20", 'until "isBusy":false', *SETTLED,
               'click "What"', "wait 5", 'click "All of the folder"', *SETTLED)
        self.assertIn("1 person gets it.", rui.do("wait 5")["team"]["lines"])
        self.picture("8a-form", rui)
        rui.do('click "Share"', *PAGE_ANSWERED)
        bia.until("team", lambda team: f"{RUI} shares it: all of the folder. You can get it and change it." in team["lines"])
        self.picture("8b-shared", rui, bia)
        bia.do("see Pick a folder...", *SETTLED, f"place {hers}", 'click "Pick a folder..."', "wait 20", 'until "isBusy":false', *PAGE_ANSWERED)
        bia.until("team", lambda team: any(line.startswith("models is in ") for line in team["lines"]))
        self.picture("8c-has-a-folder", bia)
        bia.open(hers)
        bia.do("wait 20", ASSETS, "wait 20")
        bia.groups(missing=2)
        self.assertEqual(list(hers.iterdir()), [])
        bia.do('move "castle.fbx"', "see Download castle.fbx", *SETTLED, 'click "Download castle.fbx"', *ANSWERED)
        bia.groups(missing=1)
        self.assertEqual([file.name for file in hers.iterdir() if file.is_file()], ["castle.fbx"])
        self.assertEqual((hers / "castle.fbx").read_bytes(), (his / "castle.fbx").read_bytes())
        self.picture("8d-one-model", bia)

    def test_a_3d_model_on_the_card_of_a_colleague(self):
        """Rui lends his card to Bia on the page, she asks for a model with words, he stops it, she asks again and gets it."""
        rui, bia = Person(self, "rui"), Person(self, "bia")
        tools, store = self.place / "tools", rui.store / "host/services"
        tools.mkdir()
        (tools / "make.py").write_text(STAND_IN, encoding="utf-8")
        (tools / "model.glb").write_bytes(glb())
        store.mkdir(parents=True)
        entry = {"name": "Stand-in", "program": Path(sys.executable).as_posix(), "folder": tools.as_posix(), "arguments": ["make.py", "--words", "{words-file}", "--out", "{out}"], "gives": [".glb"], "minutes": 5}
        (store / "own-script.json").write_text(json.dumps(entry), encoding="utf-8")
        self.addCleanup(self.stop_runs, store / "own")
        (tools / "input.txt").write_text(str(HERE), encoding="utf-8")  # Rui sits at his PC all the time
        rui.host_words = f" --team-input {tools / 'input.txt'}"
        self.lets_her_in(rui, bia, self.makes_the_network(rui))

        self.opens_her_project(bia)
        his_pc = self.lends_to_her(rui, bia)
        # Her session asks. He is at his PC, so it waits, and both see since when.
        session, watching = self.session(bia), self.session(bia)  # the one that asks waits for its answer
        (tools / "plan.json").write_text(json.dumps({"waits": True}), encoding="utf-8")
        first = self.asks(session, "door.glb")
        self.sees(bia, f"Waits until the person at {his_pc} is away")
        waits = self.sees(rui, "Waits since ")
        self.assertRegex(waits, r"^Waits since \d\d:\d\d, and is the next one$")
        self.assertFalse((tools / "runs.txt").exists())
        self.picture("story-3-waits", rui, bia)
        rui.do(*SETTLED, 'click "Only while I am away"', *PAGE_ANSWERED)
        self.sees(rui, "On the card since ")
        self.sees(bia, f"On the card of {his_pc} for ")
        self.picture("story-4-runs", rui, bia)
        # He stops it, and her job says who did.
        rui.do(*SETTLED, 'click "Stop..."', *SETTLED)
        self.picture("story-5-asks-before-the-stop", rui)
        rui.do('click "Stop it"', *PAGE_ANSWERED)
        job = self.ended(watching)
        self.assertEqual((job["state"], job["note"]), ("failed", f'Our 3D of the team did not make it, and no other service was asked: {his_pc} said: "The person of that PC ended it"'), job)
        with self.assertRaisesRegex(nexteditor.EditorError, "The person of that PC ended it"):
            first.result(60)  # her conversation is told the same
        self.assertEqual(list(bia.game.rglob("*.glb")), [])
        self.sees(rui, "Nothing now.")
        bia.until("team", lambda team: "You asked for" not in team["lines"])
        self.sees_free(bia)
        self.picture("story-6-stopped", rui, bia)

        (tools / "plan.json").write_text("{}", encoding="utf-8")
        made = self.asks(session, "door.glb").result(60)
        self.assertEqual((made["state"], made["files"]), ("done", ["door.glb"]), made)
        self.assertEqual((bia.game / "door.glb").read_bytes(), glb())
        self.assertEqual((tools / "words.seen").read_text(encoding="utf-8"), WORDS)
        self.history_has_both(rui, his_pc)

    def test_a_picture_with_the_key_of_a_colleague(self):
        """Rui types his key and lends its service on the page, her session gets a picture of it, and he takes it away. The key stays on his PC."""
        rui, bia = Person(self, "rui"), Person(self, "bia")
        service, key = FakeService(self), new_key()
        service.answers = [picture(png(33))]
        for person, fakes in ((rui, {"openai": service.address}), (bia, {})):
            store = person.store / "host/services"
            store.mkdir(parents=True)
            (store / "stand-ins.json").write_text(json.dumps(fakes), encoding="utf-8")
        bia.link = bia.room / "hears/nextlink.py"
        bia.link.parent.mkdir()
        bia.link.write_text(HEARS.format(link=str(programs()["NEXTLINK"])), encoding="utf-8")
        self.lets_her_in(rui, bia, self.makes_the_network(rui))
        self.opens_her_project(bia)

        rui.do(*SERVICES, 'click "Type the key"', *SETTLED, f"type {key}", "wait 5", 'click "Keep"', 'until "hasKey":true', *SETTLED)
        self.picture("key-0-typed", rui)
        rui.do("run tools.team", *SETTLED, "see Lend...", *SETTLED, 'click "Lend..."', *SETTLED)
        self.picture("key-1-form", rui)
        rui.do('click "Lend"', *PAGE_ANSWERED)
        self.sees(rui, "0 of 20 pictures today, 0 of 60 this week")
        bia.do(*SERVICES)
        self.assertEqual(self.lent_to(bia, lambda lent: LENT in lent)[LENT], {"state": "Ready", "left": "0 of 20 today, 0 of 60 this week"})
        self.picture("key-2-lent", rui, bia)

        session = self.session(bia)
        made = session.call("generate_image", to="door.png", prompt=WORDS)
        self.assertEqual((made["state"], made["files"], made["service"]), ("done", ["door.png"], f"GPT of {RUI}"), made)
        self.assertIn(f"Made by GPT of {RUI}", made["note"])
        self.assertEqual((bia.game / "door.png").read_bytes(), png(33))
        self.assertEqual(service.keys(), [f"Bearer {key}"])
        self.lent_to(bia, lambda lent: lent[LENT]["left"] == "1 of 20 today, 1 of 60 this week")
        self.sees(rui, "1 of 20 pictures today, 1 of 60 this week")
        self.picture("key-3-made", rui, bia)
        bia.do("run tools.team", *SETTLED)
        for person, title in ((rui, "History of your services"), (bia, "What you used")):
            person.do("see History...", *SETTLED, 'click "History..."', 'until "past":"known"', *SETTLED)
            lines = person.do("wait 5")["team"]["lines"]
            lines = lines[lines.index(title):]
            self.assertEqual([len([line for line in lines if line.startswith(words)]) for words in (f"{BIA}, on ", "1 picture", "made")], [1, 1, 1], lines)
            self.assertNotIn(WORDS, json.dumps(lines))
        self.picture("key-4-history", rui, bia)

        bia.do(*SERVICES)
        rui.do('click "Back"', *SETTLED, "see Change what they get of GPT, pictures", *SETTLED, 'click "Change what they get of GPT, pictures"', *SETTLED, 'click "Stop lending"', *PAGE_ANSWERED)
        self.lent_to(bia, lambda lent: LENT not in lent, 5)
        self.picture("key-5-taken-away", rui, bia)
        with self.assertRaises(nexteditor.EditorError) as raised:
            session.call("generate_image", to="other.png", prompt=WORDS)
        self.assertNotIn("Rui", str(raised.exception))
        self.assertEqual(len(service.asked), 1)
        self.never_there(bia, key)

    def lent_to(self, person, done, seconds=40):
        """What the page AI Services says of the services of others, when it is so."""
        return person.until("lentServices", done, seconds)

    def never_there(self, person, key):
        """Neither in a file of that person, nor in a word that their host and the network said."""
        said = json.dumps(person.printed)
        person.close()
        person.end_host()
        files = {file: file.read_bytes() for file in person.room.rglob("*") if file.is_file()}
        self.assertTrue(files[person.link.with_name("to-host.txt")] and files[person.link.with_name("from-host.txt")])
        for form in (key.encode(), key.encode("utf-16-le"), key[3:27].encode(), key.encode().hex().encode(), base64.b64encode(key.encode())):
            self.assertEqual([file for file, data in files.items() if form in data], [])
            self.assertNotIn(form, said.encode())

    def stop_runs(self, runs):
        """Nothing that a test left goes on after it."""
        for run in runs.glob("*/"):
            (run / "stop").write_text("")
        wait_until(lambda: not list(runs.glob("*/alive")), 20, "a keeper did not end")

    def sees(self, person, start):
        """Waits for a line of the page Team that begins so, and gives it."""
        lines = person.until("team", lambda team: any(line.startswith(start) for line in team["lines"]))["lines"]
        return next(line for line in lines if line.startswith(start))

    def to_the_card(self, person):
        """The page at its end, where the graphics card and the people are."""
        person.do('move "Share another folder..."', "wheel -99", "wait 20", *SETTLED)

    def sees_free(self, bia):
        """The row of his PC in her page, when nothing is on the card nor before her."""
        bia.until("team", lambda team: any(line.endswith(" this week. Free") for line in team["lines"]))

    def lends_to_her(self, rui, bia):
        """60 minutes a day and 180 a week, as the page proposes them. Gives the name of the PC of Rui."""
        self.to_the_card(rui)
        self.sees(rui, "Gets nothing")
        rui.do('click "Change..."', *SETTLED)
        self.picture("story-1-form", rui)
        rui.do('click "Save"', *PAGE_ANSWERED)
        self.sees(rui, "0 of 60 minutes today, 0 of 180 this week")
        self.to_the_card(bia)
        row = self.sees(bia, "60 minutes left today, 180 this week. ")
        self.assertEqual(row, "60 minutes left today, 180 this week. Waits until the person there is away")
        lines = bia.do("wait 5")["team"]["lines"]
        (lender,) = [line for line in lines[lines.index("Lent to you"):] if line.endswith(f", of {RUI}")]
        self.picture("story-2-lent", rui, bia)
        return lender.removesuffix(f", of {RUI}")

    def opens_her_project(self, bia):
        """A conversation may only work in a folder that its person trusts."""
        bia.game.mkdir()
        (bia.game / "readme.md").write_text("# An invented game\n", encoding="utf-8")
        bia.open(bia.game)
        bia.do("wait 20", "key ctrl+shift+p", "wait 5", "type Trust This Folder", "wait 5", "key enter", "wait 5", *SETTLED, 'click "Trust this folder"', "wait 20", *TEAM, 'until "state":"member"', *SETTLED)

    def session(self, person):
        """A conversation in the project of that person."""
        line = HostLine(person.store)
        self.addCleanup(line.disconnect)
        line.folder = person.game
        return line

    def asks(self, session, to):
        """In the background. Gives what the session is told."""
        pool = ThreadPoolExecutor(1)
        self.addCleanup(pool.shutdown, wait=False)
        return pool.submit(session.call, "generate_3d", to=to, prompt=WORDS, service="team-script")

    def ended(self, session):
        def newest():
            job = max(session.call("job")["jobs"], key=lambda each: int(each["job"][1:]))
            return job["state"] in ("done", "failed") and job
        return wait_until(newest, 60, "her job did not end")

    def history_has_both(self, rui, his_pc):
        self.sees(rui, "Nothing now.")
        rui.do(*SETTLED, 'click "History..."', 'until "past":"known"', *SETTLED)
        lines = rui.do("wait 5")["team"]["lines"]
        self.assertEqual(len([line for line in lines if line.startswith(f"{BIA}, on ")]), 2, lines)
        self.assertEqual([line for line in lines if line in ("made", "stopped on this PC")], ["made", "stopped on this PC"], lines)
        self.assertEqual(lines[lines.index("made") - 1], "under a minute", lines)  # it was on the card, if only for a moment
        self.assertNotIn(WORDS, json.dumps(lines))
        self.assertNotIn("door", json.dumps(lines))
        kept = {file: file.read_bytes() for file in rui.store.rglob("*") if file.is_file()}
        self.assertTrue([file for file, data in kept.items() if BIA.encode() in data and b'"stopped"' in data])  # the history is there
        self.assertEqual([file for file, data in kept.items() if WORDS.encode() in data], [])
        self.picture("story-7-history", rui)

    def share(self, rui, bia):
        """A project that both have by git, whose assets only Rui has."""
        for name, count in (("art/hero.png", 3_000_000), ("art/sky.png", 200_000), ("art/old.png", 1000), ("sound/step.wav", 50_000)):
            file = rui.game / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(os.urandom(count))
        (rui.game / ".gitignore").write_text(IGNORED, encoding="utf-8")
        (rui.game / "readme.md").write_text("# An invented game\n", encoding="utf-8")
        self.git(rui.game, "init", "--initial-branch=main")
        self.git(rui.game, "add", ".")
        self.git(rui.game, "commit", "-m", "First")
        self.git(bia.room, "clone", str(rui.game), str(bia.game))
        self.assertEqual(bia.hashes(), {})
        for person in (rui, bia):
            person.open(person.game)
            first, last = ("Share this project...", "Share") if person is rui else ("Use this folder...", "Use it")
            person.do("wait 20", ASSETS, f"see {first}", *SETTLED, f'click "{first}"', "wait 20", *(['until "isBusy":false'] if person is rui else []), *SETTLED)
            self.picture("3a-question", person)
            person.do(f'click "{last}"', *ANSWERED, 'until "isRead":true')
        bia.groups(missing=4)
        rui.until("assets", lambda assets: "Nothing to do" in assets["lines"])
        self.picture("3b-not-on-this-pc", rui, bia)
        self.assertEqual(bia.hashes(), {})
        self.assertTrue(bia.says("Not on this PC: 4, "))

    def downloads_all(self, rui, bia):
        (button,) = [name for name in bia.names() if name.startswith("Download all: 4, ")]
        bia.do(*SETTLED, f'click "{button}"', *ANSWERED)
        self.assert_same(rui, bia)
        self.picture("4-downloaded", rui, bia)

    def assert_same(self, rui, bia):
        """Nothing is left to do for her, and her files are his."""
        bia.groups()
        self.assertEqual(bia.hashes(), rui.hashes())

    def gets_the_newer_one(self, rui, bia):
        before = bia.hashes()
        (rui.game / "art/hero.png").write_bytes(os.urandom(3_100_000))
        bia.groups(newer=1)
        self.assertTrue(bia.says("Newer in the team: 1, "))
        bia.do("wait 100")
        self.assertEqual(bia.hashes(), before)
        self.picture("5a-newer", rui, bia)
        bia.do('move "art/hero.png"', "see Download hero.png", *SETTLED, 'click "Download hero.png"', *ANSWERED)
        self.assert_same(rui, bia)
        self.assertEqual(bia.in_bin(), [])  # only what she made herself goes there
        self.picture("5b-newer-is-here", rui, bia)

    def gets_both(self, rui, bia):
        for person in (rui, bia):
            (person.game / "art/sky.png").write_bytes(os.urandom(210_000))
        his, hers = (person.hashes()["art/sky.png"] for person in (rui, bia))
        for person in (rui, bia):
            person.groups(both=1)
        bia.do("see Get both", *SETTLED)
        self.picture("6a-both-changed", rui, bia)
        bia.do('click "Get both"', *ANSWERED)
        wait_until(lambda: len(bia.hashes()) == 5, 30, lambda: f"his never came beside hers: {bia.hashes()}")
        bia.until("assets", lambda assets: not assets["groups"][2])
        now = bia.hashes()
        (beside,) = set(now) - set(rui.hashes())
        self.assertEqual((now["art/sky.png"], now[beside]), (hers, his))
        self.picture("6b-both-are-here", rui, bia)

    def deletes_too(self, rui, bia):
        old = rui.hashes()["art/old.png"]
        (rui.game / "art/old.png").unlink()  # another program did it, which is not a deletion for the team
        rui.groups(newer=1, missing=2)  # hers, his own beside it as she has it, and this one
        rui.do('right "art/old.png"', *SETTLED, 'click "Delete for all..."', *SETTLED, 'click "Delete for all"', *ANSWERED)
        bia.groups(deleted=1)
        self.assertEqual(bia.hashes()["art/old.png"], old)
        bia.do("see Delete here too", *SETTLED)
        self.picture("6c-deleted-in-the-team", rui, bia)
        bia.do('click "Delete here too"', *ANSWERED)
        wait_until(lambda: "art/old.png" not in bia.hashes(), 20, "it is still at her")
        self.assertIn(old, bia.in_bin())
        bia.until("assets", lambda assets: not assets["groups"][3])
        self.picture("6d-deleted-here-too", rui, bia)

    def deletes_in_the_explorer(self, rui, bia):
        hero, hers = rui.hashes()["art/hero.png"], bia.hashes()["art/hero.png"]
        rui.do(FILES, "see art", *SETTLED, 'click "art"', "see hero.png", *SETTLED, 'right "hero.png"', *SETTLED, 'click "Delete"', "see Delete for the team", *SETTLED)
        self.picture("6e-delete-in-the-explorer", rui)
        rui.do('click "Delete for the team"', *ANSWERED)
        wait_until(lambda: "art/hero.png" not in rui.hashes(), 30, "it is still at him")
        self.assertIn(hero, rui.in_bin())
        bia.groups(deleted=1)
        self.assertEqual(bia.hashes()["art/hero.png"], hers)
        self.assertTrue(bia.says("hero.png"))
        self.picture("6f-deleted-from-the-explorer", rui, bia)
        rui.do(ASSETS, *SETTLED)

    def is_taken_out(self, rui, bia):
        rui.do(*TEAM, "see Take out", *SETTLED, 'click "Take out"', *SETTLED)
        self.picture("7a-question", rui)
        rui.do('click "##teamQuestion/Take out"', *PAGE_ANSWERED)
        bia.do(*TEAM, "wait 10")
        bia.until("team", lambda team: team["board"]["state"] == "none")
        said = bia.do("wait 20")
        self.assertRegex(" ".join(said["team"]["lines"]), "out of the team. Your files are all still here")
        self.assertIn("This PC is in no network of a team, or the network does not run.", said["assets"]["lines"])
        before = bia.hashes()
        (rui.game / "art/hero.png").write_bytes(os.urandom(3_200_000))
        rui.until("team", lambda team: "1 of 1 PC on" in team["lines"])
        time.sleep(5)
        self.assertEqual(bia.hashes(), before)
        self.assertEqual(bia.do("wait 5")["assets"]["groups"], [])
        self.picture("7b-taken-out", rui, bia)

    def makes_the_network(self, rui):
        """Rui types his name, the server and its password, and copies the code to a note."""
        rui.open()
        rui.do(*TEAM, 'until "state":"none"', *SETTLED)
        self.picture("1a-nothing", rui)
        rui.do('click "Your name"', f"type {RUI}", "wait 5", 'click "Server"', f"type {self.door.address}", "wait 5", 'click "Make the network..."', *SETTLED, f"type {self.door.password}", "wait 5")
        self.picture("1b-password", rui)
        rui.do("key enter", 'until "state":"member"', "see Code for a new member", *SETTLED, 'click "Code for a new member"', "see Copy", *SETTLED, 'until "isWaiting":false', *SETTLED)
        self.picture("1c-code", rui)
        note = rui.room / "note.txt"
        note.write_bytes(b"")
        rui.do('click "Copy"', "wait 5", 'click "Close"', "wait 5", f"open {note}", "wait 20", "key ctrl+v", "wait 5", "key ctrl+s", 'until "unsaved":[]')
        code = note.read_text(encoding="utf-8").strip()
        self.assertEqual(code.split("/")[0], self.door.address)
        return code

    def lets_her_in(self, rui, bia, code):
        """Bia types the code. The number on her screen is at Rui too, and he lets her in."""
        bia.open()
        bia.do(*TEAM, 'until "state":"none"', *SETTLED, 'click "Your name"', f"type {BIA}", "wait 5", 'click "Type the code..."', *SETTLED, f"type {code}", "wait 5", 'click "Knock"', *PAGE_ANSWERED, 'until "state":"knocking"')
        rui.do(*TEAM, "see Let in", *SETTLED)
        self.picture("2a-number", rui, bia)
        (number,) = [line.removeprefix("Number of this PC: ") for line in bia.do("wait 5")["team"]["lines"] if line.startswith("Number of this PC: ")]
        self.assertRegex(number, r"^\d{3} \d{3}$")
        (knock,) = [line for line in rui.do("wait 5")["team"]["lines"] if line.startswith(BIA)]
        self.assertTrue(knock.endswith(f"Number on their screen: {number}"), knock)
        rui.do('click "Let in"', *PAGE_ANSWERED)
        for person in (rui, bia):
            person.until("team", lambda team: team["board"]["state"] == "member" and "2 of 2 PCs on" in team["lines"])
        self.picture("2b-both-in", rui, bia)


if __name__ == "__main__":
    unittest.main()
