"""A hidden editor that waits leaves the processors to the others. On a computer without a graphics card they draw, and a few
editors that drew what nobody sees, or waited without a rest, took all of them, also those of what they waited for."""
import ctypes
from ctypes import wintypes
import os
import subprocess
import time
import unittest

from editor import command

BEGINNING, LOOK = 2, 3  # seconds


@unittest.skipUnless(os.name == "nt", "the times of a process of Windows")
class PaceTest(unittest.TestCase):
    def work(self, *steps):
        """Processors that the editor takes while these steps play."""
        with subprocess.Popen(command(*steps), stdout=subprocess.DEVNULL) as process:
            try:
                time.sleep(BEGINNING)
                before, start = self.worked(process), time.monotonic()
                time.sleep(LOOK)
                self.assertIsNone(process.poll(), "the editor did not wait")
                return (self.worked(process) - before) / (time.monotonic() - start)
            finally:
                process.kill()

    @staticmethod
    def worked(process):
        times = [wintypes.FILETIME() for _ in range(4)]
        if not ctypes.windll.kernel32.GetProcessTimes(wintypes.HANDLE(int(process._handle)), *map(ctypes.byref, times)):
            raise ctypes.WinError()
        return sum((each.dwHighDateTime << 32 | each.dwLowDateTime) / 1e7 for each in times[2:])

    def test_steps_that_wait_take_about_as_little_as_no_steps(self):
        quiet = self.work()
        self.assertLess(quiet, 0.5, "it draws what nobody sees")
        for step in ("until never there", "see never there", "wait 1000000"):
            with self.subTest(step):
                self.assertLess(self.work(step), 3 * quiet + 0.3)


if __name__ == "__main__":
    unittest.main()
