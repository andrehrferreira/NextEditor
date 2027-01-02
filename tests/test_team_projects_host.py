"""The shared projects of a team between true hosts, each with fake_nextlink.py, which carries what one says to the other. What is in the
folders is said with team.tell-files, so no file is read. See docs/specs/team-network.md, "The state of a project".
"""
import hashlib
import json
import time
import unittest

from editor import wait_until
from team import HIS, TeamTest

PROJECT = "5e" * 20
BIA = "b1ab1ab1ab1a"


def content(name):
    """The id of a file with this content."""
    return hashlib.sha256(name.encode()).hexdigest()


def assets(pc, project=PROJECT):
    """All pages, by their paths."""
    page = pc.page.call("team.assets", id=project)
    found = page["assets"]
    while len(found) < page["count"]:
        found += pc.page.call("team.assets", id=project, list=page["list"], **{"from": len(found)})["assets"]
    return {each["path"]: each for each in found}


def seen(pc):
    """What is to do for each path, without what is the same everywhere."""
    return {path: each["what"] for path, each in assets(pc).items() if each["what"] != "same"}


def project(pc):
    return pc.page.call("team.projects")["projects"][0]


def records(pc):
    """All records that its host sent to somebody."""
    return [record for order in pc.got("send") for record in order["line"].get("records", ())]


class ProjectTest(TeamTest):
    def owner(self):
        pc = self.pc("rui")
        self.make(pc)
        pc.people = json.loads((pc.room / "list.json").read_text(encoding="utf-8"))["persons"]
        pc.id = pc.people[0]["pcs"][0]["id"]
        return pc

    def member(self, rui):
        """Bia, in the same list as he."""
        pc = self.pc("bia")
        self.enter(pc)
        pc.tell(change={"change": "make", "key": rui.id, "person": rui.people[0]["person"], "name": "Rui", "pc": "ATELIER", "by": rui.id})
        pc.tell(change={"change": "add", "key": "me", "person": BIA, "name": "Bia", "pc": "STUDIO", "by": rui.id})
        people = self.board(pc, lambda board: len(board["people"]) == 2)["people"]
        pc.id = next(each["id"] for person in people for each in person["pcs"] if each["isMe"])
        rui.tell(change={"change": "add", "key": pc.id, "person": BIA, "name": "Bia", "pc": "STUDIO", "by": rui.id})
        self.board(rui, lambda board: len(board["people"]) == 2)
        return pc

    def wire(self, one, other):
        for pc, to in ((one, other), (other, one)):
            (pc.room / "wires.json").write_text(json.dumps({to.id: str(to.room)}), encoding="utf-8")

    def connect(self, one, other):
        # The one with the smaller id begins at once, and the true program never brings a word before its own is-on
        for pc, to in sorted(((one, other), (other, one)), key=lambda each: each[0].id, reverse=True):
            pc.says("is-on", id=to.id, way="direct")
            self.has_way(pc, to, "direct")

    def part(self, one, other):
        for pc, to in ((one, other), (other, one)):
            pc.says("is-off", id=to.id)
            self.has_way(pc, to, "off")

    def has_way(self, pc, to, way):
        self.board(pc, lambda board: all(each["way"] == way for person in board["people"] for each in person["pcs"] if each["id"] == to.id))

    def share(self, pc, **fields):
        folder = self.place / pc.name / "game"
        folder.mkdir(exist_ok=True)
        wait_until(lambda: pc.page.call("status")["team"]["state"] == "member", 10, "it is in no network")
        return self.press(pc, "team.share", id=PROJECT, folder=str(folder), name="Game", **fields)

    def files(self, pc, **files):
        """These are in its folder now, by the names of their contents."""
        pc.page.call("team.tell-files", id=PROJECT, files=[{"path": path.replace("__", "/") + ".png", "id": content(name) if name else "", "size": len(name), "time": int(time.time())} for path, name in files.items()])

    def rests(self, *team):
        for pc in team:
            wait_until(lambda pc=pc: not project(pc)["isBusy"], 15, f"{pc.name} never had done all")

    def until(self, pc, wanted):
        """This is what is to do there, and no more."""
        end = time.monotonic() + 40  # a computer of GitHub runs other tests beside this one
        while (now := seen(pc)) != wanted:
            self.assertLess(time.monotonic(), end, f"{pc.name} has {now}, and {project(pc)}")
            time.sleep(0.05)

    def two(self):
        """Rui and Bia share a project with a.png and b.png, and are connected."""
        rui = self.owner()
        bia = self.member(rui)
        self.wire(rui, bia)
        for pc in (rui, bia):
            self.share(pc)
        self.connect(rui, bia)
        self.files(rui, a="a1", b="b1")
        self.until(bia, {"a.png": "not-here", "b.png": "not-here"})
        self.files(bia, a="a1", b="b1")
        self.until(bia, {})
        self.rests(rui, bia)
        return rui, bia


class Together(ProjectTest):
    def test_behind_and_deleted(self):
        rui, bia = self.two()
        self.files(rui, a="a2")
        self.until(bia, {"a.png": "behind"})
        one = assets(bia)["a.png"]
        self.assertEqual((one["versions"][0]["by"], one["versions"][0]["id"], one["here"]), ("Rui", content("a2"), content("a1")))
        self.files(bia, b="")
        self.until(rui, {"b.png": "deleted"})
        self.assertEqual(seen(bia), {"a.png": "behind"})

    def test_one_was_off_and_both_changed(self):
        rui, bia = self.two()
        self.part(rui, bia)
        self.files(rui, a="a-of-rui", b="b2")
        self.files(bia, a="a-of-bia", c="c1")
        self.rests(rui, bia)
        self.assertEqual((seen(rui), seen(bia)), ({}, {}))
        self.connect(rui, bia)
        self.until(rui, {"a.png": "both", "c.png": "not-here"})
        self.until(bia, {"a.png": "both", "b.png": "behind"})
        for pc in (rui, bia):
            self.assertEqual({(each["by"], each["id"]) for each in assets(pc)["a.png"]["versions"]}, {("Rui", content("a-of-rui")), ("Bia", content("a-of-bia"))})

    def test_one_does_not_share_it(self):
        rui = self.owner()
        bia = self.member(rui)
        self.wire(rui, bia)
        self.share(rui)
        self.connect(rui, bia)
        self.files(rui, a="a1")
        wait_until(lambda: records(rui), 10, "it was not told")
        wait_until(lambda: sum(order["line"]["say"] == "taken" for order in bia.got("send")) >= 1, 10, "she did not take it")
        self.assertEqual(bia.page.call("team.projects")["projects"], [])
        self.refused("is not shared here", bia.page.call, "team.assets", id=PROJECT)
        self.share(bia)
        self.until(bia, {"a.png": "not-here"})
        self.press(bia, "team.unshare", id=PROJECT)
        self.files(rui, a="a2")
        self.rests(rui)
        self.share(bia)
        self.until(bia, {"a.png": "not-here"})
        self.assertEqual(assets(bia)["a.png"]["versions"][0]["id"], content("a2"))

    def test_who_has_no_right_hears_nothing(self):
        rui = self.owner()
        bia = self.member(rui)
        self.wire(rui, bia)
        self.share(rui, all="none")
        self.share(bia)
        self.connect(rui, bia)
        self.files(rui, a="a1")
        self.files(bia, b="b1")
        self.rests(rui, bia)
        wait_until(lambda: records(bia), 10, "she did not tell hers")
        wait_until(lambda: any(order["line"]["say"] == "taken" for order in rui.got("send")), 10, "he did not take it")
        self.assertEqual([order for order in rui.got("send") if order["line"]["say"] == "state"], [])
        self.assertEqual((list(assets(rui)), list(assets(bia))), (["a.png"], ["b.png"]))

    def test_pages(self):
        rui = self.owner()
        self.share(rui)
        self.files(rui, **{f"art__{i:04}": f"{i}" for i in range(1201)})
        self.rests(rui)
        first = rui.page.call("team.assets", id=PROJECT)
        self.assertEqual((first["count"], len(first["assets"])), (1201, 500))
        self.files(rui, **{"art__0000a": "new"})
        self.rests(rui)
        last = rui.page.call("team.assets", id=PROJECT, list=first["list"], **{"from": 1000})
        self.assertEqual([each["path"] for each in last["assets"]], [f"art/{i:04}.png" for i in range(1000, 1201)])
        other = rui.page.call("team.assets", id=PROJECT)  # another window begins, and both go on
        self.assertEqual(other["count"], 1202)
        for each in (first, other):
            self.assertEqual(rui.page.call("team.assets", id=PROJECT, list=each["list"], **{"from": 1000})["count"], each["count"])
        for _ in range(15):
            rui.page.call("team.assets", id=PROJECT)
        self.assertEqual(rui.page.call("team.assets", id=PROJECT, list=other["list"])["count"], 1202)
        self.refused("not there any more", rui.page.call, "team.assets", id=PROJECT, list=first["list"])
        self.assertLessEqual(max(len(order["records"]) for order in rui.got("sign-records")), 500)


class Harm(ProjectTest):
    """What she says is brought to him by the test, which changes it on the way."""

    def setUp(self):
        super().setUp()
        self.rui = self.owner()
        self.bia = self.member(self.rui)
        for pc in (self.rui, self.bia):
            self.share(pc)
        self.connect(self.rui, self.bia)
        self.files(self.bia, a="a1")
        wait_until(lambda: records(self.bia), 10, "she told nothing")
        self.record = records(self.bia)[0]

    def bring(self, **changed):
        self.rui.says("came", id=self.bia.id, line={"say": "state", "project": PROJECT, "records": [{**self.record, **changed}]})

    def refuses(self, why, **changed):
        before = project(self.rui)["refused"]
        self.bring(**changed)
        wait_until(lambda: project(self.rui)["refused"] == before + 1, 10, "it was not refused")
        self.assertIn(why, project(self.rui)["why"])
        self.assertEqual(assets(self.rui), {})

    def test_wrong_signatures_and_paths(self):
        self.refuses("not signed", id=content("other"))
        self.refuses("not signed", sign="ab" * 64)
        self.refuses("not signed", sign="-")
        self.refuses("not signed", by="1.7", versions={"1.7": self.record["versions"][self.record["by"]]})  # as if it was his
        for path in ("../out.png", "C:/out.png", "art/../../out.png"):
            self.refuses("", path=path)
            self.assertNotIn("not signed", project(self.rui)["why"])
        self.bring()
        self.until(self.rui, {"a.png": "not-here"})

    def test_who_was_taken_out_says_no_more(self):
        self.rui.tell(change={"change": "remove", "key": self.bia.id, "by": self.rui.id})
        self.board(self.rui, lambda board: len(board["people"]) == 1)
        self.bring()
        self.files(self.rui, b="b1")
        self.rests(self.rui)
        self.assertEqual(list(assets(self.rui)), ["b.png"])

    def test_only_so_many_are_on_the_way(self):
        def said():
            return [order for order in self.rui.got("send") if order["line"]["say"] == "state"]

        for i in range(4):  # more than 16 messages, each at most 60 KB
            self.files(self.rui, **{f"{'long' * 50}{i}__{n}": "x" for n in range(600)})
        self.rests(self.rui)
        self.assertEqual(len(said()), 16)
        self.rui.says("came", id=self.bia.id, line={"say": "taken"})
        wait_until(lambda: len(said()) == 17, 5, "the next one did not come")


class Falls(ProjectTest):
    def test_the_host_falls_while_the_program_signs(self):
        rui, bia = self.two()
        before = len(records(rui))
        rui.tell(answers={"sign-records": []})
        time.sleep(0.1)
        asked = len(rui.got("sign-records"))
        self.files(rui, a="a2")
        self.orders(rui, "sign-records", asked + 1)
        time.sleep(0.3)
        self.assertEqual(len(records(rui)), before)
        state = next(rui.folder().rglob("state.lines"))
        self.assertNotIn(content("a2"), state.read_text(encoding="utf-8"))
        rui.end()
        bia.says("is-off", id=rui.id)
        rui.start()
        wait_until(lambda: rui.page.call("team.projects")["projects"], 10, "the project is not there")
        self.assertEqual(len(assets(rui)), 2)
        self.files(rui, a="a2", b="b1")
        self.connect(rui, bia)
        self.until(bia, {"a.png": "behind"})
        self.assertEqual(seen(rui), {})

    def test_the_program_falls_while_it_checks(self):
        rui, bia = self.two()
        bia.tell(answers={"check-records": []})
        time.sleep(0.1)
        asked = len(bia.got("check-records"))
        self.files(rui, a="a2")
        self.orders(bia, "check-records", asked + 1)
        self.files(bia, b="b2")
        bia.tell(fall=True)
        self.orders(bia, "open", 2)
        rui.says("is-off", id=bia.id)
        self.board(bia, lambda board: board["link"] == "on")
        self.connect(rui, bia)
        self.until(bia, {"a.png": "behind"})
        self.until(rui, {"b.png": "behind"})

    def test_what_she_signed_is_signed_again_when_she_is_taken_out(self):
        rui, bia = self.two()
        self.files(bia, c="c1")
        self.until(rui, {"c.png": "not-here"})
        self.rests(rui)
        rui.tell(answers={"sign-records": []})
        time.sleep(0.1)
        rui.tell(change={"change": "add", "key": HIS, "person": "1f01f01f01f0", "name": "Ivo", "pc": "IVO", "by": rui.id})
        self.board(rui, lambda board: len(board["people"]) == 3)  # the fake makes one change at a time
        asked = len(rui.got("sign-records"))
        self.press(rui, "team.remove", person=BIA)
        self.orders(rui, "sign-records", asked + 1)
        rui.end()  # he falls before it is done
        rui.start()
        wait_until(lambda: rui.page.call("team.projects")["projects"] and assets(rui)["c.png"]["versions"][0]["by"] == "Rui", 10, "her version is not his now")
        self.rests(rui)
        before = len(records(rui))
        self.assertEqual([each["name"] for each in rui.board()["people"]], ["Rui", "Ivo"])
        rui.says("is-on", id=HIS, way="direct")
        rui.says("came", id=HIS, line={"say": "state", "project": PROJECT, "marks": {str(group): "" for group in range(256)}})
        wait_until(lambda: len(records(rui)) == before + 3, 10, "he did not get all")
        self.assertEqual({record["by"].split(".")[0] for record in records(rui)[before:]}, {"1"})

    def test_somebody_else_took_her_out(self):
        rui, bia = self.two()
        self.files(bia, c="c1")
        self.until(rui, {"c.png": "not-here"})
        rui.tell(change={"change": "add", "key": HIS, "person": "1f01f01f01f0", "name": "Ivo", "pc": "IVO", "by": rui.id})
        self.board(rui, lambda board: len(board["people"]) == 3)
        rui.tell(change={"change": "remove", "key": bia.id, "by": HIS})
        wait_until(lambda: assets(rui)["c.png"]["versions"][0]["by"] == "Rui", 10, "her version is not his now")
        self.assertEqual(seen(rui), {"c.png": "not-here"})


if __name__ == "__main__":
    unittest.main()
