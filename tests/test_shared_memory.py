"""Checks that the notes of Claude Code about a project are the same for all accounts. The accounts are folders of each check, and the
program is fake_claude.py, so no memory of the person is read.
"""
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import shutil
import subprocess
import unittest

from editor import on_windows, play
from fake_claude import project_name
from test_agent import ENDS, OPEN, AgentTest, say
from test_other_models import FakeOpenRouter, write_key
from test_services import new_key


class SharedMemoryTest(AgentTest):
    def setUp(self):
        super().setUp()
        self.two_accounts(small=False)
        subprocess.run(["git", "init"], cwd=self.folder, check=True, capture_output=True)  # or the project is the repository around this folder

    def notes_of(self, account, folder=None):
        return self.home / account / "projects" / project_name((folder or self.folder).resolve()) / "memory"

    def keep(self, account, **notes):
        for name, text in notes.items():
            file = self.notes_of(account) / f"{name}.md"
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(text, encoding="utf-8", newline="\n")

    def shared(self):
        place, = (self.store / "claude-memory").glob("*/notes")
        return place

    def there(self):
        return {file.relative_to(self.shared()).as_posix(): file.read_text(encoding="utf-8") for file in self.shared().rglob("*") if file.is_file()}

    def place_with(self, account, *extra):
        """The folder for the notes that a new conversation with this account gets, None when the editor leaves it to Claude Code."""
        self.settle({**self.stored(), "account": self.path(account), "projects": {}, "trusted": [self.folder.as_posix()]})
        said = self.talk("settings", ENDS, extra=extra)[-1]
        self.assertEqual(said["agentAccount"], {".claude": "Main", ".claude-accounts/studio": "Studio"}[account])
        return json.loads(said["agentLast"]).get("autoMemoryDirectory")

    def test_both_accounts_have_the_same_place(self):
        main, studio = self.place_with(".claude"), self.place_with(".claude-accounts/studio")
        self.assertEqual(main, studio)
        self.assertEqual(Path(main), self.shared())

    def test_a_folder_of_the_person_or_none_wanted_leaves_it_to_claude(self):
        own = json.dumps({"autoMemoryDirectory": "~/notes"})
        self.assertIsNone(self.place_with(".claude", "--set", "agent.share-memory=false"))
        for file in (self.home / ".claude/settings.json", self.folder / ".claude/settings.json", self.folder / ".claude/settings.local.json"):
            with self.subTest(file.relative_to(self.place).as_posix()):
                file.parent.mkdir(exist_ok=True)
                file.write_text(own, encoding="utf-8")
                self.assertIsNone(self.place_with(".claude"))
                file.unlink()
        self.assertIsNotNone(self.place_with(".claude"))

    def test_folder_with_accents_brings_its_notes(self):
        self.folder = self.place / "Projeção 🎈"
        (self.folder / ".git").mkdir(parents=True)
        self.keep(".claude-accounts/studio", names="Short.\n")
        self.place_with(".claude")
        self.assertEqual(self.there(), {"names.md": "Short.\n"})

    def test_a_worktree_has_the_notes_of_its_repository_and_a_stranger_does_not(self):
        """The files are those that git writes for a worktree. Without the one in the repository any folder could ask for its notes."""
        first, tree = self.place_with(".claude"), self.place / "tree"
        known = self.folder / ".git/worktrees/tree"
        known.mkdir(parents=True)
        tree.mkdir()
        (tree / ".git").write_text(f"gitdir: {known.as_posix()}\n", encoding="utf-8")
        self.folder = tree
        self.assertNotEqual(self.place_with(".claude"), first)
        (known / "gitdir").write_text(f"{(tree / '.git').as_posix()}\n", encoding="utf-8")
        self.assertEqual(self.place_with(".claude"), first)

    def test_index_stays_within_what_claude_loads(self):
        """It loads 200 lines or 25 KB, and what has no room is in a second page that the index names."""
        for what, lines, letters in (("lines", 150, 5), ("bytes", 60, 250)):
            with self.subTest(what):
                every = [[f"- [{account} {number}](n.md): " + "x" * letters for number in range(lines)] for account in ("Main", "Studio")]
                for account, index in zip((".claude", ".claude-accounts/studio"), every, strict=True):
                    self.keep(account, MEMORY="\n".join(index) + "\n")
                self.place_with(".claude")
                there = self.there()
                index, rest = there["MEMORY.md"], there["more-of-the-index.md"]
                self.assertLessEqual(len(index.splitlines()), 200)
                self.assertLessEqual(len(index.encode()), 25_000)
                self.assertEqual(index.count("](more-of-the-index.md)"), 1)
                self.assertEqual([line for line in every[0] + every[1] if line not in (index + rest).splitlines()], [])
                shutil.rmtree(self.store / "claude-memory")

    def fill(self):
        self.keep(".claude", MEMORY="# Index\n\n## Work\n- [Tests](tests.md): how they run\n- [Port](port.md): 4000\n", tests="Run them all.\n", port="4000\n")
        self.keep(".claude-accounts/studio", MEMORY="# Index\n\n## Work\n- [Port](port.md): 4000\n- [Tests](tests.md): only one class\n- [Names](names.md): short\n", tests="Run one class.\n", port="4000\n", names="Short.\n")

    def test_all_notes_stay_and_the_index_has_each_line_once(self):
        self.fill()
        before = {file: file.read_bytes() for file in self.home.glob("**/memory/*")}
        self.panel(*say("say hi"), ENDS)
        self.assertEqual(self.there(), {
            "MEMORY.md": "# Index\n\n## Work\n- [Tests](tests.md): how they run\n- [Port](port.md): 4000\n- [Tests](tests.Studio.md): only one class\n- [Names](names.md): short\n",
            "tests.md": "Run them all.\n", "tests.Studio.md": "Run one class.\n", "port.md": "4000\n", "names.md": "Short.\n"})
        self.assertEqual({file: file.read_bytes() for file in self.home.glob("**/memory/*")}, before)

    def test_a_note_that_was_taken_away_does_not_come_back_and_a_new_one_comes(self):
        self.fill()
        self.panel(*say("say hi"), ENDS)
        (self.shared() / "port.md").unlink()
        self.keep(".claude", later="Later.\n")
        self.panel(*say("say again"), ENDS)
        self.assertEqual(sorted(self.there()), ["MEMORY.md", "later.md", "names.md", "tests.Studio.md", "tests.md"])

    def test_two_windows_at_the_same_time_bring_each_note_once(self):
        self.fill()
        with ThreadPoolExecutor() as windows:
            for each in [windows.submit(play, *OPEN, *say("say hi"), ENDS, "state", folder=self.folder, extra=self.options(), seconds=120) for _ in range(2)]:
                each.result()
        self.assertEqual(sorted(self.there()), ["MEMORY.md", "names.md", "port.md", "tests.Studio.md", "tests.md"])
        self.assertEqual(self.there()["MEMORY.md"].count("[Port]"), 1)

    @on_windows  # Linux has no other services yet
    def test_an_account_of_another_service_keeps_its_own(self):
        """What is written about the project goes to another company only when the person says so."""
        self.fill()
        self.keep(".claude-openrouter", other="Of the other service.\n")
        write_key(self.store, new_key())
        host = "--host", f"--openrouter {FakeOpenRouter(self).address}"
        choose = 'click "Account"', 'until "agentOtherKey":true', "wait 20", 'click "MiniMax M3"', "wait 5"
        claude, other = self.panel(*say("settings"), ENDS, "state", "run agent.new", "wait 5", *choose, *say("settings"), ENDS, extra=host)
        self.assertIn("autoMemoryDirectory", json.loads(claude["agentLast"]))
        self.assertEqual(other["agentAccount"], "OpenRouter")
        self.assertNotIn("autoMemoryDirectory", json.loads(other["agentLast"]))
        self.assertNotIn("other.md", self.there())


if __name__ == "__main__":
    unittest.main()
