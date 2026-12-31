"""The turn of the builds, without a build, and the parts of the tests in the CI."""
import argparse
from collections import Counter
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest

import editor  # it also drops the variables of git, which the hook of a push has

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))
import test as runner

import tools


class PlayTest(unittest.TestCase):
    def test_steps_that_take_too_long_tell_what_was_said_until_then(self):
        with self.assertRaisesRegex(AssertionError, r"did not end in 5 seconds\. Errors: unknown step: nothing\n.*'documents'"):
            editor.play("nothing", "state", "until never", seconds=5)

    def test_until_takes_what_was_there_and_is_over_when_it_was_watched(self):
        before, after = editor.play("run side.search", "state", 'watch "side":"search"', "run side.changes", "wait 5", 'until "side":"search"', "state")
        self.assertEqual((before["side"], after["side"]), ("search", "changes"))


class ForgetTest(unittest.TestCase):
    def test_only_what_was_compiled_from_a_source_that_changed_meanwhile_is_forgotten(self):
        with tempfile.TemporaryDirectory(dir=tools.ROOT / "zig-out") as place:
            root, start = Path(place), time.time() - 100
            cache = root / "cache"
            (root / "src").mkdir()
            cache.mkdir()

            def write(file, text, age):
                file.write_text(text, encoding="utf-8")
                os.utime(file, (start + age, start + age))

            write(root / "src/changed.h", "new", 10)
            write(root / "src/same.h", "same", -50)
            write(cache / "stale.txt", "0\n3 1 1 abc 0 src\\changed.h\n", 20)
            write(cache / "whole.txt", f"0\n3 1 1 abc 0 {str(root / 'src/changed.h').upper()}\n", 20)
            write(cache / "right.txt", "0\n4 1 1 abc 0 src\\same.h\n", 20)
            write(cache / "before.txt", "0\n3 1 1 abc 0 src\\changed.h\n", -20)
            self.assertEqual(tools.forget_changed(start, root, cache), ["src/changed.h"])
            self.assertEqual(sorted(note.name for note in cache.iterdir()), ["before.txt", "right.txt"])
            self.assertEqual(tools.forget_changed(start + 30, root, cache), [])


    def test_program_is_linked_again_when_a_header_that_its_note_leaves_out_is_new(self):
        with tempfile.TemporaryDirectory(dir=tools.ROOT / "zig-out") as folder:
            root, now = Path(folder), time.time()
            cache = root / "cache"

            def write(file, text, age):
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_text(text)
                os.utime(file, (now - age, now - age))

            write(root / "src/new.h", "", 10)
            write(root / "src/old.h", "", 100)
            sources = "0\n3 1 1 abc 0 src\\a.cpp\n3 1 1 abc 0 F:\\p\\src\\b.cpp\n"
            write(cache / "left-out.txt", sources + "3 1 1 abc 0 src\\old.h\n", 50)
            write(cache / "has-it.txt", sources + "3 1 1 abc 0 src\\new.h\n", 50)  # Zig sees that by itself
            write(cache / "made-after.txt", sources, 5)
            write(cache / "one-object.txt", "0\n3 1 1 abc 0 src\\a.cpp\n", 50)
            self.assertEqual(tools.forget_left_out(root, cache), ["src/new.h"])
            self.assertEqual(sorted(note.name for note in cache.iterdir()), ["has-it.txt", "made-after.txt", "one-object.txt"])
            self.assertEqual(tools.forget_left_out(root, cache), [])


class PartsTest(unittest.TestCase):
    def test_each_class_is_in_one_part(self):
        every = list(runner.classes([]))
        self.assertIn("test_tools.PartsTest", every)
        for count in (1, 2, 3, 4, 7, len(every) + 1):
            parts = [runner.of_part(every, number, count) for number in range(1, count + 1)]
            self.assertEqual(Counter(name for each in parts for name in each), Counter(every))
            self.assertLessEqual(max(map(len, parts)) - min(map(len, parts)), 1)

    def test_part_that_is_none_is_refused(self):
        self.assertEqual(runner.part("4/4"), (4, 4))
        for text in ("0/4", "5/4", "1", "1/0", "a/b", "-1/4", ""):
            with self.subTest(text), self.assertRaises(argparse.ArgumentTypeError):
                runner.part(text)


class TurnTest(unittest.TestCase):
    WAITS = """import sys; from pathlib import Path; sys.path.insert(0, sys.argv[1]); import tools
with tools.turn(is_first=sys.argv[3] == "gate", place=Path(sys.argv[2]) / "turn.txt"), (Path(sys.argv[2]) / "order.txt").open("a") as order:
    order.write(sys.argv[3] + " ")"""

    def test_by_arrival_after_the_gate_and_without_those_that_ended(self):
        without = {name: value for name, value in os.environ.items() if name != tools.HAS_TURN}  # the tests run in a turn
        with tempfile.TemporaryDirectory(dir=tools.ROOT / "zig-out") as folder:
            place, running = Path(folder), []
            try:
                with (place / "turn.txt").open("a+", encoding="utf-8") as file:
                    self.assertTrue(tools.is_free(file))  # as the scripts from before the tickets have it
                    for count, name in enumerate(("ended", "one", "two", "three", "gate"), 1):
                        running.append(subprocess.Popen([sys.executable, "-B", "-c", self.WAITS, str(tools.ROOT / "scripts"), folder, name], env=without, stdout=subprocess.DEVNULL))
                        give_up = time.monotonic() + 30
                        while not (place / "turn").is_dir() or len(list((place / "turn").iterdir())) < count:
                            self.assertLess(time.monotonic(), give_up, f"{name} took no ticket")
                            time.sleep(0.02)
                    running[0].kill()
                    time.sleep(1)
                    self.assertFalse((place / "order.txt").exists())
                self.assertEqual([each.wait(60) for each in running[1:]], [0] * 4)
                self.assertEqual((place / "order.txt").read_text().split(), ["gate", "one", "two", "three"])
                self.assertEqual(list((place / "turn").iterdir()), [])
            finally:
                for each in running:
                    each.kill()
                    each.wait()

    def test_test_run_goes_beside_a_build_and_what_it_starts_waits_for_nobody(self):
        without = {name: value for name, value in os.environ.items() if name != tools.HAS_TURN}
        inner = "import os, sys; sys.path.insert(0, sys.argv[1]); import tools\nwith tools.turn(place=tools.Path(sys.argv[2])): print('in')"
        outer = """import os, subprocess, sys; sys.path.insert(0, sys.argv[1]); import tools
build, tests = (tools.Path(sys.argv[2]) / name for name in ("turn.txt", "tests.txt"))
free = lambda place: tools.is_free(place.open("a+"))
with tools.turn(place=tests):
    print(free(build), free(tests))
    with tools.turn(place=build), tools.turn(place=build):
        print(free(build), free(tests))
    print(free(tests), subprocess.run([sys.executable, "-B", "-c", sys.argv[3], sys.argv[1], str(tests)], capture_output=True, text=True, timeout=20).stdout.strip())
print(free(tests), tools.HAS_TURN in os.environ)"""
        with tempfile.TemporaryDirectory(dir=tools.ROOT / "zig-out") as folder:
            done = subprocess.run([sys.executable, "-B", "-c", outer, str(tools.ROOT / "scripts"), folder, inner], env=without, capture_output=True, text=True, timeout=60)
            self.assertEqual(done.stdout.split("\n"), ["True False", "False False", "False in", "True False", ""], done.stderr)

    def test_ticket_that_another_one_looks_at_ends_nothing(self):
        """Windows deletes no file that is open. What stays is nobody's, and the next one that looks takes it away."""
        with tempfile.TemporaryDirectory(dir=tools.ROOT / "zig-out") as folder:
            with tools.ticket_in(Path(folder), False):
                [ticket] = Path(folder).iterdir()
                looking = ticket.open("r+b")
            looking.close()
            if ticket.exists():
                old = ticket.rename(ticket.with_name(f"1-{time.time_ns() - 60 * 10**9:020}-1"))
                self.assertFalse(tools.is_waiting(old))
            self.assertEqual(list(Path(folder).iterdir()), [])


if __name__ == "__main__":
    unittest.main()
