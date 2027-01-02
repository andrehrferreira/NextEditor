"""Checks what a service with a key makes for a colleague: nothing is paid for twice, whatever ends and whenever this computer falls, and
what is counted is never less than what may have been made. No network and no host: a small program runs src/nexthost/services/key_runs.cpp
with the true adapters, and the test gives it what the services answer.

python scripts/test.py lent_runs
"""
import json
import shutil
import subprocess
import unittest

from editor import ROOT
from fake_services import chat, decisions, glb, picture, png
from test_rulebook import zig

PLACE = ROOT / "zig-out/tests/lent-runs-probe"
SERVICES = ("key_runs", "jobs", "choices", "ceiling", "catalogue", "lent_work", "work_checks", "questions", "replies", "file_kinds", "project_files",
            "openai", "openrouter", "elevenlabs", "kimi", "jev", "meshy", "tripo", "router")
SOURCES = ["tests/lent_runs_probe.cpp", *(f"src/nexthost/services/{name}.cpp" for name in SERVICES), "src/nexthost/models/router_list.cpp",
           *(f"src/platform/{name}.cpp" for name in ("files", "json_text", "key_files", "secrets"))]
NOW = 1798632000  # a Wednesday
NONE, RUNS, MADE, FAILED = range(4)
IMAGE, MODEL, CHAT, JUDGE = "openai:image", "meshy:model-3d", "openrouter:chat", "jev:judge"
DOOR = {"prompt": "a red door", "format": "png"}
CHAIR = {"prompt": "a chair", "format": "glb"}


def answer(status, body, headers=None):
    return ["answer", status, headers or {}, body if isinstance(body, str) else json.dumps(body)]


def said(reply):
    """An answer of fake_services."""
    return answer(reply["status"], reply["body"])


def task(status, **more):
    return answer(200, {"id": "018a-7", "status": status, "task_error": None, "consumed_credits": 30, "output": None, **more})


def make(number, kind, work, most, pictures=()):
    return ["make", number, kind, json.dumps(work), [str(each) for each in pictures], most]


class LentRunsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(PLACE, ignore_errors=True)
        PLACE.mkdir(parents=True)
        cls.probe = PLACE / "probe.exe"
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann", *SOURCES, "-lcrypt32", "-o", cls.probe], cwd=ROOT, check=True)

    def setUp(self):
        self.place = PLACE / self._testMethodName
        self.place.mkdir()
        self.store = self.place / "store"
        (self.place / "door.glb").write_bytes(glb())
        (self.place / "door.png").write_bytes(png())

    def run_steps(self, *steps, copies=None, now=NOW):
        """The answers of the steps, without the one of the "open" before them."""
        steps = list(steps) if steps[0][0] == "open" else [["open", str(self.store)], *steps]
        file = self.place / "steps.json"
        file.write_text(json.dumps({"now": now, "steps": steps, **({"copies": str(copies)} if copies else {})}), encoding="utf-8")
        done = subprocess.run([self.probe, file], capture_output=True, timeout=120)
        self.assertEqual(done.returncode, 0, done.stderr)
        return json.loads(done.stdout)[1:]

    def kept(self, folder=None):
        return json.loads(((folder or self.store) / "lent/jobs.json").read_text(encoding="utf-8"))

    def made_model(self):
        return task("SUCCEEDED", output={"model_urls": {"glb": str(self.place / "door.glb")}})

    def paid(self, answers):
        """The requests that can cost something."""
        return [each for answer in answers if isinstance(answer, list) for each in answer if isinstance(each, dict) and each.get("method") == "POST"]

    # ─── Nothing twice ───────────────────────────────────────────────────

    def test_a_model_that_failed_at_the_service_is_not_asked_for_again(self):
        ends = {"failed": task("FAILED", task_error={"type": "internal_server_error", "message": "a fault at /srv/meshy"}),
                "no model": task("SUCCEEDED", output={}), "gone": answer(404, {"message": "no such task"}), "odd": answer(200, "what?")}
        for number, (name, end) in enumerate(ends.items(), 1):
            with self.subTest(name):
                looks = [["update", 30], end] if name in ("failed", "no model") else [each for _ in range(12) for each in (["update", 30], end)]
                answers = self.run_steps(make(number, MODEL, CHAIR, 1), ["update", 0], task("PENDING"), *looks, *[["update", 30]] * 8, ["look", number])
                self.assertEqual(len(self.paid(answers)), 1, answers)
                run = answers[-1]
                self.assertEqual((run["state"], run["used"], run["end"], run["files"]), (FAILED, 1, "failed", []))
                self.assertNotIn("/srv", json.dumps(run))

    def test_the_same_with_the_other_service_of_models(self):
        begun = answer(200, {"code": 0, "data": {"task_id": "123e-4", "status": "queued"}})
        failed = answer(200, {"code": 0, "data": {"task_id": "123e-4", "status": "failed"}})
        answers = self.run_steps(make(1, "tripo:model-3d", CHAIR, 1), ["update", 0], begun, ["update", 30], failed, *[["update", 30]] * 8, ["look", 1])
        self.assertEqual(len(self.paid(answers)), 1, answers)
        self.assertEqual((answers[-1]["state"], answers[-1]["used"]), (FAILED, 1))

    def test_a_fall_at_any_moment_pays_for_nothing_twice(self):
        """After each step and before each request the whole folder is copied. A host begins in each copy, and the whole story has no more
        requests that cost than what was asked for. So is a copy in which the disk has the ends of one moment and the jobs of the one before."""
        stories = {
            "model": (MODEL, CHAIR, 1, [task("PENDING"), task("IN_PROGRESS"), self.made_model()]),
            "model that failed": (MODEL, CHAIR, 1, [task("PENDING"), task("FAILED", task_error={"type": "x", "message": "y"})]),
            "pictures": (IMAGE, {**DOOR, "count": 3}, 3, [said(picture())] * 3),
            "question": (CHAT, {"prompt": "Is it right?"}, 90000, [said(chat("Yes"))])}
        for name, (kind, work, most, replies) in stories.items():
            count, copies = work.get("count", 1), self.place / f"copies-{name}"
            copies.mkdir()
            story = [each for reply in replies for each in (["update", 30], reply)]
            self.store = self.place / f"store-{name}"
            answers = self.run_steps(make(7, kind, work, most), *story, ["update", 30], ["look", 7], copies=copies)
            self.assertEqual(len(self.paid(answers)), count, answers)
            moments = sorted(copies.iterdir(), key=lambda each: int(each.name))
            self.assertGreater(len(moments), 2 * len(replies))
            # How many requests were out when each copy was made: the steps that are in it, and the one that is about to go.
            outs, sent = [], 0
            for step in [None, *answers]:
                posts = len(self.paid([step]))
                outs += [sent + 1] * posts + [sent] * (len(step) - posts if isinstance(step, list) and step and isinstance(step[0], dict) else 0)
                sent += posts
                outs.append(sent)
            self.assertEqual(len(outs), len(moments))
            for at, moment in enumerate(moments):
                before = [moment]
                if at:
                    mixed = copies / f"{moment.name}-torn"
                    shutil.copytree(moment, mixed)
                    shutil.copy(moments[at - 1] / "lent/jobs.json", mixed / "lent/jobs.json")
                    before.append(mixed)
                for folder in before:
                    with self.subTest((name, folder.name)):
                        # The jobs are on the disk before a request goes out, so in a torn copy the newest did not go.
                        out = outs[at] if folder is moment else outs[at - 1]
                        self.store = folder
                        rest = self.run_steps(["look", 7], ["update", 30])
                        again = len(self.paid(rest))
                        if again:
                            rest = self.run_steps(*[["update", 30]] * 4, ["look", 7])
                            again += len(self.paid(rest))
                        self.assertLessEqual(out + again, count)
                        after = self.run_steps(*[["update", 30]] * 3, ["look", 7])[-1]
                        if after["state"] == FAILED:
                            self.assertGreaterEqual(after["used"], out)

    def test_what_was_going_out_fails_and_counts_with_the_most(self):
        for number, (kind, work, most) in enumerate(((IMAGE, {**DOOR, "count": 3}, 3), (MODEL, CHAIR, 1)), 1):
            with self.subTest(kind):
                self.run_steps(make(number, kind, work, most), ["update", 0])
                answers = self.run_steps(["update", 30], ["update", 30], ["look", number])
                self.assertEqual(self.paid(answers), [])
                self.assertEqual((answers[-1]["state"], answers[-1]["used"]), (FAILED, most))
                self.assertIn("may have been made", answers[-1]["why"])

    def test_what_did_not_go_out_yet(self):
        self.run_steps(make(1, IMAGE, DOOR, 1), make(2, CHAT, {"prompt": "Is it right?", "files": [{"name": "a.cpp", "text": "int a;"}]}, 90000), make(3, MODEL, {"format": "glb"}, 1, [self.place / "door.png"]))
        answers = self.run_steps(["look", 1], ["update", 0], *[["look", number] for number in (1, 2, 3)])
        self.assertEqual((answers[0]["state"], answers[0]["used"]), (RUNS, 1))
        self.assertEqual([each["service"] for each in answers[1]], ["openai"])
        for run in answers[3:]:
            self.assertEqual((run["state"], run["used"], run["why"]), (FAILED, 0, "That PC started again before it was made"))

    def test_a_model_that_goes_on_there_is_looked_at_again(self):
        self.run_steps(make(1, MODEL, CHAIR, 1), ["update", 0], task("PENDING"), ["update", 1])
        answers = self.run_steps(["update", 30], self.made_model(), ["update", 30], ["look", 1])
        self.assertEqual([each["method"] for each in answers[0]], ["GET"])
        run = answers[-1]
        self.assertEqual((run["state"], run["used"], run["end"], run["line"]["cost"]), (MADE, 1, "made", "30 credits"))
        (path, end, size), = run["files"]
        self.assertEqual((end, size), (".glb", len(glb())))
        self.assertTrue(path.endswith("1/made.glb"), path)

    def test_a_number_that_is_known_makes_nothing_new(self):
        again = make(1, IMAGE, DOOR, 1)
        answers = self.run_steps(again, again, ["update", 0], again, said(picture()), ["update", 0], again, ["update", 30], ["look", 1])
        self.assertEqual(len(self.paid(answers)), 1)
        self.assertEqual(answers[-1]["state"], MADE)
        self.assertEqual(self.paid(self.run_steps(again, ["update", 30])), [])

    # ─── What is given back ──────────────────────────────────────────────

    def test_two_of_three_pictures(self):
        answers = self.run_steps(make(1, IMAGE, {**DOOR, "count": 3}, 3), ["update", 0], said(picture()), ["update", 1], said(picture()), ["update", 1], answer(400, {"error": {"message": "no more"}}), ["update", 1], ["look", 1])
        run = answers[-1]
        self.assertEqual((run["state"], len(run["files"]), run["why"], run["line"]["model"] != ""), (MADE, 2, "", True))
        self.assertGreaterEqual(run["used"], 2)

    def test_an_answer_is_a_file_and_no_word_of_it_stays_elsewhere(self):
        answers = self.run_steps(make(1, CHAT, {"prompt": "Is the lamp on?"}, 90000), ["update", 0], said(chat("It is glowing", cost=0.01)), ["update", 1], ["look", 1])
        run = answers[-1]
        self.assertEqual((run["state"], run["used"], run["line"]["tokensIn"], run["line"]["tokensOut"]), (MADE, 940, 900, 40))
        given = json.loads((self.store / "lent/1/answer.json").read_text(encoding="utf-8"))
        self.assertEqual(given, {"text": "It is glowing", "tokensIn": 900, "tokensOut": 40, "isCut": False})
        (self.store / "work.json").unlink()
        for file in self.store.rglob("*.json"):
            text = file.read_text(encoding="utf-8")
            self.assertNotIn("lamp", text, file)
            self.assertNotIn("glowing", "" if file.name == "answer.json" else text, file)

    def test_decisions(self):
        work = {"prompt": "a mail", "questions": ["Is it kind?", "Is it short?"]}
        body = decisions({"body": json.dumps({"questions": {"q1": {"type": "noul"}, "q2": {"type": "noul"}}})})["body"]
        answers = self.run_steps(make(1, JUDGE, work, 2), ["update", 0], answer(200, body), ["update", 1], ["look", 1])
        self.assertEqual(answers[-1]["used"], 2, answers[-1])

    def test_words_of_a_service_only_when_it_refused_the_work(self):
        answers = self.run_steps(
            make(1, IMAGE, DOOR, 1), ["update", 0], answer(400, {"error": {"message": "no doors here"}}), ["update", 0], ["look", 1],
            make(2, IMAGE, DOOR, 1), ["update", 0], answer(500, {"error": {"message": "fault of org-4711"}}), ["update", 9], ["look", 2],
            make(3, IMAGE, DOOR, 1), ["update", 0], answer(401, {"error": {"message": "wrong, org-4711"}}), ["update", 9], ["look", 3], ["told"])
        self.assertIn("no doors here", answers[4]["why"])
        self.assertNotIn("4711", json.dumps(answers))
        self.assertEqual([answers[at]["state"] for at in (4, 9, 14)], [FAILED] * 3)
        self.assertEqual(len(self.paid(answers)), 3)
        self.assertEqual(len(answers[-1]["told"]), 1) # the key is not taken, which the person of this computer hears

    # ─── What can be lent, and how much ──────────────────────────────────

    def test_no_login_and_no_script(self):
        every = self.run_steps(["all"])[0]
        self.assertEqual({each["kind"] for each in every}, {"openai:image", "meshy:model-3d", "tripo:model-3d", "elevenlabs:speech", "elevenlabs:sound", "openrouter:chat", "kimi:chat", "jev:judge"})
        for kind in ("router:chat", "router:image", "own-script:model-3d", "team-script:model-3d", "openai:chat", "", "openai"):
            with self.subTest(kind):
                answers = self.run_steps(make(1, kind, DOOR, 1), ["why", kind, 1], ["most", kind, json.dumps(DOOR), 0], ["update", 0])
                self.assertEqual(answers, ["It is not lent"] * 3 + [[]])

    def test_a_service_that_is_turned_off(self):
        answers = self.run_steps(["turn", "openai", False], ["all"], make(1, IMAGE, DOOR, 1), ["update", 0])
        self.assertEqual([each["kind"] for each in answers[1] if not each["isReady"]], [IMAGE])
        self.assertTrue(answers[2])
        self.assertEqual(answers[3], [])

    def test_more_than_was_said_is_refused(self):
        answers = self.run_steps(make(1, IMAGE, {**DOOR, "count": 3}, 1), ["update", 0], ["look", 1])
        self.assertEqual(answers[:2], ["It takes more than what was asked for", []])
        self.assertEqual(answers[2]["state"], NONE)

    def test_the_week_of_the_owner_holds_for_both(self):
        """4 pictures in a week: the owner made 2, a colleague 1 that is paid and 1 that waits. Then there is none for anybody."""
        answers = self.run_steps(
            ["limit", "openai", "image", 4], ["own", "openai", "image", 2], make(1, IMAGE, {**DOOR, "count": 3}, 3), make(2, IMAGE, DOOR, 1), ["update", 0], said(picture()), ["update", 0],
            make(3, IMAGE, DOOR, 1), ["update", 0], make(4, IMAGE, DOOR, 1), ["own", "openai", "image", 1], ["why", IMAGE, 1], ["update", 0])
        self.assertIn("limit", answers[2])
        self.assertEqual((answers[3], answers[7]), ("", ""))
        for refused in (answers[9], answers[10], answers[11]):
            self.assertIn("limit", refused)
        self.assertEqual(len(self.paid(answers)), 2)
        self.assertEqual(self.run_steps(["why", IMAGE, 1])[0], answers[11])

    def test_two_that_wait_do_not_go_over_the_week_together(self):
        answers = self.run_steps(["limit", "openai", "image", 1], make(1, IMAGE, DOOR, 1), make(2, IMAGE, DOOR, 1), ["update", 0], said(picture()), ["update", 30], ["look", 1], ["look", 2])
        self.assertEqual(len(self.paid(answers)), 1)
        self.assertEqual([(run["state"], run["used"]) for run in answers[-2:]], [(MADE, 1), (FAILED, 0)])

    # ─── What nobody wants any more ──────────────────────────────────────

    def test_what_nobody_wants(self):
        answers = self.run_steps(make(1, IMAGE, DOOR, 1), make(2, IMAGE, DOOR, 1), ["keep", [2]], ["update", 0], ["keep", []], ["look", 2], said(picture()), ["update", 0], ["look", 1], ["look", 2])
        self.assertEqual(len(self.paid(answers)), 1)  # the first one never went out
        self.assertEqual(answers[5]["state"], RUNS)
        # A number that was there never begins again, so they are not as one that is not known.
        self.assertEqual([(run["state"], run["files"]) for run in answers[-2:]], [(FAILED, [])] * 2)
        self.assertEqual(self.paid(self.run_steps(["update", 30], ["update", 30])), [])
        self.assertEqual([each.name for each in (self.store / "lent").iterdir()], ["jobs.json"])
        self.assertEqual(self.kept(), {"jobs": [], "most": {}})


if __name__ == "__main__":
    unittest.main()
