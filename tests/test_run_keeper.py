"""Checks what keeps a run, `nexthost --run`, with the fields `output` and `limits`: the output of a program that prints much, the
bytes as they came, the limits that Windows holds the program to, and that all it started ends with its keeper. A small program in C++
stands for what is run.

Build first (zig build), then: python scripts/test.py run_keeper
"""
import json
import os
import shutil
import subprocess
import unittest

from editor import FOLDERS, ROOT, wait_until
from host import HOST
from test_own_script import is_alive
from test_rulebook import zig

PLACE = FOLDERS / f"run-keeper-{os.getpid()}"  # a run that was cut off leaves its own
FIRST, LAST = 8 << 20, 56 << 20
LIMITS = {"processor": 80, "memory": 75, "programs": 512}
# Of the flags of a job of Windows.
PRIORITY, ACTIVE, JOB_MEMORY, KILL = 0x20, 0x8, 0x200, 0x2000
BELOW_NORMAL, RATE_HARD_CAP = 0x4000, 0x1 | 0x4


def pattern(start, end):
    """The bytes that `print` of the probe has from `start` to `end`."""
    first = start - start % 16
    return b"".join(b"%015d\n" % at for at in range(first, end, 16))[start - first:end - first]


class RunKeeperTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        shutil.rmtree(PLACE, ignore_errors=True)
        PLACE.mkdir(parents=True)
        cls.probe = PLACE / "probe.exe"
        subprocess.run([zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "tests/keeper_probe.cpp", "-o", cls.probe], cwd=ROOT, check=True)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(PLACE, ignore_errors=True)

    def folder(self, arguments, **fields):
        folder = PLACE / self._testMethodName
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
        run = {"program": str(self.probe), "folder": str(PLACE), "arguments": arguments, "minutes": 5, **fields}
        (folder / "run.json").write_text(json.dumps(run), encoding="utf-8")
        return folder

    def run_to_end(self, arguments, **fields):
        folder = self.folder(arguments, **fields)
        subprocess.run([HOST, "--run", folder], check=True, timeout=120, creationflags=subprocess.CREATE_NO_WINDOW)
        return folder, json.loads((folder / "ended.json").read_text(encoding="utf-8"))

    def test_much_output_keeps_the_first_and_the_last_bytes(self):
        total = 200 << 20
        folder, ended = self.run_to_end(["print", str(total)], output=True)
        self.assertEqual(ended["code"], 0)
        line = b"\n[... %d bytes are missing here ...]\n" % (total - FIRST - LAST)
        kept = (folder / "output.txt").read_bytes()
        self.assertEqual(len(kept), FIRST + LAST + len(line))
        self.assertTrue(kept == pattern(0, FIRST) + line + pattern(total - LAST, total), "the kept bytes are not those printed")
        self.assertFalse((folder / "output.ring").exists())

    def test_output_that_fits_is_whole(self):
        total = FIRST + LAST
        folder, _ = self.run_to_end(["print", str(total)], output=True)
        self.assertTrue((folder / "output.txt").read_bytes() == pattern(0, total), "the output is not whole")

    def test_a_letter_cut_at_the_end_stays_as_it_came(self):
        printed = "até ".encode() + "é".encode()[:1]
        folder, ended = self.run_to_end(["bytes", printed.hex()], output=True)
        self.assertEqual((folder / "output.txt").read_bytes(), printed)
        self.assertTrue(ended["words"].startswith("até "))

    def test_a_program_that_prints_nothing(self):
        folder, ended = self.run_to_end(["code", "0"], output=True)
        self.assertEqual((ended["code"], ended["words"]), (0, ""))
        self.assertEqual((folder / "output.txt").read_bytes(), b"")

    def test_an_exit_code_above_255(self):
        _, ended = self.run_to_end(["code", "3221225477"], output=True, limits=LIMITS)
        self.assertEqual(ended["code"], 3221225477)

    def test_without_the_fields_nothing_is_new(self):
        folder, ended = self.run_to_end(["limits"])
        said = json.loads(ended["words"])
        self.assertEqual((said["flags"], said["rateFlags"]), (KILL, 0))
        self.assertFalse((folder / "output.txt").exists())

    def test_the_limits_are_those_of_the_file(self):
        for limits in (LIMITS, {"processor": 35, "memory": 20, "programs": 7}):
            with self.subTest(limits=limits):
                _, ended = self.run_to_end(["limits"], limits=limits)
                said = json.loads(ended["words"])
                self.assertEqual(said["flags"], KILL | PRIORITY | ACTIVE | JOB_MEMORY)
                self.assertEqual((said["programs"], said["priority"], said["own"]), (limits["programs"], BELOW_NORMAL, BELOW_NORMAL))
                self.assertEqual((said["rateFlags"], said["rate"]), (RATE_HARD_CAP, limits["processor"] * 100))
                # Windows rounds to whole pages.
                self.assertAlmostEqual(said["memory"], said["physical"] // 100 * limits["memory"], delta=1 << 16)

    def test_the_end_of_the_keeper_ends_all_that_it_started(self):
        ids = PLACE / "ids.txt"
        ids.unlink(missing_ok=True)
        folder = self.folder(["tree", str(ids)], output=True, limits=LIMITS)
        keeper = subprocess.Popen([HOST, "--run", folder], creationflags=subprocess.CREATE_NO_WINDOW)
        self.addCleanup(keeper.kill)
        wait_until(lambda: ids.exists() and len(ids.read_text().split()) == 3, problem="the three programs did not come up")
        programs = [int(one) for one in ids.read_text().split()]
        self.assertTrue(all(map(is_alive, programs)))
        keeper.kill()
        keeper.wait(30)
        wait_until(lambda: not any(map(is_alive, programs)), problem="the three programs did not end")

    def test_a_wrong_field_starts_nothing(self):
        for fields in (
            {"output": "yes"},
            {"limits": 80},
            {"limits": {"processor": 80, "memory": 75}},
            {"limits": {**LIMITS, "disk": 1}},
            {"limits": {**LIMITS, "processor": 101}},
            {"limits": {**LIMITS, "memory": 0}},
            {"limits": {**LIMITS, "programs": "512"}},
            {"limits": {**LIMITS, "programs": 1.5}},
        ):
            with self.subTest(fields=fields):
                ids = PLACE / "started.txt"
                ids.unlink(missing_ok=True)
                folder, ended = self.run_to_end(["tree", str(ids)], **fields)
                self.assertIn(next(iter(fields)), ended["problem"])
                self.assertFalse(ids.exists())
                self.assertFalse((folder / "output.txt").exists())


if __name__ == "__main__":
    unittest.main()
