"""Checks everything that needs no build: Python, spelling, the workflows of GitHub, and the rules of this project.

    python scripts/lint.py
"""
from collections.abc import Iterator
import json
import re
import subprocess
import sys

from tools import ROOT, tool

TEXT = {".cpp", ".h", ".py", ".sh", ".zig", ".zon", ".json", ".md", ".yml", ".toml", ".rc", ".manifest"}
NOT_OURS = ("thirdparty/", ".rulebook/", ".claude/")
CODE = ("src/", "python/", "scripts/", "tests/", "plugin_template/")
# In two parts, so that this file does not find itself.
UNFINISHED = re.compile(r"\b(TO" r"DO|FIX" r"ME|XX" r"X|HA" r"CK)\b")
# UzEngine-Editor-<process> is the pipe of UzEditor, which NextEditor talks to.
OF_THE_ENGINE = re.compile(r"\b(UzEngine(?!-Editor-)|UzmiGames|uzeditor|uz::)")
# The user git of an ssh address, git@<host>:<path>, is nobody.
OF_A_PERSON = (re.compile(r"[A-Za-z]:[\\/]+Users[\\/]+(?!<)\w+", re.I), re.compile(r"(?<![\\\w.+-])(?!git@[\w.-]+:\S)[\w.+-]+@(?!example\.|users\.noreply\.|noreply\.)[\w-]+(?:\.[\w-]+)+"))
A_NAME_AND_NOT_AN_ADDRESS = re.compile(r"@v?\d")  # actions/checkout@v7.0.1


def files():
    """Those that git has or would take."""
    said = subprocess.run(["git", "ls-files", "-co", "--exclude-standard"], cwd=ROOT, capture_output=True, encoding="utf-8", check=True).stdout
    for name in said.splitlines():
        file = ROOT / name
        if file.suffix in TEXT and not name.startswith(NOT_OURS) and file.is_file():
            yield name, file.read_bytes()


def text_rules(name, raw) -> Iterator[str]:
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        yield f"{name}: is not UTF-8"
        return
    if "\r" in text:
        yield f"{name}: has the ends of line of Windows"
    if text and not text.endswith("\n"):
        yield f"{name}: has no end of line at its end"
    is_code = name.startswith(CODE)
    if name.endswith(".h") and not text.startswith("#pragma once"):
        yield f"{name}: has to start with #pragma once"
    for number, line in enumerate(text.splitlines(), 1):
        place = f"{name}:{number}"
        if line != line.rstrip() and not name.endswith(".md"):
            yield f"{place}: space at the end"
        if is_code and "\t" in line:
            yield f"{place}: tab"
        if is_code and name != "plugin_template/main.py" and UNFINISHED.search(line):  # the example counts them
            yield f"{place}: unfinished work goes to a task, not to a comment"
        if name.startswith(("src/", "python/")) and OF_THE_ENGINE.search(line):
            yield f"{place}: a word of the engine that this code came from"
        for found in (match for pattern in OF_A_PERSON for match in pattern.finditer(line)):
            if not A_NAME_AND_NOT_AN_ADDRESS.search(found[0]):
                yield f"{place}: {found[0]} belongs to a person"


def setting_rules(sources) -> Iterator[str]:
    """An id that is not declared ends the editor, and one that nobody reads does nothing on the screen."""
    declared = {setting["id"] for section in json.loads((ROOT / "settings/editor-default.json").read_text(encoding="utf-8"))["sections"] for setting in section["settings"]}
    read = {}
    for name, raw in sources:
        for found in re.finditer(r'GetSettings\(\)\s*\.\s*(?:On|Number|Text|Choice|Value|Origin)\("([^"]+)"\)', raw.decode("utf-8", "replace")):
            read.setdefault(found[1], name)
    everything = "".join(raw.decode("utf-8", "replace") for name, raw in sources)
    yield from (f"{name}: reads the setting {id}, which settings/editor-default.json does not declare" for id, name in sorted(read.items()) if id not in declared)
    yield from (f"settings/editor-default.json: nothing in src reads {id}" for id in sorted(declared) if f'"{id}"' not in everything)


def task_rules(tasks) -> Iterator[str]:
    """A task that is complete and not archived hides what is really left."""
    for file in sorted(tasks.glob("*/tasks.md")):
        if not re.search(r"^\s*- \[ \]", file.read_text(encoding="utf-8"), re.M):
            yield f".rulebook/tasks/{file.parent.name}: no open box is left, so archive it: rulebook task archive {file.parent.name}"


def main():
    found = list(files())
    wrong = [problem for name, raw in found for problem in text_rules(name, raw)]
    wrong += setting_rules([(name, raw) for name, raw in found if name.startswith("src/")])
    wrong += task_rules(ROOT / ".rulebook/tasks")
    print("\n".join(wrong + [f"rules: {len(found)} files, {len(wrong)} problems"]), flush=True)
    codes = [subprocess.run([tool(name), *rest], cwd=ROOT).returncode for name, *rest in (("ruff", "check", "--quiet", "--no-cache", "."), ("codespell", "."), ("actionlint",))]
    return 1 if wrong or any(codes) else 0


if __name__ == "__main__":
    sys.exit(main())
