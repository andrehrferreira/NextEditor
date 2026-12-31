"""The page of the MCP servers: Claude Code itself adds and removes them, and a key that is typed there is written nowhere.

Build first (zig build), then in this folder: python -m unittest test_mcp_page
"""
import json
import os
import subprocess
import unittest

from editor import command, nexteditor, remove, wait_until
from test_agent import ENDS, OPEN, AgentTest, say

OPENS, ADDS = (*say("/mcp"), "wait 60"), ('click "Add a server"', "wait 5")
DONE = 'until "isChanging":false'
KEY = "invented-Value/42"


def fill(field, text):
    return f'click "##server-{field}"', "wait 3", f"type {text}", "wait 3"


VARIABLE = ('click "Add a variable"', "wait 5", 'click "##value-name"', "wait 3", "type API_KEY", 'click "##value"', "wait 3", f"type {KEY}", "wait 3")


class ServersTest(AgentTest):
    def lines(self, folder=".claude"):
        file = self.home / folder / "mcp.jsonl"
        return [json.loads(line)["line"] for line in file.read_text(encoding="utf-8").splitlines()] if file.is_file() else []

    def servers(self, folder=".claude"):
        file = self.home / folder / "servers.json"
        return json.loads(file.read_text(encoding="utf-8")) if file.is_file() else {}

    def test_a_program_is_added_and_its_key_is_written_nowhere_else(self):
        states = self.panel(*OPENS, *ADDS, *fill("name", "forecast"), *fill("command", "python"), *fill("arguments", 'run.py "two words"'),
                            *VARIABLE, "state",
                            'click "Add"', "wait 5", DONE, "wait 60", "see Remove...:2")
        self.assertEqual((states[0]["agentServers"]["hasForm"], states[0]["agentServers"]["values"]), (True, 1))
        self.assertEqual(self.servers(), {"local": {"forecast": {"type": "stdio", "command": "python", "args": ["run.py", "two words"], "env": {"API_KEY": KEY}}}})
        self.assertEqual(self.lines(), [["add-json", "-s", "local", "--", "forecast", "-"]])
        self.assertEqual((states[-1]["agentServers"]["hasForm"], states[-1]["agentServers"]["waits"], states[-1]["agentServers"]["problem"]), (False, False, ""))
        self.assertNotIn(KEY, json.dumps(states))
        for file in self.store.rglob("*"):
            if file.is_file():
                self.assertNotIn(KEY.encode(), file.read_bytes(), file)

    def test_what_claude_code_refuses_is_said_without_the_key(self):
        last = self.panel(*OPENS, *ADDS, *fill("name", "refused"), *fill("command", "python"), *VARIABLE, 'click "Add"', "wait 5", DONE)[-1]["agentServers"]
        self.assertIn("(hidden)", last["problem"])
        self.assertNotIn(KEY, last["problem"])
        self.assertTrue(last["hasForm"])

    def test_an_address_for_all_projects(self):
        self.panel(*OPENS, *ADDS, 'click "An address"', "wait 5", *fill("name", "web"), *fill("address", "https://example.com/mcp"), 'click "Who gets it"', "wait 5", 'click "All my projects"', "wait 5",
                   'click "Add"', "wait 5", DONE)
        self.assertEqual(self.servers(), {"user": {"web": {"type": "http", "url": "https://example.com/mcp", "headers": {}}}})

    def test_a_remove_asks_and_an_open_conversation_starts_again(self):
        (self.home / ".claude/servers.json").write_text(json.dumps({"user": {"forecast": {"command": "python"}}}), encoding="utf-8")
        asks, removed, last = self.panel(*say("say hi"), ENDS, *OPENS, 'click "Remove...:2"', "wait 5", "state", 'click "Remove"', "wait 5", DONE, "state", 'click "Start this one again"', "wait 60")
        self.assertEqual((asks["agentServers"]["asks"], self.servers()), ("forecast", {"user": {}}))
        self.assertEqual((removed["agentServers"]["waits"], last["agentServers"]["waits"]), (True, False))
        self.assertEqual(self.lines(), [["remove", "-s", "user", "--", "forecast"]])

    def test_the_form_is_gone_when_the_page_is_left(self):
        last = self.panel(*OPENS, *ADDS, *fill("name", "forecast"), "key escape", "wait 3", "key escape", "wait 5", *OPENS)[-1]
        self.assertFalse(last["agentServers"]["hasForm"])

    def test_a_server_goes_to_the_account_of_the_conversation(self):
        self.two_accounts()
        self.settle({**self.stored(), "account": self.path(".claude-accounts/studio")})
        self.panel(*OPENS, *ADDS, *fill("name", "forecast"), *fill("command", "python"), 'click "Add"', "wait 5", DONE)
        self.assertEqual((self.servers(), list(self.servers(".claude-accounts/studio")["local"])), ({}, ["forecast"]))

    def test_an_agent_is_kept_out_while_the_form_is_open(self):
        steps = [part for step in ("wait 20", *OPEN, *OPENS, *ADDS, *VARIABLE, "wait 1000000") for part in ("--step", step)]
        editor = self.start(*self.options()[:4], *steps)

        def is_refused():  # a picture, because input of an agent would meet the steps
            try:
                editor.call("screenshot", width=64)
            except nexteditor.EditorError as wrong:
                return "fills in the form of an MCP server" in str(wrong)
            return False
        wait_until(is_refused, 60, "an agent could look at the window while the form was open")
        with self.assertRaisesRegex(nexteditor.EditorError, "fills in the form of an MCP server"):
            editor.window_input(steps=["wait 1"])

    def test_a_window_breaks_while_a_value_is_typed(self):
        """Once in its field, and once when the field was left and only the form has it."""
        crashes = self.store / "reports/crashes"
        for left in ((), ('click "##server-name"', "wait 5")):
            with self.subTest(left=left):
                line = command("wait 20", *OPEN, *OPENS, *ADDS, *VARIABLE, *left, "state", "break memory", folder=self.folder, extra=self.options())
                done = subprocess.run(line, capture_output=True, encoding="utf-8", timeout=120, check=False)
                self.assertNotEqual(done.returncode, 0)
                self.assertIn('"values":1', done.stdout)
                wait_until(lambda: any(crashes.glob("*/editor.log")), 60, "the report never came")
                folder, = crashes.iterdir()
                if os.name == "nt":
                    self.assertEqual((folder / "crash.dmp").read_bytes()[:4], b"MDMP")
                for file in self.store.rglob("*"):
                    if file.is_file():
                        self.assertFalse([name for name in ("utf-8", "utf-16-le") if KEY.encode(name) in file.read_bytes()], file)
                remove(self.store / "reports")


if __name__ == "__main__":
    unittest.main()
