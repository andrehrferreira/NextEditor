"""The logins of Codex in the page of the accounts, with a program in the place of the true one.

Build first (zig build), then in this folder: python -m unittest test_codex_login -v
"""
import json
import os
import unittest
from unittest import mock

from editor import ROOT, FolderTest

CLAUDE = ROOT / "tests/fake_claude.py"
CODEX = ROOT / "tests/fake_codex.py"
NOTES = "notes.txt"
OPEN = (f"open {NOTES}", "run agent.focus", "wait 5", 'click "Account"', "wait 5", 'click "Accounts and limits..."', 'until "Claude Code in"')
CLOSE = ("key escape", "wait 5")
ASKING, WAITING, OUT, IN = "Asking Codex...", "Finish the login in the window that opened", "Not logged in", "Logged in using ChatGPT"
AGAIN = "Log in again or with another account..."


def until(state, account=""):
    return f'until "codex/{account}":"{state}"'


class CodexLoginTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.write(NOTES, "alpha\n")
        self.default, self.work = self.place / "default", self.place / "home/.nexteditor/accounts/codex/work"
        for home in (self.default, self.work, self.store):
            home.mkdir(parents=True)
        claude = self.place / "home/.claude/fake.json"  # it is logged in, so each "Log in" of the page is of Codex
        claude.parent.mkdir()
        claude.write_text(json.dumps({"in": True}), encoding="utf-8")
        given = mock.patch.dict(os.environ, CODEX_HOME=str(self.default))
        given.start()
        self.addCleanup(given.stop)

    def add_work(self):
        (self.store / "assistant.json").write_text(json.dumps({"providers": {"codex": {"active": "", "list": [{"id": "work", "name": "Work", "folder": self.work.as_posix()}]}}}), encoding="utf-8")

    def page(self, *steps, program=CODEX):
        return self.play(*OPEN, *steps, extra=["--claude", str(CLAUDE), "--codex", str(program), "--accounts", str(self.place / "home"), "--settings", str(self.store)])

    def asked(self, home):
        file = home / "asked"
        return len(file.read_text(encoding="utf-8").splitlines()) if file.is_file() else 0

    def test_an_account_that_is_logged_in_has_no_button_to_log_in(self):
        state, names = self.page(until(IN), "wait 200", "state", "names")
        shown = [each[1] for each in names["names"]]
        self.assertEqual(state["agentLogins"], {"codex/": IN})
        self.assertNotIn("Log in", shown)
        self.assertIn("More about Codex", shown)
        self.assertEqual(self.asked(self.default), 1, "it is asked once, and not in every frame")

    def test_each_account_shows_its_own_login(self):
        self.add_work()
        (self.work / "no-login").touch()
        state, names = self.page(until(IN), until(OUT, "work"), "state", "names")
        self.assertEqual(state["agentLogins"], {"codex/": IN, "codex/work": OUT})
        self.assertEqual([each[1] for each in names["names"]].count("Log in"), 1)

    def test_another_account_is_added_and_taken_out_again(self):
        added, gone = self.page(until(IN), 'click "Add account"', "wait 5", 'click "Codex"', "wait 5", 'click "##new"', "type Spare", 'click "Add and log in"', until(IN, "spare"), "wait 5", "state",
                                'click "More about Spare of Codex"', "wait 5", 'click "Take it out of this list"', "wait 20", "state")
        self.assertEqual((added["agentLogins"], gone["agentLogins"]), ({"codex/": IN, "codex/spare": IN}, {"codex/": IN}))
        self.assertTrue((self.place / "home/.nexteditor/accounts/codex/spare").is_dir())

    def test_a_login_that_ends_shows_by_itself(self):
        (self.default / "no-login").touch()
        self.page(until(OUT), 'click "Log in"', until(WAITING), until(IN))
        self.assertEqual(self.asked(self.default), 2, "at the opening of the page and at the end of the login")

    def test_another_login_is_in_the_menu_of_the_account(self):
        self.page(until(IN), 'click "More about Codex"', "wait 5", f'click "{AGAIN}"', until(WAITING), until(IN))
        self.assertEqual(self.asked(self.default), 2)

    def test_a_login_from_outside_shows_when_the_page_opens_again(self):
        (self.default / "no-login").touch()
        (self.default / "soon").touch()
        self.page(until(OUT), *CLOSE, *OPEN[3:], until(IN))
        self.assertEqual(self.asked(self.default), 2)

    def test_nothing_of_a_key_is_shown(self):
        (self.default / "says").write_text("a warning of the settings\nLogged in using an API key - sk-proj-***ABCDE", encoding="utf-8")
        state = self.page(until("Logged in using an API key"), "state")[-1]
        self.assertNotIn("sk-proj", json.dumps(state))

    def test_an_answer_that_nobody_knows_is_not_a_login(self):
        (self.default / "says").write_text("a new kind of answer", encoding="utf-8")
        names = self.page(until("Codex did not say if it is logged in"), "names")[-1]["names"]
        self.assertIn("Log in", [each[1] for each in names])

    def test_a_program_that_hangs_is_ended_and_the_page_goes_on(self):
        (self.default / "hangs").touch()
        before, after = self.page(until(ASKING), "state", until("Codex did not answer if it is logged in"), "state")
        self.assertEqual((before["agentPage"], after["agentPage"]), ("accounts", "accounts"))

    def test_a_program_that_is_gone_is_told(self):
        names = self.page(until("Codex could not be started"), "names", program=self.place / "codex.exe")[-1]["names"]
        self.assertIn("Log in", [each[1] for each in names])


if __name__ == "__main__":
    unittest.main()
