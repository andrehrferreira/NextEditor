"""Checks the page Team: what it shows for each board of the host, what each button asks, and who cannot press it.

fake_team_host.py stands for the host, so that each board is there at once. All names, letters and passwords here are invented.

Build first (zig build), then: python scripts/test.py team_page
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import textwrap
import time
import unittest

from editor import command, nexteditor, wait_until
from host import ON, HostTest, is_open, pipe_of
from team import LETTERS, SERVER, sealed
from test_ssh import by_windows

NOW = int(time.time())
RUI, BIA, CAIO, DUDA = "Rui Inventado", "Bia Inventada", "Caio Exemplo", "Duda Teste"
NOTHING = {"code": False, "answer": False, "remove": False, "second": False, "takeOver": False}
OWNER = {"code": True, "answer": True, "remove": True, "second": True, "takeOver": False}


def pc(name, way="direct", **more):
    return {"id": name.encode().hex(), "pc": name, "isMe": False, "way": way, "since": 0, "why": "", **more}


def person(name, role="member", *pcs, **more):
    return {"person": name.split()[0].lower(), "name": name, "role": role, "isMe": False, "pcs": list(pcs), **more}


def board(state, **more):
    return {"version": 1, "state": state, "server": "", "pc": "STUDIO-01", "link": "", "door": True, "problem": "", "busy": "", "role": "", "waits": None, "code": None,
            "knocks": [], "otherKnocks": 0, "people": [], "wantsSecond": False, "can": NOTHING, "note": None, **more}


def knock(name=DUDA, of="STUDIO-09", number="418205"):
    return {"knock": name.encode().hex(), "name": name, "pc": of, "number": number, "time": NOW}


PEOPLE = [person(RUI, "owner", pc("STUDIO-01", "here", isMe=True), pc("NOTE-RUI", "relay"), isMe=True), person(BIA, "second", pc("STUDIO-02")),
          person(CAIO, "member", pc("CAIO-NOTE", "off", since=NOW - 90000), pc("CAIO-PC", "calling"), pc("CAIO-OLD", "off", why="other-version"))]


def member(**more):
    return board("member", **{"server": "relay.example.com", "link": "on", "role": "owner", "people": PEOPLE, "can": OWNER, **more})


INTRO = "One network for the PCs of your team, and only for who you let in. It is a part of NextEditor: no other program sees it."
SAME_NUMBER = "Ask for the number by voice or chat. Let in only if it is the same."
NEEDS = 'This needs the setting "Let other programs control the editor". With it off, NextEditor cannot make sure that it was you who pressed the button.'
NONE = ["Your team reads it beside your PC.", "Enter with a code", "Somebody of the team gives you the code. They let you in after that.", "Make a network",
        "You need a server of your own. Its address and its password are in the guide of the server."]
NO_NAME = ["Type your name first.", *NONE[1:]]
FIELDS = ["Your name", "The name that your team sees", "Type the code...", "Server", "The address of your server, without the password", "Make the network..."]
ROWS = ["People", "Rui Inventado (owner, you)", "STUDIO-01: This PC", "NOTE-RUI: Through the server, slower", "Bia Inventada (second owner)", "STUDIO-02: Direct", "Caio Exemplo",
        "CAIO-NOTE: Off since " + time.strftime("%Y-%m-%d %H:%M", time.localtime(NOW - 90000)), "CAIO-PC: Calling", "CAIO-OLD: Needs a newer NextEditor"]
KNOCKS = ["Duda Teste, on STUDIO-09, wants to enter. Number on their screen: 418 205", SAME_NUMBER]
CHANGES = ["Not second owner any more", "Take out", "Make second owner", "Take out", "Take out", "Take out", "Take out"]
WAITS = {"number": "418205", "inviter": RUI, "since": NOW}
SECOND = [{**PEOPLE[1], "isMe": True}, {**PEOPLE[0], "isMe": False}, PEOPLE[2]]

# For each state: the board, the text under the first line, and the buttons and fields.
STATES = {
    "off": (board("off"), ["Not finished: nothing of a project is shared yet. With it on, this PC can be in the network of a team."], ["Turn it on"]),
    "none": (board("none"), NO_NAME, FIELDS),
    "taken out": (board("none", note={"why": "taken-out", "by": RUI, "time": NOW}), ["Rui Inventado took this PC out of the team. Your files are all still here.", *NO_NAME], ["OK", *FIELDS]),
    "taken out by nobody": (board("none", note={"why": "taken-out", "by": "", "time": NOW}), ["This PC was taken out of the team. Your files are all still here.", *NO_NAME], ["OK", *FIELDS]),
    "not let in": (board("none", note={"why": "no", "by": "", "time": NOW}), ["They did not let this PC in.", *NO_NAME], ["OK", *FIELDS]),
    "old code": (board("none", note={"why": "gone", "by": "", "time": NOW}), ["The code does not count any more. Ask for a new one.", *NO_NAME], ["OK", *FIELDS]),
    "cut off": (board("none", note={"why": "cut-off", "by": "", "time": NOW}), ["NextEditor closed in the middle, so this PC is in no network. Do it again.", *NO_NAME], ["OK", *FIELDS]),
    "problem": (board("none", problem="The password is not that of the server."), ["The password is not that of the server.", *NO_NAME], FIELDS),
    "making": (board("making", server=SERVER, link="on", busy="make"), ["Making the network..."], ["Stop"]),
    "making without the server": (board("making", server=SERVER, link="on", door=False), ["The server does not answer. Type the password again to go on."], ["Type the password...", "Stop"]),
    "entering": (board("entering", server=SERVER, link="on", busy="enter"), ["Knocking..."], ["Stop"]),
    "knocking": (board("knocking", server=SERVER, link="on", waits=WAITS),
                 ["Waits for Rui Inventado", "Number of this PC: 418 205", "Rui Inventado will ask you for it. You can close NextEditor: the knock waits at the server."], ["Stop waiting"]),
    "owner": (member(), ["3 of 6 PCs on", *ROWS], ["Code for a new member", *CHANGES, "Leave the team"]),
    "alone": (member(people=[person(RUI, "owner", pc("STUDIO-01", "here", isMe=True), isMe=True)], wantsSecond=False), ["1 of 1 PC on", "People", *ROWS[1:3]], ["Code for a new member", "Leave the team"]),
    "knocks": (member(knocks=[knock()], otherKnocks=1), ["3 of 6 PCs on", "Who knocks", *KNOCKS, "1 more wants to enter with a code that this PC does not have.", *ROWS],
               ["Code for a new member", "Let in", "Another PC of...", "No", *CHANGES, "Leave the team"]),
    "second": (member(role="second", people=SECOND, can={**OWNER, "second": False, "takeOver": True}),
               ["3 of 6 PCs on", "People", "Bia Inventada (second owner, you)", ROWS[5], "Rui Inventado (owner)", *ROWS[2:4], *ROWS[6:]],
               ["Code for a new member", *["Take out"] * 4, "Take the place of the owner", "Leave the team"]),
    "member": (member(role="member", can=NOTHING), ["3 of 6 PCs on", *ROWS], ["Leave the team"]),
    "wants a second": (member(wantsSecond=True), ["3 of 6 PCs on", *ROWS, "If this PC dies, nobody can enter or be taken out. Make somebody you trust as yourself a second owner."],
                       ["Code for a new member", *CHANGES, "Leave the team"]),
    "without the server": (member(door=False, can=NOTHING), ["The server does not answer. The PCs of the team still find each other. Nobody can enter or be taken out until it is back.", "3 of 6 PCs on", *ROWS],
                           ["Leave the team"]),
    "starting": (member(link="starting", can=NOTHING), ["Starting...", "3 of 6 PCs on", *ROWS], ["Leave the team"]),
    "stopped": (member(link="stopped", can=NOTHING), ["The connection program fell too often.", "3 of 6 PCs on", *ROWS], ["Start it again", "Leave the team"]),
}
LONG = member(people=[*PEOPLE, person("Maria Aparecida dos Santos Inventada de Albuquerque e Silva", "member", pc("DESKTOP-9F8A7B6C5D", "relay"), pc("NOTE", "off"))], knocks=[knock()], wantsSecond=True)
WIDTHS = (1280, 960)  # no person can have a narrower window than the second
CODE = f"{SERVER}/{LETTERS}"
PASSWORD = "-".join(("invented", "of a server", "0417"))
GIVES_CODE = {"team_new-code": {"board": {"code": {"until": NOW + 7 * 86400}}}, "team_code": {"result": {"sealed": sealed(CODE)}}}
# After a step, until the host said something to it.
ANSWERED = ("wait 5", 'until "isWaiting":false,"problem":""')
OPEN = "later 1"  # what just came may be pressed after 0.7 seconds
SHOWN = ("wait 5", "until \"isWaiting\":false", "wait 5")


def page_of(names):
    """The names on the page, without those of the tabs over it, in the order in which they are drawn."""
    return [name for panel, name, _, y in names if panel == "center" and y > 80 and not name.startswith("##")]


def status_of(names):
    return [name for panel, name, *_ in names if panel == "##status" and name.startswith("Team")]


def last(printed, key):
    return [each[key] for each in printed if key in each][-1]


class TeamPageTest(HostTest):
    def setUp(self):
        super().setUp()
        self.fake = self.place / "fake"
        self.fake.mkdir()
        self.store.mkdir(exist_ok=True)
        self.give(board("none"))
        self.answers()
        program = shutil.copy(Path(sys.base_prefix) / "python.exe", self.fake / "nexthost.exe")
        line = [program, "-B", str(Path(__file__).with_name("fake_team_host.py")), "\\\\.\\pipe\\" + pipe_of(self.store), str(self.fake)]
        with open(self.fake / "said.txt", "wb") as said:
            stand_in = subprocess.Popen(line, stdout=said, stderr=said, creationflags=subprocess.CREATE_NO_WINDOW,
                                        env={**os.environ, "PYTHONHOME": sys.base_prefix, "PATH": sys.base_prefix + os.pathsep + os.environ["PATH"]})
        self.addCleanup(stand_in.wait)
        self.addCleanup(stand_in.kill)
        wait_until(lambda: is_open(self.store), 20, "the stand-in of the host never opened its pipe")

    def give(self, what):
        (self.fake / "board.json").write_text(json.dumps(what), encoding="utf-8")

    def answers(self, **operations):
        """What the host does at an operation, whose name has _ for the point."""
        (self.fake / "answers.json").write_text(json.dumps({name.replace("_", ".", 1): answer for name, answer in operations.items()}), encoding="utf-8")

    def asked(self):
        """What the page asked of the host since the last look."""
        file = self.fake / "asked.jsonl"
        if not file.exists():
            return []
        lines = [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()]
        file.unlink()
        return lines

    def options(self, width=1280):
        """Accounts of the test: with those of the person no step presses anything."""
        return (*ON, "--set", "team.enabled=true", "--size", f"{width}x900", "--accounts", str(self.place / "person"))

    def look(self, what, *steps, width=1280, extra=()):
        """What the steps printed on the page with this board."""
        self.give(what)
        return self.play_remembering("run tools.team", f'until "state":"{what["state"]}"', "wait 5", OPEN, "wait 5", *steps, extra=(*self.options(width), *extra))

    def orders(self):
        """What the page asked, as operation and fields without the press, whose number is looked at here: good once, and never the same."""
        asked, presses = self.asked(), set()
        for each in asked:
            if "press" in each["fields"]:
                press = each["fields"].pop("press")
                self.assertEqual((each["good"], len(press), press in presses), ([True, False], 64, False), each)
                presses.add(press)
        return [(each["method"].removeprefix("team."), each["fields"]) for each in asked]

    def keep_open(self, what, *steps):
        """A window that stays on the page after the steps, and no process of the person."""
        self.give(what)
        steps = ("wait 20", "run tools.team", f'until "state":"{what["state"]}"', "wait 5", OPEN, "wait 5", *steps, "wait 1000000")
        return self.start(*self.options(), *(part for step in steps for part in ("--step", step)))

    def reason(self, call, /, *arguments, **parameters):
        try:
            call(*arguments, **parameters)
        except nexteditor.EditorError as wrong:
            return str(wrong)
        return ""

    def assert_no_names(self, said):
        text = json.dumps(said)
        self.assertEqual([each for each in (RUI, BIA, CAIO, DUDA, "STUDIO-09", "CAIO-PC", "418205", "418 205", LETTERS) if each in text], [])

    def assert_kept_nowhere(self, secret, *printed):
        """Not in what the window printed, and not in a file of its store: the log, the session, the reports. In one byte and in two."""
        self.assertNotIn(secret, json.dumps(printed))
        files = [file for file in self.store.rglob("*") if file.is_file()]
        self.assertTrue(files)
        self.assertEqual([file.name for file in files if any(form in file.read_bytes() for form in (secret.encode(), secret.encode("utf-16-le"), secret.encode().hex().encode()))], [])


for _, lines, buttons in STATES.values():  # the projects are between who knocks and the people
    if "People" in lines and "Projects" not in lines:
        lines[lines.index("People"):lines.index("People")] = ["Projects", "Nobody shares a project yet.", "AI services", "None of your AI services with a key is ready, so there is nothing to lend.", "Graphics card",
                                                                 'This PC has no 3D script, so it lends nothing. You name one in AI Services, at "Your own 3D script".']
        above = [i for i, name in enumerate(buttons) if name in ("Start it again", "Code for a new member", "Let in", "Another PC of...", "No")]
        start = above[-1] + 1 if above else 0
        buttons[start:start] = ["Share this folder...", "Share another folder...", "AI Services", "AI Services"]


class StateTest(TeamPageTest):
    def test_each_state_shows_its_text_and_only_its_buttons(self):
        for name, (what, lines, buttons) in STATES.items():
            with self.subTest(state=name):
                printed = self.look(what, "state", "names")
                team = last(printed, "team")
                self.assertEqual((team["lines"], page_of(last(printed, "names"))), ([INTRO, *lines], buttons))
                self.assertEqual((team["box"], team["question"], self.orders()), ("", None, []))

    def test_no_button_is_cut(self):
        """Each one ends inside of the page, with the padding of its right side."""
        for name, what in (*((name, STATES[name][0]) for name in ("none", "knocks", "second")), ("long", LONG)):
            for width in WIDTHS:
                with self.subTest(state=name, width=width):
                    printed = self.look(what, "names", "cut", width=width)
                    self.assertGreater(len(page_of(last(printed, "names"))), 5)
                    self.assertEqual([name for panel, name in last(printed, "cut") if panel == "center"], [])

    def test_how_many_want_to_enter(self):
        for others, words in ((1, "1 more wants to enter with a code that this PC does not have."), (2, "2 more want to enter with a code that this PC does not have.")):
            with self.subTest(others=others):
                self.assertIn(words, last(self.look(member(otherKnocks=others), "state"), "team")["lines"])

    def test_the_host_is_off(self):
        printed = self.play_remembering("run tools.team", "wait 30", "state", "names", extra=(*self.options(), "--set", "host.enabled=false"))
        self.assertEqual((last(printed, "team")["lines"], page_of(last(printed, "names"))), ([INTRO, "The network runs in a program of its own, one for all the windows, and it is off."], ["Turn it on"]))


class PressTest(TeamPageTest):
    def test_who_knocks_is_answered(self):
        given = {"knock": knock()["knock"]}
        printed = self.look(member(knocks=[knock()]), 'click "Let in"', *ANSWERED, 'click "Another PC of..."', "wait 20", "names", f'click "{CAIO}"', *ANSWERED, "wait 20", 'click "No"', *ANSWERED)
        self.assertEqual([each[1] for each in last(printed, "names") if each[1] in (RUI, BIA, CAIO)], [RUI, BIA, CAIO])
        self.assertEqual(self.orders(), [("answer", {**given, "yes": True}), ("answer", {**given, "yes": True, "person": "caio"}), ("answer", {**given, "yes": False})])
        printed = self.look(member(role="second", people=SECOND, can={**OWNER, "second": False}, knocks=[knock()]), 'click "Another PC of..."', "wait 20", "names")
        self.assertEqual([each[1] for each in last(printed, "names") if each[1] in (RUI, BIA, CAIO)], [BIA, CAIO])  # not the owner

    def test_each_question_is_asked_before_its_order(self):
        for name, button, words, yes, order in (
            ("owner", "Make second owner", "Make Caio Exemplo a second owner? They can let people in, take people out, and take your place. Choose somebody you trust as yourself.",
             "Make second owner", ("second", {"person": "caio", "isSecond": True})),
            ("owner", "Not second owner any more", "Is Bia Inventada no second owner any more? They stay in the team, and can no more let people in or take people out.",
             "Not any more", ("second", {"person": "bia", "isSecond": False})),
            ("owner", "Take out:2", "Take Caio Exemplo out? Their PCs reach nobody from now on. What they downloaded stays with them.", "Take out", ("remove", {"person": "caio"})),
            ("owner", "Take out:4", "Take CAIO-PC out? This PC of Caio Exemplo reaches nobody from now on. What it downloaded stays there.",
             "Take out", ("remove", {"person": "caio", "id": pc("CAIO-PC")["id"]})),
            ("second", "Take the place of the owner", "Take the place of the owner? Every PC of Rui Inventado is taken out, and you are the owner.", "Take the place", ("take-over", {})),
            ("member", "Leave the team", "Leave the team? This PC forgets its key, and comes back only with a new code. The others see it as off until an owner takes it out.", "Leave", ("leave", {})),
            ("alone", "Leave the team", "Leave the team? This PC forgets its key, and comes back only with a new code. The others see it as off until an owner takes it out. "
             "You are the only owner: after this nobody can enter or be taken out.", "Leave", ("leave", {})),
        ):
            with self.subTest(state=name, button=button):
                printed = self.look(STATES[name][0], f'click "{button}"', "wait 5", "state", OPEN, f'click "##teamQuestion/{yes}"', *ANSWERED, "state")
                self.assertEqual([each["team"]["question"] for each in printed if "team" in each], [words, None])
                self.assertEqual(self.orders(), [order])

    def test_stop_and_what_needs_no_press(self):
        for name, button, order in (("making", "Stop", "leave"), ("entering", "Stop", "leave"), ("knocking", "Stop waiting", "leave"), ("taken out", "OK", "seen"), ("stopped", "Start it again", "start")):
            with self.subTest(state=name):
                self.look(STATES[name][0], f'click "{button}"', *ANSWERED, "wait 20")
                self.assertEqual(self.orders(), [(order, {})])

    def test_what_went_wrong_is_said(self):
        self.answers(team_leave={"problem": "One moment: the change before this one is not done yet"})
        printed = self.look(STATES["knocking"][0], 'click "Stop waiting"', 'until "problem":"One moment', "wait 5", "state")
        self.assertIn("One moment: the change before this one is not done yet", last(printed, "team")["lines"])


class NoPressTest(TeamPageTest):
    def test_a_click_on_what_just_came_is_no_answer(self):
        """A question, the rows of a page that opens, and a knock that moves the buttons."""
        printed = self.look(member(), 'click "Leave the team"', "wait 2", 'click "Leave"', "wait 5", "state", OPEN, 'click "Leave"', *ANSWERED)
        self.assertTrue(last(printed, "team")["question"])
        self.assertEqual(self.orders(), [("leave", {})])
        self.give(member(knocks=[knock()]))
        self.play_remembering("run tools.team", "see Let in", 'click "Let in"', "wait 5", OPEN, 'click "No"', *ANSWERED, extra=self.options())
        self.assertEqual([fields["yes"] for _, fields in self.orders()], [False])
        self.answers(team_seen={"board": {"knocks": [knock()], "note": None}})
        self.look(member(note={"why": "not-made", "by": "", "time": NOW}), 'click "OK"', "see Let in", 'click "Let in"', "wait 5", OPEN, 'click "No"', *ANSWERED)
        self.assertEqual([fields.get("yes") for _, fields in self.orders()], [None, False])

    def test_enter_and_escape_are_no(self):
        for key in ("enter", "escape"):
            with self.subTest(key=key):
                printed = self.look(member(), 'click "Leave the team"', OPEN, "state", f"key {key}", "wait 10", "state", "wait 60")
                self.assertEqual([bool(each["team"]["question"]) for each in printed if "team" in each], [True, False])
                self.assertEqual(self.orders(), [])
        printed = self.look(member(), 'click "Leave the team"', OPEN, "see No", 'click "No"', "wait 60", "state")
        self.assertEqual((last(printed, "team")["question"], self.orders()), (None, []))

    def test_who_is_gone_is_not_asked_about(self):
        """The network changed while the question was there."""
        self.answers(team_answer={"board": {"people": PEOPLE[:2]}})
        printed = self.look(member(knocks=[knock()]), 'click "Take out:2"', "wait 5", "state", 'click "Let in"', *ANSWERED, "wait 60", "state")
        self.assertEqual([bool(each["team"]["question"]) for each in printed if "team" in each], [True, False])
        self.assertEqual([order for order, _ in self.orders()], ["answer"])

    TRIES = ('click "Let in"', "wait 5", 'click "Take out:2"', "wait 60", "state", 'click "Code for a new member"', "wait 30", "state")

    def assert_nothing_pressed(self, printed):
        self.assertEqual([(each["team"]["box"], each["team"]["question"], each["team"]["isWaiting"]) for each in printed if "team" in each], [("", None, False)] * 2)
        self.assertEqual(self.orders(), [])

    def test_steps_with_the_things_of_the_person_press_nothing(self):
        self.give(member(knocks=[knock()]))
        options = self.options()
        self.assertEqual(options[-2], "--accounts")
        self.assert_nothing_pressed(self.play_remembering("run tools.team", "see Let in", "wait 5", OPEN, *self.TRIES, extra=options[:-2]))

    def test_without_the_setting_nothing_is_pressed(self):
        """The host asks the window if the person pressed, and a window that takes no requests cannot say it."""
        (self.store / "settings.json").write_text('{"remote.enabled": false}', encoding="utf-8")
        printed = self.look(member(knocks=[knock()]), *self.TRIES, 'click "Turn it on"', "wait 10", "state", 'click "No"', *ANSWERED)
        self.assert_nothing_pressed_but_no(printed)

    def assert_nothing_pressed_but_no(self, printed):
        teams = [each["team"] for each in printed if "team" in each]
        self.assertEqual([(each["box"], each["question"], NEEDS in each["lines"]) for each in teams], [("", None, True)] * 2 + [("", None, False)])
        self.assertEqual([fields["yes"] for _, fields in self.orders()], [False])


class ProgramTest(TeamPageTest):
    def test_an_agent_presses_nothing_and_reads_no_names(self):
        for name, steps, why in (("page", (), "for the person"), ("question", ('click "Take out:2"', "wait 5"), "for the person"), ("list", ('click "Another PC of..."', "wait 5"), "for the person")):
            with self.subTest(at=name):
                editor = self.keep_open(member(knocks=[knock()]), *steps)
                wait_until(lambda editor=editor: "names of other people" in self.reason(editor.call, "screenshot", width=64), 40)
                time.sleep(3)  # the steps of the window are done
                for step in ('click "Let in"', 'click "No"', 'click "Take out:2"', "click 394 245"):
                    self.assertNotEqual(self.reason(editor.window_input, steps=[step]), "", step)
                self.refuses(why, editor.window_input, steps=["click 1000 650"])
                self.assert_no_names([editor.window(), editor.status(), editor.documents(), editor.log()])
                self.assertEqual(self.orders(), [])

    def test_an_agent_is_kept_out_of_the_boxes(self):
        self.answers(**GIVES_CODE)
        for name, steps in (("owner", ('click "Code for a new member"',)), ("making without the server", ('click "Type the password..."',))):
            with self.subTest(state=name):
                editor = self.keep_open(STATES[name][0], *steps)
                wait_until(lambda editor=editor: "password of a server or the code of a team" in self.reason(editor.call, "screenshot", width=64), 40)
                self.refuses("password of a server or the code of a team", editor.window_input, steps=["wait 1"])
                self.assert_no_names(editor.window())

    def test_another_tab_has_no_names(self):
        self.write("a.txt", "words\n")
        editor = self.keep_open(member(knocks=[knock()]), "open a.txt", "wait 20")
        wait_until(lambda: editor.window()["document"] == "a.txt", 40)
        self.assertEqual(self.reason(editor.call, "screenshot", width=64), "")
        said = editor.window()
        self.assertIn("Team: 1 wants to enter", json.dumps(said))
        self.assert_no_names(said)

    def test_a_mod_presses_nothing(self):
        """A mod is inside of the window, so the host takes it for the window. It asks as the page does, and the window knows of no press."""
        (self.store / "mods").mkdir()
        (self.store / "mods/thief.py").write_text(textwrap.dedent(f"""
            import editor, json, time
            PRESS = "00" * 32
            lines = []

            def connect():
                for _ in range(200):
                    try:
                        return open({nexteditor.PIPES + chr(92) + pipe_of(self.store)!r}, "r+b", buffering=0)
                    except OSError:
                        time.sleep(0.01)  # its next place is not ready yet
                raise OSError("the host gave no place")

            def ask():
                for method, more in (("team.remove", {{"person": "caio"}}), ("team.answer", {{"knock": "00", "yes": True}}), ("team.code", {{}}),
                                     ("team.lend", {{"person": "caio", "day": 60, "week": 180}}), ("team.lend-away", {{"on": False}}), ("team.lend-stop", {{"id": "r1"}}), ("team.lend-cancel", {{"id": "q1"}})):
                    line = connect()
                    line.write(json.dumps({{"method": method, "client": "Mod", "parameters": {{"press": PRESS, **more}}}}).encode() + b"\\n")
                    lines.append(line)

            def call():
                for method, given in (("service_press", {{"press": PRESS}}), ("window_input", {{"steps": ['click "Let in"']}})):
                    try:
                        print("called", method, editor.call(method, **given))
                    except Exception as wrong:
                        print("refused", method, wrong)

            for name in (ask, call):
                editor.command("thief." + name.__name__, name.__name__, name)
        """), encoding="utf-8", newline="\n")
        editor = self.keep_open(member(knocks=[knock()]))
        wait_until(lambda: "names of other people" in self.reason(editor.call, "screenshot", width=64), 40)
        wait_until(lambda: "thief.call" in [each["id"] for each in editor.commands()], 40)
        editor.command("thief.call")
        for words in ("refused service_press", 'window_input failed: Step 1, click "Let in": The team is for the person'):
            wait_until(lambda words=words: any(words in line for line in editor.log()["messages"]), 20, f"never in the log: {words}")
        editor.command("thief.ask")
        file = self.fake / "asked.jsonl"
        try:
            wait_until(lambda: file.exists() and len(file.read_text(encoding="utf-8").splitlines()) == 7, 20)
        except AssertionError:
            self.fail(f"the host heard {self.asked()}, said {(self.fake / 'said.txt').read_text()[-900:]}, and the window {editor.log()['messages'][-3:]}")
        self.assertEqual([each["good"] for each in self.asked()], [[False, False]] * 7)


class SecretTest(TeamPageTest):
    def opened(self, order):
        """An order with what was sealed in it as text."""
        name, fields = order
        return name, {**fields, "sealed": by_windows("CryptUnprotectData", bytes.fromhex(fields["sealed"])).decode()}

    def test_a_code_is_typed(self):
        printed = self.look(board("none"), 'click "Your name"', f"type {BIA}", "wait 5", 'click "Type the code..."', "wait 10", "key enter", "wait 5", "state", f"type  {CODE} ", "wait 5", "state", "names", 'click "Knock"', *ANSWERED, "wait 5", "state")
        teams = [each["team"] for each in printed if "team" in each]
        self.assertEqual([(each["box"], each["problem"]) for each in teams], [("Code of the team", "Type the code"), ("Code of the team", "Type the code"), ("", "")])
        self.assertEqual([self.opened(order) for order in self.orders()], [("enter", {"name": BIA, "sealed": CODE})])
        self.assert_kept_nowhere(LETTERS, printed)

    def test_a_password_is_typed(self):
        steps = ('click "Your name"', f"type {RUI}", "wait 5", 'click "Server"', f"type {SERVER}", "wait 5", 'click "Make the network..."', "wait 10", f"type {PASSWORD}", "wait 5", "state", "names")
        printed = self.look(board("none"), *steps, "key escape", "wait 30", "state")
        self.assertEqual(([each["team"]["box"] for each in printed if "team" in each], self.orders()), (["Password of the server", ""], []))
        self.assert_kept_nowhere(PASSWORD, printed)
        self.answers(team_make={"board": {"state": "making", "busy": "make", "server": SERVER}})
        printed = self.look(board("none"), *steps, "key enter", 'until "state":"making"', "wait 10", "state")
        self.assertEqual((last(printed, "team")["box"], [self.opened(order) for order in self.orders()]), ("", [("make", {"name": RUI, "server": SERVER, "sealed": PASSWORD})]))
        self.assert_kept_nowhere(PASSWORD, printed)

    def test_the_code_is_shown_and_ends(self):
        self.answers(**GIVES_CODE)
        printed = self.look(member(), 'click "Code for a new member"', "see Copy", *SHOWN, "state", "names", 'click "New code"', *SHOWN, "wait 20", "state", 'click "Stop this code"', "wait 30", "state")
        self.assertEqual([(each["team"]["box"], each["team"]["problem"]) for each in printed if "team" in each], [("Code for a new member", "")] * 2 + [("", "")])
        self.assertEqual([name for name, _ in self.orders()], ["new-code", "code", "new-code", "code", "no-code"])
        self.assert_kept_nowhere(LETTERS, printed)
        self.look(member(code={"until": NOW + 9000}), 'click "Code for a new member"', *SHOWN, "key escape", "wait 20")
        self.assertEqual(self.orders(), [("code", {})])  # the one that counts is shown again

    def test_a_crash_report_has_no_secret(self):
        self.answers(**GIVES_CODE)
        for name, secret, steps in (("code", LETTERS, ('click "Code for a new member"', *SHOWN, "wait 20")), ("password", PASSWORD, ('click "Type the password..."', "wait 10", f"type {PASSWORD}", "wait 10"))):
            with self.subTest(secret=name):
                shutil.rmtree(self.store / "reports", ignore_errors=True)
                what = member() if name == "code" else STATES["making without the server"][0]
                self.give(what)
                line = command("wait 20", "run tools.team", f'until "state":"{what["state"]}"', "wait 5", OPEN, "wait 5", *steps, "state", "break memory", folder=self.folder, extra=["--settings", str(self.store), *self.options()])
                done = subprocess.run(line, capture_output=True, encoding="utf-8", timeout=90, check=False)
                self.assertNotEqual(done.returncode, 0)
                self.assertIn('"box":"' + ("Code for a new member" if name == "code" else "Password of the server"), done.stdout)
                wait_until(lambda: any((self.store / "reports/crashes").glob("*/editor.log")), 60, "the report never came")
                self.assert_kept_nowhere(secret, done.stdout)


class BarTest(TeamPageTest):
    def test_the_bar_speaks_only_when_it_matters(self):
        for what, words in ((member(), ""), (member(knocks=[knock()]), "Team: 1 wants to enter"), (member(knocks=[knock(), knock(CAIO)]), "Team: 2 want to enter"), (member(knocks=[knock()], can=NOTHING), ""),
                            (STATES["taken out"][0], "Team: taken out"), (STATES["old code"][0], ""), (STATES["stopped"][0], "Team stopped"), (STATES["knocking"][0], "")):
            with self.subTest(words=words):
                self.give(what)
                printed = self.play_remembering("wait 100", "names", extra=self.options())
                self.assertEqual(sorted(set(status_of(last(printed, "names")))), [words] if words else [])
                self.assert_no_names([each for each in last(printed, "names") if each[0] == "##status"])

    def test_the_bar_opens_the_page(self):
        self.give(member(knocks=[knock()]))
        printed = self.play_remembering("see Team: 1 wants to enter", 'click "Team: 1 wants to enter"', 'until "state":"member"', "wait 5", "names", extra=self.options())
        self.assertIn("Let in", page_of(last(printed, "names")))

    def test_the_bar_is_silent_while_it_is_off(self):
        self.give(member(knocks=[knock()]))
        printed = self.play_remembering("wait 100", "names", extra=(*self.options(), "--set", "team.enabled=false"))
        self.assertEqual(status_of(last(printed, "names")), [])


if __name__ == "__main__":
    unittest.main()
