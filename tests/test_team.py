"""The network of a team in the host, with tests/fake_nextlink.py for the program that connects. Nothing here leaves this process's
computer, and no Rust is needed. See docs/specs/team-network.md."""
from contextlib import suppress
import json
import os
import time
import unittest
import winreg

from editor import nexteditor, wait_until
from host import is_open
from team import (
    HERS,
    HIS,
    KNOCK,
    LETTERS,
    NETWORK,
    PASSWORD,
    SERVER,
    TeamTest,
    sealed,
    unsealed,
)

ROLES = ("bar", "assistant", None)  # None is an agent
CODE = f"{SERVER}/{LETTERS}"
# What the person has to press for, with all that it needs beside the press.
PRESSED = {
    "team.make": {"name": "Rui", "server": SERVER, "sealed": "00"},
    "team.enter": {"name": "Bia", "sealed": "00"},
    "team.leave": {},
    "team.new-code": {},
    "team.code": {},
    "team.no-code": {},
    "team.answer": {"knock": KNOCK, "yes": True},
    "team.remove": {"person": "bia"},
    "team.second": {"person": "bia", "isSecond": True},
    "team.take-over": {},
}
OPERATIONS = {"team.board": {}, "team.seen": {}, "team.start": {}, **PRESSED}
FELL = "The connection program fell"
WEEK = 7 * 24 * 60 * 60


class TwoTest(TeamTest):
    """Two people in a network: this computer, and one that the stand-in says it is connected with."""

    def of_two(self, name="one"):
        """The computer of Rui, in a network with the one of Bia."""
        pc = self.pc(name)
        self.make(pc)
        pc.tell(change={"change": "add", "key": HERS, "person": "bia", "name": "Bia", "pc": "STUDIO-02"})
        self.board(pc, lambda board: len(board["people"]) == 2)
        return pc

    def let_in(self, pc):
        """The network of Rui, who lets this computer in as one of Bia."""
        pc.tell(change={"change": "make", "key": HIS, "person": "rui", "name": "Rui", "pc": "STUDIO-01"})
        pc.tell(change={"change": "add", "key": "me", "person": "bia", "name": "Bia", "pc": "STUDIO-02"})

    def as_second(self, name="one"):
        """The computer of Bia, the second owner in the network of Rui."""
        pc = self.pc(name)
        self.enter(pc)
        self.let_in(pc)
        pc.tell(change={"change": "second", "person": "bia"})
        self.board(pc, lambda board: board["role"] == "second")
        pc.says("is-on", id=HIS, way="direct", address=None)
        return pc

    def said(self, pc, word, count=1, to=HERS):
        """What was said to the other computer."""
        def found():
            return [each["line"] for each in pc.got("send") if each["to"] == to and each["line"]["say"] == word]

        wait_until(lambda: len(found()) >= count, 10, f"{word} was not said {count} times")
        return found()

    def settled(self, pc):
        """Everything that was told before this came to the host. The stand-in does one after the other, and so does the host."""
        door = not pc.board()["door"]
        for on in (door, not door):
            pc.says("door", on=on)
            self.board(pc, lambda board, on=on: board["door"] is on)

    def knock(self, pc, /, *others, **fields):
        pc.says("knocks", knocks=[{"knock": KNOCK, "id": "12" * 32, "name": "Ivo", "pc": "STUDIO-03", "number": "418205", "time": 1798700000, **fields}, *others], others=len(others))


class Idle(TeamTest):
    def test_nothing_runs_without_a_network(self):
        pc = self.pc()
        board = pc.board()
        self.assertEqual((board["state"], board["link"], board["door"], board["people"], board["note"]), ("none", "none", None, [], None))
        time.sleep(1.5)  # more than one turn of the host
        self.assertEqual(pc.got(), [])
        self.assertFalse(pc.folder().exists())
        self.assertEqual(pc.page.call("status")["team"], {"state": "none", "link": "none", "process": 0, "on": 0})

    def test_off_until_the_person_turns_it_on(self):
        pc = self.pc(on=False)
        self.assertEqual(pc.board()["state"], "off")
        self.refused("turned off in the settings", self.make, pc)
        self.assertEqual(pc.got(), [])

    def test_only_a_window_asks(self):
        pc = self.pc()
        for role in ROLES:
            line = pc.line(role)
            for operation, fields in OPERATIONS.items():
                with self.subTest(role=role, operation=operation):
                    self.refused("may not ask for", line.call, operation, **fields)

    def test_the_board_waits_for_something_new(self):
        pc = self.pc()
        version = pc.board()["version"]
        began = time.monotonic()
        self.assertEqual(pc.page.call("team.board", after=version, seconds=1.5)["version"], version)
        self.assertGreater(time.monotonic() - began, 1.3)


class Guards(TwoTest):
    def test_nothing_changes_without_a_press(self):
        pc = self.pc()
        used = pc.press()
        # Each has to be able to do what it is asked: an owner with a code and a knock, a second owner, and one without a network.
        pc.page.call("team.make", press=used, name="Rui", server=SERVER, sealed=sealed(PASSWORD))
        pc.tell(change={"change": "add", "key": HERS, "person": "bia", "name": "Bia", "pc": "STUDIO-02"})
        self.press(pc, "team.new-code")
        self.knock(pc)
        self.board(pc, lambda board: board["knocks"] and len(board["people"]) == 2)
        second, other = self.as_second("second"), self.pc("other")
        tried = ((pc, ("team.leave", "team.new-code", "team.code", "team.no-code", "team.answer", "team.remove", "team.second")), (second, ("team.take-over",)), (other, ("team.make", "team.enter")))
        for where, operations in tried:
            self.settled(where) if where is not other else None
            before, orders = where.board(), (where.room / "got.jsonl").read_bytes() if where is not other else b""
            for operation in operations:
                for press in ("", "made-up", used):
                    with self.subTest(operation=operation, press=press):
                        self.refused("Only the person", where.page.call, operation, **PRESSED[operation], press=press)
                with self.subTest(operation=operation, press=None):
                    self.refused("press", where.page.call, operation, **PRESSED[operation])
            self.assertEqual(where.board(), before)
            self.assertEqual((where.room / "got.jsonl").read_bytes() if where is not other else b"", orders)
        self.assertEqual(other.got(), [])
        self.assertFalse(other.folder().exists())
        self.assertEqual(set(PRESSED), {operation for _, operations in tried for operation in operations})

    def test_no_secret_gets_out(self):
        pc, name = self.pc(), "Rumpelstilz"
        boards = [pc.board()]
        self.make(pc, name=name)
        boards.append(pc.board())
        self.press(pc, "team.new-code")
        answer = self.press(pc, "team.code")
        self.assertEqual(unsealed(answer["sealed"]), CODE)
        boards.extend((answer, pc.board(), pc.page.call("status"), pc.page.call("events", after=0)))
        made = (pc.network() / "key.dat").read_bytes()
        self.knock(pc, name=name, pc=name)
        self.board(pc, lambda board: board["knocks"])
        pc.tell(answers={"answer": [{"is": "failed", "what": "answer", "why": LETTERS}], "stop-code": [{"is": "failed", "what": "stop-code", "why": f"{name}-{LETTERS}"}]})
        for operation, fields in (("team.answer", {"knock": KNOCK, "yes": True}), ("team.no-code", {})):
            with self.assertRaises(nexteditor.EditorError) as raised:
                wait_until(lambda operation=operation, fields=fields: self.press(pc, operation, **fields) and None, 5)
            self.assertNotIn(LETTERS, str(raised.exception))
            self.assertNotIn(name, str(raised.exception))
        boards.append(pc.board()["problem"])
        self.press(pc, "team.leave")
        self.enter(pc, name=name)
        boards.append(pc.board())
        status = pc.page.call("status")
        keys = [order["key"] for order in pc.got("open")]
        self.assertEqual(len(set(keys)), 2)  # each network has a key of its own
        pc.tell(say={"is": "failed", "what": "make", "why": "Rumpelstilz at relay.example.com"})
        pc.tell(say={"is": "members", "persons": [{"name": name}]})
        wait_until(lambda: "should be" in pc.logged(), 10, "the line was not refused")
        files = {file: file.read_bytes() for file in pc.store.rglob("*") if file.is_file() and file.suffix != ".lock"}
        self.assertTrue(any(file.name == "key.dat" for file in files))
        files["the key.dat of before"] = made
        for secret in (PASSWORD, LETTERS, *keys):
            for file, text in files.items():
                self.assertNotIn(secret.encode(), text, file)
            self.assertNotIn(secret, json.dumps([boards, status, [start["line"] for start in pc.got()]]))
        self.assertNotIn(name, json.dumps([status, pc.page.call("events", after=0)]))
        self.assertNotIn(name, pc.logged())
        self.assertNotIn(name.encode(), b"".join(text for file, text in files.items() if file == "the key.dat of before" or "team" not in file.parts))

    def test_the_key_is_sealed(self):
        pc = self.pc()
        pc.folder().parent.mkdir(parents=True, exist_ok=True)
        pc.folder().write_text("in the way", encoding="utf-8")
        with self.assertRaises(nexteditor.EditorError):
            self.make(pc)
        self.assertEqual(pc.got(), [])  # without a key on the disk nothing is started
        pc.folder().unlink()
        pc.tell(answers={"make": []})
        (pc.room / "answers.json").write_text('{"make": []}', encoding="utf-8")
        answer = pc.later("team.make", name="Rui", server=SERVER, sealed=sealed(PASSWORD))
        self.orders(pc, "make")
        key = pc.got("open")[0]["key"]
        self.assertRegex(key, "^[0-9a-f]{64}$")
        kept = (pc.folder() / "new/key.dat").read_bytes()
        self.assertNotIn(key.encode(), kept)
        self.assertNotIn(bytes.fromhex(key), kept)
        pc.tell(answers={"make": None}, fall=True)
        self.assertRaises(nexteditor.EditorError, answer.result, 20)


class Making(TeamTest):
    def test_a_network_is_made(self):
        pc = self.pc()
        self.assertEqual(self.make(pc, name="  Rui "), {})
        board = pc.board()
        self.assertEqual((board["state"], board["role"], board["server"], board["link"], board["door"], board["busy"], board["problem"]), ("member", "owner", SERVER, "on", True, "", ""))
        self.assertEqual(board["can"], {"code": True, "answer": True, "remove": True, "second": True, "takeOver": False})
        [me] = board["people"]
        self.assertEqual((me["name"], me["role"], me["isMe"], [(each["pc"], each["way"], each["isMe"]) for each in me["pcs"]]), ("Rui", "owner", True, [(board["pc"], "here", True)]))
        self.assertFalse(board["wantsSecond"])
        [opened], [made] = pc.got("open"), pc.got("make")
        self.assertEqual({key: value for key, value in opened.items() if key != "key"}, {"do": "open", "door": f"https://{SERVER}:8443", "relay": f"https://{SERVER}", "listen": ["127.0.0.1"], "port": 0})
        self.assertEqual((made["name"], made["pc"], made["password"]), ("Rui", board["pc"], PASSWORD))
        self.assertRegex(made["person"], "^[a-z0-9]{12}$")
        self.assertEqual(pc.network().name, NETWORK)
        self.assertEqual([each.name for each in pc.folder().iterdir()], [NETWORK])
        self.assertEqual(len((pc.network() / "chain.lines").read_text(encoding="utf-8").splitlines()), 1)
        status = pc.page.call("status")["team"]
        self.assertEqual((status["state"], status["link"], status["on"]), ("member", "on", 0))
        self.assertGreater(status["process"], 0)
        self.refused("in a network already", self.make, pc)
        self.refused("in a network already", self.enter, pc)

    def test_a_wrong_password(self):
        pc = self.pc()
        self.refused("The password of the server is not right", self.make, pc, password="wrong password")
        board = pc.board()
        self.assertEqual((board["state"], board["link"], board["note"]["why"], board["server"]), ("none", "none", "not-made", ""))
        self.assertIn("password", board["problem"])
        self.assertEqual([each.name for each in pc.folder().iterdir()], ["note.json"])
        pc.page.call("team.seen")
        board = pc.board()
        self.assertEqual((board["note"], board["problem"]), (None, ""))
        self.assertEqual(list(pc.folder().iterdir()), [])
        self.make(pc)
        self.assertEqual(pc.board()["state"], "member")

    def test_a_server_that_does_not_answer(self):
        pc = self.pc()
        (pc.room / "answers.json").write_text(json.dumps({"make": [{"is": "failed", "what": "make", "why": "door-is-off"}]}), encoding="utf-8")
        self.refused("The server does not answer", self.make, pc)
        board = pc.board()
        self.assertEqual((board["state"], board["door"], board["busy"], board["note"]), ("making", False, "", None))
        self.refused("Stop that first", self.make, pc, server="other.example.com")
        pc.tell(answers={"make": None})
        time.sleep(0.1)
        self.make(pc)
        self.assertEqual(pc.board()["state"], "member")
        first, second = pc.got("make")
        self.assertEqual(first, second)  # the same person, so it is the same network
        self.assertEqual(pc.starts(), 1)

    def test_it_is_stopped_in_the_middle(self):
        pc = self.pc()
        (pc.room / "answers.json").write_text('{"make": []}', encoding="utf-8")
        answer = pc.later("team.make", name="Rui", server=SERVER, sealed=sealed(PASSWORD))
        self.board(pc, lambda board: board["busy"] == "make")
        self.refused("One moment", self.make, pc)
        self.press(pc, "team.leave")
        self.refused("It was stopped", answer.result, 20)
        board = pc.board()
        self.assertEqual((board["state"], board["busy"], board["note"], board["problem"]), ("none", "", None, ""))
        self.assertEqual(list(pc.folder().iterdir()), [])
        self.refused("in no network", self.press, pc, "team.leave")

    def test_what_the_person_typed(self):
        pc = self.pc()
        for server in ("", "relay", "relay.example.com:8443", "http://relay.example.com", "a..b", "-a.com", "a.b/c", "127.0.0.1:0", "a." * 130 + "com"):
            with self.subTest(server=server):
                self.refused("not the address of a server", self.make, pc, server=server)
        for name, sentence in (("  ", "Type your name"), ("x" * 61, "at most 60"), ("é" * 60 + "123456789", "at most 60"), ("a\nb", "at most 60"), ("a\u202eb", "at most 60")):
            with self.subTest(name=name):
                self.refused(sentence, self.make, pc, name=name)
        for code in ("", LETTERS, f"{SERVER}/", f"{SERVER}/K7QM 4TZP", f"{SERVER}/é", f"/{LETTERS}"):
            with self.subTest(code=code):
                self.assertRaises(nexteditor.EditorError, self.enter, pc, code=code)
        self.refused("Type the password", self.make, pc, password="")
        self.refused("not sealed by a window", self.press, pc, "team.make", name="Rui", server=SERVER, sealed="00ff")
        self.assertEqual(pc.got(), [])
        self.assertFalse(pc.folder().exists())


class Entering(TwoTest):
    def test_a_knock_and_a_yes(self):
        pc = self.pc()
        self.assertEqual(self.enter(pc, code=f" https://{CODE}\n"), {})
        board = pc.board()
        self.assertEqual((board["state"], board["server"], board["busy"], board["waits"]["number"], board["waits"]["inviter"]), ("knocking", SERVER, "", "418205", "Rui"))
        self.assertAlmostEqual(board["waits"]["since"], time.time(), delta=20)
        [opened], [entered] = pc.got("open"), pc.got("enter")
        self.assertEqual(set(opened), {"do", "key", "door", "listen", "port"})
        self.assertEqual(entered, {"do": "enter", "name": "Bia", "pc": board["pc"], "letters": LETTERS})
        # The knock is at the server, so it goes on after the host was away.
        pc.end()
        pc.start()
        self.board(pc, lambda board: board["link"] == "on")
        self.assertEqual(pc.board()["waits"], board["waits"])
        again, [waited] = self.orders(pc, "open", 2)[1], self.orders(pc, "wait")
        self.assertEqual((again["key"], again["network"], again["relay"], waited["knock"]), (opened["key"], NETWORK, "https://relay.example.com", "0c" * 16))
        self.let_in(pc)
        board = self.board(pc, lambda board: board["state"] == "member")
        self.assertEqual((board["role"], board["waits"], board["note"], set(board["can"].values())), ("member", None, None, {False}))
        self.assertEqual([(each["name"], each["isMe"]) for each in board["people"]], [("Bia", True), ("Rui", False)])
        self.assertEqual(pc.network().name, NETWORK)
        self.assertEqual(len((pc.network() / "chain.lines").read_text(encoding="utf-8").splitlines()), 2)

    def test_not_let_in(self):
        pc = self.pc()
        for why in ("no", "gone"):
            with self.subTest(why=why):
                self.enter(pc)
                pc.says("not-let-in", knock="0c" * 16, why=why)
                board = self.board(pc, lambda board: board["state"] == "none")
                self.assertEqual((board["note"]["why"], board["note"]["by"], board["waits"], board["link"]), (why, "Rui", None, "none"))
                self.assertEqual([each.name for each in pc.folder().iterdir()], ["note.json"])
        pc.end()
        pc.start()
        self.assertEqual(pc.board()["note"], board["note"])  # also who was away reads it
        self.assertEqual(pc.starts(), 2)

    def test_a_code_that_does_not_count(self):
        pc = self.pc()
        for why, note, sentence in (("no-such-code", "gone", "Ask for a new one"), ("door-is-off", None, "The server does not answer"), ("so-new-a-word", None, "It was not done: so-new-a-word"), ("Words\nof a server", None, "It was not done")):
            with self.subTest(why=why):
                (pc.room / "answers.json").write_text(json.dumps({"enter": [{"is": "failed", "what": "enter", "why": why}]}), encoding="utf-8")
                self.refused(sentence, self.enter, pc)
                board = pc.board()
                self.assertEqual((board["state"], board["note"] and board["note"]["why"]), ("none", note))
                self.assertIn(sentence, board["problem"])
                self.assertNotIn("server\nof", board["problem"])

    def test_it_waits_no_more(self):
        pc = self.pc()
        self.enter(pc)
        self.press(pc, "team.leave")
        self.assertEqual((pc.board()["state"], pc.board()["note"]), ("none", None))
        self.assertEqual(list(pc.folder().iterdir()), [])


class Falls(TeamTest):
    def test_the_link_falls(self):
        pc = self.pc()
        self.make(pc)
        pc.says("is-open", id="aa" * 32, port=41234)
        pc.tell(fall=True)
        self.board(pc, lambda board: board["link"] == "starting" and board["door"] is None)
        self.board(pc, lambda board: board["link"] == "on" and board["door"])
        first, second = pc.got("open")
        self.assertEqual((second["key"], second["port"], second["network"], second["relay"], second["door"]), (first["key"], 41234, NETWORK, first["relay"], first["door"]))
        self.assertEqual([each["change"] for each in self.orders(pc, "members")[-1]["changes"]], ["make"])
        # Four more, each at its start.
        (pc.room / "falls").touch()
        pc.tell(fall=True)
        board = self.board(pc, lambda board: board["link"] == "stopped")
        self.assertEqual((board["state"], pc.starts()), ("member", 5))
        self.assertIn("five times", board["problem"])
        time.sleep(1.5)
        self.assertEqual(pc.starts(), 5)
        (pc.room / "falls").unlink()
        pc.page.call("team.start")
        self.board(pc, lambda board: board["link"] == "on" and not board["problem"])
        pc.page.call("team.start")  # nothing to do
        self.assertEqual(pc.starts(), 6)
        self.assertIn("The connection program ended", pc.logged())

    def test_an_order_when_the_link_falls(self):
        for what, silent in (("team.make", "make"), ("team.enter", "enter")):
            with self.subTest(what=what):
                pc = self.pc(silent)
                (pc.room / "answers.json").write_text(json.dumps({silent: []}), encoding="utf-8")
                answer = pc.later(what, name="Rui", **({"server": SERVER, "sealed": sealed(PASSWORD)} if silent == "make" else {"sealed": sealed(CODE)}))
                self.orders(pc, silent)
                pc.tell(fall=True)
                self.refused(FELL, answer.result, 20)
                board = pc.board()
                self.assertEqual((board["state"], board["busy"], board["note"] and board["note"]["why"]), ("none", "", "not-made" if silent == "make" else None))
                self.assertIn(FELL, board["problem"])
                self.assertFalse((pc.folder() / "new").exists())
                self.assertEqual(pc.starts(), 1)

    def test_making_cut_off(self):
        pc = self.pc()
        (pc.room / "answers.json").write_text('{"make": []}', encoding="utf-8")
        answer = pc.later("team.make", name="Rui", server=SERVER, sealed=sealed(PASSWORD))
        self.orders(pc, "make")
        self.assertTrue((pc.folder() / "new/key.dat").exists())
        pc.end()
        self.assertTrue(answer.exception(20))
        pc.start()
        board = pc.board()
        self.assertEqual((board["state"], board["note"]["why"], board["link"]), ("none", "cut-off", "none"))
        self.assertEqual([each.name for each in pc.folder().iterdir()], ["note.json"])
        self.assertEqual(pc.starts(), 1)

    def test_a_member_after_a_restart(self):
        pc = self.pc()
        self.make(pc)
        key = pc.got("open")[0]["key"]
        pc.end()
        (pc.network() / "chain.lines").write_text("{broken", encoding="utf-8")
        pc.start()
        board = self.board(pc, lambda board: board["link"] == "on" and board["people"])
        self.assertEqual((board["state"], board["role"], board["server"]), ("member", "owner", SERVER))
        self.assertEqual((pc.got("open")[-1]["key"], pc.got("open")[-1]["port"]), (key, 41000))
        self.assertEqual(pc.got("members"), [{"do": "members", "changes": []}])  # so that the door gives all of it again

    def test_a_list_that_is_refused(self):
        pc = self.pc()
        self.make(pc)
        pc.end()
        (pc.room / "answers.json").write_text('{"members": [{"is": "failed", "what": "members", "why": "bad-sign"}]}', encoding="utf-8")
        pc.start()
        given = self.orders(pc, "members", 2)
        time.sleep(0.5)
        self.assertEqual([len(each["changes"]) for each in given], [1, 0])
        self.assertEqual(len(pc.got("members")), 2)

    def test_a_key_that_does_not_open(self):
        pc = self.pc()
        self.make(pc)
        pc.end()
        key = pc.network() / "key.dat"
        good = key.read_bytes()
        key.write_bytes(b"of another user of Windows")
        pc.start()
        board = pc.board()
        self.assertEqual((board["state"], board["link"]), ("none", "none"))
        self.assertIn("cannot be opened by your user", board["problem"])
        self.assertTrue(key.exists())
        self.assertEqual(pc.starts(), 1)
        key.write_bytes(good)  # it was another program that held it
        self.board(pc, lambda board: board["state"] == "member")
        pc.end()
        key.write_bytes(b"of another user of Windows")
        pc.start()
        self.press(pc, "team.leave")
        self.assertEqual((pc.board()["problem"], list(pc.folder().iterdir())), ("", []))

    def test_a_program_that_is_not_there(self):
        pc = self.pc()
        pc.end()
        pc.link = pc.room / "nothing.exe"
        pc.start()
        self.refused("no program for the network", self.make, pc)
        board = pc.board()
        self.assertEqual((board["state"], board["link"]), ("none", "none"))
        self.assertEqual(list(pc.folder().iterdir()), [])


class Between(TwoTest):
    def way(self, pc, way, seconds=10):
        """What the page shows of the computer of Bia, when it is connected in this way."""
        def of(board):
            return next(each for person in board["people"] for each in person["pcs"] if each["id"] == HERS)

        return of(self.board(pc, lambda board: of(board)["way"] == way, seconds))

    def test_how_the_others_are(self):
        pc = self.of_two()
        self.assertTrue(pc.board()["wantsSecond"])
        self.assertEqual(self.way(pc, "calling"), {"id": HERS, "pc": "STUDIO-02", "isMe": False, "way": "calling", "since": 0, "why": ""})
        pc.says("failed", what="call", id=HERS, why="other-version", again=5)
        self.assertEqual((self.way(pc, "off")["since"], self.way(pc, "off")["why"]), (0, "other-version"))
        pc.says("is-on", id=HERS, way="relay", address=None)
        self.assertEqual(self.way(pc, "relay")["why"], "")
        self.assertEqual(pc.page.call("status")["team"]["on"], 1)
        pc.says("way", id=HERS, way="direct", address="10.0.0.7:41000")
        self.way(pc, "direct")
        pc.says("is-off", id=HERS, why="called-twice")
        self.assertEqual(self.way(pc, "calling")["since"], 0)
        pc.says("is-on", id=HERS, way="direct", address="10.0.0.7:41000")
        self.way(pc, "direct")
        pc.says("failed", what="call", id=HERS, why="no-answer", again=5)  # a call too many, while it is connected
        pc.says("is-off", id=HERS, why="no-answer")
        self.assertAlmostEqual(self.way(pc, "off")["since"], time.time(), delta=20)
        pc.says("is-on", id=HIS, way="direct", address=None)  # of nobody in the list
        pc.says("is-on", id=HERS, way="direct", address="10.0.0.7:41000")
        self.way(pc, "direct")
        self.assertEqual(pc.page.call("status")["team"]["on"], 1)
        # The first address of a computer is on the disk at once, and not a minute later.
        wait_until(lambda: "10.0.0.7:41000" in (pc.network() / "link.json").read_text(encoding="utf-8"), 5, "the address was not written")
        pc.tell(fall=True)
        self.assertGreater(self.way(pc, "off")["since"], 0)
        self.assertEqual(self.orders(pc, "open", 2)[1]["addresses"], {HERS: ["10.0.0.7:41000"]})
        self.assertEqual(json.loads((pc.network() / "link.json").read_text(encoding="utf-8"))["stage"], "member")

    def test_the_list_goes_around(self):
        pc = self.of_two()
        pc.says("is-on", id=HERS, way="direct", address=None)
        [hello] = self.said(pc, "hello")
        self.assertEqual((hello["number"], bool(hello["build"])), (2, True))
        pc.says("came", id=HERS, line={"say": "hello", "build": "x", "number": 1})
        [given] = self.said(pc, "changes")
        self.assertEqual([(each["number"], each["change"]) for each in given["changes"]], [(2, "add")])
        pc.tell(change={"change": "second", "person": "bia"})
        self.assertEqual([each["number"] for each in self.said(pc, "changes", 2)[1]["changes"]], [3])
        self.assertEqual(self.board(pc, lambda board: not board["wantsSecond"])["people"][1]["role"], "second")
        # What she knows first goes to the program, which looks at the signature, and does not come back to her.
        news = [{"number": 4, "change": "not-second", "person": "bia", "by": HERS, "time": 1, "sign": "x"}]
        pc.says("came", id=HERS, line={"say": "changes", "changes": news})
        self.assertEqual(self.orders(pc, "members")[-1]["changes"], news)
        pc.tell(change={"change": "not-second", "person": "bia"})
        self.board(pc, lambda board: board["wantsSecond"])
        # Each connection has one hello, so nobody can ask for the list again and again.
        pc.says("came", id=HERS, line={"say": "hello", "build": "x", "number": 0})
        pc.says("is-on", id=HERS, way="direct", address=None)
        self.said(pc, "hello", 2)
        self.assertEqual(len(self.said(pc, "changes")), 2)

    def test_a_bad_line_of_another_pc(self):
        pc = self.of_two()
        pc.says("is-on", id=HERS, way="direct", address=None)
        self.way(pc, "direct")
        before, orders = pc.board(), len(pc.got("members"))
        bad = [None, 7, "hello", [], {}, {"say": None}, {"say": ["hello"]}, {"say": "something new"}, {"say": "hello"}, {"say": "hello", "number": "3"}, {"say": "hello", "number": -1}, {"say": "hello", "number": 1.5},
            {"say": "changes"}, {"say": "changes", "changes": {}}, {"say": "changes", "changes": []}, {"say": "changes", "changes": [1]}, {"say": "changes", "changes": [{}]}, {"say": "changes", "changes": [{"number": "1"}]},
            {"say": "changes", "changes": [{"number": each} for each in range(2000)]}, {"say": "code", "letters": 5}, {"say": "code", "letters": LETTERS}]
        for line in bad:
            pc.says("came", id=HERS, line=line)
        pc.says("came", id=HIS, line={"say": "hello", "number": 0})
        pc.says("way", id=HERS, way="relay", address=None)  # after all of them
        self.way(pc, "relay")
        self.assertEqual({**pc.board(), "people": 0, "version": 0}, {**before, "people": 0, "version": 0})
        self.assertEqual(len(pc.got("members")), orders)
        self.assertEqual(self.said(pc, "hello")[1:], [])
        pc.says("came", id=HERS, line={"say": "hello", "number": 1})
        self.said(pc, "changes")  # none of them was taken for a hello

    def test_a_long_list_goes_in_parts(self):
        pc = self.of_two()
        pc.says("members", network=NETWORK, number=1200, me=pc.board()["people"][0]["person"], persons=json.loads((pc.room / "list.json").read_text(encoding="utf-8"))["persons"], changes=[{"number": each, "change": "rename"} for each in range(3, 1201)])
        pc.says("is-on", id=HERS, way="direct", address=None)
        self.assertEqual(self.said(pc, "hello")[0]["number"], 1200)
        pc.says("came", id=HERS, line={"say": "hello", "number": 0})
        parts = [[each["number"] for each in part["changes"]] for part in self.said(pc, "changes", 3)]
        self.assertEqual([len(part) for part in parts], [500, 500, 200])
        self.assertEqual(sum(parts, []), list(range(1, 1201)))

    def test_names_are_cut(self):
        pc = self.of_two()
        pc.tell(change={"change": "add", "key": HIS, "person": "ivo", "name": "I\u202e\n\x1b" + "é" * 60, "pc": "PC\t\u200b3"})
        board = self.board(pc, lambda board: len(board["people"]) == 3)
        ivo = next(each for each in board["people"] if each["person"] == "ivo")
        self.assertEqual((ivo["name"], ivo["pcs"][0]["pc"]), ("I" + "é" * 59, "PC3"))


class Codes(TwoTest):
    def test_a_code(self):
        pc = self.of_two()
        self.assertIsNone(pc.board()["code"])
        self.refused("There is no code now", self.press, pc, "team.code")
        self.assertEqual(self.press(pc, "team.new-code"), {})
        board = pc.board()
        self.assertAlmostEqual(board["code"]["until"], time.time() + WEEK, delta=20)
        self.assertNotIn(LETTERS, json.dumps(board))
        self.assertEqual(unsealed(self.press(pc, "team.code")["sealed"]), CODE)
        self.assertEqual(self.orders(pc, "knocks"), [{"do": "knocks", "letters": LETTERS}])
        # It is there after a start, and who knocks is asked for again.
        pc.end()
        pc.start()
        self.assertEqual(self.orders(pc, "knocks", 2)[1]["letters"], LETTERS)
        self.assertEqual(self.board(pc, lambda board: board["link"] == "on")["code"], board["code"])
        self.assertEqual(unsealed(self.press(pc, "team.code")["sealed"]), CODE)
        self.assertEqual(self.press(pc, "team.no-code"), {})
        self.assertEqual(len(pc.got("stop-code")), 1)
        self.assertEqual(self.orders(pc, "knocks", 3)[2], {"do": "knocks"})
        self.assertIsNone(pc.board()["code"])
        pc.end()
        pc.start()
        self.board(pc, lambda board: board["link"] == "on" and board["people"])
        self.settled(pc)
        self.assertIsNone(pc.board()["code"])
        self.assertEqual(len(pc.got("knocks")), 3)

    def test_who_knocks(self):
        pc = self.of_two()
        self.press(pc, "team.new-code")
        self.knock(pc, {"knock": "0d" * 16, "id": "13" * 32, "name": "E\u202eva", "pc": "PC\n4", "number": "000017", "time": 1798700009})
        board = self.board(pc, lambda board: board["knocks"])
        self.assertEqual(board["knocks"], [{"knock": KNOCK, "name": "Ivo", "pc": "STUDIO-03", "number": "418205", "time": 1798700000}, {"knock": "0d" * 16, "name": "Eva", "pc": "PC4", "number": "000017", "time": 1798700009}])
        self.assertEqual(board["otherKnocks"], 1)
        self.refused("not there any more", self.press, pc, "team.answer", knock="0e" * 16, yes=True)
        self.refused("not in the team any more", self.press, pc, "team.answer", knock=KNOCK, yes=True, person="nobody")
        self.assertEqual(pc.got("answer"), [])
        self.assertEqual(self.press(pc, "team.answer", knock="0d" * 16, yes=False, person="bia"), {})
        self.assertEqual(pc.got("answer"), [{"do": "answer", "knock": "0d" * 16}])
        self.assertEqual([each["knock"] for each in pc.board()["knocks"]], [KNOCK])
        self.press(pc, "team.answer", knock=KNOCK, yes=True)
        self.assertEqual(pc.board()["knocks"], [])
        self.assertRegex(pc.got("answer")[1]["person"], "^[a-z0-9]{12}$")
        # Another PC of somebody who is there.
        self.knock(pc)
        self.board(pc, lambda board: board["knocks"])
        self.press(pc, "team.answer", knock=KNOCK, yes=True, person="bia")
        self.assertEqual(pc.got("answer")[2], {"do": "answer", "knock": KNOCK, "person": "bia"})
        # The next program says them again, so none is shown that went meanwhile.
        self.knock(pc)
        self.board(pc, lambda board: board["knocks"])
        pc.tell(fall=True)
        self.board(pc, lambda board: board["link"] == "on" and not board["knocks"])
        self.assertEqual(self.orders(pc, "knocks", 2)[1]["letters"], LETTERS)

    def test_the_letters_go_to_the_owners(self):
        pc = self.of_two()
        pc.says("is-on", id=HERS, way="direct", address=None)
        self.said(pc, "hello")
        self.press(pc, "team.new-code")
        pc.says("came", id=HERS, line={"say": "asks-code"})
        self.settled(pc)
        self.assertEqual(self.said(pc, "code", 0), [])  # she is a member
        self.press(pc, "team.second", person="bia", isSecond=True)
        [code] = self.said(pc, "code")
        self.assertEqual(code["letters"], LETTERS)
        self.assertEqual(code["time"] + WEEK, pc.board()["code"]["until"])
        pc.says("is-on", id=HERS, way="direct", address=None)
        self.assertEqual(self.said(pc, "code", 2)[1], code)
        pc.says("came", id=HERS, line={"say": "asks-code"})
        self.assertEqual(self.said(pc, "code", 3)[2], code)
        self.press(pc, "team.no-code")
        self.assertEqual(self.said(pc, "code", 4)[3], {**code, "letters": None})

    def test_the_code_of_another_owner(self):
        pc, other, made = self.as_second(), "ABCD-EFGH-JKLM-NPQR", int(time.time()) - 1000
        self.said(pc, "hello", to=HIS)
        for line in ({"say": "code"}, {"say": "code", "letters": 5}, {"say": "code", "letters": ""}, {"say": "code", "letters": "A B"}, {"say": "code", "letters": "A" * 65}, {"say": "code", "letters": LETTERS, "time": made - WEEK}):
            pc.says("came", id=HIS, line=line)
        self.settled(pc)
        self.assertEqual((pc.board()["code"], pc.got("knocks")), (None, []))
        pc.says("came", id=HIS, line={"say": "code", "letters": LETTERS, "time": made})
        self.assertEqual(self.orders(pc, "knocks"), [{"do": "knocks", "letters": LETTERS}])
        self.assertEqual(self.board(pc, lambda board: board["code"])["code"], {"until": made + WEEK})
        self.assertEqual(unsealed(self.press(pc, "team.code")["sealed"]), CODE)
        # Nobody gets it from here but from who made it, and the end of another code is not the end of this one.
        pc.tell(change={"change": "add", "key": HERS, "person": "ana", "name": "Ana", "pc": "STUDIO-04"})
        pc.tell(change={"change": "second", "person": "ana"})
        pc.says("is-on", id=HERS, way="direct", address=None)
        self.said(pc, "hello")
        for line in ({"letters": None}, {"letters": None, "time": made - 1}, {"letters": other, "time": made - 1}):
            pc.says("came", id=HERS, line={"say": "code", **line})
        self.settled(pc)
        self.assertEqual((pc.board()["code"], self.said(pc, "code", 0), len(pc.got("knocks"))), ({"until": made + WEEK}, [], 1))
        # A newer one takes its place, and another owner can stop it.
        pc.says("came", id=HERS, line={"say": "code", "letters": other, "time": made + 5})
        self.assertEqual(self.orders(pc, "knocks", 2)[1]["letters"], other)
        pc.says("came", id=HIS, line={"say": "code", "letters": None, "time": made + 5})
        self.assertEqual(self.orders(pc, "knocks", 3)[2], {"do": "knocks"})
        self.assertIsNone(pc.board()["code"])
        # A member has no use for the letters.
        pc.says("came", id=HIS, line={"say": "code", "letters": LETTERS, "time": made + 9})
        self.board(pc, lambda board: board["code"])
        pc.tell(change={"change": "not-second", "person": "bia"})
        self.board(pc, lambda board: board["role"] == "member" and not board["code"])
        pc.says("came", id=HIS, line={"say": "code", "letters": LETTERS, "time": made + 9})
        self.settled(pc)
        self.assertEqual((pc.board()["code"], len(pc.got("knocks"))), (None, 5))
        pc.tell(change={"change": "second", "person": "bia"})
        self.said(pc, "asks-code", to=HIS)

    def test_a_code_ends(self):
        pc = self.of_two()
        self.press(pc, "team.new-code")
        pc.tell(change={"change": "add", "key": HIS, "person": "ivo", "name": "Ivo", "pc": "STUDIO-03"})
        pc.tell(change={"change": "remove", "key": HIS, "time": int(time.time()) - 1000})  # from before the code
        self.settled(pc)
        self.assertEqual(len(pc.board()["people"]), 2)
        self.assertIsNotNone(pc.board()["code"])
        self.press(pc, "team.remove", person="bia")
        self.assertEqual(self.board(pc, lambda board: not board["code"])["knocks"], [])
        self.assertEqual(self.orders(pc, "knocks", 2)[1], {"do": "knocks"})
        # Seven days, of which three seconds are left.
        pc = self.as_second("second")
        pc.says("came", id=HIS, line={"say": "code", "letters": LETTERS, "time": int(time.time()) - WEEK + 3})
        self.board(pc, lambda board: board["code"])
        self.board(pc, lambda board: not board["code"], 10)
        self.refused("There is no code now", self.press, pc, "team.code")

    def test_a_code_that_the_door_does_not_know(self):
        pc = self.of_two()
        self.press(pc, "team.new-code")
        pc.says("failed", what="knocks", why="no-members-yet")
        self.settled(pc)
        self.assertTrue(pc.board()["code"])
        pc.says("failed", what="knocks", why="no-such-code")
        self.board(pc, lambda board: not board["code"])
        self.refused("There is no code now", self.press, pc, "team.code")


class Changes(TwoTest):
    def test_take_out(self):
        pc = self.of_two()
        me = pc.board()["people"][0]
        pc.tell(change={"change": "add", "key": HIS, "person": "bia", "name": "Bia", "pc": "STUDIO-03"})
        pc.tell(change={"change": "add", "key": "14" * 32, "person": "ivo", "name": "Ivo", "pc": "STUDIO-04"})
        self.board(pc, lambda board: len(board["people"]) == 3)
        self.refused("the PC in front of you", self.press, pc, "team.remove", person=me["person"])
        self.refused("not in the team any more", self.press, pc, "team.remove", person="nobody")
        self.refused("not in the team any more", self.press, pc, "team.remove", person="ivo", id=HIS)
        self.assertEqual(pc.got("change"), [])
        # One after the other, and after one that was refused there is no other.
        pc.tell(answers={"change": [{"is": "failed", "what": "change", "why": "look-again"}]})
        self.settled(pc)
        self.refused("Another owner changed the team", self.press, pc, "team.remove", person="bia")
        self.assertEqual(len(pc.got("change")), 1)
        pc.tell(answers={"change": None})
        self.settled(pc)
        self.assertEqual(self.press(pc, "team.remove", person="bia"), {})
        self.assertCountEqual(pc.got("change")[1:], [{"do": "change", "change": "remove", "key": key} for key in (HERS, HIS)])
        self.assertEqual([each["name"] for each in pc.board()["people"]], ["Rui", "Ivo"])
        pc.tell(change={"change": "add", "key": HIS, "person": "ivo", "name": "Ivo", "pc": "STUDIO-03"})
        self.board(pc, lambda board: len(board["people"][1]["pcs"]) == 2)
        self.press(pc, "team.remove", person="ivo", id=HIS)
        self.assertEqual([each["pc"] for each in pc.board()["people"][1]["pcs"]], ["STUDIO-04"])

    def test_a_second_owner(self):
        pc = self.of_two()
        me = pc.board()["people"][0]["person"]
        self.refused("You are the owner already", self.press, pc, "team.second", person=me, isSecond=True)
        self.refused("You are the owner already", self.press, pc, "team.take-over")
        self.press(pc, "team.second", person="bia", isSecond=True)
        self.assertEqual(self.press(pc, "team.second", person="bia", isSecond=True), {})  # it is so
        self.assertEqual((pc.board()["people"][1]["role"], pc.board()["wantsSecond"]), ("second", False))
        self.press(pc, "team.second", person="bia", isSecond=False)
        self.assertEqual((pc.board()["people"][1]["role"], pc.board()["wantsSecond"]), ("member", True))
        self.assertEqual(pc.got("change"), [{"do": "change", "change": each, "person": "bia"} for each in ("second", "not-second")])

    def test_who_is_over_whom(self):
        pc = self.as_second()
        self.assertEqual(pc.board()["can"], {"code": True, "answer": True, "remove": True, "second": False, "takeOver": True})
        for operation, fields in (("team.remove", {"person": "rui"}), ("team.second", {"person": "rui", "isSecond": True})):
            self.refused("Your role in the team", self.press, pc, operation, **fields)
        pc.tell(change={"change": "not-second", "person": "bia"})
        self.board(pc, lambda board: board["role"] == "member")
        for operation in ("team.new-code", "team.no-code", "team.answer", "team.remove", "team.second", "team.take-over"):
            with self.subTest(operation=operation):
                self.refused("Your role in the team", self.press, pc, operation, **PRESSED[operation])
        self.assertEqual([line for line in pc.got("change") + pc.got("new-code") + pc.got("stop-code") + pc.got("answer")], [])

    def test_take_the_place(self):
        pc = self.as_second()
        pc.says("came", id=HIS, line={"say": "code", "letters": LETTERS, "time": int(time.time())})
        self.board(pc, lambda board: board["code"])
        self.assertEqual(self.press(pc, "team.take-over"), {})
        board = pc.board()
        self.assertEqual((pc.got("change"), board["role"], board["code"], [each["name"] for each in board["people"]]), ([{"do": "change", "change": "takes-over"}], "owner", None, ["Bia"]))

    def test_one_change_at_a_time(self):
        pc = self.of_two()
        pc.tell(answers={"new-code": []})
        self.settled(pc)
        first = pc.later("team.new-code")
        self.board(pc, lambda board: board["busy"] == "new-code")
        for operation in ("team.no-code", "team.code", "team.remove"):
            self.refused("One moment", self.press, pc, operation, **PRESSED[operation])
        pc.says("code", letters=LETTERS)
        self.assertEqual(first.result(20), {})
        self.assertEqual(pc.board()["busy"], "")
        pc.says("door", on=False)
        board = self.board(pc, lambda board: board["door"] is False)
        self.assertEqual(set(board["can"].values()), {False})
        self.refused("The server does not answer", self.press, pc, "team.remove", person="bia")
        self.assertEqual(unsealed(self.press(pc, "team.code")["sealed"]), CODE)  # which is here
        self.assertEqual(pc.got("change"), [])

    def test_taken_out_deletes_the_key(self):
        pc = self.as_second()
        network, process = pc.network(), pc.page.call("status")["team"]["process"]
        for why in ("taken-out", "not-a-member"):  # the word of one PC
            pc.says("is-off", id=HIS, why=why)
        self.settled(pc)
        self.assertEqual(pc.board()["state"], "member")
        self.assertTrue((network / "key.dat").exists())
        pc.tell(change={"change": "remove", "key": "me", "by": HIS})
        self.board(pc, lambda board: not board["role"])
        self.assertTrue((network / "key.dat").exists())  # the list of a PC is not the word of the door
        pc.says("taken-out")
        board = self.board(pc, lambda board: board["state"] == "none")
        self.assertEqual((board["note"]["why"], board["note"]["by"], board["people"], board["link"]), ("taken-out", "Rui", [], "none"))
        self.assertAlmostEqual(board["note"]["time"], time.time(), delta=20)
        wait_until(lambda: not network.exists(), 10, "the key is still there")
        self.assertEqual(pc.page.call("status")["team"], {"state": "none", "link": "none", "process": 0, "on": 0})
        self.assertGreater(process, 0)
        pc.end()
        pc.start()
        self.assertEqual(pc.board()["note"], board["note"])
        pc.page.call("team.seen")
        self.assertIsNone(pc.board()["note"])
        # The owner whose place was taken, and one who never heard who it was.
        pc = self.of_two("owner")
        pc.tell(change={"change": "second", "person": "bia"})
        pc.tell(change={"change": "takes-over", "by": HERS})
        pc.says("taken-out")
        self.assertEqual(self.board(pc, lambda board: board["note"])["note"]["by"], "Bia")
        pc = self.of_two("late")
        pc.says("taken-out")
        self.assertEqual(self.board(pc, lambda board: board["note"])["note"]["by"], "")


class Stays(TeamTest):
    """The life of the host of a PC in a network. What Windows starts is in a key of the registry of this test."""
    KEY = f"Software\\NextEditor checks\\{os.getpid()} team"

    def setUp(self):
        super().setUp()
        self.addCleanup(self.remove_key)

    def remove_key(self):
        with suppress(FileNotFoundError):
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, self.KEY)

    def line_in(self):
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, self.KEY) as opened:
                return winreg.QueryValueEx(opened, "NextEditor")[0]
        except FileNotFoundError:
            return None

    def test_it_stays_and_starts_with_windows(self):
        pc = self.pc("one", "--idle", "2", "--sign-in", self.KEY)
        self.assertIsNone(self.line_in())
        self.make(pc)
        line = wait_until(self.line_in, 10, "Windows would not start the host")
        self.assertIn("nexthost.exe", line)
        time.sleep(4)  # twice as long as it stays when nothing needs it
        self.assertEqual(pc.board()["state"], "member")
        self.press(pc, "team.leave")
        wait_until(lambda: not self.line_in(), 10, "it starts without a network")
        pc.process.wait(20)
        pc = self.pc("other", "--set", "team.stays=false", "--idle", "2", "--sign-in", self.KEY)
        self.make(pc)
        pc.process.wait(20)
        self.assertIsNone(self.line_in())

    def test_a_newer_host_takes_its_place(self):
        pc = self.pc()
        self.make(pc)
        pc.page.call("hello", folder="C:/Work/Shop", project="Shop")
        pc.page.call("replace")
        pc.process.wait(20)
        pc.start()
        self.assertEqual(self.board(pc, lambda board: board["link"] == "on")["state"], "member")


class Settings(TeamTest):
    def test_settings_are_of_the_person(self):
        _, editor = self.window()
        wait_until(lambda: is_open(self.store), 30, "the host never opened")  # one that only starts would outlive the test
        for name in ("team.enabled", "team.stays"):
            self.refused("because it says who reaches this computer", editor.set_settings, values={name: True})


if __name__ == "__main__":
    unittest.main()
