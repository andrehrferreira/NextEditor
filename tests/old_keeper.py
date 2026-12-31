"""Stands for the keeper of an editor of before (docs/specs/nexthost.md, Keepers), which goes on while a newer editor takes the place of
its window. It has the words of the pipe, and says nothing of what came later: if the program takes input, the modes and the size of a terminal.

    <python> old_keeper.py <id>                      a terminal that shows what is typed in it
    <python> old_keeper.py <id> <program> <options>  a program that speaks in lines

A window talks only to a nexthost.exe, so `start` runs this in a copy of Python with that name.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading

if os.name == "nt":  # the tests that start it import it everywhere
    import _winapi
    BOTH_WAYS_AND_AT_ONCE = 3 | _winapi.FILE_FLAG_OVERLAPPED

ALREADY_THERE = 535  # code of Windows for a window that connected before anybody waited for it
NO_OTHER_COMPUTER, SIZE = 8, 1 << 16
OLD = "an old keeper has this"


def start(test, name, *program, **options):
    """Runs one until the end of the test, or until a window ends it."""
    folder = test.place / "old"
    folder.mkdir()
    base = Path(sys.base_prefix)
    for file in (base / "python.exe", *base.glob("python3*.dll"), *base.glob("vcruntime*.dll")):
        shutil.copy(file, folder / ("nexthost.exe" if file.suffix == ".exe" else file.name))
    variables = {**os.environ, "PYTHONHOME": str(base), **options.pop("env", {})}
    keeper = subprocess.Popen([str(folder / "nexthost.exe"), "-B", __file__, name, *program], stdout=subprocess.PIPE, encoding="utf-8", env=variables, **options)
    test.addCleanup(keeper.stdout.close)
    test.addCleanup(keeper.wait)
    test.addCleanup(keeper.kill)
    test.assertEqual(keeper.stdout.readline(), "ready\n")
    return keeper


class Keeper:
    def __init__(self, name, program):
        self.pipe = _winapi.CreateNamedPipe(f"\\\\.\\pipe\\NextKeep-{name}", BOTH_WAYS_AND_AT_ONCE, NO_OTHER_COMPUTER, 1, SIZE, SIZE, 0, 0)
        self.writes = threading.Lock()
        self.program = subprocess.Popen(program, stdin=subprocess.PIPE, stdout=subprocess.PIPE) if program else None
        print("ready", flush=True)

    def say(self, text):
        with self.writes:
            work, _ = _winapi.WriteFile(self.pipe, text.encode("utf-8") + b"\n", overlapped=True)
            work.GetOverlappedResult(True)

    def heard(self):
        """The lines of the window, until it leaves."""
        pending = b""
        while True:
            try:
                work, _ = _winapi.ReadFile(self.pipe, SIZE, overlapped=True)
                work.GetOverlappedResult(True)
            except BrokenPipeError:
                return
            *lines, pending = (pending + work.getbuffer()).split(b"\n")
            yield from (line.decode("utf-8") for line in lines)

    def serve(self):
        try:
            _winapi.ConnectNamedPipe(self.pipe, overlapped=True).GetOverlappedResult(True)
        except OSError as problem:
            if problem.winerror != ALREADY_THERE:
                raise
        for line in self.heard():
            word, _, rest = line.partition(" ")
            if word == "attach":
                self.attach(int(rest))
            elif word == "type":
                self.say("bytes " + rest)
            elif word == "send":
                self.program.stdin.write(rest.encode("utf-8") + b"\n")
                self.program.stdin.flush()
            elif word == "end":
                break
        if self.program:
            self.program.kill()

    def attach(self, after):
        """What this one has begins where the one that the window had before ended."""
        text = f"{OLD}\r\n>".replace("\n", "\\n")
        self.say("attached " + json.dumps({"process": self.program.pid if self.program else os.getpid(), "first": after + 1, "last": after if self.program else len(text) - 1}))
        if self.program:
            threading.Thread(target=self.tell, args=(after,), daemon=True).start()
        else:
            self.say("bytes " + text)

    def tell(self, after):
        for number, line in enumerate(self.program.stdout, after + 1):
            self.say(f"line {number} " + line.decode("utf-8").rstrip("\r\n"))


if __name__ == "__main__":
    Keeper(sys.argv[1], sys.argv[2:]).serve()
