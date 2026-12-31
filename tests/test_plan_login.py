"""Kimi and Grok by the plan of the person, in the page of the accounts: without their programs, installed, logged out and logged in. A program
of the tests stands for both and for npm.

Build first (zig build), then: python scripts/test.py plan_login
"""
import os
import shutil
import unittest
from unittest import mock

from editor import ROOT, FolderTest

NOTES = "notes.txt"
OPEN = (f"open {NOTES}", "run agent.focus", "wait 5", 'click "Account"', "wait 5", 'click "Accounts and limits..."', 'until "Claude Code in"')
WAITING, OUT, IN = "Finish the login in the window that opened", "Not logged in", "Logged in"


def use_plans(test, *installed, logged_in=()):
    """The options of an editor with a stand-in for npm, and for the programs that are installed."""
    place = test.place / "plans"
    place.mkdir()
    for name in ("npm", *installed):
        shutil.copyfile(ROOT / "tests/fake_plan.py", place / f"{name}.py")
    for name in logged_in:
        (place / f"{name}-in").touch()
    given = mock.patch.dict(os.environ, FAKE_PLAN=str(place), FAKE_PLAN_AGENT=str(ROOT / "tests/fake_acp.py"))
    given.start()
    test.addCleanup(given.stop)
    return [each for name in ("kimi", "grok", "npm") for each in (f"--{name}", str(place / f"{name}.py"))]


class PlanLoginTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.write(NOTES, "alpha\n")
        claude = self.place / "home/.claude/fake.json"  # it is logged in, so each "Log in" of the page is of Kimi or Grok
        claude.parent.mkdir(parents=True)
        claude.write_text('{"in": true}', encoding="utf-8")

    def page(self, *steps, extra=()):
        return self.play(*OPEN, *steps, extra=["--claude", str(ROOT / "tests/fake_claude.py"), "--accounts", str(self.place / "home"), "--settings", str(self.store), *extra], seconds=90)

    def shown(self, *steps, extra):
        return [each[1] for each in self.page(*steps, "names", extra=extra)[-1]["names"]]

    def asked(self, name):
        file = self.place / f"plans/{name}-asked"
        lines = file.read_text(encoding="utf-8").splitlines() if file.is_file() else []
        return [line for line in lines if not line.startswith("web ") and not line.endswith(" stdio")]  # test_plan_usage.py looks at those

    def test_a_program_that_is_missing_can_be_installed_from_the_page(self):
        plans = use_plans(self, "grok", logged_in=["grok"])
        before, after = self.page(f'until "grok/":"{IN}"', "state", 'click "Install"', f'until "kimi/":"{OUT}"', "state", extra=plans)
        self.assertEqual(before["agentLogins"], {"grok/": IN})
        self.assertEqual(after["agentLogins"], {"kimi/": OUT, "grok/": IN})
        self.assertEqual(self.asked("npm"), ["install -g @moonshot-ai/kimi-code"])

    def test_an_installation_that_fails_can_be_tried_again(self):
        plans = use_plans(self, "grok")
        (self.place / "plans/no-npm").touch()
        shown = self.shown('click "Install"', "wait 5", "see Install", 'click "Install"', "wait 5", "see Install", extra=plans)
        self.assertEqual(len(self.asked("npm")), 2)
        self.assertIn("Install", shown)

    def test_a_program_that_was_installed_elsewhere_is_found(self):
        plans = use_plans(self, "grok", logged_in=["kimi", "grok"])
        plans[1] = str(self.place / "plans/later.py")
        self.assertIn("Look again", self.shown(f'until "grok/":"{IN}"', extra=plans))
        self.assertEqual(self.asked("npm"), [])

    def test_without_npm_nothing_can_be_installed(self):
        plans = [*use_plans(self)[:4], "--npm", "off"]
        self.page('click "Install"', "wait 30", extra=plans)
        self.assertEqual(self.asked("npm"), [])

    def test_a_login_ends_and_shows_by_itself(self):
        plans = use_plans(self, "kimi", "grok", logged_in=["grok"])
        state = self.page(f'until "kimi/":"{OUT}"', f'until "grok/":"{IN}"', 'click "Log in"', f'until "kimi/":"{IN}"', "state", extra=plans)[-1]
        self.assertEqual(state["agentLogins"], {"kimi/": IN, "grok/": IN})
        self.assertEqual(self.asked("kimi"), ["provider list", "login", "provider list"])
        self.assertEqual(self.asked("grok"), ["models"])

    def test_neither_offers_a_logout(self):
        shown = self.shown(f'until "kimi/":"{IN}"', "wait 5", 'click "More about Kimi"', "wait 5", extra=use_plans(self, "kimi", "grok", logged_in=["kimi", "grok"]))
        self.assertIn("Log in again or with another account...", shown)
        self.assertNotIn("Log out", shown)


if __name__ == "__main__":
    unittest.main()
