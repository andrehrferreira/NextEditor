"""Checks the file that starts the hooks of the rulebook, with a rulebook of the test in every place where it can be."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

from editor import (
    ROOT,  # it also drops the variables of git, which the hook of a push has
    remove,
)

LAUNCHER = ROOT / ".claude/hooks/rulebook-hook-main.js"
ENTRY = "@hivehub/rulebook/dist/cli/hook-main.js"
NODE = shutil.which("node")


class SettingsTest(unittest.TestCase):
    def test_no_hook_has_a_path_of_one_computer(self):
        events = json.loads((ROOT / ".claude/settings.json").read_text(encoding="utf-8"))["hooks"]
        lines = [" ".join([hook["command"], *hook.get("args", [])]) for entries in events.values() for entry in entries for hook in entry["hooks"]]
        self.assertTrue(lines)
        self.assertEqual([line for line in lines if re.search(r"(^|[\s\"'])([A-Za-z]:[\\/]|/)", line)], [])


@unittest.skipUnless(NODE, "Node is not on this computer")
class LauncherTest(unittest.TestCase):
    def setUp(self):
        self.place = Path(tempfile.mkdtemp(dir=ROOT / "zig-out"))
        self.addCleanup(remove, self.place)  # Windows holds the copy of Node for a moment after its end
        # A copy of Node, or the rulebook beside the real one would be found first.
        self.node = self.place / "node" / Path(NODE).name
        self.node.parent.mkdir()
        shutil.copy(Path(NODE).resolve(), self.node)
        self.project = self.place / "project"
        self.project.mkdir()

    def put(self, modules, text="console.log('ran ' + process.argv.slice(2)); process.exitCode = 3;"):
        file = modules / ENTRY
        file.parent.mkdir(parents=True)
        (file.parent / "package.json").write_text('{"type": "module"}', encoding="utf-8")
        file.write_text(text, encoding="utf-8")
        return file

    def run_it(self, **more):
        base = {name: os.environ[name] for name in ("SystemRoot", "ComSpec", "PATHEXT") if name in os.environ}
        base["PATH"] = os.pathsep.join([str(self.place / "bin"), *([os.path.join(os.environ["SystemRoot"], "System32")] if os.name == "nt" else ["/usr/bin", "/bin"])])
        done = subprocess.run([self.node, LAUNCHER, "session"], cwd=self.place, env={**base, "CLAUDE_PROJECT_DIR": str(self.project), **more}, capture_output=True, text=True, timeout=60)
        return done.returncode, done.stdout.strip(), done.stderr.strip()

    def test_without_a_rulebook_it_says_nothing(self):
        self.assertEqual(self.run_it(), (0, "", ""))

    def test_finds_it_in_each_place(self):
        places = {"project": (self.project / "node_modules", {}), "nvm": (self.place / "nvm/node_modules", {"NVM_SYMLINK": str(self.place / "nvm")}),
                  "npm": (self.place / "roaming/npm/node_modules", {"APPDATA": str(self.place / "roaming")})}
        for name, (modules, more) in places.items():
            with self.subTest(name):
                self.put(modules)
                self.assertEqual(self.run_it(**more), (3, "ran session", ""))
                shutil.rmtree(modules)

    def test_asks_npm_for_any_other_place(self):
        self.put(self.place / "elsewhere")
        (self.place / "bin").mkdir()
        if os.name == "nt":
            (self.place / "bin/npm.cmd").write_text(f"@echo {self.place / 'elsewhere'}\n", encoding="utf-8")
        else:
            (self.place / "bin/npm").write_text(f"#!/bin/sh\necho '{self.place / 'elsewhere'}'\n", encoding="utf-8")
            (self.place / "bin/npm").chmod(0o755)
        self.assertEqual(self.run_it(), (3, "ran session", ""))

    def test_one_that_breaks_blocks_nothing(self):
        broken = self.put(self.place / "broken", "throw new Error('no');")
        code, said, problem = self.run_it(RULEBOOK_HOOK_MAIN=str(broken))
        self.assertEqual((code, said), (0, ""))
        self.assertIn("did not run", problem)


if __name__ == "__main__":
    unittest.main()
