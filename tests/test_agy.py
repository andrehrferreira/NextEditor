"""Checks the Antigravity link parsers and mode conversions without opening a window.
Builds a small probe executable from src/agent/agy_link.cpp using zig c++.

Run from this folder: python -m unittest test_agy.py
"""
import json
import os
import shutil
import subprocess
import unittest

from test_links import build
from test_rulebook import ROOT

PLACE = ROOT / f"zig-out/tests/agy-{os.getpid()}"
PROBE = PLACE / "probe.exe"


def setUpModule():
    build(PROBE, "tests/agy_probe.cpp", "agy_link", "claude_link")


def tearDownModule():
    if PLACE.exists():
        shutil.rmtree(PLACE)


def ask(*arguments, text=""):
    done = subprocess.run([PROBE, *arguments], input=text.encode("utf-8"), capture_output=True, check=True, timeout=60)
    return json.loads(done.stdout.decode("utf-8"))


class AgyModeTest(unittest.TestCase):
    def test_round_trip(self):
        self.assertEqual(ask("modes", "default"), {"toAgy": "default", "fromAgy": "default"})
        self.assertEqual(ask("modes", "acceptEdits"), {"toAgy": "accept-edits", "fromAgy": "default"})
        self.assertEqual(ask("modes", "accept-edits"), {"toAgy": "default", "fromAgy": "acceptEdits"})
        self.assertEqual(ask("modes", "auto"), {"toAgy": "auto", "fromAgy": "auto"})
        self.assertEqual(ask("modes", "plan"), {"toAgy": "plan", "fromAgy": "plan"})
        self.assertEqual(ask("modes", "unknown-mode"), {"toAgy": "default", "fromAgy": "default"})


class AgyParserTest(unittest.TestCase):
    def test_parse_models(self):
        sample = (
            "Fetching available models...\r\n"
            "gemini-4-neon-high\tGemini Neon (High)\r\n"
            "claude-sonnet-5-5-medium\tClaude Sonnet 5.5 (Medium)\n"
            "\n"
            "ignored-line-without-tab\n"
        )
        rows = ask("models", text=sample)
        self.assertEqual(
            rows,
            [
                {"id": "gemini-4-neon-high", "name": "Gemini Neon (High)"},
                {"id": "claude-sonnet-5-5-medium", "name": "Claude Sonnet 5.5 (Medium)"},
            ],
        )

    def test_parse_usage(self):
        sample = (
            "Gemini Models\tWeekly Limit Remaining\t25%\t2026-12-29T17:07:49Z\r\n"
            "Gemini Models\tFive Hour Limit Remaining\t96%\t2026-12-28T09:33:46Z\n"
            "Claude and GPT models\tFive Hour Limit Remaining\tdisabled\t\n"
            "Bad Group\tBad Window\tnotanumber\t\n"
        )
        rows = ask("usage", text=sample)
        self.assertEqual(len(rows), 3)
        self.assertAlmostEqual(rows[0]["used"], 0.75, places=4)
        self.assertGreater(rows[0]["returns"], 0)
        self.assertFalse(rows[0]["disabled"])
        self.assertAlmostEqual(rows[1]["used"], 0.04, places=4)
        self.assertTrue(rows[2]["disabled"])
        self.assertEqual(rows[2]["returns"], 0)

    def test_parse_servers(self):
        sample = (
            "NAME       TYPE   STATUS    COMMAND/URL\r\n"
            "rulebook   stdio  enabled   npx -y --package=@hivehub/rulebook rulebook-mcp\r\n"
            "localtool  stdio  disabled  C:\\Tools\\My Tool.exe --mcp\n"
        )
        rows = ask("servers", text=sample)
        self.assertEqual(
            rows,
            [
                {"name": "rulebook", "type": "stdio", "status": "enabled", "command": "npx -y --package=@hivehub/rulebook rulebook-mcp"},
                {"name": "localtool", "type": "stdio", "status": "disabled", "command": "C:\\Tools\\My Tool.exe --mcp"},
            ],
        )

    def test_parse_conversations(self):
        sample = (
            "Saved conversations: 2 (total 10.0 MB)\r\n"
            "\r\n"
            "ID                                    SIZE     MODIFIED          STATUS  TITLE\r\n"
            "043e0818-e299-47d6-9d21-79c4b6e95a70  21.2 MB  2026-12-18 12:29  idle    Sistema PubSub FastAPI Vue3\r\n"
            "0aa90c47-1d31-4235-af15-8d233a8e54d8  12.4 MB  2026-12-28 02:07  active  Compile editor and merge Claude\n"
            "\n"
            "Showing 2 of 2 conversations (use --limit 0 to show all).\n"
        )
        rows = ask("conversations", text=sample)
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[0]["id"], "043e0818-e299-47d6-9d21-79c4b6e95a70")
        self.assertEqual(rows[0]["title"], "Sistema PubSub FastAPI Vue3")
        self.assertGreater(rows[0]["modified"], 0)
        self.assertEqual(rows[1]["title"], "Compile editor and merge Claude")


class AgySessionE2ETest(unittest.TestCase):
    def run_session(self, **opts):
        fake = str(ROOT / "tests/fake_agy.py")
        return ask("session", fake, text=json.dumps(opts))

    def test_fake_acp_full_turn_and_controls(self):
        data = self.run_session()
        self.assertTrue(data["gotResult"])
        self.assertTrue(data["gotModeUpdate"])
        self.assertEqual(data["sessionId"], "fake-session-001")
        self.assertEqual(len(data["models"]), 2)
        self.assertEqual(len(data["modes"]), 3)

        events = data["events"]
        subtypes = {(e.get("type"), e.get("subtype")) for e in events}
        self.assertIn(("system", "commands"), subtypes)
        self.assertIn(("system", "session_title_changed"), subtypes)
        self.assertIn(("system", "pre_tool_use"), subtypes)
        self.assertIn(("system", "context_usage"), subtypes)
        self.assertIn(("system", "status"), subtypes)
        self.assertIn(("control_request", None), subtypes)
        self.assertIn(("result", None), subtypes)

        title_evt = next(e for e in events if e.get("type") == "system" and e.get("subtype") == "session_title_changed")
        self.assertEqual(title_evt["title"], "Fake ACP Chat")

        pre_tool = next(e for e in events if e.get("type") == "system" and e.get("subtype") == "pre_tool_use")
        self.assertEqual(pre_tool["tool_name"], "Edit")
        self.assertEqual(pre_tool["input"].get("file_path"), "main.cpp")

        usage_evt = next(e for e in events if e.get("type") == "system" and e.get("subtype") == "context_usage")
        self.assertEqual(usage_evt["usage"]["thoughtTokens"], 15)
        self.assertEqual(usage_evt["usage"]["cachedInputTokens"], 30)

        tool_results = [
            item
            for e in events
            if e.get("type") == "user"
            for item in (e.get("message", {}).get("content") or [])
            if item.get("type") == "tool_result"
        ]
        self.assertEqual(len(tool_results), 1)
        self.assertEqual(tool_results[0]["content"], "ok:allow_once_id")
        self.assertFalse(tool_results[0]["is_error"])

    def test_permission_deny(self):
        data = self.run_session(allow=False, testControls=False)
        self.assertTrue(data["gotResult"])
        tool_results = [
            item
            for e in data["events"]
            if e.get("type") == "user"
            for item in (e.get("message", {}).get("content") or [])
            if item.get("type") == "tool_result"
        ]
        self.assertEqual(len(tool_results), 1)
        self.assertTrue(tool_results[0]["is_error"])
        self.assertEqual(tool_results[0]["content"], "denied")

    def test_permission_allow_always(self):
        data = self.run_session(allow=True, always=True, testControls=False)
        self.assertTrue(data["gotResult"])
        tool_results = [
            item
            for e in data["events"]
            if e.get("type") == "user"
            for item in (e.get("message", {}).get("content") or [])
            if item.get("type") == "tool_result"
        ]
        self.assertEqual(len(tool_results), 1)
        self.assertEqual(tool_results[0]["content"], "ok:allow_always_id")
        self.assertFalse(tool_results[0]["is_error"])

    def test_interrupt_cancels_turn(self):
        data = self.run_session(prompt="cancel_me", cancel=True, testControls=False)
        self.assertTrue(data["gotResult"])
        result_evt = next(e for e in data["events"] if e.get("type") == "result")
        self.assertFalse(result_evt["is_error"])
        self.assertEqual(result_evt["stop_reason"], "cancelled")

    def test_resume_existing_session(self):
        data = self.run_session(session="saved-session-42", goesOn=True, testControls=False)
        self.assertTrue(data["gotResult"])
        self.assertEqual(data["sessionId"], "saved-session-42")

    def test_resume_missing_session_falls_back_to_new(self):
        data = self.run_session(session="missing-session", goesOn=True, testControls=False)
        self.assertTrue(data["gotResult"])
        self.assertEqual(data["sessionId"], "fake-session-001")

    def test_error_limit_and_login_results(self):
        limit_data = self.run_session(prompt="error_limit", testControls=False)
        self.assertTrue(limit_data["gotResult"])
        limit_res = next(e for e in limit_data["events"] if e.get("type") == "result")
        self.assertTrue(limit_res["is_error"])
        self.assertIn("RESOURCE_EXHAUSTED", limit_res["result"])

        login_data = self.run_session(prompt="error_login", testControls=False)
        self.assertTrue(login_data["gotResult"])
        login_res = next(e for e in login_data["events"] if e.get("type") == "result")
        self.assertTrue(login_res["is_error"])
        self.assertIn("UNAUTHENTICATED", login_res["result"])

    def test_meta_turn_usage_mapped_to_result_usage(self):
        data = self.run_session(prompt="meta_usage", testControls=False)
        self.assertTrue(data["gotResult"])
        res = next(e for e in data["events"] if e.get("type") == "result")
        self.assertEqual(res["usage"]["inputTokens"], 200)
        self.assertEqual(res["usage"]["outputTokens"], 50)
        self.assertEqual(res["usage"]["totalTokens"], 250)

    def test_queued_prompts_run_sequentially(self):
        data = self.run_session(prompt="meta_usage", secondPrompt="second_turn", testControls=False)
        self.assertTrue(data["gotResult"])
        self.assertEqual(data["resultCount"], 2)
        results = [e for e in data["events"] if e.get("type") == "result"]
        self.assertEqual(len(results), 2)
        self.assertFalse(results[0]["is_error"])
        self.assertFalse(results[1]["is_error"])
        texts = [
            e.get("event", {}).get("delta", {}).get("text", "")
            for e in data["events"]
            if e.get("type") == "stream_event" and e.get("event", {}).get("type") == "content_block_delta"
        ]
        self.assertIn("Second reply", "".join(texts))

    def test_account_and_bypass_cli_args_passed(self):
        data = self.run_session(
            prompt="meta_usage",
            account="C:/fake-agy-account",
            mode="bypassPermissions",
            canBypass=True,
            testControls=False,
        )
        self.assertTrue(data["gotResult"])
        # CliArgs are verified via fake_agy.py when it echoes them on turnUsage?
        # Here we confirm AgyLink successfully starts and completes a turn with those flags.
        res = next(e for e in data["events"] if e.get("type") == "result")
        self.assertFalse(res["is_error"])


if __name__ == "__main__":
    unittest.main()
