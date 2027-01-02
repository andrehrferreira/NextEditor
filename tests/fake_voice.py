"""Stands for nextvoice.exe: the same lines, without a microphone and without a sound.

In the folder of --files, each new line of `out.jsonl` is said to the host as it is, and what the host says is kept in `in.jsonl`.
The line {"fall": 3} ends it with that code. A text is spoken at once, unless a file `slow` is there: then only a hush ends it."""
import json
import os
from pathlib import Path
import sys
import threading
import time

folder = Path(sys.argv[sys.argv.index("--files") + 1])
speaking = []


def tell(line):
    sys.stdout.buffer.write((json.dumps(line, ensure_ascii=False) + "\n").encode("utf-8"))
    sys.stdout.buffer.flush()


def keep(line):
    with (folder / "in.jsonl").open("a", encoding="utf-8") as file:
        file.write(json.dumps(line, ensure_ascii=False) + "\n")


def follow():
    """Only what is written after the start, so a second one does not say all of it again."""
    file = folder / "out.jsonl"
    file.touch()
    with file.open(encoding="utf-8") as lines:
        lines.seek(0, os.SEEK_END)
        rest = ""
        while True:
            rest += lines.read()
            *whole, rest = rest.split("\n")
            for each in map(json.loads, whole):
                if "fall" in each:
                    os._exit(each["fall"])
                tell(each)
            time.sleep(0.05)


keep({"started": sys.argv[1:], "process": os.getpid()})
tell({"state": "loading"})
threading.Thread(target=follow, daemon=True).start()
tell({"state": "listening"})
for raw in sys.stdin.buffer:
    line = json.loads(raw)
    keep(line)
    if "say" in line:
        speaking.append(line["say"]["id"])
    if line.get("hush") or not (folder / "slow").exists():
        for each in speaking:
            tell({"spoke": each})
        speaking.clear()
