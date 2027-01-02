"""What a person does to an asset with a button of its line: delete, keep, rename, and the choice when two changed it. Two true hosts, each with
fake_nextlink.py. No file goes to the true Recycle Bin. See docs/specs/team-network.md, "Two persons at the same file" and "Delete and rename".
"""
import time
import unittest

from editor import wait_until
import nexteditor
import test_team_get
from test_team_projects_host import PROJECT, assets, content, project, seen


class DeedsTest(test_team_get.Many):
    test_all_of_them_four_at_once = test_stopped = test_no_room = None

    def pc(self, name="one", *extra, **options):
        return super().pc(name, "--team-bin", str(self.place / "bin"), *extra, **options)

    def binned(self):
        """What is in the bin of the check, by its name."""
        return {file.name: file.read_text(encoding="utf-8") for file in (self.place / "bin").glob("*")}

    def files(self, pc, *paths, take=None):
        """What the lines of these show now, as the page gives it back."""
        lines = assets(pc)
        files = [{"path": path, "here": lines[path]["here"], "versions": [each["id"] for each in lines[path]["versions"]], "from": lines[path]["from"]} for path in paths]
        return [{**file, "take": content(take)} if take else file for file in files]

    def does(self, pc, deed, files):
        return self.press(pc, f"team.{deed}", id=PROJECT, files=files)["changed"]

    def differ(self, rui, bia, **files):
        """Both changed these without knowing of each other: his is called rui-, hers bia-."""
        self.part(rui, bia)
        for pc in (rui, bia):
            self.write(pc, **{path: f"{pc.name}-{name}" for path, name in files.items()})
        self.sees_all(rui, bia)
        self.connect(rui, bia)
        paths = {path.replace("__", "/") + ".png": "both" for path in files}
        for pc in (rui, bia):
            self.until(pc, paths)

    def deleted(self, rui, bia, path="b.png"):
        """He deleted it, and she has it."""
        (self.game(rui) / path).unlink()
        self.until(rui, {path: "not-here"})
        self.assertEqual(self.does(rui, "delete", self.files(rui, path)), [])
        self.until(rui, {})
        self.until(bia, {path: "deleted"})


class WithoutAFile(DeedsTest):
    def test_mine_counts(self):
        rui, bia = self.both()
        self.differ(rui, bia, a="2")
        before = assets(bia)["a.png"]["versions"]
        with open(self.game(bia) / "a.png", "rb"):  # no program that has it open stops what touches no file
            self.assertEqual(self.does(bia, "mine-counts", self.files(bia, "a.png")), [])
            self.ends(bia, 3, done=1, failed=0)
        self.until(bia, {})
        self.until(rui, {"a.png": "behind"})
        mine = next(each for each in before if each["by"] == "Bia")
        self.assertEqual(assets(rui)["a.png"]["versions"], [mine])
        self.assertEqual((self.text(rui, "a.png"), self.text(bia, "a.png")), ("rui-2", "bia-2"))
        self.has(rui, "a.png", 1)
        self.get(rui, "a.png")
        self.ends(rui, done=1)
        self.assertEqual((self.text(rui, "a.png"), self.binned()), ("bia-2", {"a (mine).png": "rui-2"}))

    def test_deleted_and_kept(self):
        rui, bia = self.both()
        self.deleted(rui, bia)
        self.assertEqual(assets(bia)["b.png"]["versions"][0]["by"], "Rui")
        self.assertEqual(self.does(bia, "keep", self.files(bia, "b.png")), [])
        self.until(bia, {})
        self.until(rui, {"b.png": "not-here"})
        version = assets(rui)["b.png"]["versions"][0]
        self.assertEqual((version["by"], version["id"], version["size"]), ("Bia", content("b1"), 2))
        self.assertAlmostEqual(version["time"], time.time(), delta=60)
        self.sees_all(rui, bia)
        self.until(bia, {})
        self.assertEqual(self.text(bia, "b.png"), "b1")

    def test_a_deletion_that_is_behind(self):
        """She deletes the version that she saw, and not only the one that she had."""
        rui, bia = self.both()
        self.write(rui, a="a2")
        self.until(bia, {"a.png": "behind"})
        (self.game(bia) / "a.png").unlink()
        self.until(bia, {"a.png": "not-here"})
        self.assertEqual(self.does(bia, "delete", self.files(bia, "a.png")), [])
        self.until(bia, {})
        self.until(rui, {"a.png": "deleted"})

    def test_changed_since_it_was_shown(self):
        rui, bia = self.both()
        self.differ(rui, bia, a="2", b="2", c="2")
        files = self.files(bia, "a.png", "b.png", "c.png")
        self.write(rui, a="rui-3")
        self.write(bia, b="bia-3")
        for pc in (rui, bia):
            wait_until(lambda pc=pc: assets(pc)["a.png"]["versions"][0]["id"] == content("rui-3") and content("bia-3") in [each["id"] for each in assets(pc)["b.png"]["versions"]], 10, "the changes were not told")
        unknown = {**files[0], "path": "never.png"}
        self.assertEqual(self.does(bia, "mine-counts", [*files, unknown]), [{"path": path, "why": why} for path, why in (("a.png", "it changed meanwhile"), ("b.png", "it changed meanwhile"), ("never.png", "nobody knows it"))])
        self.ends(bia, done=1, failed=0)
        self.until(bia, {"a.png": "both", "b.png": "both"})
        self.assertEqual([each["why"] for each in self.does(bia, "keep", self.files(bia, "a.png"))], ["it changed meanwhile"])  # it is not deleted
        with self.assertRaises(nexteditor.EditorError):
            self.does(bia, "keep", [{"path": "a.png"}])


class Deletes(DeedsTest):
    def test_for_all(self):
        """One that is the same, one that is behind and one that both changed."""
        rui, bia = self.both()
        self.differ(rui, bia, b="2")
        self.write(rui, a="a2", c="c1")
        self.until(bia, {"a.png": "behind", "b.png": "both", "c.png": "not-here"})
        self.get(bia, "c.png")
        self.ends(bia, done=1)
        self.assertEqual(self.does(bia, "delete", self.files(bia, "a.png", "b.png", "c.png")), [])
        self.ends(bia, done=3, failed=0)
        self.assertEqual([file.name for file in self.game(bia).glob("*.png")], [])
        self.assertEqual(self.binned(), {"a (mine).png": "a1", "b (mine).png": "bia-2", "c (mine).png": "c1"})
        self.until(bia, {})
        self.until(rui, {"a.png": "deleted", "b.png": "deleted", "c.png": "deleted"})
        self.assertEqual([self.text(rui, f"{name}.png") for name in "abc"], ["a2", "rui-2", "c1"])
        self.sees_all(rui, bia)
        self.until(bia, {})

    def test_here_too(self):
        rui, bia = self.both()
        self.deleted(rui, bia)
        with open(self.game(bia) / "b.png", "rb"):
            self.assertEqual(self.does(bia, "delete-too", self.files(bia, "b.png")), [])
            wait_until(lambda: assets(bia)["b.png"].get("get", {}).get("now") == "open", 10, "it does not wait")
            self.assertEqual(self.does(bia, "delete-too", self.files(bia, "b.png")), [{"path": "b.png", "why": "something is done with it already"}])
            self.assertEqual(self.text(bia, "b.png"), "b1")
        self.ends(bia, done=1, failed=0)
        self.assertFalse((self.game(bia) / "b.png").exists())
        self.assertEqual(self.binned(), {"b (mine).png": "b1"})
        self.sees_all(rui, bia)
        for pc in (rui, bia):
            self.until(pc, {})

    def test_changed_after_the_press(self):
        """The program saves while its file waits to be deleted: then it stays."""
        rui, bia = self.both()
        file = self.game(bia) / "a.png"
        with open(file, "r+b") as opened:
            self.assertEqual(self.does(bia, "delete", self.files(bia, "a.png")), [])
            wait_until(lambda: assets(bia)["a.png"].get("get", {}).get("now") == "open", 10, "it does not wait")
            opened.write(b"a3")
        self.ends(bia, done=0, failed=1)
        self.assertEqual(self.about(bia)["problem"], "a.png: it changed meanwhile")
        self.assertEqual((self.text(bia, "a.png"), self.binned()), ("a3", {}))
        self.until(rui, {"a.png": "behind"})

    def test_a_start_before_it_is_heard(self):
        """Both made the same. He deletes one and renames one while she is off, and her new host looks at the folder before it meets him."""
        rui, bia = self.both()
        self.part(rui, bia)
        for pc in (rui, bia):
            self.write(pc, c="c1", d="d1", e=f"{pc.name}-e")
            wait_until(lambda pc=pc: assets(pc).keys() >= {"c.png", "d.png", "e.png"}, 15, lambda pc=pc: f"{pc.name} has {assets(pc)}")
        self.connect(rui, bia)
        for pc in (rui, bia):
            self.until(pc, {"e.png": "both"})  # so the records of the others, which are in the same message, are there too
        self.part(rui, bia)
        self.rests(bia)
        bia.end()
        (self.game(rui) / "c.png").unlink()
        self.until(rui, {"c.png": "not-here", "e.png": "both"})
        self.assertEqual(self.does(rui, "delete", self.files(rui, "c.png")), [])
        (self.game(rui) / "d.png").rename(self.game(rui) / "new.png")
        wait_until(lambda: "new.png" in assets(rui) and not assets(rui).keys() & {"c.png", "d.png"}, 15, lambda: f"he has {assets(rui)}")
        self.starts(bia)
        wait_until(lambda: project(bia)["look"]["files"] == 5 and not project(bia)["look"]["isBusy"] and not project(bia)["isBusy"], 15, lambda: f"she never had seen all: {project(bia)}")
        self.assertEqual(seen(bia), {"e.png": "both"})
        self.connect(rui, bia)
        self.until(bia, {"c.png": "deleted", "new.png": "renamed", "e.png": "both"})
        self.until(rui, {"e.png": "both"})
        self.assertEqual(set(assets(rui)), {"a.png", "b.png", "e.png", "new.png"})


class Takes(DeedsTest):
    def test_theirs(self):
        rui, bia = self.both()
        self.differ(rui, bia, a="2", b="2")
        self.assertEqual(self.does(bia, "take", self.files(bia, "a.png", take="rui-2")), [])
        self.ends(bia, done=1, failed=0)
        self.assertEqual((self.text(bia, "a.png"), self.binned(), self.parts(bia)), ("rui-2", {"a (mine).png": "bia-2"}, []))
        self.until(bia, {"b.png": "both"})
        self.until(rui, {"b.png": "both"})
        self.sees_all(rui, bia)
        self.until(bia, {"b.png": "both"})
        self.assertEqual([each["why"] for each in self.does(bia, "take", self.files(bia, "b.png", take="never"))], ["this version is not one to choose from"])

    def test_both_of_them(self):
        rui, bia = self.both()
        self.differ(rui, bia, a="2")
        self.assertEqual(self.does(bia, "take-both", self.files(bia, "a.png", take="rui-2")), [])
        self.ends(bia, done=1, failed=0)
        beside = f"a (Rui {content('rui-2')[:4]}).png"
        self.assertEqual((self.text(bia, "a.png"), self.text(bia, beside), self.binned()), ("bia-2", "rui-2", {}))
        self.until(rui, {"a.png": "behind", beside: "not-here"})
        self.until(bia, {})

    def test_the_name_beside_is_taken(self):
        rui, bia = self.both()
        self.differ(rui, bia, a="2", b="2")
        beside = [self.game(bia) / f"{name} (Rui {content('rui-2')[:4]}).png" for name in "ab"]
        beside[0].write_text("other", encoding="utf-8")
        beside[1].write_text("rui-2", encoding="utf-8")  # as after a kill
        self.sees_all(bia)
        self.assertEqual(self.does(bia, "take-both", self.files(bia, "a.png", "b.png", take="rui-2")), [])
        self.ends(bia, done=1, failed=1)
        self.assertEqual(self.about(bia)["problem"], f"a.png: another file has the name {beside[0].name}")
        self.assertEqual([file.read_text(encoding="utf-8") for file in beside], ["other", "rui-2"])
        self.until(bia, {"a.png": "both"})

    def test_changed_while_it_comes(self):
        """Here, and by the other one: each time mine stays."""
        rui, bia = self.both()
        self.differ(rui, bia, a="2", b="2")
        self.silent(bia)
        self.assertEqual(self.does(bia, "take", self.files(bia, "a.png", "b.png", take="rui-2")), [])
        self.orders(bia, "fetch", 1)  # both paths have the same content
        self.write(bia, a="bia-3")
        self.write(rui, b="rui-3")
        self.ends(bia, done=0, failed=2)
        self.assertEqual((self.text(bia, "a.png"), self.text(bia, "b.png"), self.binned()), ("bia-3", "bia-2", {}))
        self.until(bia, {"a.png": "both", "b.png": "both"})


class Meanwhile(DeedsTest):
    def test_four_come_and_one_is_stopped(self):
        """A delete does not wait for the downloads, a take does, and can be stopped."""
        rui, bia = self.both()
        self.differ(rui, bia, a="2")
        self.write(rui, **{f"c{i}": f"c{i}" for i in range(4)})
        self.until(bia, {"a.png": "both"} | {f"c{i}.png": "not-here" for i in range(4)})
        self.has(bia, "c3.png", 1)
        self.silent(bia)
        self.get(bia, "")
        self.orders(bia, "fetch", 4)
        self.assertEqual(self.does(bia, "delete", self.files(bia, "b.png")), [])
        wait_until(lambda: not (self.game(bia) / "b.png").exists(), 10, "the delete waits for the downloads")
        self.assertEqual(self.does(bia, "take", self.files(bia, "a.png", take="rui-2")), [])
        self.assertEqual([each["why"] for each in self.does(bia, "delete", self.files(bia, "c0.png"))], ["something is done with it already"])
        self.press(bia, "team.stop-get", id=PROJECT, paths=["a.png"])
        self.answers(bia)
        self.ends(bia, done=5, failed=0)
        self.assertEqual((self.text(bia, "a.png"), self.binned()), ("bia-2", {"b (mine).png": "b1"}))
        self.until(bia, {"a.png": "both"})


class Renames(DeedsTest):
    def renamed(self, rui, bia, old, new):
        (self.game(rui) / new).parent.mkdir(exist_ok=True)
        (self.game(rui) / old).rename(self.game(rui) / new)
        self.until(bia, {new: "renamed"})
        self.assertEqual(assets(bia)[new]["from"], old)

    def names(self, pc):
        return sorted(file.relative_to(self.game(pc)).as_posix() for file in self.game(pc).rglob("*.png"))

    def test_into_another_folder(self):
        rui, bia = self.both()
        self.renamed(rui, bia, "a.png", "art/new.png")
        self.assertEqual(self.does(bia, "rename-too", self.files(bia, "art/new.png")), [])
        self.ends(bia, done=1, failed=0)
        self.assertEqual((self.names(bia), self.text(bia, "art/new.png"), self.binned()), (["art/new.png", "b.png"], "a1", {}))
        self.assertEqual(bia.got("fetch"), [])
        self.sees_all(rui, bia)
        for pc in (rui, bia):
            self.until(pc, {})
            self.assertEqual(list(assets(pc)), ["art/new.png", "b.png"])

    def test_only_large_and_small_letters(self):
        rui, bia = self.both()
        self.renamed(rui, bia, "a.png", "A.png")
        self.assertEqual(self.does(bia, "rename-too", self.files(bia, "A.png")), [])
        self.ends(bia, done=1, failed=0)
        self.assertEqual((self.names(bia), self.text(bia, "A.png")), (["A.png", "b.png"], "a1"))
        self.sees_all(rui, bia)
        for pc in (rui, bia):
            self.until(pc, {})
            self.assertEqual(list(assets(pc)), ["A.png", "b.png"])

    def test_letters_of_a_folder(self):
        """Other files are in it, so one of them does not rename it."""
        rui, bia = self.both()
        self.write(rui, art__c="c1")
        self.until(bia, {"art/c.png": "not-here"})
        self.has(bia, "art/c.png", 1)
        self.get(bia, "art/c.png")
        self.ends(bia, done=1)
        (self.game(rui) / "art").rename(self.game(rui) / "Art")
        self.until(bia, {"Art/c.png": "renamed"})
        self.assertEqual(self.does(bia, "rename-too", self.files(bia, "Art/c.png")), [])
        self.ends(bia, done=0, failed=1)
        self.assertIn("its folder differs", self.about(bia)["problem"])
        self.assertEqual(self.names(bia), ["a.png", "art/c.png", "b.png"])

    def test_the_name_is_taken_meanwhile(self):
        rui, bia = self.both()
        self.renamed(rui, bia, "a.png", "new.png")
        with open(self.game(bia) / "a.png", "rb"):
            self.assertEqual(self.does(bia, "rename-too", self.files(bia, "new.png")), [])
            wait_until(lambda: assets(bia)["new.png"].get("get", {}).get("now") == "open", 10, "it does not wait")
            self.write(bia, new="other")
        self.ends(bia, done=0, failed=1)
        self.assertEqual((self.text(bia, "a.png"), self.text(bia, "new.png"), self.binned()), ("a1", "other", {}))


class Killed(DeedsTest):
    def dies(self, deed, steps, ready, ends):
        """Her host ends at each of these steps. Nothing is lost, and when the line still asks after the next start, the same press does it."""
        rui, bia = self.both()
        for i, step in enumerate(steps):
            with self.subTest(step):
                mine, theirs = f"bia-{i}", f"rui-{i}"
                path = ready(rui, bia, str(i))
                take = theirs if deed.startswith("take") else None

                def press(path=path, take=take):
                    self.assertEqual(self.does(bia, deed, self.files(bia, path, take=take)), [])

                was = assets(bia)[path]
                self.again(bia, rui, "--team-dies", step)
                wait_until(lambda path=path, was=was: self.shown(bia, path) == (was["what"], len(was["versions"])), 40, lambda path=path, was=was: f"the line was {was} and is {assets(bia).get(path)} after the start, {project(bia)}")
                self.sees_all(bia)
                press()
                bia.process.wait(20)
                self.assertIn(mine, [*self.binned().values(), *(file.read_text(encoding="utf-8") for file in self.game(bia).glob("*.png"))])
                self.again(bia, rui)
                self.sees_all(rui, bia)
                now = self.shown(bia, path)[0]
                if now and (now != "same" or deed == "delete"):
                    press()
                    self.ends(bia, done=1, failed=0)
                there = {file.name: file.read_text(encoding="utf-8") for file in self.game(bia).glob("*.png") if file.name not in ("a.png", "b.png")}
                wanted, binned = ends(path, mine, theirs)
                self.assertEqual((there, set(self.binned().values()), self.parts(bia)), (wanted, binned, []))
                self.sees_all(bia)
                self.until(bia, {})
                if deed == "delete":
                    self.until(rui, {path: "deleted"})
                    self.does(rui, "delete-too", self.files(rui, path))
                if deed == "take-both":
                    self.until(rui, {name: "behind" if name == path else "not-here" for name in there})
                self.get(rui, "")
                self.ends(rui)
                self.until(rui, {})
                self.sees_all(rui)  # the look misses the loss of a file that it has never seen, see files-state.md
                for pc in (rui, bia):  # the next step begins without it
                    for name in there:
                        (self.game(pc) / name).unlink(missing_ok=True)
                self.sees_all(rui, bia)
                self.does(bia, "delete", self.files(bia, *there))
                for pc in (rui, bia):
                    self.until(pc, {})
                for file in (self.place / "bin").glob("*"):
                    file.unlink()

    def shown(self, pc, path):
        line = assets(pc).get(path, {"what": "", "versions": []})
        return line["what"], len(line["versions"])

    def both_have(self, rui, bia, i):
        for pc in (rui, bia):
            self.write(pc, **{f"k{i}": f"bia-{i}"})
        for pc in (rui, bia):
            wait_until(lambda pc=pc: assets(pc).get(f"k{i}.png", {}).get("what") == "same", 10, "they never had the same")
        self.sees_all(rui, bia)
        return f"k{i}.png"

    def both_changed(self, rui, bia, i):
        self.differ(rui, bia, **{f"k{i}": i})
        return f"k{i}.png"

    def test_delete(self):
        self.dies("delete", ("held", "second name", "bin", "put", "took"), self.both_have, lambda path, mine, theirs: ({}, {mine}))

    def test_rename(self):
        def ready(rui, bia, i):
            old = self.game(rui) / self.both_have(rui, bia, i)
            old.rename(old.with_name(f"new{i}.png"))
            self.until(bia, {f"new{i}.png": "renamed"})
            return f"new{i}.png"
        self.dies("rename-too", ("held", "put", "took"), ready, lambda path, mine, theirs: ({path: mine}, set()))


class KilledAtATake(Killed):
    test_delete = test_rename = None

    def test_take(self):
        self.dies("take", ("whole", "held", "second name", "bin", "put", "took"), self.both_changed, lambda path, mine, theirs: ({path: theirs}, {mine}))

    def test_take_both(self):
        def ends(path, mine, theirs):
            return {path: mine, f"{path[:-4]} (Rui {content(theirs)[:4]}).png": theirs}, set()
        self.dies("take-both", ("whole", "held", "put", "took"), self.both_changed, ends)


if __name__ == "__main__":
    unittest.main()
