"""Which other PCs of the same person may run commands on this one. One true host with fake_nextlink.py, which plays the other PCs. Nothing
runs for another PC here: this is only the line between "may" and "may not". See docs/specs/remote-machines.md.
"""
from contextlib import suppress
import json
import os
import threading
import unittest
import winreg

from editor import nexteditor, wait_until
from team import HERS
from test_team import TwoTest

LAPTOP, TOWER = "12" * 32, "34" * 32  # two more PCs of Rui, whose PC this is
OPERATIONS = {"team.serve": {"pc": LAPTOP, "on": True, "agents": True}, "team.serve-pause": {"on": True}}


class ServeTest(TwoTest):
    def of_mine(self, name="one", *extra, pcs=(LAPTOP, TOWER)):
        """The computer of Rui, in a network with two more of his own and the one of Bia. All are connected."""
        pc = self.pc(name, *extra)
        self.make(pc)
        self.me = self.board(pc, lambda board: board["people"])["people"][0]["person"]
        for key in pcs:
            self.adds(pc, key)
        pc.tell(change={"change": "add", "key": HERS, "person": "bia", "name": "Bia", "pc": "STUDIO-02"})
        for key in (*pcs, HERS):
            self.connects(pc, key)
        self.settled(pc)
        return pc

    def adds(self, pc, key, person=None):
        person = person or self.me
        pc.tell(change={"change": "add", "key": key, "person": person, "name": person.title(), "pc": f"PC-{key[:2]}"})

    def removes(self, pc, key):
        pc.tell(change={"change": "remove", "key": key})

    def connects(self, pc, key):
        pc.says("is-on", id=key, way="direct", address=None)

    def again(self, pc, *extra):
        """The same PC after its host fell. The stand-in connects nobody by itself."""
        pc.end()
        pc.start(*extra)
        self.board(pc, lambda board: board["link"] == "on" and board["people"])
        return pc

    def mark(self, pc, key=LAPTOP, on=True, agents=False):
        return self.press(pc, "team.serve", pc=key, on=on, agents=agents)

    def marks(self, pc):
        """The PCs that may run commands here, each with what its agents may."""
        return {each["id"]: each["agents"] for each in pc.page.call("team.serving")["pcs"] if each["mayRun"]}

    def file(self, pc):
        return pc.network() / "serve.json"

    def words(self, pc, key=LAPTOP):
        """What was said to this PC of what it may: on, for its agents, paused."""
        lines = [each["line"] for each in pc.got("send") if each["to"] == key and each["line"]["say"] == "may-run"]
        for line in lines:
            self.assertEqual(set(line), {"say", "on", "agents", "paused"})
        return [(line["on"], line["agents"], line["paused"]) for line in lines]

    def hears(self, pc, *words, key=LAPTOP):
        """All that it was told so far is this, and nothing more comes."""
        wait_until(lambda: len(self.words(pc, key)) >= len(words), 10, f"it was not told {len(words)} times")
        self.settled(pc)
        self.assertEqual(self.words(pc, key), list(words))


class Marks(ServeTest):
    def test_off_until_the_person_marks_one(self):
        pc = self.of_mine()
        serving = pc.page.call("team.serving")
        self.assertFalse(serving["paused"])
        self.assertEqual([(each["id"], each["pc"], each["isOn"], each["mayRun"], each["agents"]) for each in serving["pcs"]], [(LAPTOP, "PC-12", True, False, False), (TOWER, "PC-34", True, False, False)], "the PC of Bia and this one are not offered")
        self.mark(pc)
        self.assertEqual(self.marks(pc), {LAPTOP: False})
        self.mark(pc, agents=True)
        self.assertEqual(self.marks(pc), {LAPTOP: True})
        self.mark(pc, agents=False)
        self.assertEqual(self.marks(pc), {LAPTOP: False})
        self.mark(pc, on=False)
        self.mark(pc, on=False)
        self.assertEqual(self.marks(pc), {})
        self.assertEqual(json.loads(self.file(pc).read_text(encoding="utf-8")), {"paused": False, "marks": {}})

    def test_only_the_person_marks(self):
        pc = self.of_mine()
        used = pc.press()
        pc.page.call("team.serve", press=used, pc=TOWER, on=True, agents=False)
        for operation, fields in OPERATIONS.items():
            for press in ("", "made-up", used):
                with self.subTest(operation=operation, press=press):
                    self.refused("Only the person", pc.page.call, operation, press=press, **fields)
            self.refused("press", pc.page.call, operation, **fields)
            for role in (None, "assistant", "bar"):  # None is an agent, and a mod of the editor comes as one
                with self.subTest(operation=operation, role=role):
                    self.refused("may not ask for", pc.line(role).call, operation, press=pc.press(), **fields)
        for role in (None, "assistant", "bar"):
            self.refused("may not ask for", pc.line(role).call, "team.serving")
        self.assertEqual((self.marks(pc), pc.page.call("team.serving")["paused"]), ({TOWER: False}, False))
        self.assertEqual(self.words(pc), [])

    def test_only_pcs_of_this_person(self):
        pc = self.of_mine()
        mine = next(each["id"] for person in pc.board()["people"] for each in person["pcs"] if each["isMe"])
        for key in (HERS, "56" * 32, "", LAPTOP[:-1], LAPTOP.upper() + " "):
            with self.subTest(key=key):
                self.refused("not one of yours", self.mark, pc, key)
        self.refused("That is this PC", self.mark, pc, mine)
        self.assertEqual((self.marks(pc), self.file(pc).exists()), ({}, False))

    def test_no_network_no_marks(self):
        pc = self.pc()
        for operation, fields in OPERATIONS.items():
            self.refused("in no network", self.press, pc, operation, **fields)
        self.assertEqual(pc.page.call("team.serving"), {"paused": False, "pcs": []})


class Ends(ServeTest):
    def test_a_pc_that_went_to_somebody_else(self):
        pc = self.of_mine()
        self.mark(pc, LAPTOP, agents=True)
        self.mark(pc, TOWER)
        self.hears(pc, (True, True, False))
        self.removes(pc, LAPTOP)
        self.adds(pc, LAPTOP, "bia")
        self.connects(pc, LAPTOP)
        self.settled(pc)
        self.assertEqual(self.marks(pc), {TOWER: False})
        self.assertEqual(list(json.loads(self.file(pc).read_text(encoding="utf-8"))["marks"]), [TOWER])
        self.refused("not one of yours", self.mark, pc, LAPTOP)
        self.hears(pc, (True, True, False))  # nothing is said to a PC of Bia

    def test_it_does_not_come_back_with_the_pc(self):
        pc = self.of_mine()
        self.mark(pc)
        self.removes(pc, LAPTOP)
        self.adds(pc, LAPTOP)
        self.connects(pc, LAPTOP)
        self.settled(pc)
        self.assertEqual([each["id"] for each in pc.page.call("team.serving")["pcs"]], [TOWER, LAPTOP])
        self.assertEqual(self.marks(pc), {})
        self.again(pc)
        self.assertEqual(self.marks(pc), {})

    def test_taken_out_while_this_host_was_away(self):
        """The file still has the mark, and the list has other news when the host is there again."""
        pc = self.of_mine()
        self.mark(pc, LAPTOP)
        self.mark(pc, TOWER)
        kept = self.file(pc).read_bytes()
        self.removes(pc, LAPTOP)
        self.removes(pc, TOWER)
        self.adds(pc, TOWER)
        self.settled(pc)
        pc.end()
        self.file(pc).write_bytes(kept)
        pc.start()
        self.board(pc, lambda board: board["link"] == "on" and board["people"])
        self.settled(pc)
        self.assertEqual(self.marks(pc), {})
        self.assertEqual(json.loads(self.file(pc).read_text(encoding="utf-8"))["marks"], {})

    def test_a_mark_of_another_person(self):
        """What the file says of whose mark it is has to be this person."""
        pc = self.of_mine()
        self.mark(pc)
        pc.end()
        kept = json.loads(self.file(pc).read_text(encoding="utf-8"))
        self.assertEqual(kept["marks"][LAPTOP]["person"], self.me)
        kept["marks"][LAPTOP]["person"] = "bia"
        kept["marks"][HERS] = {**kept["marks"][LAPTOP], "number": 4}
        self.file(pc).write_text(json.dumps(kept), encoding="utf-8")
        pc.start()
        self.board(pc, lambda board: board["link"] == "on" and board["people"])
        self.connects(pc, LAPTOP)
        self.connects(pc, HERS)
        self.settled(pc)
        self.assertEqual(self.marks(pc), {})
        self.assertEqual((self.words(pc), self.words(pc, HERS)), ([], []))

    def test_leaving_takes_all_marks(self):
        pc = self.of_mine()
        self.mark(pc)
        file = self.file(pc)
        self.press(pc, "team.leave")
        wait_until(lambda: not file.exists(), 10, "the marks stay after the network")
        self.assertEqual(pc.page.call("team.serving")["pcs"], [])


class Kept(ServeTest):
    def test_after_a_restart(self):
        pc = self.of_mine()
        self.mark(pc, LAPTOP, agents=True)
        self.mark(pc, TOWER)
        self.press(pc, "team.serve-pause", on=True)
        self.again(pc)
        self.assertEqual((self.marks(pc), pc.page.call("team.serving")["paused"]), ({LAPTOP: True, TOWER: False}, True))

    def test_a_fall_while_it_is_written(self):
        for step, after in (("serve-write", {LAPTOP: False}), ("serve-written", {LAPTOP: False, TOWER: True})):
            with self.subTest(step=step):
                pc = self.of_mine(step)
                self.mark(pc, LAPTOP)
                self.again(pc, "--team-dies", step)
                with self.assertRaises((nexteditor.EditorError, OSError)):
                    self.mark(pc, TOWER, agents=True)
                pc.process.wait(10)
                (pc.network() / "serve.json.1.new").write_text('{"paused": false, "marks": {"', encoding="utf-8")  # what a fall in the middle of it leaves
                self.again(pc)
                self.assertEqual(self.marks(pc), after)

    def test_falls_at_any_moment(self):
        """The file is always a whole one, so the mark that nobody touches is there after each fall."""
        pc = self.of_mine()
        self.mark(pc, TOWER)
        for last in (1, 4, 9, 16):
            begun = threading.Event()

            def work(page=pc.page, begun=begun, last=last):
                with suppress(Exception):  # the host falls in the middle of one of them
                    for i in range(1000):
                        if i == last:
                            begun.set()
                        page.call("team.serve", press=pc.press(), pc=LAPTOP, on=True, agents=i % 2 == 0)

            worker = threading.Thread(target=work)
            worker.start()
            self.assertTrue(begun.wait(10))
            pc.process.kill()
            worker.join(20)
            self.again(pc)
            self.assertEqual(self.marks(pc).get(TOWER), False)

    def test_a_broken_file_gives_no_mark(self):
        pc = self.of_mine()
        self.mark(pc)
        whole = json.loads(self.file(pc).read_text(encoding="utf-8"))
        mark = whole["marks"][LAPTOP]

        def with_mark(**more):
            return json.dumps({**whole, "marks": {LAPTOP: {**mark, **more}}})

        for text in ("", "{", json.dumps(whole)[:-2], "[]", "null", json.dumps({"marks": whole["marks"]}), json.dumps({**whole, "more": 1}), json.dumps({**whole, "paused": 0}), json.dumps({**whole, "marks": [LAPTOP]}), json.dumps({**whole, "marks": {LAPTOP: True}}), json.dumps({**whole, "marks": {LAPTOP: mark, "x": mark}}), with_mark(agents=1), with_mark(number=str(mark["number"])), with_mark(number=mark["number"] + 2**32), with_mark(number=-1), with_mark(person=None), with_mark(all=True)):
            with self.subTest(text=text):
                pc.end()
                self.file(pc).write_text(text, encoding="utf-8")
                pc.start()
                self.board(pc, lambda board: board["link"] == "on" and board["people"])
                self.assertEqual(self.marks(pc), {})
                self.assertIn("No other PC may run commands here", pc.logged())
        self.mark(pc, TOWER)
        self.again(pc)
        self.assertEqual(self.marks(pc), {TOWER: False})

    def test_what_is_taken_away_ends_also_when_the_disk_says_no(self):
        pc = self.of_mine()
        self.mark(pc)
        self.hears(pc, (True, False, False))
        with open(self.file(pc), encoding="utf-8"):  # without the right to replace it
            self.refused("nothing changed", self.mark, pc, TOWER)
            self.refused("It counts from now on", self.mark, pc, LAPTOP, on=False)
            self.assertEqual(self.marks(pc), {})
            self.hears(pc, (True, False, False), (False, False, False))
        wait_until(lambda: json.loads(self.file(pc).read_text(encoding="utf-8"))["marks"] == {}, 20, "it was not written later")


class Words(ServeTest):
    def test_only_a_marked_pc_hears_it(self):
        pc = self.of_mine()
        self.hears(pc)
        self.mark(pc)
        self.hears(pc, (True, False, False))
        self.mark(pc, agents=True)
        self.hears(pc, (True, False, False), (True, True, False))
        self.mark(pc, on=False)
        self.hears(pc, (True, False, False), (True, True, False), (False, False, False))
        pc.says("is-off", id=LAPTOP)
        self.connects(pc, LAPTOP)
        self.hears(pc, (True, False, False), (True, True, False), (False, False, False))
        self.assertEqual((self.words(pc, TOWER), self.words(pc, HERS)), ([], []))

    def test_when_it_comes_on(self):
        pc = self.of_mine()
        pc.says("is-off", id=LAPTOP)
        self.settled(pc)
        self.mark(pc)
        self.hears(pc)
        self.connects(pc, LAPTOP)
        self.hears(pc, (True, False, False))
        pc.says("is-off", id=LAPTOP)
        self.settled(pc)
        self.mark(pc, on=False)
        self.connects(pc, LAPTOP)
        self.hears(pc, (True, False, False), (False, False, False))

    def test_after_a_restart(self):
        pc = self.of_mine()
        self.mark(pc)
        self.hears(pc, (True, False, False))
        self.again(pc)
        for key in (LAPTOP, TOWER, HERS):
            self.connects(pc, key)
        self.hears(pc, (True, False, False), (True, False, False))
        self.assertEqual((self.words(pc, TOWER), self.words(pc, HERS)), ([], []))

    def test_the_pause_is_told(self):
        pc = self.of_mine()
        self.mark(pc, agents=True)
        self.press(pc, "team.serve-pause", on=True)
        self.press(pc, "team.serve-pause", on=True)
        self.hears(pc, (True, True, False), (True, True, True))
        self.assertEqual((pc.page.call("team.serving")["paused"], self.marks(pc)), (True, {LAPTOP: True}))
        self.press(pc, "team.serve-pause", on=False)
        self.hears(pc, (True, True, False), (True, True, True), (True, True, False))
        self.assertEqual((self.words(pc, TOWER), self.words(pc, HERS)), ([], []))

    def test_the_word_of_another_pc_gives_nothing(self):
        pc = self.of_mine()
        for key in (LAPTOP, HERS):
            pc.says("came", id=key, line={"say": "may-run", "on": True, "agents": True, "paused": False})
        self.settled(pc)
        self.assertEqual((self.marks(pc), self.file(pc).exists()), ({}, False))


class Stays(ServeTest):
    """What Windows starts is in a key of the registry of this test."""
    KEY = f"Software\\NextEditor checks\\{os.getpid()} serve"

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

    def test_the_host_of_a_marked_pc_stays(self):
        options = ("--set", "team.stays=false", "--idle", "2")
        marked, other = self.of_mine("one", *options, "--sign-in", self.KEY), self.of_mine("other", *options)
        for pc in (marked, other):
            pc.page.call("hello", folder="C:/Work/Shop", project="Shop")
        self.assertIsNone(self.line_in())
        self.mark(marked)
        self.assertIn("nexthost.exe", wait_until(self.line_in, 10, "Windows would not start the host"))
        marked.close_window()
        other.close_window()
        other.process.wait(30)  # so long is enough for one without a mark
        self.assertIsNone(marked.process.poll())
        marked.open_window()
        marked.page = marked.line("window", marked.window.pid)
        self.assertEqual(self.marks(marked), {LAPTOP: False})
        self.mark(marked, on=False)
        wait_until(lambda: not self.line_in(), 10, "it starts with Windows without a mark")
        marked.close_window()
        marked.process.wait(30)


if __name__ == "__main__":
    unittest.main()
