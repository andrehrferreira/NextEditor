"""Checks the file with what a colleague asks a service of this PC for: what it may have, how much it takes, and that a key, an address, a
model or a path in it refuses the whole work. No network and no host: a small program asks src/nexthost/services/lent_work.cpp.

python scripts/test.py lent_work
"""
import json
import shutil
import subprocess
import unittest

from editor import ROOT
from test_rulebook import zig

PLACE = ROOT / "zig-out/tests/lent-work-probe"
SOURCES = [
    "tests/lent_work_probe.cpp", *(f"src/nexthost/services/{name}.cpp" for name in ("lent_work", "work_checks", "questions", "replies", "file_kinds")),
    *(f"src/platform/{name}.cpp" for name in ("files", "json_text", "secrets"))]
KINDS = ["image", "model-3d", "speech", "sound", "chat", "judge"]
IMAGE = {"prompt": "a red door", "format": "png", "count": 3}
WORKS = {
    "image": IMAGE, "model-3d": {"prompt": "a chair", "format": "glb"}, "speech": {"prompt": "Good morning", "format": "mp3", "voice": "abc-1"},
    "sound": {"prompt": "rain", "format": "mp3", "seconds": 2.5}, "chat": {"prompt": "Is it right?", "files": [{"name": "src/a.cpp", "text": "int a;"}], "mostWritten": 900},
    "judge": {"prompt": "a mail", "questions": ["Is it kind?", "Is it short?"], "options": ["yes", "no"]}}


class LentWorkTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(PLACE, ignore_errors=True)
        PLACE.mkdir(parents=True)
        cls.probe = PLACE / "probe.exe"
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann", *SOURCES, "-lcrypt32", "-o", cls.probe], cwd=ROOT, check=True)

    def read(self, kind, work, pictures=0):
        file = PLACE / f"{self._testMethodName}.json"
        text = work if isinstance(work, str) else json.dumps(work)
        file.write_text(json.dumps([{"kind": KINDS.index(kind), "pictures": pictures, "text": text}]), encoding="utf-8")
        return json.loads(subprocess.run([self.probe, file], capture_output=True, check=True).stdout)[0]

    def refused(self, kind, work, word="", pictures=0):
        answer = self.read(kind, work, pictures)
        self.assertIn(word, answer.get("why", ""), answer)
        self.assertNotIn("again", answer)

    def test_every_kind_is_the_same_after_it_was_written_again(self):
        for kind, work in WORKS.items():
            with self.subTest(kind):
                again = self.read(kind, work)
                self.assertEqual({name: value for name, value in json.loads(again["again"]).items() if name in work}, work)
                self.assertEqual(self.read(kind, again["again"]), again)

    def test_the_most_is_counted_from_the_work(self):
        self.assertEqual([self.read(kind, WORKS[kind])["most"] for kind in ("image", "model-3d", "judge")], [3, 1, 2])
        words = self.read("chat", WORKS["chat"])["most"]
        self.assertGreater(words, 900)
        self.assertGreater(self.read("chat", {"prompt": "Is it right?"})["most"], 16000)

    def test_a_member_that_is_not_known_refuses_all_of_it(self):
        for name in ("model", "address", "key", "headers", "from", "kind", "service"):
            for kind, work in WORKS.items():
                with self.subTest((kind, name)):
                    self.refused(kind, {**work, name: "x"}, "not known here")
        self.refused("image", {**IMAGE, "voice": "abc"}, "not known here")
        self.refused("chat", {"prompt": "a", "files": [{"name": "a", "text": "b", "path": "c"}]}, "not known here")

    def test_a_voice_that_is_a_path_is_refused(self):
        for voice in ("../user", "a/b", "a?b=c", "%2e%2e", "a b", "é", "a" * 201):
            with self.subTest(voice):
                self.refused("speech", {**WORKS["speech"], "voice": voice}, "only letters and digits")

    def test_words_that_look_like_a_key_are_refused(self):
        key = "sk-" + "proj-" + "a1B2c3D4" * 6
        self.refused("image", {**IMAGE, "prompt": f"write {key} on a door"}, "looks like a key")
        self.refused("chat", {"prompt": "a", "files": [{"name": "a.txt", "text": key}]}, "looks like a key")
        self.refused("chat", {"prompt": "a", "files": [{"name": key, "text": "a"}]}, "looks like a key")
        self.refused("chat", {"messages": [{"role": "user", "text": key}]}, "looks like a key")
        self.refused("judge", {"questions": [key]}, "looks like a key")

    def test_pictures_or_words_of_a_model_and_no_pictures_for_the_others(self):
        self.assertEqual(self.read("model-3d", {"format": "glb"}, pictures=2)["most"], 1)
        self.refused("model-3d", WORKS["model-3d"], "not both", pictures=1)
        self.refused("model-3d", {"format": "glb"}, "empty")
        for kind in ("speech", "sound", "chat", "judge"):
            with self.subTest(kind):
                self.refused(kind, WORKS[kind], "no pictures", pictures=1)

    def test_numbers_and_types(self):
        for change, word in (({"count": 0}, "from 1"), ({"count": 11}, "from 1 to 10"), ({"count": 4294967297}, "goes from"), ({"count": 1.5}, "`count`"), ({"count": "3"}, "`count`"), ({"prompt": ["a"]}, "`prompt`"), ({"format": "exe"}, ".png"), ({"format": ""}, ".png"), ({"size": "1024x1024/.."}, "1024x1024"), ({"prompt": ""}, "empty")):
            with self.subTest(change):
                self.refused("image", {**IMAGE, **change}, word)
        for seconds in (0.1, 31, -1):
            self.refused("sound", {**WORKS["sound"], "seconds": seconds}, "seconds")
        for written in (-1, 16001, 1e30, "9"):
            self.refused("chat", {**WORKS["chat"], "mostWritten": written}, "mostWritten")
        for text in ("", "{", "[]", "3", "null", '"a"'):
            self.refused("image", text, "cannot be read")

    def test_questions(self):
        for work, word in (({"questions": []}, "empty"), ({"questions": ["a", ""]}, "empty"), ({"questions": ["a"] * 51}, "50"), ({"questions": ["a"], "options": ["b"]}, "options"), ({"questions": ["a"], "levels": ["b"] * 11}, "levels"), ({"questions": ["a"], "options": ["b", "c"], "levels": ["b", "c"]}, "not both"), ({"questions": [1]}, "`questions`"), ({"questions": "a"}, "`questions`")):
            with self.subTest(work):
                self.refused("judge", work, word)

    def test_messages_of_a_program(self):
        talk = [{"role": role, "text": "a"} for role in ("system", "user", "assistant", "user")]
        self.assertEqual(json.loads(self.read("chat", {"messages": talk})["again"])["messages"], talk)
        self.refused("chat", {"messages": [{"role": "tool", "text": "a"}]}, "`messages`")
        self.refused("chat", {"messages": talk, "prompt": "a"}, "not both")
        self.refused("chat", {}, "empty")

    def test_too_many_words(self):
        half = "word " * 11000
        self.assertIn("most", self.read("chat", {"prompt": half}))
        self.refused("chat", {"prompt": half, "files": [{"name": "a", "text": half}]}, "96 KB")
        self.refused("chat", {"messages": [{"role": "user", "text": half}] * 2}, "96 KB")
        self.refused("chat", {"prompt": "a", "files": [{"name": str(each), "text": "a"} for each in range(21)]}, "20 files")
        self.refused("chat", " " * (1 << 20) + "{}", "too large")


if __name__ == "__main__":
    unittest.main()
