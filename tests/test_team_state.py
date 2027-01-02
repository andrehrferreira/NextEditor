"""Which version of an asset is the newest, and how the PCs of a team agree on it: src/nexthost/team/state.cpp and records.cpp, without a network.

The random parts have a fixed seed, so that the suite is never red by luck. TEAM_STATE_SEED=random takes one by chance and prints it, and with a
number that one is done again.
"""

from concurrent.futures import ThreadPoolExecutor
import json
import os
import random
import re
import subprocess
import sys
import time
import unittest

from editor import FOLDERS, ROOT, remove

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

SOURCES = ["tests/team_state_probe.cpp", "src/nexthost/team/state.cpp", "src/nexthost/team/records.cpp", "src/nexthost/team/rules.cpp", "src/platform/files.cpp", "src/platform/key_files.cpp"]
STATE, RECORDS = SOURCES[1:3]
FLAGS = ["-target", "x86_64-windows-gnu", "-std=c++23", "-O2", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann"]
LIBRARIES = ["-luser32", "-lshell32", "-lole32", "-ladvapi32", "-lbcrypt"]
BUILT = FOLDERS / f"team-state-{os.getpid()}"
RUNS, PARTS = 10_000, 10


def zig(*arguments):
    made = subprocess.run([find_zig(), "c++", *map(str, arguments)], cwd=ROOT, capture_output=True, encoding="utf-8", errors="replace")
    if made.returncode:
        raise RuntimeError("the program of this test was not built:\n" + made.stderr[:3000])


def object_of(source):
    return BUILT / (source.replace("/", "-") + ".o")


def setUpModule():
    BUILT.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor() as pool:
        list(pool.map(lambda source: zig("-c", source, *FLAGS, "-o", object_of(source)), SOURCES))
    zig(*map(object_of, SOURCES), *FLAGS[:2], *LIBRARIES, "-o", BUILT / "probe.exe")


def tearDownModule():
    remove(BUILT)


def ask(name, probe="probe.exe", **question):
    file = BUILT / f"{name}.json"
    file.write_text(json.dumps(question), encoding="utf-8")
    said = subprocess.run([BUILT / probe, file], capture_output=True, encoding="utf-8", timeout=100)
    if said.returncode:
        raise RuntimeError(f"the program ended with {said.returncode:#x}: {question if len(str(question)) < 300 else name}")
    return json.loads(said.stdout)


def story(*steps, probe="probe.exe", name="story"):
    return ask(name, probe, deed="story", steps=steps)


D = "art/door.fbx"
RESTORED = (["A", "changed", D, "1"], ["A", "meet", "B"], ["A", "save"], ["A", "changed", D, "2"], ["A", "meet", "B"], ["A", "restore"], ["A", "changed", D, "3"], ["A", "meet", "B"], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
RESTORED_FURTHER = (*RESTORED[:4], ["A", "changed", D, "2b"], *RESTORED[4:])
# B made its change from a change that A does not know any more, and A gives the same number to another one
RESTORED_BUILT_ON = (*RESTORED[:5], ["B", "took", D, "2"], ["B", "changed", D, "4"], *RESTORED[5:])
RESTORED_SAME = (*RESTORED[:6], ["A", "changed", D, "2", 5], ["A", "meet", "B"], ["A", "have", "B"])
MADE_BY_TWO = (["A", "changed", D, "1"], ["C", "changed", D, "1"], ["A", "meet", "B"], ["C", "meet", "B"], ["B", "changed", D, "1"], ["B", "deleted", D], ["B", "see"], ["B", "meet", "A"], ["A", "see"])
MET_WITH_THE_SAME = (["A", "changed", D, "1"], ["B", "changed", D, "1"], ["A", "meet", "B"])
STARTED_ANEW = (["A", "deleted", D], ["A", "renamed", D, "art/gate.fbx"])
SEEDS_OF_BEFORE = (549081081114, 7000000361, 7004000517, 31007006041, 82012006513, 155003002669, 300003001137)
SCALE = 1 << 24  # a count has the mark of its change in its last bits
# 17 versions of one PC that do not know of each other: what it counted for others is invented
MANY_OF_ONE = [{"path": D, "id": "ab" * 32, "size": 1, "versions": {"3.1": 1 << 24, f"{i}.1": 1 << 24}, "by": "3.1", "time": 1, "sign": "x"} for i in range(4, 21)]


def seed_of_run():
    wanted = os.environ.get("TEAM_STATE_SEED", "953638937197")
    seed = int.from_bytes(os.urandom(5), "big") if wanted == "random" else int(wanted)
    print(f"seed {seed}", flush=True)
    return seed


class Team(unittest.TestCase):
    """What random changes, deletes, renames and losses of messages give."""

    def test_five_states_end_equal(self):
        seed = seed_of_run()
        each = RUNS // PARTS
        with ThreadPoolExecutor(4) as pool:
            said = list(pool.map(lambda part: ask(f"part{part}", deed="simulate", seed=seed + part * each, runs=each), range(PARTS)))
        self.assertEqual([part["problem"] for part in said], [""] * PARTS, said)
        self.assertGreater(sum(part["changes"] for part in said), RUNS * 15)
        self.assertGreater(sum(part["conflicts"] for part in said), RUNS)
        self.assertGreater(sum(part["taken out"] for part in said), RUNS / 10)

    def test_seeds_that_were_red(self):
        for seed in SEEDS_OF_BEFORE:
            self.assertEqual(ask(f"seed{seed}", deed="simulate", seed=seed, runs=1)["problem"], "", seed)

    def test_a_hundred_thousand(self):
        few, said, again = (ask("many", deed="many", count=count) for count in (10_000, 100_000, 10_000))
        print(json.dumps(said), flush=True)
        for meeting in ("halves", "empty"):
            self.assertTrue(said[meeting]["equal"])
            self.assertEqual(said[meeting]["count"], 100_000)
            # Ten times as many take about 12 times as long, and 100 times if each one looked at all. The seconds themselves say nothing:
            # the same work took from 1 to 4 of them, as other programs used the memory.
            self.assertLess(said[meeting]["seconds"], 35 * max(0.05, few[meeting]["seconds"], again[meeting]["seconds"]))
        for meeting in ("one", "one the other way"):
            self.assertTrue(said[meeting]["equal"])
            self.assertLess(said[meeting]["bytes"], 20_000)
        self.assertLess(said["nothing"]["bytes"], 5_000)
        self.assertTrue(said["disk"]["equal"])
        self.assertEqual((said["have"]["equal"], said["lines"]["count"]), (True, 100_000))

    def test_random_bytes(self):
        seed = seed_of_run()
        with ThreadPoolExecutor(4) as pool:
            for said in pool.map(lambda part: ask(f"harm{part}", deed="harm", seed=seed + part, runs=40_000), range(4)):
                self.assertTrue(said["whole"])
                self.assertGreater(said["parsed"], 40_000)


class Stories(unittest.TestCase):
    """What the person of each PC sees."""

    def test_newer_and_older(self):
        said = story(["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "see"], ["B", "took", D, "1"], ["B", "changed", D, "2"], ["B", "meet", "A"], ["A", "see"], ["B", "see"])
        self.assertEqual(said, [{D: ["not here", ["A"]]}, {D: ["behind", ["B"]]}, {D: ["same", ["B"]]}])

    def test_both_changed_it(self):
        start = (["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "took", D, "1"], ["A", "changed", D, "2"], ["B", "changed", D, "3"], ["A", "meet", "B"], ["A", "meet", "C"], ["C", "see"], ["A", "see"])
        both = {D: ["both", ["B", "A"]]}  # the later one first
        end = (["A", "meet", "B"], ["B", "meet", "C"], ["A", "see"], ["B", "see"], ["C", "see"])
        self.assertEqual(story(*start, ["A", "took", D, "3"], *end), [both, both, {D: ["same", ["A"]]}, {D: ["same", ["A"]]}, {D: ["not here", ["A"]]}])
        self.assertEqual(story(*start, ["A", "newest", D, "2"], *end), [both, both, {D: ["same", ["A"]]}, {D: ["behind", ["A"]]}, {D: ["not here", ["A"]]}])
        # a third one chooses for itself and decides nothing for the others
        self.assertEqual(story(*start, ["C", "took", D, "2"], ["C", "took", D, "3"], *end), [both, both, both, both, both])

    def test_the_same_change_by_two_is_no_conflict(self):
        said = story(["A", "changed", D, "1"], ["B", "changed", D, "1"], ["A", "meet", "B"], ["A", "see"], ["A", "changed", D, "2"], ["A", "meet", "B"], ["B", "see"])
        self.assertEqual(said, [{D: ["same", ["B"]]}, {D: ["behind", ["A"]]}])
        # B puts a file in its place that two have made, and its deletion knows of both
        self.assertEqual(story(*MADE_BY_TWO), [{}, {D: ["deleted", ["B"]]}])

    def test_deleted(self):
        start = (["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "took", D, "1"])
        gone = (*start, ["A", "deleted", D], ["A", "meet", "B"], ["B", "see"])
        self.assertEqual(story(*gone, ["B", "took", D, ""], ["B", "see"]), [{D: ["deleted", ["A"]]}, {}])
        self.assertEqual(story(*gone, ["B", "newest", D, "1"], ["A", "meet", "B"], ["A", "see"])[1:], [{D: ["not here", ["B"]]}])
        # one that was away does not bring it back
        self.assertEqual(story(["A", "changed", D, "1"], ["A", "meet", "C"], ["A", "deleted", D], ["C", "meet", "A"], ["A", "see"], ["C", "see"]), [{}, {}])
        # the change wins
        self.assertEqual(story(*start, ["A", "deleted", D], ["B", "changed", D, "2"], ["A", "meet", "B"], ["A", "see"], ["B", "see"]), [{D: ["not here", ["B"]]}, {D: ["same", ["B"]]}])
        # a pull of git took it, which is no deletion
        self.assertEqual(story(*start, ["B", "lost", D], ["B", "see"], ["B", "lost with", "1"], ["B", "meet", "A"], ["A", "see"]), [{D: ["not here", ["A"]]}, D, {D: ["same", ["A"]]}])

    def test_renamed(self):
        said = story(["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "took", D, "1"], ["A", "renamed", D, "art/gate.fbx"], ["A", "meet", "B"], ["B", "see"], ["B", "took", D, ""], ["B", "took", "art/gate.fbx", "1"], ["B", "see"])
        self.assertEqual(said, [2, {"art/gate.fbx": ["renamed", ["A"], D]}, {"art/gate.fbx": ["same", ["A"]]}])

    def test_a_start_before_the_others_are_met(self):
        """Two made the same. One deletes or renames it, and the other looks at its files anew before it hears of that: that is no change."""
        gate = "art/gate.fbx"
        for which in (0, 1):
            end = (STARTED_ANEW[which], ["B", "changed", D, "1"], ["B", "heads", D], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
            said = story(*MET_WITH_THE_SAME, *end)[-3:]
            self.assertEqual(said, [[2, {}, {D: ["deleted", ["A"]]}], [2, {gate: ["same", ["A"]]}, {gate: ["renamed", ["A"], D]}]][which])
        # one of the two versions is gone by then, as somebody deleted it who did not know of the other, and deletes that one too
        late = (["A", "changed", D, "1"], ["B", "changed", D, "1"], ["A", "meet", "C"], ["C", "took", D, "1"], ["C", "deleted", D], ["A", "meet", "B"], ["C", "meet", "B"])
        said = story(*late, ["B", "heads", D], ["B", "changed", D, "1"], ["B", "heads", D], ["A", "meet", "C"], ["A", "deleted", D], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
        self.assertEqual(said, [2, 2, {}, {D: ["deleted", ["A"]]}])

    def test_a_change_before_the_others_are_met(self):
        """The work of a person that nobody knows of wins over a deletion, also when the line of it is lost."""
        for gone in STARTED_ANEW:
            said = story(*MET_WITH_THE_SAME, gone, ["B", "changed", D, "2"], ["A", "meet", "B"], ["A", "see"], ["B", "see"])[-2:]
            self.assertEqual([each[D] for each in said], [["not here", ["B"]], ["same", ["B"]]])
        text = story(*MET_WITH_THE_SAME, ["B", "changed", D, "2"], ["B", "text"])[-1]
        broken = "".join(line for line in text.splitlines(keepends=True) if '"by":"2.' not in line)
        self.assertNotEqual(broken, text)
        said = story(*MET_WITH_THE_SAME, STARTED_ANEW[0], ["B", "load", broken], ["B", "changed", D, "2"], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
        self.assertEqual(said, [False, {D: ["not here", ["B"]]}, {D: ["same", ["B"]]}])

    def test_who_only_gets(self):
        said = story(["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "may not change"], ["B", "took", D, "1"], ["B", "changed", D, "2"], ["B", "see"], ["B", "newest", D, "2"], ["B", "meet", "A"], ["A", "heads", D], ["B", "took", D, "1"], ["B", "see"])
        self.assertEqual(said, [{D: ["only here", ["A"]]}, {"problem": "this person may not change the project"}, 1, {D: ["same", ["A"]]}])

    def test_somebody_was_taken_out(self):
        said = story(["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "sign again", "A"], ["B", "see"], ["C", "sign again", "A"], ["B", "meet", "C"], ["C", "see"])
        self.assertEqual(said, [1, {D: ["not here", ["B"]]}, 0, {D: ["not here", ["B"]]}])
        # with a version of B beside it both stay, and the person chooses
        said = story(["A", "changed", D, "1"], ["B", "changed", D, "2"], ["A", "meet", "B"], ["B", "sign again", "A"], ["B", "see"], ["B", "sign again", "A"])
        self.assertEqual(said, [1, {D: ["both", ["B", "B"]]}, 0])
        # who only gets cannot sign it, and keeps it
        self.assertEqual(story(["A", "changed", D, "1"], ["A", "meet", "B"], ["B", "may not change"], ["B", "sign again", "A"], ["B", "see"]), [0, {D: ["not here", ["A"]]}])

    def test_several_sign_again_what_somebody_left(self):
        start = (["A", "changed", D, "1"], *(["A", "meet", each] for each in "BCD"), ["C", "took", D, "1"])
        said = story(*start, ["B", "sign again", "A"], ["C", "sign again", "A"], ["B", "meet", "C"], ["B", "heads", D], ["C", "heads", D], ["B", "see"], ["C", "see"])
        self.assertEqual(said[:4], [1, 1, 1, 1])
        self.assertEqual((said[4][D][0], said[5][D][0], said[4][D][1]), ("not here", "same", said[5][D][1]))
        # D was off: C changed it on top of what B signed, and that is newer than what D signs now
        late = (*start, ["B", "sign again", "A"], ["C", "sign again", "A"], ["B", "meet", "C"], ["C", "changed", D, "2"], ["D", "sign again", "A"], ["D", "meet", "C"], ["D", "heads", D], ["D", "see"], ["C", "see"])
        self.assertEqual(story(*late), [1, 1, 1, 1,{D: ["not here", ["C"]]}, {D: ["same", ["C"]]}])

    def test_large_and_small_letters(self):
        said = story(["A", "changed", "Art/Ä.png", "1"], ["B", "changed", "art/ä.png", "2"], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
        differs = "it differs from {} only by large and small letters"
        self.assertEqual(said[0], {"Art/Ä.png": ["same", ["A"]], "art/ä.png": ["not here", ["B"], differs.format("Art/Ä.png")]})
        self.assertEqual(said[1], {"Art/Ä.png": ["not here", ["A"], differs.format("art/ä.png")], "art/ä.png": ["same", ["B"]]})

    def test_a_state_of_before(self):
        """It counts the same numbers again. Both changes stay, and the person chooses."""
        for steps in (RESTORED, RESTORED_FURTHER, RESTORED_BUILT_ON):
            said = story(*steps)
            self.assertEqual([said[0], *(line[D][0] for line in said[1:])], [True, "both", "both"])
        # the same content again is no conflict: the same one of the two records stays at both
        self.assertEqual(story(*RESTORED_SAME, ["B", "see"]), [True, [True, [D]], {D: ["not here", ["A"]]}])
        # seed 300003001137: it made "3" and deleted it, and the team has its deletion of before. Without the deletion "3" stays
        start = (["A", "save"], ["A", "changed", D, "1"], ["A", "changed", D, "2"], ["A", "deleted", D], ["A", "meet", "B"], ["A", "restore"], ["A", "changed", D, "3"])
        end = (["A", "meet", "B"], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
        self.assertEqual(story(*start, ["A", "deleted", D], *end), [True, {}, {}])
        self.assertEqual(story(*start, *end), [True, {D: ["same", ["A"]]}, {D: ["not here", ["A"]]}])

    def test_another_folder(self):
        """A clone in another folder has an older file. It is not told as the newest, and the one of now is the same."""
        start = (["A", "changed", D, "1"], ["A", "changed", D, "2"], ["A", "meet", "B"], ["B", "took", D, "2"], ["A", "another folder"], ["A", "see"])
        said = story(*start, ["A", "changed", D, "1"], ["A", "meet", "B"], ["A", "see"], ["B", "see"])
        self.assertEqual(said, [{D: ["not here", ["A"]]}, {D: ["both", ["A", "A"]]}, {D: ["both", ["A", "A"]]}])
        self.assertEqual(story(*start, ["A", "changed", D, "2"], ["A", "heads", D], ["A", "see"])[1:], [1, {D: ["same", ["A"]]}])

    def test_a_change_that_nobody_has(self):
        """The line of a change was broken on the disk: it says both and not behind, and the change is told again."""
        text = story(["B", "changed", D, "1"], ["B", "meet", "A"], ["A", "took", D, "1"], ["B", "changed", D, "2"], ["B", "meet", "A"], ["A", "changed", D, "3"], ["A", "text"])[0]
        lines = text.splitlines(keepends=True)
        broken = "".join(line for line in lines if '"by":"1.' not in line)
        self.assertEqual(len(broken.splitlines()), len(lines) - 1)
        said = story(["B", "changed", D, "1"], ["B", "changed", D, "2"], ["B", "meet", "C"], ["A", "load", broken], ["A", "see"], ["A", "changed", D, "3"], ["A", "heads", D])
        self.assertEqual((said[0], said[1][D][0], said[2]), (False, "both", 2))

    def test_a_state_that_is_not_whole(self):
        text = story(["A", "changed", D, "1"], ["A", "changed", "b.png", "2"], ["A", "text"])[0]
        lines = text.splitlines(keepends=True)
        self.assertEqual(len(lines), 6)
        for wrong in ("", text[:-20], "".join(lines[:2] + lines[3:]), "".join(lines[:-1]), text.replace('"here"', '"hare"'), text.replace("first-commit", "another"), "[]\n" + text, "{}\n" * 3):
            said = story(["A", "load", wrong], ["A", "changed", D, "3"], ["A", "text"])
            self.assertFalse(said[0], wrong)
            self.assertGreater(len(json.loads(said[1].splitlines()[0])["lives"]), 1)
        self.assertTrue(story(["A", "load", text])[0])

    def test_what_is_whole_here(self):
        start = (["A", "changed", "a.png", "1"], ["A", "changed", "b.png", "2"], ["A", "changed", "c.png", "3"], ["A", "meet", "B"], ["B", "took", "b.png", "2"])
        self.assertEqual(story(*start, ["A", "have", "B"], ["B", "have", "A"]), [[True, ["a.png", "b.png", "c.png"]], [True, ["b.png"]]])
        self.assertEqual(story(*start, ["B", "changed", "d.png", "4"], ["A", "have", "B"]), [[False, []]])

    def test_what_is_refused(self):
        good = {"path": D, "id": "ab" * 32, "size": 1, "versions": {"2.7": SCALE}, "by": "2.7", "time": 1, "sign": "pc2-0"}
        said = story(["A", "receive", {"records": [good, 5]}])[0]
        self.assertEqual((said["news"], said["refused"]), (0, [f"{D}: it is not signed by somebody who may change the project", "it is no record"]))
        # a record of another PC that is given on is good, and one that was changed on the way is not
        text = json.loads(story(["B", "changed", D, "1"], ["B", "text"])[0].splitlines()[1])
        self.assertEqual(story(["A", "receive", {"records": [text, text]}])[0]["news"], 1)
        self.assertEqual(story(["A", "receive", {"records": [text | {"size": 6}]}])[0]["news"], 0)


NAMED, WINDOWS, LETTER, HIDDEN, ENDS = "a name belongs to Windows", "a name is a short name of Windows", "the path has a letter that Windows does not allow", "the path has a letter that is not shown", "a name ends with a point or a space"
WRONG = {
    "": "the path is empty",
    "/a.png": "the path is not relative",
    "a//b.png": "the path is not relative",
    "a/": "the path is not relative",
    "../a.png": ENDS,
    "a/../b.png": ENDS,
    "a/..": ENDS,
    "./a.png": ENDS,
    "a./b.png": ENDS,
    "a.png.": ENDS,
    "a.png ": ENDS,
    "a /b.png": ENDS,
    "C:/a.png": LETTER,
    "a.png:hidden": LETTER,
    "a\\b.png": LETTER,
    "a?.png": LETTER,
    "a|b": LETTER,
    "a\n.png": HIDDEN,
    "a\0.png": HIDDEN,
    "a\x7f.png": HIDDEN,
    "a\x85.png": HIDDEN,
    "a\u202egnp.exe": HIDDEN,
    "a\u2067b.png": HIDDEN,
    **{name: NAMED for name in ("CON", "con.txt", "a/NUL.png", "aux /a.png".replace(" ", ""), "nul .png", "COM1.fbx", "lpt9", "com¹.png", "CONIN$", "prn/a.png")},
    "GIT~1/config.png": WINDOWS,
    "a/DOOR~12.FBX": WINDOWS,
    ".git/a.png": "a folder begins with a point",
    "a/.vs/b.png": "a folder begins with a point",
    ".gitignore": "the file belongs to git",
    "art/.GitIgnore": "the file belongs to git",
    ".gitattributes": "the file belongs to git",
    ".env": "the file is one for keys",
    "a/id_rsa": "the file is one for keys",
    "a/Server.PEM": "the file is one for keys",
    "é" * 241: "the path is too long",
}
GOOD = ["a.png", "art/Tür für uns/door (Bia 4f2a).fbx", "art/日本.png", "a/.hidden.png", "com10.png", "console.png", "a~b.png", "a/long name~1.png", "key.png", "é" * 240, "a..b.png", "environment/keyboard.png"]
NOT_ALLOWED = "{} runs by itself and is not allowed here"


PART = ("# NextEditor assets: shared by the network of the team", "# NextEditor assets end")


class Assets(unittest.TestCase):
    """Which files the .gitignore of a project calls assets, beside what git itself says."""

    def assets(self, *lines, paths):
        return ask("assets", deed="assets", gitignore="\n".join(lines) + "\n", paths=list(paths))

    def test_what_git_says(self):
        by_chance = random.Random(seed_of_run())
        folder = BUILT / "git"
        subprocess.run(["git", "init", "-q", folder], check=True, creationflags=subprocess.CREATE_NO_WINDOW)
        names = ["a", "b", "ab", "Ba", "a.png", "B.PNG", "a b.png", "[a].png", "é.png", "!a", "#b", "a-1", "x.fbx"]
        words = ["a", "b", "B", "*", "**", "?", "/", "/", "/**/", "**/", "/**", "*.png", ".png", "[ab]", "[!a]", "[^b]", "[a-c]", "[A-C]", "[]a]", "[[:alpha:]]", "[[:upper:]]", "[a", "\\*", "\\", "\\[", " ", "\\ ", "#", "!", "é", "x.fbx", "art"]
        found = 0
        for _ in range(300):
            paths = sorted({"/".join(by_chance.choice([*names, "art"]) for _ in range(by_chance.randint(1, 4))) for _ in range(60)})
            lines = [by_chance.choice(["", "", "!", "/"]) + "".join(by_chance.choice(words) for _ in range(by_chance.randint(1, 4))) + by_chance.choice(["", "", "/", "\r", "  "]) for _ in range(by_chance.randint(1, 5))]
            (folder / ".gitignore").write_bytes(("\n".join(lines) + "\n").encode())
            said = subprocess.run(["git", "-c", "core.ignorecase=true", "-c", "core.excludesFile=", "check-ignore", "--no-index", "-z", "--stdin"], cwd=folder, input="\0".join(paths).encode() + b"\0", capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
            self.assertIn(said.returncode, (0, 1), said.stderr)
            ignored = said.stdout.decode().split("\0")[:-1]
            found += len(ignored)
            self.assertEqual(self.assets(PART[0], *lines, PART[1], paths=paths), ignored, lines)
        self.assertGreater(found, 1000)

    def test_only_the_part_for_assets(self):
        paths = ["a.png", "art/b.fbx", "art/small/c.fbx", "art/keep/d.fbx", "build/e.png", "f.txt", "logo.png"]
        part = [PART[0], "*.png", "art/**", "!art/keep/", "!art/keep/**", PART[1]]
        self.assertEqual(self.assets("build/", *part, "!logo.png", paths=paths), ["a.png", "art/b.fbx", "art/small/c.fbx"])
        for broken in (["*.png"], part[:-1], [PART[0], *part], ["*.png", PART[1]]):
            self.assertIsNone(self.assets(*broken, paths=paths), broken)

    def test_a_line_that_asks_for_much_work(self):
        began = time.monotonic()
        self.assertEqual(self.assets(PART[0], "*a" * 100 + "b", "**/a*" * 50 + "b", PART[1], paths=["a" * 240, "a/" * 119 + "c"]), [])
        self.assertLess(time.monotonic() - began, 5)


class Refused(unittest.TestCase):
    """Paths, kinds and fields that another PC sends."""

    def ask(self, paths=(), records=(), beside=(), project="C:/p", allowed=()):
        return ask("paths", deed="paths", project=str(project), allowed=list(allowed), paths=list(paths), records=list(records), beside=list(beside))

    def test_paths(self):
        said = self.ask([*WRONG, *GOOD])["paths"]
        for (path, why), answer in zip([*WRONG.items(), *((path, "") for path in GOOD)], said, strict=True):
            with self.subTest(path=path):
                self.assertEqual(answer[0], why)
                if why:
                    self.assertEqual(answer[1], why)

    def test_kinds_and_places_of_this_pc(self):
        kinds = [".exe", ".dll", ".bat", ".cmd", ".ps1", ".lnk", ".js", ".vbs", ".py", ".scr", ".msi", ".com", ".hta", ".reg", ".jar"]
        said = self.ask([*(f"a/b.png{kind.upper()}" for kind in kinds), ".js", "a.py/b.png", "readme.txt", "é" * 235, "é" * 236], allowed=[])["paths"]
        self.assertEqual([each[0] for each in said], [""] * len(said))
        self.assertEqual([each[1] for each in said], [*(NOT_ALLOWED.format(kind) for kind in [*kinds, ".js"]), "", "it is not in what the project shares", "", "the path is too long with the folder of the project"])
        self.assertEqual([each[1] for each in self.ask(["a.PY", "a.exe"], allowed=[".py"])["paths"]], ["", NOT_ALLOWED.format(".exe")])

    def test_links(self):
        project = BUILT / "project"
        (project / "real").mkdir(parents=True)
        (BUILT / "outside").mkdir()
        (project / "real" / "a.png").write_bytes(b"a")
        subprocess.run(["cmd", "/c", "mklink", "/J", str(project / "real" / "junction"), str(BUILT / "outside")], check=True, capture_output=True)
        said = self.ask(["real/a.png", "real/junction/a.png", "real/junction", "real/new/a.png"], project=project.as_posix())["paths"]
        self.assertEqual([each[2] for each in said], [False, True, True, False])

    def test_fields(self):
        good = {"path": D, "id": "ab" * 32, "size": 5, "versions": {"3.5": 7 * SCALE, "5.1": 2 * SCALE + 1}, "by": "3.5", "time": 9, "from": "a.png", "sign": "x"}
        signed_again = {"versions": {"5.1": SCALE}}  # who signs did not change it
        self.assertEqual(self.ask(records=[good, {key: value for key, value in good.items() if key not in ("id", "size", "from")}, good | signed_again])["records"], ["", "", ""])
        wrong = [{"path": 5}, {"path": "../a"}, {"id": "ab"}, {"id": "AB" * 32}, {"id": None}, {"size": -1}, {"size": 1.5}, {"size": 2**43}, {"size": "5"}, {"versions": {}}, {"versions": []}, {"versions": {"3.5": 0}}, {"versions": {"3.5": SCALE - 1}}]
        wrong += [{"versions": {"3.5": SCALE, key: SCALE}} for key in ("3", "03.5", "3.", ".5", "3.5 ", "+3.5", "-3.5", "4294967296.1", "a.b")]
        wrong += [{"versions": {"3.5": 2**53}}, {"versions": {"3.5": SCALE} | {f"4.{i}": SCALE for i in range(256)}}, {"by": "3"}, {"by": 3}, {"time": -1}, {"time": 1e9}, {"time": 2**60}]
        wrong += [{"from": D}, {"from": "/a"}, {"from": 1}, {"sign": ""}, {"sign": "a b"}, {"sign": "é"}, {"sign": "x" * 513}, {"sign": None}]
        for change, why in zip(wrong, self.ask(records=[good | each for each in wrong])["records"], strict=True):
            self.assertTrue(why, change)
        for key in ("path", "versions", "by", "time", "sign", "size"):
            self.assertTrue(self.ask(records=[{name: value for name, value in good.items() if name != key}])["records"][0], key)

    def test_what_is_signed_and_names(self):
        said = self.ask(beside=[["art/door.fbx", "Bia"], ["door", "../Bia: x"], ["a.b/door", "a\nb"], ["a.png", "é" * 90]])
        self.assertTrue(said["differs"])
        self.assertEqual(said["beside"], ["art/door (Bia 4f2a).fbx", "door (.._Bia_ x 4f2a)", "a.b/door (a_b 4f2a)", f"a ({'é' * 40} 4f2a).png"])
        self.assertEqual([each[0] for each in self.ask(said["beside"])["paths"]], [""] * 4)

    def test_the_words_of_the_rule_for_keys(self):
        """records.cpp asks the slow rule only for names with one of its words, so it has to have them all."""
        rule = "".join(re.findall(r'R"\((.*)\)"', (ROOT / "src/platform/key_files.cpp").read_text(encoding="utf-8")))
        words = re.findall(r'"([^"]+)"', re.search(r"kKeyWords = \{(.*?)\};", (ROOT / RECORDS).read_text(encoding="utf-8"), re.S)[1])
        beside = {"example", "sample", "template", "dist", "rsa", "dsa", "ecdsa", "ed", "sk", "json", "ml", "ya", "toml", "db", "dat", "data", "client", "service", "git", "rc", "ss", "w"}
        found = {word for word in re.findall(r"[a-z]{2,}", rule)}
        self.assertGreater(len(found), 40)
        self.assertEqual({word for word in found - beside if not any(key in word or word in key for key in words)}, set())


SIMULATED = {"deed": "simulate", "seed": 1, "runs": 400}
ABSORBS = "if (head.record.id == entry.mine.id) entry.mine.versions.Join(head.record.versions);"
# the part that is taken out, and what stands there then
PARTS_OF_STATE = {
    "the same content of two is known to both": (ABSORBS, "(void)head;"),
    "the choice against an own change is told": ("if (isAgainstOurs && m_mayChange)", "if (isAgainstOurs && !m_mayChange)"),
    "who signs again counts nothing": ("record.by = Me(), record.sign = m_means", "record.by = Me(), record.versions.Set(Me(), NextCount(record.versions.Of(Me()), record.id)), record.sign = m_means"),
    "everywhere the same one of two stays": ("return place(one) < place(other);", "return true;"),
    "who was taken out comes last": ("std::tuple(m_removed.contains(head.record.by.pc), ", "std::tuple("),
    "an older version goes": ("if (isOlder) digest -= head.mark.first;\n        return isOlder;", "return isOlder && false;"),
    "the digest forgets an older one": ("if (isOlder) digest -= head.mark.first;", ""),
    "the newest counts above all": ("all.Join(head.record.versions);", "(void)head;"),
    "no clock decides": ("const bool isOlder = record.versions.Covers(head.record.versions)", "const bool isOlder = record.time > head.record.time"),
    "a lost state is somebody new": ("uint32_t life = m_means.random();", "uint32_t life = 7;"),
    "asks for what it does not have": ("if (!missing.empty()) asks", "if (missing.empty()) asks"),
}


class Guards(unittest.TestCase):
    """The tests see it when a part is missing."""

    def without(self, name, source, old, new):
        text = (ROOT / source).read_text(encoding="utf-8")
        self.assertEqual(text.count(old), 1, f"{name}: the part is written in another way now")
        file = BUILT / f"{name}.cpp"
        file.write_text(text.replace(old, new), encoding="utf-8")
        zig("-c", file, *FLAGS, "-o", BUILT / f"{name}.o")
        zig(*(object_of(each) for each in SOURCES if each != source), BUILT / f"{name}.o", *FLAGS[:2], *LIBRARIES, "-o", BUILT / f"{name}.exe")
        return f"{name}.exe"

    def test_random_changes_need_each_part(self):
        def problem(part):
            name, (old, new) = part
            return name, ask(name, self.without(name, STATE, old, new), **SIMULATED)["problem"]

        self.assertEqual(ask("whole", **SIMULATED)["problem"], "")
        with ThreadPoolExecutor(6) as pool:
            for name, said in pool.map(problem, PARTS_OF_STATE.items()):
                print(f"without '{name}': {said[:90]}", flush=True)
                self.assertTrue(said, name)

    def test_stories_need_each_part(self):
        def counted():
            probe = self.without("counted twice", STATE, "if (!Knows(entry.mine.versions.Of(me), said) && ", "if (false && ")
            return story(*RESTORED_FURTHER, probe=probe, name="counted")[1][D][0] != "both"

        def same_counts():
            probe = self.without("same counts", STATE, "isSame ? head.record.id == record.id && IsBefore(head, now) : ", "")
            return not story(*RESTORED_SAME, probe=probe, name="same")[1][0]

        def made_by_two():
            probe = self.without("made by two", STATE, "        JoinEqual(*entry);\n        return {};", "        return {};")
            return story(*MADE_BY_TWO, probe=probe, name="two") != [{}, {D: ["deleted", ["B"]]}]

        def marks():
            probe = self.without("marks", RECORDS, "| (mark >> (64 - kMarkBits)) | 1", "| 1")
            return story(*RESTORED_BUILT_ON, probe=probe, name="marks")[1][D][0] == "behind"

        def signed():
            probe = self.without("signature", STATE, "if (!isOurs && !m_means.check(record, bytes))", "if (false)")
            return story(["A", "receive", {"records": [MANY_OF_ONE[0]]}], probe=probe, name="signed")[0]["news"] == 1

        def lengths():
            probe = self.without("length", RECORDS, "    for (int shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(text.size() >> shift & 0xFF);\n", "")
            return not ask("lengths", probe, deed="paths", project="C:/p", allowed=[], paths=[], records=[], beside=[])["differs"]

        def limit():
            step = ["A", "receive", {"records": MANY_OF_ONE}]
            unsigned = ("if (!isOurs && !m_means.check(record, bytes))", "if (false)")
            text = (ROOT / STATE).read_text(encoding="utf-8")
            self.assertEqual(text.count(unsigned[0]), 1)
            return story(step, probe=self.without("no limit", STATE, unsigned[0], unsigned[1]), name="limit")[0]["refused"] == [f"{D}: one PC has too many versions of it"]

        with ThreadPoolExecutor(6) as pool:
            for case in [pool.submit(each) for each in (counted, same_counts, made_by_two, marks, signed, lengths, limit)]:
                self.assertTrue(case.result())


if __name__ == "__main__":
    unittest.main()
