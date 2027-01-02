"""Checks what the other agents may do: the links of Codex and of ACP, with the fake agents and without a window.
Builds a small probe from src/agent with zig c++.

Run from this folder: python -m unittest test_links.py
"""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import unittest
from unittest import mock

from editor import remove
from test_rulebook import ROOT, zig

PLACE = ROOT / f"zig-out/tests/links-{os.getpid()}"
PROBE = PLACE / "probe.exe"
SOURCES = ["tests/link_probe.cpp", *(f"src/agent/{name}.cpp" for name in ("acp_link", "agent_link", "agy_link", "claude_link", "codex_link", "diff", "provider_login")),
           *(f"src/platform/{name}.cpp" for name in ("agent_ceiling", "files", "json_text", "kept_process", "process", "processors", "programs")),
           *(f"src/remote/{name}.cpp" for name in ("channel", "kept_pipe"))]
FLAGS = ["-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-Wall", "-Wextra", "-Werror", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann"]
LIBS = ["-ladvapi32", "-lbcrypt", "-lntdll", "-lshell32", "-lole32", "-luser32", "-lpsapi"]
ACP, CODEX = ROOT / "tests/fake_acp.py", ROOT / "tests/fake_codex.py"


def setUpModule():
    PLACE.mkdir(parents=True, exist_ok=True)
    subprocess.run([zig(), "c++", *FLAGS, *SOURCES, *LIBS, "-o", PROBE], cwd=ROOT, check=True)


def tearDownModule():
    remove(PLACE)  # the programs behind a batch file end a moment later


def ask(*arguments, wanted=None, folder=PLACE, **variables):
    own = {name: value for name, value in os.environ.items() if name.upper() != "NODEFAULTCURRENTDIRECTORYINEXEPATH"}  # some agents run the tests with it
    done = subprocess.run([PROBE, *arguments], input=json.dumps(wanted or {}).encode(), capture_output=True, check=True, timeout=60, cwd=folder, env={**own, **variables})
    return json.loads(done.stdout.decode("utf-8"))


def say(*texts):
    return [{"say": text} for text in texts]


def steps_of(*steps):
    return [step for each in steps for step in (say(each) if isinstance(each, str) else [each])]


def text_of(seen):
    parts = [event["event"]["delta"].get("text", "") for event in seen["events"] if event["type"] == "stream_event" and event["event"]["type"] == "content_block_delta"]
    return "".join(parts)


def results(seen):
    return [event for event in seen["events"] if event["type"] == "result"]


def told_modes(seen):
    return [event["permissionMode"] for event in seen["events"] if event.get("subtype") == "status"]


def requests(seen):
    return [event["request"] for event in seen["events"] if event["type"] == "control_request"]


def gone(seen):
    return [event["request_id"] for event in seen["events"] if event["type"] == "control_cancel_request"]


def ends(seen):
    return [event.get("stop_reason") for event in results(seen)]


class ProgramTest(unittest.TestCase):
    """No program is taken from the folder of the project."""

    def setUp(self):
        self.place = PLACE / self._testMethodName
        self.project = self.place / "project"
        self.project.mkdir(parents=True)

    def test_an_agent_in_the_folder_of_the_project_is_not_found(self):
        (self.project / "codex.cmd").write_text("@echo off\n", encoding="utf-8")
        nothing = {"APPDATA": str(self.place), "USERPROFILE": str(self.place), "LOCALAPPDATA": str(self.place), "GROK_HOME": ""}
        path = os.pathsep.join([".", "", str(Path(os.environ["SYSTEMROOT"]) / "System32")])
        for command in ("codex.cmd", "codex", "./codex.cmd"):
            self.assertEqual(ask("find", command, folder=self.project, PATH=path, **nothing), {"custom": "", "codex": "", "kimi": "", "grok": ""}, command)
        found = ask("find", "codex", folder=self.place, PATH=str(self.project), **nothing)
        self.assertEqual([Path(found[name]) for name in ("custom", "codex")], [self.project / "codex.cmd"] * 2)

    def test_kimi_and_grok_are_found_where_their_installers_put_them(self):
        nothing = {"APPDATA": str(self.place / "data"), "USERPROFILE": str(self.place), "LOCALAPPDATA": str(self.place), "GROK_HOME": str(self.place / "own"), "PATH": str(Path(os.environ["SYSTEMROOT"]) / "System32")}
        for name, places in (("kimi", (".local/bin/kimi.exe", "data/npm/kimi.cmd")), ("grok", ("data/npm/grok.cmd", ".grok/bin/grok.exe", "own/bin/grok.exe"))):
            for place in places:  # each one goes before those that are there already
                (self.place / place).parent.mkdir(parents=True, exist_ok=True)
                (self.place / place).touch()
                self.assertEqual(Path(ask("find", "codex", folder=self.project, **nothing)[name]), self.place / place)

    def test_the_batch_file_of_an_agent_takes_no_program_of_the_project(self):
        tools = self.place / "tools"
        tools.mkdir()
        (tools / "agent.cmd").write_text(f'@node "{ACP}" %*\n', encoding="utf-8")
        (tools / "node.cmd").write_text(f'@"{sys.executable}" -X utf8 %*\n', encoding="utf-8")
        (self.project / "node.cmd").write_text("@echo taken> mark.txt\n", encoding="utf-8")
        seen = ask("run", tools / "agent.cmd", wanted={"provider": "opencode", "steps": say("hello")}, folder=self.project, PATH=os.pathsep.join([str(tools), os.environ["PATH"]]))
        self.assertFalse((self.project / "mark.txt").exists())
        self.assertIn("ACP reply: hello", text_of(seen))


class NeverAsksTest(unittest.TestCase):
    def test_the_words_that_mean_no_question(self):
        for words in (["bypassPermissions"], ["yolo"], ["full-access"], ["x", "Full access"], ["danger-full-access"], ["unrestricted"], ["never"], ["dontAsk"], ["x", "Don't ask"]):
            self.assertTrue(ask("never", *words)["never"], words)
        for words in (["default"], ["acceptEdits", "Accept edits"], ["auto", "Auto"], ["plan"], ["build", "Build"], ["ask", "Ask before edits"]):
            self.assertFalse(ask("never", *words)["never"], words)


    def test_the_description_says_that_nothing_is_asked(self):
        for words in ("Runs unattended", "Fully autonomous \u2014 agent decides everything without asking.", "Edits files and runs commands without asking", "Auto-approves all tools", "Never asks", "Works in the folder. Does not ask."):
            self.assertTrue(ask("never", "auto", "Auto", words)["never"], words)
        for words in ("Auto-approves edit tools", "Approve file edits in the workspace without asking.", "Changes files without asking, but asks before commands", "Edits without asking but asks for commands",
                      "Manual approvals; tools execute normally.", "Read-only planning; no tool execution.", "Prompts for approval", "Prompts for dangerous operations", ""):
            self.assertFalse(ask("never", "auto", "Auto", words)["never"], words)


class LoginTest(unittest.TestCase):
    """What Kimi and Grok say of their login, each in its own words."""

    def setUp(self):
        self.folder = PLACE / self._testMethodName
        self.folder.mkdir()

    def login(self, provider, says="", ends=0, what="status", **variables):
        return ask(what, ACP, provider, self.folder, FAKE_ACP_LOGIN=says, FAKE_ACP_LOGIN_ENDS=str(ends), **variables)

    def asked(self):
        return [json.loads(line) for line in (self.folder / "asked").read_text(encoding="utf-8").splitlines()]

    def test_each_one_says_it_in_its_own_words(self):
        no_words = "did not say if it is logged in"
        for provider, says, ends, state, text in (
                ("grok", "You are not authenticated.\ngrok-4.6", 0, "out", "Not logged in"),
                ("grok", "You are using XAI_API_KEY.", 0, "out", "Grok uses a key of the API, not a plan"),
                ("grok", "a warning\nYou are logged in with someone@example.com", 0, "in", "Logged in"),
                ("grok", "You are logged in with someone@example.com", 1, "failed", f"Grok {no_words}"),
                ("grok", "something new", 0, "failed", f"Grok {no_words}"),
                ("kimi", "No providers configured.", 0, "out", "Not logged in"),
                ("kimi", "other:key\nmanaged:kimi-code  2 models", 0, "in", "Logged in"),
                ("kimi", "", 0, "out", "Not logged in"),
                ("kimi", "it broke", 1, "failed", f"Kimi {no_words}")):
            with self.subTest(provider=provider, says=says, ends=ends):
                self.assertEqual(self.login(provider, says, ends), {"state": state, "text": text})

    def test_the_login_and_the_question_get_the_account_and_no_key(self):
        self.assertEqual(self.login("grok", "You are logged in with grok.com", what="login", XAI_API_KEY="made-up")["state"], "in")
        self.assertEqual([arguments for arguments, _ in self.asked()], [["login", "--oauth"], ["models"]])
        for _, seen in self.asked():
            self.assertEqual([Path(seen["GROK_HOME"]), seen["XAI_API_KEY"]], [self.folder, ""])

    def test_kimi_has_no_logout_to_open(self):
        self.assertFalse(self.login("kimi", what="logout")["opens"])
        self.assertFalse((self.folder / "asked").exists())
        self.assertTrue(self.login("grok", what="logout")["opens"])
        self.assertEqual(self.asked()[0][0], ["logout"])


class CodexTest(unittest.TestCase):
    def run_codex(self, *steps, gives=None, fails="", **wanted):
        return ask("run", CODEX, wanted={"provider": "codex", "steps": steps_of(*steps), **wanted}, FAKE_CODEX_GIVES=json.dumps(gives or {}), FAKE_CODEX_FAILS=fails)

    def test_each_mode_asks_for_its_rights(self):
        asks = "untrusted workspaceWrite user"
        for mode, free, rights, true_mode in (("default", False, asks, "default"), ("", False, asks, "default"), ("acceptEdits", False, asks, "acceptEdits"), ("auto", False, "on-request workspaceWrite user", "auto"),
                                              ("plan", False, "untrusted readOnly user", "plan"), ("bypassPermissions", False, asks, "default"), ("bypassPermissions", True, "never dangerFullAccess user", "bypassPermissions")):
            with self.subTest(mode=mode, free=free):
                seen = self.run_codex("show_rights", mode=mode, canBypass=free)
                self.assertEqual(text_of(seen), "RIGHTS " + rights)
                self.assertEqual([seen["mode"], seen["told"], *told_modes(seen)], [true_mode] * 3)
                self.assertEqual(seen["modes"], ["default", "acceptEdits", "auto", "plan"])

    def test_more_rights_than_asked_stop_it(self):
        for mode, gives in (("default", {"approvalPolicy": "on-request"}), ("auto", {"approvalPolicy": "never"}), ("auto", {"approvalPolicy": {"granular": {}}}), ("plan", {"sandbox": {"type": "workspaceWrite"}}),
                            ("default", {"sandbox": {"type": "dangerFullAccess"}}), ("default", {"sandbox": None}), ("default", {"approvalsReviewer": "auto_review"})):
            with self.subTest(mode=mode, gives=gives):
                seen = self.run_codex("show_rights", mode=mode, gives=gives)
                self.assertFalse(seen["runs"])
                self.assertEqual(text_of(seen), "")
                self.assertTrue(results(seen)[0]["is_error"])
                self.assertIn("more rights", results(seen)[0]["result"])
        self.assertTrue(self.run_codex("hello", mode="auto", gives={"approvalPolicy": "untrusted", "sandbox": {"type": "readOnly"}})["runs"])

    def test_another_mode_needs_a_new_start_and_the_true_one_is_told(self):
        seen = self.run_codex("hello", mode="auto")
        self.assertEqual(seen["needs"], {"default": True, "acceptEdits": True, "auto": False, "plan": True, "bypassPermissions": True})
        changed = ask("run", CODEX, wanted={"provider": "codex", "mode": "auto", "steps": [*say("hello"), {"mode": "plan"}, *say("show_rights")]})
        self.assertEqual(told_modes(changed), ["auto", "auto"])
        self.assertIn("RIGHTS on-request", text_of(changed))

    def test_the_question_about_a_file_shows_its_changes(self):
        seen = self.run_codex("ask_edit", answer={"behavior": "deny", "interrupt": True})
        self.assertEqual(requests(seen)[0], {**requests(seen)[0], "tool_name": "Edit", "input": {"file_path": "notes.txt", "structuredPatch": [{"oldStart": 1, "newStart": 1, "lines": [" alpha", "-beta", "+gamma"]}]}})
        self.assertIn("DECISION cancel", text_of(seen))
        self.assertIn("DECISION decline", text_of(self.run_codex("ask_edit", answer={"behavior": "deny", "interrupt": False})))
        self.assertIn("DECISION accept.", text_of(self.run_codex("ask_edit", answer={"behavior": "allow"})))

    def test_each_kind_of_change_of_a_file_is_told(self):
        def asked(*changes):
            seen = ask("run", CODEX, wanted={"provider": "codex", "answer": {"behavior": "deny"}, "steps": say("ask_edit")}, FAKE_CODEX_CHANGES=json.dumps(changes))
            used = [part for event in seen["events"] if event["type"] == "assistant" for part in event["message"]["content"] if part["type"] == "tool_use"]
            request = requests(seen)[0]
            self.assertEqual([(part["name"], part["input"]) for part in used], [(request["tool_name"], request["input"])])
            return request["tool_name"], request["input"]

        def part(before, after, *lines, **more):
            return {"oldStart": before, "newStart": after, "lines": list(lines), **more}

        made = {"path": "new.txt", "kind": {"type": "add"}, "diff": "one\n\ntwo\n"}
        gone = {"path": "old.txt", "kind": {"type": "delete"}, "diff": "@@ was\n"}
        moved = {"path": "a.txt", "kind": {"type": "update", "move_path": "b.txt"}, "diff": "@@ -7 +7,2 @@\n-x\n+y\n+z\n\n\nMoved to: b.txt"}
        twice = {"path": "c.txt", "kind": {"type": "update", "move_path": None}, "diff": "@@ -3,2 +3 @@\n a\n-b\n@@ -20,1 +19,1 @@\n-@@\n+--\n"}
        self.assertEqual(asked(made), ("Write", {"file_path": "new.txt", "content": "one\n\ntwo\n"}))
        self.assertEqual(asked(twice), ("Edit", {"file_path": "c.txt", "structuredPatch": [part(3, 3, " a", "-b"), part(20, 19, "-@@", "+--")]}))
        self.assertEqual(asked(gone), ("Edit", {"files": ["old.txt"], "structuredPatch": [part(1, 1, "-@@ was", file="old.txt", moved="", what="deleted")]}))
        self.assertEqual(asked(moved), ("Edit", {"files": ["a.txt"], "structuredPatch": [part(7, 7, "-x", "+y", "+z", file="a.txt", moved="b.txt", what="")]}))
        self.assertEqual(asked(made, {**moved, "diff": "\n\nMoved to: b.txt"}, twice), ("Edit", {"files": ["new.txt", "a.txt", "c.txt"], "structuredPatch": [
            part(1, 1, "+one", "+", "+two", file="new.txt", moved="", what="new"), {"lines": [], "file": "a.txt", "moved": "b.txt", "what": ""},
            part(3, 3, " a", "-b", file="c.txt", moved="", what=""), part(20, 19, "-@@", "+--")]}))
        self.assertEqual(asked(), ("Edit", {}))

    def test_read_only_says_no_by_itself(self):
        """A yes lets the true Codex write also with the sandbox that only reads."""
        for prompt in ("ask_edit", "ask_perm"):
            with self.subTest(prompt=prompt):
                seen = self.run_codex(prompt, mode="plan", answer={"behavior": "allow"})
                self.assertEqual([requests(seen), text_of(seen), ends(seen)], [[], "DECISION decline. Codex Declined.", ["completed"]])

    def test_what_was_refused_is_not_shown_as_done(self):
        def told(answer):
            blocks = [part for event in self.run_codex("ask_edit", answer=answer)["events"] if event["type"] == "user" for part in event["message"]["content"]]
            return [(part["tool_use_id"], part["is_error"], part["content"]) for part in blocks]

        refused = [("edit-1", True, "The tool use was rejected")]  # the words that timeline.cpp knows
        self.assertEqual([told({"behavior": "deny"}), told({"behavior": "deny", "interrupt": True})], [refused, refused])
        self.assertEqual(told({"behavior": "allow"}), [("edit-1", False, "ok")])

    def test_a_helper_does_not_answer_or_end_the_turn(self):
        seen = self.run_codex("ask_helper")
        self.assertEqual([text_of(seen), ends(seen)], ["Codex reply: ask_helper", ["completed"]])

    def test_a_stop_also_ends_the_helpers(self):
        """With the true Codex they go on without the turn that began them."""
        stopped = self.run_codex("slow_helper", {"stop": "It works"}, "show_helpers")
        refused = self.run_codex("helper_asks", "show_helpers", answer={"behavior": "deny", "interrupt": True})
        for seen in (stopped, refused):
            self.assertEqual([text_of(seen), ends(seen)], ["It worksHELPERS []", ["interrupted", "completed"]])

    def test_a_question_shows_the_command_without_the_powershell_of_the_computer(self):
        shell, old = r"C:\\Program Files\\PowerShell\\7\\pwsh.exe", r"C:\\WINDOWS\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"
        for command, shown in ((f'"{shell}" -Command \'echo hello > a.txt\'', "echo hello > a.txt"), (f'"{old}" -NoProfile -Command "echo \\"it\'s\\" C:\\\\a"', 'echo "it\'s" C:\\a'),
                               (f'"{shell}" -Command dir', "dir"), *[(each, each) for each in ("dir", f'"{shell}" -File a.ps1', f'"{shell}" -Command dir more', f'"{shell}" -Command \'no end',
                                                                                               r'"C:\\Tools\\pwsh.exe" -Command dir', "pwsh.exe -Command dir")]):
            with self.subTest(command):
                seen = ask("run", CODEX, wanted={"provider": "codex", "answer": {"behavior": "allow"}, "steps": say("ask_perm")}, FAKE_CODEX_COMMAND=command)
                used = [part["input"] for event in seen["events"] if event["type"] == "assistant" for part in event["message"]["content"] if part["type"] == "tool_use"]
                asked = [event["request"]["input"] for event in seen["events"] if event["type"] == "control_request"]
                self.assertEqual([*asked, *used], [{"command": shown}] * 2)
                self.assertEqual(requests(seen)[0]["tool_name"], "PowerShell")

    def test_bash_is_said_only_when_the_command_names_it(self):
        for command, tool in (('"C:\\\\Program Files\\\\Git\\\\bin\\\\bash.exe" -lc ls', "Bash"), ("/bin/sh -c ls", "Bash"), ("bashful", "PowerShell"), ("", "PowerShell")):
            with self.subTest(command):
                seen = ask("run", CODEX, wanted={"provider": "codex", "answer": {"behavior": "allow"}, "steps": say("ask_perm")}, FAKE_CODEX_COMMAND=command)
                self.assertEqual(requests(seen)[0]["tool_name"], tool)

    def test_the_yes_of_the_person_goes_along_and_not_into_the_settings_of_codex(self):
        """Also through the batch file of npm, where cmd reads the line again."""
        folder, tools = PLACE / "it's a & 100% %PATH% \u00c9", PLACE / "tools & more"
        folder.mkdir(), tools.mkdir()
        (tools / "codex.cmd").write_text(f'@"{sys.executable}" -X utf8 "{CODEX}" %*\n', encoding="utf-8")
        for program in (CODEX, tools / "codex.cmd"):
            with self.subTest(program=program):
                seen = ask("run", program, wanted={"provider": "codex", "steps": say("show_trust")}, folder=folder)
                self.assertEqual(text_of(seen), "TRUST " + json.dumps([{"projects": {str(folder): {"trust_level": "trusted"}}}]))

    def test_each_message_has_its_own_block(self):
        starts = [event for event in self.run_codex("two_messages")["events"] if event["type"] == "stream_event" and event["event"]["type"] == "content_block_start"]
        self.assertEqual(len(starts), 2)

    def test_the_name_of_the_protocol_may_be_there_or_not(self):
        for variables in ({}, {"FAKE_CODEX_JSONRPC": "1"}):
            with self.subTest(variables=variables):
                seen = ask("run", CODEX, wanted={"provider": "codex", "answer": {"behavior": "allow"}, "steps": say("ask_perm", "hello")}, **variables)
                self.assertEqual([seen["session"], len(seen["models"]), ends(seen)], ["thr-codex-1", 2, ["completed", "completed"]])
                self.assertIn("DECISION accept. Codex Approved.Codex reply: hello", text_of(seen))

    def test_the_use_of_tokens_is_the_one_of_the_context_now(self):
        used = [event["usage"] for event in self.run_codex("hello")["events"] if event.get("subtype") == "context_usage"]
        self.assertEqual(used, [{"inputTokens": 2000, "cachedInputTokens": 3000, "outputTokens": 250, "reasoningTokens": 150, "totalTokens": 5400, "maxTokens": 272000}])

    def test_a_question_that_is_closed_elsewhere_goes_away(self):
        seen = self.run_codex("ask_elsewhere", {"stop": "Answered elsewhere"})
        self.assertEqual([len(requests(seen)), gone(seen), ends(seen)], [1, ["8004"], ["interrupted"]])
        self.assertEqual(gone(self.run_codex("ask_perm", answer={"behavior": "allow"})), [])  # the person closed this one

    def test_an_error_is_told(self):
        def told(seen):
            return [(event["goes_on"], event["text"]) for event in seen["events"] if event.get("subtype") == "agent_error"]

        once = self.run_codex("fail_once")
        self.assertEqual([told(once), ends(once)], [[(True, "Reconnecting... 1/5")], ["completed"]])
        now = self.run_codex("fail_now")
        self.assertEqual([told(now), [each["is_error"] for each in results(now)]], [[(False, "The model is not there")], [True]])

    def test_an_error_at_the_start_ends_the_turn(self):
        for method in ("initialize", "thread/start", "turn/start"):
            with self.subTest(method=method):
                self.assertEqual([(each["is_error"], each["result"]) for each in results(self.run_codex("hello", fails=method))], [(True, f"{method} does not work today")])

    def test_an_account_without_a_login_gets_no_message(self):
        home = PLACE / "account-out"
        home.mkdir()
        (home / "no-login").touch()
        seen = self.run_codex("hello", account=str(home))
        self.assertEqual([seen["runs"], seen["session"], text_of(seen)], [False, "", ""])
        self.assertIn("not logged in", results(seen)[0]["result"])

    def test_a_request_that_the_editor_does_not_know_gets_an_error(self):
        seen = self.run_codex("ask_unknown")
        self.assertEqual([text_of(seen), ends(seen)], ["CODE -32601.", ["completed"]])

    def test_what_waits_for_the_start_does_not_go_after_a_stop(self):
        seen = self.run_codex("hello", {"stop": ""}, "again")
        self.assertEqual([text_of(seen), ends(seen)], ["Codex reply: again", ["interrupted", "completed"]])

    def test_a_turn_stops_also_before_it_has_a_name(self):
        seen = self.run_codex("hello", "go_slow", {"stop": ""}, "again")
        self.assertEqual(ends(seen), ["completed", "interrupted", "completed"])
        self.assertIn("Codex reply: again", text_of(seen))

    def test_a_stop_ends_a_turn_that_waits_for_an_answer(self):
        seen = self.run_codex("ask_perm", {"stop": "control_request"}, "again")
        self.assertEqual([text_of(seen), ends(seen), gone(seen)], ["Codex reply: again", ["interrupted", "completed"], ["8001"]])


class AcpTest(unittest.TestCase):
    def run_acp(self, *steps, modes=None, fails="", variables=None, provider="opencode", **wanted):
        return ask("run", ACP, wanted={"provider": provider, "steps": steps_of(*steps), **wanted}, FAKE_ACP_MODES=json.dumps(modes or {}), FAKE_ACP_FAILS=fails, **(variables or {}))

    def assert_refused(self, seen, *words):
        """The message did not go, and the person knows why."""
        self.assertEqual([each["is_error"] for each in results(seen)], [True])
        self.assertEqual(text_of(seen), "")
        for word in (*words, "was not sent"):
            self.assertIn(word, results(seen)[0]["result"])

    def assert_stopped(self, seen):
        self.assertFalse(seen["runs"])
        self.assertEqual(told_modes(seen)[-1], "default")
        self.assertEqual([each["is_error"] for each in results(seen)], [True])
        self.assertIn('"Yolo", which never asks', results(seen)[0]["result"])

    def test_the_mode_on_the_screen_is_the_one_of_the_agent(self):
        asks = {"now": "ask", "all": ["code", "ask", "plan"]}
        for mode, modes, true_mode in (("default", {}, "build"), ("", {}, "build"), ("acceptEdits", {}, "build"), ("auto", {}, "build"), ("auto", asks, "ask"), ("bypassPermissions", {}, "build"), ("plan", {}, "plan"),
                                       ("default", asks, "ask"), ("acceptEdits", asks, "ask"), ("plan", asks, "plan"), ("plan", {**asks, "old": True}, "plan"), ("code", asks, "code")):
            with self.subTest(mode=mode, modes=modes):
                seen = self.run_acp("show_mode", mode=mode, modes=modes)
                self.assertEqual(text_of(seen), "MODE " + true_mode)
                told = mode if mode in ("acceptEdits", "auto") else true_mode # it has none of these, so the editor answers for it in the usual one
                self.assertEqual([seen["mode"], *told_modes(seen)], [told] * 2)
                self.assertEqual([name for name, needs in seen["needs"].items() if needs], ["bypassPermissions"])
        none = self.run_acp("show_mode", mode="default", modes={"now": "", "all": []})
        self.assertEqual([none["mode"], *told_modes(none), len(results(none))], ["default", "default", 1])

    def test_a_message_waits_for_its_mode_and_does_not_go_in_another_one(self):
        for modes, why in (({"all": ["build"]}, "plan"), ({"refuses": ["plan"]}, "Invalid value"), ({"refuses": ["plan"], "old": True}, "Invalid value")):
            with self.subTest(modes=modes):
                seen = self.run_acp("show_mode", mode="plan", modes=modes)
                self.assert_refused(seen, why, '"Build"')
                self.assertEqual([seen["mode"], *told_modes(seen)], ["build", "build"])
        again = self.run_acp("show_mode", "show_mode", mode="plan", modes={"refuses": ["plan"]})
        self.assertEqual(text_of(again), "MODE build")
        changed = self.run_acp("show_mode", {"mode": "plan"}, "show_mode", {"mode": "default"}, "show_mode", mode="default")
        self.assertEqual(text_of(changed), "MODE buildMODE planMODE build")
        self.assertEqual(told_modes(changed), ["build", "plan", "build"])
        late = self.run_acp("hello", {"mode": "plan"}, "show_mode", mode="default", modes={"refuses": ["plan"]})
        self.assertNotIn("MODE", text_of(late))
        self.assertEqual([each["is_error"] for each in results(late)], [False, True])

    def test_a_mode_chosen_while_the_agent_starts_is_shown_and_counts(self):
        seen = self.run_acp({"mode": "plan"}, "show_mode", mode="default")
        self.assertEqual([text_of(seen), *told_modes(seen)], ["MODE plan", "plan", "plan"])
        refused = self.run_acp({"mode": "plan"}, "show_mode", mode="default", modes={"refuses": ["plan"]})
        self.assert_refused(refused, '"Build"')
        self.assertEqual(told_modes(refused), ["plan", "build"])
        self.assertEqual(told_modes(self.run_acp({"mode": "yolo"}, "hello", mode="default"))[0], "default")

    def test_a_mode_that_never_asks_stops_the_agent(self):
        free = {"now": "yolo", "all": ["build", "plan", "yolo"]}
        by_itself = {**free, "now": "build"}
        for modes in (free, {**free, "old": True}):
            with self.subTest(modes=modes):
                seen = self.run_acp("hello", mode="default", modes=modes)
                self.assert_stopped(seen)
                self.assertEqual(text_of(seen), "")
        self.assert_stopped(self.run_acp("go_yolo", mode="default", modes=by_itself))
        with_model = self.run_acp("hello", mode="default", model="acp/pro", modes={**by_itself, "with_model": "yolo"})
        self.assert_stopped(with_model)
        self.assertEqual(text_of(with_model), "")
        self.assert_refused(self.run_acp("hello", mode="yolo", modes=by_itself), '"Yolo"', '"Build"')

        allowed = self.run_acp("show_mode", mode="yolo", modes=by_itself, canBypass=True)
        self.assertEqual([text_of(allowed), *told_modes(allowed)], ["MODE yolo", "yolo"])
        # Chosen or not, the person sees it before the first message goes there.
        seen = self.run_acp("hello", mode="default", modes=free, canBypass=True)
        self.assert_refused(seen, '"Yolo"')
        self.assertEqual(told_modes(seen), ["yolo"])

    def test_the_description_of_a_mode_can_say_that_it_never_asks(self):
        about = {"auto": "Fully autonomous \u2014 agent decides everything without asking.", "edits": "Auto-approves edit tools"}
        modes = {"now": "default", "all": ["default", "auto", "edits"], "about": about}
        for mode, true_mode in (("auto", "default"), ("edits", "edits")):
            seen = self.run_acp("show_mode", mode=mode, modes=modes, provider="opencode")
            self.assertEqual([text_of(seen), told_modes(seen)], [f"MODE {true_mode}", [true_mode]])
        by_itself = self.run_acp("go_auto", mode="default", modes=modes, provider="opencode")
        self.assertFalse(by_itself["runs"])
        self.assertIn('"Auto", which never asks', results(by_itself)[0]["result"])
        self.assertEqual(text_of(self.run_acp("show_mode", mode="auto", modes=modes, provider="opencode", canBypass=True)), "MODE auto")

    def variables(self, **wanted):
        return json.loads(text_of(self.run_acp("show_variables", **wanted)).removeprefix("VARIABLES "))

    def test_the_account_of_kimi_is_in_the_folder_that_it_looks_at(self):
        folder = str(PLACE / "account")
        self.assertEqual(Path(self.variables(provider="kimi", account=folder)["KIMI_CODE_HOME"]), Path(folder))

    def test_the_account_of_grok_is_apart_and_gets_no_key_of_the_api(self):
        folder, key = str(PLACE / "account"), {"XAI_API_KEY": "made-up"}
        seen = self.variables(provider="grok", account=folder, variables=key)
        self.assertEqual([Path(seen["GROK_HOME"]), seen["XAI_API_KEY"]], [Path(folder), ""])
        self.assertEqual(self.variables(provider="grok", variables=key)["XAI_API_KEY"], "", "also with the account of the computer")
        self.assertEqual(self.variables(provider="opencode", variables=key)["XAI_API_KEY"], "made-up")

    def test_kimi_has_the_auto_mode_of_the_editor_and_its_own_auto_never_asks(self):
        modes = {"now": "default", "all": ["default", "auto", "yolo"], "about": {"auto": "The best for most work"}}
        for mode, wanted, true_mode, told in (("auto", {}, "yolo", "auto"), ("auto", {"canBypass": True}, "yolo", "auto"), ("bypassPermissions", {}, "default", "default"), ("bypassPermissions", {"canBypass": True}, "auto", "bypassPermissions")):
            with self.subTest(mode=mode, wanted=wanted):
                seen = self.run_acp("show_mode", mode=mode, modes=modes, provider="kimi", **wanted)
                self.assertEqual([text_of(seen), told_modes(seen)], [f"MODE {true_mode}", [told]])
        self.assertTrue(self.run_acp("go_yolo", mode="default", modes=modes, provider="kimi")["runs"])
        self.assertFalse(self.run_acp("go_auto", mode="default", modes=modes, provider="kimi")["runs"])
        self.assertEqual(text_of(self.run_acp("show_mode", mode="auto", modes=modes, provider="opencode")), "MODE auto", "only Kimi has other names")

    def test_a_question_without_an_input_shows_all_that_it_tells(self):
        about = "Working directory\nC:/work\nRequesting approval to run it"
        one, two = ({"file_path": f"{name}.txt", "old_string": f"old {name}", "new_string": f"new {name}", "content": f"new {name}"} for name in ("one", "two"))
        for prompt, tool, given in (("ask_command", "Bash", {"command": "rm notes.txt"}), ("ask_change", "Edit", one), ("ask_changes", "Changes of files", {"changes": [one, two]})):
            with self.subTest(prompt=prompt):
                seen = self.run_acp(prompt, provider="kimi", answer={"behavior": "allow"})
                self.assertEqual([(each["tool_name"], each["input"]) for each in requests(seen)], [(tool, {**given, "description": about})])
                self.assertIn("CHOICE approve_once.", text_of(seen))

    def test_the_effort_goes_to_the_option_that_the_agent_has(self):
        for provider, option, wanted, asked in (("kimi", "thinking", {}, "thinking=high"), ("kimi", "", {}, ""), ("kimi", "late thinking", {}, ""), ("kimi", "late thinking", {"model": "acp/pro"}, "thinking=high"),
                                                ("grok", "", {}, "reasoning_effort=high"), ("antigravity", "", {}, "thought_level=high"), ("opencode", "", {}, "")):
            with self.subTest(provider=provider, option=option, wanted=wanted):
                seen = self.run_acp("show_effort", provider=provider, effort="high", variables={"FAKE_ACP_EFFORT": option}, **wanted)
                self.assertEqual(text_of(seen).strip(), f"EFFORT {asked}".strip())

    def test_grok_has_two_modes_that_it_does_not_list(self):
        modes = {"now": "default", "all": ["default", "plan"], "unlisted": True}
        for mode, true_mode in (("plan", "plan"), ("default", "default"), ("acceptEdits", "default"), ("auto", "default"), ("bypassPermissions", "default")):
            with self.subTest(mode=mode):
                seen = self.run_acp("show_mode", mode=mode, modes=modes, provider="grok", canBypass=True)
                self.assertEqual([text_of(seen), seen["mode"], seen["modes"]], [f"MODE {true_mode}", mode if mode in ("acceptEdits", "auto") else true_mode, ["default", "plan"]])

    def test_grok_asks_also_when_its_own_settings_say_that_it_never_does(self):
        for session in ("", "old-7"):
            with self.subTest(session=session):
                seen = self.run_acp("show_start", " show_told", provider="grok", session=session, server=str(ROOT / "python/nexteditor_mcp.py"))
                started, told = text_of(seen).removeprefix("START ").split("TOLD ")
                arguments, meta = json.loads(started)
                plugin = arguments.pop(5)
                self.assertEqual([arguments, meta], [["--permission-mode", "default", "agent", "--no-leader", "--plugin-dir", "stdio"], {"yoloMode": False}])
                self.assertTrue(os.path.samefile(plugin, ROOT / "python/grok_asks"))
                self.assertEqual(json.loads(told), [{"sessionId": seen["session"] or session, "yolo_mode": False, "auto_mode": False}])
                self.assertEqual(self.unasked(seen), [])
        self.assertEqual(text_of(self.run_acp("show_start", " show_told", provider="kimi")), 'START [["acp"], null]TOLD []')

    def unasked(self, seen):
        """What tells the person that Grok works without the plugin of the editor."""
        return [each["text"] for each in seen["events"] if each.get("subtype") == "agent_error"]

    def test_grok_works_without_the_plugin_and_says_that_it_does_not_ask_about_everything(self):
        for why, variables, given in (("too old", {"FAKE_ACP_OLD": "1"}, {"server": str(ROOT / "python/nexteditor_mcp.py")}), ("python/grok_asks", {}, {})):
            with self.subTest(why=why):
                seen = self.run_acp("show_start", provider="grok", variables=variables, **given)
                self.assertEqual(json.loads(text_of(seen).removeprefix("START "))[0], ["--permission-mode", "default", "agent", "--no-leader", "stdio"])
                self.assertEqual([each["is_error"] for each in results(seen)], [False])
                told, = self.unasked(seen)
                self.assertIn("does not ask before everything", told)
                self.assertIn(why, told)

    def test_the_plugin_of_grok_asks_about_all_but_what_only_looks(self):
        hook, = json.loads((ROOT / "python/grok_asks/hooks/hooks.json").read_text(encoding="utf-8"))["hooks"]["PreToolUse"]
        for name, asks in (("run_terminal_command", True), ("write", True), ("search_replace", True), ("use_tool", True), ("a_new_one", True), ("read_file_and_more", True), ("read_file", False), ("grep", False), ("spawn_subagent", False)):
            self.assertEqual(bool(re.match(hook["matcher"], name)), asks, name)
        command, = hook["hooks"]
        self.assertTrue(command["failClosed"])
        self.assertTrue(command["args"][-1].endswith("ask.json "), "the space at the end puts the path in quotes, for a folder with & in its name")
        self.assertEqual(json.loads((ROOT / "python/grok_asks/ask.json").read_text(encoding="utf-8"))["decision"], "ask")

    def test_what_a_hook_of_grok_puts_in_the_title_is_not_the_name_of_the_tool(self):
        board = {"tool_name": "nexteditor__board", "tool_input": {"operation": "list"}}
        true = {"_meta": {"x.ai/tool": {"name": "use_tool"}}}  # as Grok 1.0.122: the title is the tool inside, and only this says which one calls it
        for name, reason, told, first, more in (("plugin/nexteditor-asks/hooks:pre_tool_use[0].hooks[0]", "NextEditor asks", "", "nexteditor__board", true), ("mine", "Not on Friday", "Not on Friday", "use_tool", {})):
            with self.subTest(hook=name):
                title = f"{first} \u2014 hook '{name}' asks: {reason}"
                seen = self.run_acp("run_tools " + json.dumps([{"title": title, "kind": "other", "rawInput": board, "hook": {"hookName": name, "reason": reason}, **more}]), provider="grok", answer={"behavior": "allow"})
                asked = next(each["request"] for each in seen["events"] if each["type"] == "control_request")
                self.assertEqual((asked["tool_name"], asked["called"], asked["decision_reason"]), ("use_tool", "mcp__nexteditor__board", told))

    def test_only_grok_itself_says_that_a_call_starts_an_agent(self):
        meta = {"x.ai/tool": {"name": "spawn_subagent"}}
        server = {"server": str(ROOT / "python/nexteditor_mcp.py")}
        for provider, call, given, starts in (("grok", {"title": "Count", "_meta": meta}, server, True), ("grok", {"title": "spawn_subagent"}, server, False), ("kimi", {"title": "Count", "_meta": meta}, server, False), ("grok", {"title": "Count", "_meta": meta}, {}, False)):
            with self.subTest(provider=provider, call=call, given=given):
                seen = self.run_acp("run_tools " + json.dumps([{"kind": "other", "rawInput": {"prompt": "Count"}, **call}]), provider=provider, answer={"behavior": "allow"}, **given)
                self.assertEqual([each["request"]["starts_agent"] for each in seen["events"] if each["type"] == "control_request"], [starts])

    def test_grok_does_not_get_the_command_after_which_it_never_asks(self):
        seen = self.run_acp("/always-approve on", "  /always-approve", "hello", provider="grok")
        self.assertEqual([text_of(seen), [each["is_error"] for each in results(seen)]], ["ACP reply: hello", [True, True, False]])
        for provider, names in (("grok", ["review"]), ("opencode", ["review", "always-approve"])):
            told = next(each for each in self.run_acp("hello", provider=provider)["events"] if each.get("subtype") == "commands")
            self.assertEqual([each["name"] for each in told["commands"]], names)

    def test_the_tokens_of_grok_are_told(self):
        usage = results(self.run_acp("show_usage", provider="grok"))[0]["usage"]
        self.assertEqual([usage["inputTokens"], usage["cacheReadTokens"], usage["outputTokens"]], [30, 20, 5])

    def test_a_login_that_is_missing_is_said_with_the_page_for_it(self):
        for provider, name in (("kimi", "Kimi"), ("grok", "Grok")):
            for method, wanted in (("initialize", {}), ("session/new", {}), ("session/load", {"session": "old-7"}), ("session/prompt", {})):
                with self.subTest(provider=provider, method=method):
                    seen = self.run_acp("hello", provider=provider, fails=method, **wanted)
                    self.assertEqual([each["result"] for each in results(seen)], [f'{name} is not logged in with this account. Log in on the page "Accounts and limits", and send the message again'])
        self.assertEqual(text_of(self.run_acp("hello", fails="session/load", session="old-7")), "ACP reply: hello", "the others begin a new session")

    def test_the_question_has_the_command_also_when_only_the_tool_told_it(self):
        for prompt in ("ask_perm", "ask_perm_bare"):
            with self.subTest(prompt):
                self.assertEqual([each["input"] for each in requests(self.run_acp(prompt, answer={"behavior": "allow"}))], [{"command": "echo hi"}])

    def test_opencode_asks_before_edits_and_commands(self):
        for wanted in ({}, {"mode": "plan"}, {"mode": "bypassPermissions"}, {"canBypass": True}):
            with self.subTest(wanted=wanted):
                settings = json.loads(self.variables(**wanted)["OPENCODE_CONFIG_CONTENT"])
                for rules in (settings["permission"], *(settings["agent"][name]["permission"] for name in ("build", "general"))):
                    self.assertEqual([rules[name] for name in ("edit", "bash", "edi?", "bas?")], ["ask"] * 4)
                for name in ("plan", "explore"):
                    rules = settings["agent"][name]["permission"]
                    self.assertEqual([rules[name] for name in ("edit", "bash", "edi?", "bas?")], ["deny", "ask", "deny", "ask"])
                self.assertEqual(next(iter(settings["agent"]["build"]["permission"]["task"].items())), ("*", "ask"))  # the last rule counts
        self.assertEqual(self.variables(mode="bypassPermissions", canBypass=True)["OPENCODE_CONFIG_CONTENT"], "")
        self.assertEqual(self.variables(provider="gemini")["OPENCODE_CONFIG_CONTENT"], "")

    def test_a_mode_that_the_agent_takes_by_itself_is_told(self):
        seen = self.run_acp("go_plan show_mode", mode="default")
        self.assertEqual([seen["mode"], *told_modes(seen)], ["plan", "build", "plan"])

    def test_antigravity_has_its_own_names_and_never_asks_only_from_the_start(self):
        modes = {"now": "default", "all": ["default", "accept-edits", "plan"], "old": True}
        seen = self.run_acp("show_mode", mode="acceptEdits", modes=modes, provider="antigravity")
        self.assertEqual([text_of(seen), seen["mode"], *told_modes(seen)], ["MODE accept-edits", "acceptEdits", "acceptEdits"])
        self.assertEqual(seen["modes"], ["default", "acceptEdits", "plan"])
        others = dict.fromkeys(("default", "acceptEdits", "auto", "plan"), False)
        self.assertEqual(seen["needs"], {**others, "bypassPermissions": True})
        free = self.run_acp("hello", {"mode": "plan"}, "hello", mode="bypassPermissions", modes=modes, provider="antigravity", canBypass=True)
        self.assertEqual([free["mode"], *told_modes(free)], ["bypassPermissions"] * 3)
        self.assertEqual(free["needs"], {**dict.fromkeys(others, True), "bypassPermissions": False})
        unallowed = self.run_acp("hello", mode="bypassPermissions", modes=modes, provider="antigravity")
        self.assertEqual([unallowed["mode"], *told_modes(unallowed)], ["default", "default"])

    def test_several_ways_to_allow_are_a_choice_of_the_person(self):
        question = 'Which way?\n{"path":"notes.txt"}'
        for answer, choice in (("Fast", "way-0"), ("Safe", "way-1"), ("Safe (2)", "way-2"), ("No", "way-3"), ("the best one", "cancelled"), ("", "cancelled")):
            with self.subTest(answer=answer):
                seen = self.run_acp("ask_ways", answer={"behavior": "allow", "updatedInput": {"answers": {question: answer}}})
                asked = requests(seen)[0]
                self.assertEqual([asked["tool_name"], asked["tool_use_id"], asked["input"]["path"]], ["AskUserQuestion", "acp-tc-1", "notes.txt"])
                part = asked["input"]["questions"][0]
                self.assertEqual([part["question"], [each["label"] for each in part["options"]], part["multiSelect"]], [question, ["Fast", "Safe", "Safe (2)", "No"], False])
                self.assertIn(f"CHOICE {choice}.", text_of(seen))
        self.assertIn("CHOICE way-3.", text_of(self.run_acp("ask_ways", answer={"behavior": "deny"})))
        always = self.run_acp("ask_always", answer={"behavior": "allow"})
        self.assertEqual(requests(always)[0]["input"]["questions"][0]["options"][0], {"label": "Yes", "description": "It does not ask this again"})
        self.assertIn("CHOICE cancelled.", text_of(always))

    def test_the_agent_does_not_open_a_box_of_the_editor_by_its_name(self):
        seen = self.run_acp("ask_box", answer={"behavior": "allow"})
        self.assertEqual(requests(seen)[0]["tool_name"], "edit")
        self.assertNotIn("ExitPlanMode", json.dumps(seen["events"]))
        self.assertIn("CHOICE way-0.", text_of(seen))

    def test_the_session_goes_on(self):
        seen = self.run_acp("show_session", session="old-7")
        self.assertEqual([seen["session"], text_of(seen)], ["old-7", "SESSION old-7"])
        new = self.run_acp("show_session")
        self.assertEqual([new["session"], text_of(new)], ["acp-ses-1", "SESSION acp-ses-1"])

    def test_lines_that_the_screen_has_do_not_come_again(self):
        history = {"FAKE_ACP_HISTORY": "Old answer. "}
        for has_lines, text in ((False, "Old answer. ACP reply: hello"), (True, "ACP reply: hello")):
            with self.subTest(has_lines=has_lines):
                seen = self.run_acp("hello", session="old-7", hasLines=has_lines, variables=history)
                self.assertEqual(text_of(seen), text)
                self.assertEqual("old question" in json.dumps(seen["events"]), not has_lines)
                self.assertEqual("old-1" in json.dumps(seen["events"]), not has_lines)

    def test_an_error_at_the_start_ends_the_turn(self):
        for method in ("initialize", "session/new"):
            with self.subTest(method=method):
                seen = self.run_acp("hello", fails=method)
                self.assertEqual([(each["is_error"], each["result"]) for each in results(seen)], [(True, f"{method} does not work today")])
                self.assertFalse(seen["runs"])
        nameless = self.run_acp("hello", mode="plan", variables={"FAKE_ACP_SESSION": ""})
        self.assertEqual([each["result"] for each in results(nameless)], ["The agent opened no session"])

    def uses(self, *updates, provider="kimi"):
        """The name and the input of each use of a tool that the screen gets, and how many results."""
        seen = self.run_acp("use_tools " + json.dumps([{"toolCallId": "0:call_1", **each} for each in updates]), provider=provider)
        parts = [part for event in seen["events"] if event["type"] in ("assistant", "user") for part in event["message"]["content"]]
        self.assertLessEqual({part.get("id", part.get("tool_use_id")) for part in parts}, {"0:call_1"})
        return [(part["name"], part["input"]) for part in parts if part["type"] == "tool_use"], sum(part["type"] == "tool_result" for part in parts)

    def test_a_tool_gets_the_input_that_comes_after_it(self):
        begun, work = {"sessionUpdate": "tool_call", "title": "Bash", "status": "pending"}, {"command": "mkdir made"}
        told = {"sessionUpdate": "tool_call_update", "title": "Running: mkdir made", "status": "in_progress", "rawInput": work}
        done = {"sessionUpdate": "tool_call_update", "status": "completed"}
        self.assertEqual(self.uses(begun, told, told, done), ([("Bash", {}), ("Bash", work)], 1))
        self.assertEqual(self.uses({**begun, "rawInput": work}, {**told, "rawInput": {**work, "variant": "Bash"}}, done, provider="grok"), ([("Bash", work)], 1))
        self.assertEqual(self.uses(begun, {**told, "title": "mcp__nexteditor__board"}, done), ([("Bash", {}), ("mcp__nexteditor__board", work)], 1))
        self.assertEqual(self.uses({**begun, "title": ""}, {**told, "title": "Shell"}, done), ([("Tool", {}), ("Shell", work)], 1))
        self.assertEqual(self.uses(told, done), ([], 1))

    def test_the_tools_of_the_editor_have_one_name_for_all_agents(self):
        lines = {"lines": ["one"]}
        for provider, title, given in (("kimi", "mcp__nexteditor__board", lines), ("opencode", "nexteditor_board", lines), ("grok", "nexteditor__board", lines),
                                       ("grok", "use_tool", {"tool_name": "nexteditor__board", "tool_input": lines})):
            with self.subTest(provider=provider, title=title):
                self.assertEqual(self.uses({"sessionUpdate": "tool_call", "title": title, "rawInput": given}, provider=provider)[0], [("mcp__nexteditor__board", lines)])
        self.assertEqual(self.uses({"sessionUpdate": "tool_call", "title": "nexteditor_board of others", "rawInput": lines})[0], [("nexteditor_board of others", lines)])

    def test_the_server_of_the_editor_gives_only_tools_that_look(self):
        for session in ("", "old-7"):
            with self.subTest(session=session):
                self.assertEqual(text_of(self.run_acp("show_servers", session=session)), 'SERVERS [["nexteditor", "--inside", "--looks"]]')

    def test_a_request_that_the_editor_does_not_know_gets_an_error(self):
        seen = self.run_acp("ask_unknown")
        self.assertEqual([text_of(seen), ends(seen)], ["CODE -32601.", ["end_turn"]])

    def test_what_waits_for_the_start_or_for_a_mode_does_not_go_after_a_stop(self):
        seen = self.run_acp("hello", {"stop": ""}, "again")
        self.assertEqual([text_of(seen), ends(seen)], ["ACP reply: again", ["cancelled", "end_turn"]])
        changing = self.run_acp("hello", {"mode": "plan"}, "wrong", {"stop": ""}, "show_mode")
        self.assertEqual([text_of(changing), ends(changing)], ["ACP reply: helloMODE plan", ["end_turn", "cancelled", "end_turn"]])

    def test_no_and_stop_ends_the_turn(self):
        for prompt in ("ask_perm", "ask_ways"):
            with self.subTest(prompt=prompt):
                seen = self.run_acp(prompt, answer={"behavior": "deny", "interrupt": True})
                self.assertEqual([text_of(seen), ends(seen)], ["CHOICE cancelled. ", ["cancelled"]])
        goes_on = self.run_acp("ask_perm", answer={"behavior": "deny", "interrupt": False})
        self.assertIn("CHOICE reject_once.", text_of(goes_on))
        self.assertEqual(ends(goes_on), ["end_turn"])

    def test_a_stop_answers_every_question_that_waits(self):
        seen = self.run_acp("ask_two", {"stop": '"request_id":"9003"'}, "again")
        self.assertEqual([len(requests(seen)), text_of(seen), ends(seen)], [2, "CHOICE cancelled. CHOICE cancelled. ACP reply: again", ["cancelled", "end_turn"]])

    def test_a_question_that_comes_after_the_stop_is_not_shown(self):
        seen = self.run_acp("ask_late", {"stop": "works on it"}, "ask_perm", answer={"behavior": "allow"})
        self.assertEqual([len(requests(seen)), ends(seen)], [1, ["cancelled", "end_turn"]])
        self.assertEqual(text_of(seen), "ACP works on it. CHOICE cancelled. CHOICE allow_once. ACP Done.")

    def test_choices_in_groups(self):
        for grouped in (False, True):
            with self.subTest(grouped=grouped):
                seen = self.run_acp("show_mode", mode="plan", modes={"grouped": grouped})
                self.assertEqual([seen["modes"], seen["models"], text_of(seen)], [["build", "plan"], ["acp/fast", "acp/pro"], "MODE plan"])


def call_of(name, call, answer, failed=False, **given):
    """The updates of a tool of Kimi, which tells the input after the call. Without an answer it goes on."""
    update = {"sessionUpdate": "tool_call_update", "toolCallId": call}
    updates = [{"sessionUpdate": "tool_call", "toolCallId": call, "title": name, "status": "pending"}, {**update, "title": name, "status": "in_progress", "rawInput": given}]
    return updates + ([{**update, "status": "failed" if failed else "completed", "content": [{"type": "content", "content": {"type": "text", "text": answer}}]}] if answer else [])


def agent_of(call, task="", **given):
    return call_of("Agent", call, f"task_id: {task}\nstatus: running\n\nIt works." if task else "", description=f"Look at {call}", subagent_type="explore", prompt="Look.", **given)


def use(*calls):
    return "use_tools " + json.dumps([update for call in calls for update in call])


def listed(*tasks):
    return {"text": f"Background tasks ({len(tasks)}):\n" + "\n".join(f"- {task}: About {task} (running)" for task in tasks)}


def said(text):
    return {"sessionUpdate": "agent_message_chunk", "content": {"type": "text", "text": text}}


def grok_agent(id, *then, method="_x.ai/session/update", **given):
    """What Grok tells of a subagent: that it began, and each of the others with its own values."""
    told = {"method": method, "subagent_id": id}
    begun = {**told, "sessionUpdate": "subagent_spawned", "child_session_id": f"child-{id}", "subagent_type": "explore", "description": f"Look at {id}", **given}
    return [begun, *({**told, "sessionUpdate": f"subagent_{kind}", **values} for kind, values in then)]


A, B, JOB = "agent-aaaaaaaa", "agent-bbbbbbbb", "bash-cccccccc"
NONE = {"text": "No background tasks."}
ENDED = {"until": '"status":"ended"'}


class GrokSubagentsTest(unittest.TestCase):
    """Grok tells its subagents in messages of its own. The names are from its manual and its program, and no true run was seen."""

    def events(self, *updates, **wanted):
        seen = ask("run", ACP, wanted={"provider": "grok", "steps": steps_of(use(*updates)), **wanted})
        return [event for event in seen["events"] if event.get("subtype", "").startswith("task_")]

    def told(self, *updates, **wanted):
        rows = {}
        for event in self.events(*updates, **wanted):
            rows.setdefault(event["task_id"], []).append(event.get("task_type") or event.get("status") or event["description"])
        return rows

    def test_one_has_a_row_from_its_beginning_to_its_end(self):
        went = ("progress", {"duration_ms": 10, "turn_count": 1, "tool_call_count": 2, "tokens_used": 900}), ("finished", {"status": "completed", "tool_calls": 2})
        for method in ("_x.ai/session/update", "x.ai/session/update", "_x.ai/session_notification", "x.ai/session_notification"):
            with self.subTest(method):
                self.assertEqual(self.told(grok_agent("one", *went, method=method)), {"one": ["local_agent", "Working", "Working, 2 tools used", "completed"]})
        begun = self.events(grok_agent("one"))[0]
        self.assertEqual([begun["description"], begun["subagent_type"], begun["is_backgrounded"], begun["tells_moves"], begun["cannot_stop"]], ["Look at one", "explore", True, True, True])

    def test_the_other_way_to_write_the_names_is_known(self):
        method = "_x.ai/session/update"
        updates = [{"method": method, "sessionUpdate": kind, "subagentId": "one", **more} for kind, more in (("SubagentSpawned", {"description": "Look", "subagentType": "explore"}), ("SubagentProgress", {"toolCallCount": 1}), ("SubagentFinished", {"status": "failed"}))]
        self.assertEqual(self.told(updates), {"one": ["local_agent", "Working", "Working, 1 tool used", "failed"]})

    def test_a_message_by_the_clock_is_no_sign(self):
        same = [("progress", {"duration_ms": at, "turn_count": 1, "tool_call_count": 3}) for at in (10, 20, 30)]
        self.assertEqual(self.told(grok_agent("one", *same)), {"one": ["local_agent", "Working", "Working, 3 tools used"]})

    def test_each_end_has_its_name(self):
        for values, end in (({"status": "cancelled"}, "stopped"), ({"status": "failed", "error": "x"}, "failed"), ({"error": "It broke"}, "failed"), ({}, "completed")):
            with self.subTest(end=end, values=values):
                self.assertEqual(self.told(grok_agent("one", ("finished", values)))["one"][-1], end)

    def test_what_comes_after_the_end_or_without_a_beginning_makes_no_wrong_row(self):
        late = grok_agent("one", ("finished", {"status": "completed"}), ("progress", {"tool_call_count": 9}))
        self.assertEqual(self.told(late, grok_agent("two", ("finished", {}))[1:]), {"one": ["local_agent", "Working", "completed"]})
        self.assertEqual(self.told(grok_agent("two", ("progress", {"tool_call_count": 9}))[1:]), {"two": ["local_agent", "Working", "Working, 9 tools used"]})

    def test_a_command_in_the_background_has_a_row_until_its_end(self):
        told = {"method": "_x.ai/session/update"}
        begun = {**told, "sessionUpdate": "task_backgrounded", "tool_call_id": "call", "task_id": "job", "command": "build", "description": "Build it"}
        for values, end in (({"exit_code": 0}, "completed"), ({"exit_code": 2}, "failed"), ({"exit_code": None, "explicitly_killed": True}, "stopped")):
            with self.subTest(end):
                self.assertEqual(self.told([begun, {**told, "sessionUpdate": "task_completed", "task_snapshot": {"task_id": "job", **values}, "will_wake": True}]), {"job": ["local_bash", end]})
        self.assertEqual([self.events([begun])[0][key] for key in ("tool_use_id", "description")], ["call", "Build it"])
        self.assertEqual(self.told([{**told, "sessionUpdate": "task_completed", "task_snapshot": {"task_id": "job"}}]), {})

    def test_the_messages_of_another_maker_are_not_taken(self):
        self.assertEqual(self.told(grok_agent("one"), provider="kimi"), {})


class KimiTasksTest(unittest.TestCase):
    """The agents that Kimi starts are in the list of the editor, though it tells only their call and its result."""

    def talk(self, *steps, tasks=(NONE,), every=0.2, **wanted):
        return ask("run", ACP, wanted={"provider": "kimi", "steps": steps_of(*steps), "tasksEvery": every, **wanted}, FAKE_ACP_TASKS=json.dumps(tasks), FAKE_ACP_HISTORY="old answer")

    def rows(self, seen):
        """What was told of each row, in order: a kind, what it does, or its end."""
        events = [event for event in seen["events"] if event.get("subtype", "").startswith("task_")]
        self.assertTrue(all(event["cannot_stop"] for event in events))
        rows = {}
        for event in events:
            rows.setdefault(event["task_id"], []).append(event.get("task_type") or event.get("status") or event["description"])
        return rows

    def test_one_in_the_background_is_there_until_kimi_does_not_list_it(self):
        seen = self.talk(use(agent_of("one", A, run_in_background=True)), ENDED, "show_tasks", tasks=[listed(A), listed(A), NONE])
        self.assertEqual(self.rows(seen), {"one": ["local_agent", "Working", "In the background", "ended"]})
        self.assertEqual([text_of(seen), len(results(seen))], ["TASKS 3", 2])
        start = next(event for event in seen["events"] if event.get("subtype") == "task_started")
        self.assertEqual([start["tool_use_id"], start["description"], start["subagent_type"]], ["one", "Look at one", "explore"])

    def test_the_words_of_version_0_29_are_known(self):
        """Seen with 0.29.2: it lists those that ended too, and has another text for none."""
        def lines(*states):
            return {"text": f"Background tasks ({len(states)}):\n" + "\n".join(f"- {task}: {state} \u00b7 {words.get(task, task)} \u00b7 subagent=explore" for task, state in states)}
        words = {A: "Look at one", B: "Look at two"}
        both = [agent_of("one", A), agent_of("two", B)]
        listed_first = [lines((A, "running"), (B, "running"), ("question-dddddddd", "running")), lines((A, "completed"), (B, "running"))]
        seen = self.talk(use(*both), ENDED, {"rest": 0.5}, tasks=listed_first)
        self.assertEqual([self.rows(seen)["one"][-1], self.rows(seen)["two"][-1], text_of(seen)], ["ended", "In the background", ""])
        seen = self.talk(use(both[0]), ENDED, tasks=[{"text": "No background tasks for this session."}])
        self.assertEqual([self.rows(seen)["one"][-1], text_of(seen)], ["ended", ""])

    def test_words_that_nobody_knows_are_on_the_screen_only_once(self):
        seen = self.talk(use(agent_of("one", A, run_in_background=True)), {"rest": 1}, "show_tasks", tasks=[{"text": "Nothing at work."}])
        self.assertEqual([text_of(seen), self.rows(seen)["one"][-1]], ["Nothing at work.TASKS 1", "In the background"])

    def test_one_that_the_answer_waits_for_ends_as_its_result_says(self):
        for answer, failed, end in (("agent_id: x\nstatus: completed\n\nstatus: failed", False, "completed"), ("agent_id: x\nstatus: failed", False, "failed"), ("It broke", True, "failed")):
            with self.subTest(answer=answer):
                seen = self.talk(use(call_of("Agent", "one", answer, failed, description="Look", prompt="Look.")), {"rest": 0.5}, "show_tasks")
                self.assertEqual(self.rows(seen), {"one": ["local_agent", "Working", end]})
                self.assertEqual(text_of(seen), "TASKS 0")

    def test_a_command_has_a_row_only_in_the_background(self):
        there = call_of("Bash", "job", "", command="build", description="Build", run_in_background=True)
        seen = self.talk(use(call_of("Bash", "now", f"task_id: {JOB}", command="echo"), call_of("Bash", "bad", "No", True, command="x", run_in_background=True), there), ENDED)
        self.assertEqual(self.rows(seen), {"job": ["local_bash", "In the background", "ended"]})

    def test_what_goes_to_the_background_by_itself_has_a_row_too(self):
        """As 2.12 says it: a command whose time is over is moved there. Its first title can be a sentence, and then the editor does not know the tool."""
        result = f"task_id: {JOB}\npid: 7\ndescription: Make the model\nstatus: running\nautomatic_notification: true\nnext_step: The task now runs in the background."
        for moved in (call_of("Bash", "job", result, command="make", timeout=60), call_of("Running: make", "job", result, command="make"), call_of("Bash", "job", 'Tool "Bash" moved to the background.', command="make")):
            with self.subTest(moved[0]["title"]):
                seen = self.talk(use(moved), ENDED, "show_tasks", tasks=[listed(JOB), listed(JOB), NONE])
                self.assertEqual([self.rows(seen), text_of(seen)], [{"job": ["local_bash", "In the background", "ended"]}, "TASKS 3"])
        begun = next(event for event in seen["events"] if event.get("subtype") == "task_started")
        self.assertEqual(begun["description"], "make")

    def test_a_task_of_another_tool_is_understood(self):
        other = "mcp-tools-make-dddddddd"
        moved = call_of("mcp__tools__make", "x", 'Tool "mcp__tools__make" moved to the background.', thing="tree")
        self.assertEqual(self.rows(self.talk(use(moved), ENDED, tasks=[listed(other), NONE])), {"x": ["local_bash", "In the background", "ended"]})

    def test_nothing_is_asked_when_nothing_runs_or_kimi_does_not_know_it(self):
        self.assertEqual(text_of(self.talk("hello", {"rest": 0.6}, "show_tasks")), "ACP reply: helloTASKS 0")
        old = self.talk(use(agent_of("one", A, run_in_background=True)), {"rest": 0.6}, "show_tasks", tasks=[])
        self.assertEqual([text_of(old), self.rows(old)], ["TASKS 0", {"one": ["local_agent", "Working", "In the background"]}])

    def test_the_question_goes_at_once_and_then_waits_its_time(self):
        self.assertEqual(text_of(self.talk(use(agent_of("one", A)), {"rest": 0.6}, "show_tasks", every=15, tasks=[listed(A)])), "TASKS 1")

    def test_an_answer_that_is_not_understood_ends_nothing(self):
        for text in ("/tasks failed: it is busy", "Background tasks (2):\n- agent-zzzzzzzz: Other (running)"):
            with self.subTest(text=text):
                seen = self.talk(use(agent_of("one", A)), {"rest": 0.8}, "again", tasks=[{"text": text}])
                self.assertEqual([self.rows(seen)["one"][-1], text_of(seen)], ["In the background", "ACP reply: again"])

    def test_the_words_of_its_own_turn_are_not_cut(self):
        own = {**NONE, "before": [said("The agent ")], "after": [said("is done."), {"sessionUpdate": "usage_update", "used": 10, "size": 100}]}
        seen = self.talk(use(agent_of("one", A)), {"until": "context_usage"}, "again", tasks=[own])
        blocks = [event["event"]["type"] for event in seen["events"] if event["type"] == "stream_event"]
        self.assertEqual(text_of(seen), "The agent is done.ACP reply: again")
        self.assertEqual(blocks[:4], ["content_block_start", "content_block_delta", "content_block_delta", "content_block_stop"])
        self.assertEqual([self.rows(seen)["one"][-1], len(results(seen))], ["ended", 2])

    def test_a_resumed_agent_a_new_one_and_a_command_are_each_there_until_its_own_end(self):
        """As the person saw on 2026-12-30: the row of an agent that was resumed went away while it worked."""
        calls = [agent_of("again", A, resume="agent-9", run_in_background=True), agent_of("new", B, run_in_background=True), call_of("Bash", "job", "", command="make", description="Make it", run_in_background=True)]
        def lines(**tasks):
            return {"text": f"Background tasks ({len(tasks)}):\n" + "\n".join(f"- {name.replace('_', '-')}: {about} (running)" for name, about in tasks.items())}
        first = lines(agent_bbbbbbbb="Look at new", bash_cccccccc="Make it", agent_aaaaaaaa="Look at again")
        seen = self.talk(use(*calls), ENDED, "show_tasks", {"rest": 0.8}, tasks=[first, first, lines(agent_bbbbbbbb="Look at new", bash_cccccccc="Make it"), lines(agent_bbbbbbbb="Look at new")])
        self.assertEqual(self.rows(seen), {"again": ["local_agent", "Working", "In the background", "ended"], "new": ["local_agent", "Working", "In the background"], "job": ["local_bash", "In the background", "ended"]})

    def test_two_with_the_same_words_are_two(self):
        same = [call_of("Agent", call, "", description="Look", prompt=call, run_in_background=True) for call in ("one", "two")]
        both, one = ({"text": f"Background tasks ({len(tasks)}):\n" + "\n".join(f"- {task}: Look (running)" for task in tasks)} for tasks in ((A, B), (B,)))
        seen = self.talk(use(*same), ENDED, {"rest": 0.6}, tasks=[both, one])
        self.assertEqual(sorted(rows[-1] for rows in self.rows(seen).values()), ["In the background", "ended"])

    def test_one_that_ends_inside_the_turn_ends_with_its_result(self):
        done = [{"sessionUpdate": "tool_call_update", "toolCallId": call, "status": state, "content": [{"type": "content", "content": {"type": "text", "text": f"agent_id: agent-1\nstatus: {end}"}}]} for call, state, end in (("one", "completed", "completed"), ("two", "completed", "failed"))]
        seen = self.talk(use(agent_of("one", A, run_in_background=True), agent_of("two", B, run_in_background=True), done), {"rest": 0.5}, "show_tasks")
        self.assertEqual([self.rows(seen), text_of(seen)], [{"one": ["local_agent", "Working", "completed"], "two": ["local_agent", "Working", "failed"]}, "TASKS 0"])

    def test_the_result_that_comes_after_the_turn_is_dropped_and_the_list_tells_the_end(self):
        late = [{"ends": "end_turn"}, *call_of("Agent", "one", "agent_id: agent-1\nstatus: completed")[2:]]
        seen = self.talk(use(agent_of("one", A, run_in_background=True), late), ENDED, tasks=[listed(A), NONE])
        self.assertEqual(self.rows(seen), {"one": ["local_agent", "Working", "In the background", "ended"]})

    def test_a_result_that_comes_late_all_the_same_ends_it(self):
        for call, name, kind in (("one", "Agent", ["local_agent", "Working"]), ("job", "Bash", ["local_bash"])):
            with self.subTest(name):
                calls = call_of(name, call, "agent_id: x\nstatus: failed", description="It", run_in_background=True)
                seen = self.talk(use(calls[:2]), {"until": '"status":"failed"'}, tasks=[{**listed(A, JOB), "after": calls[2:]}])
                self.assertEqual(self.rows(seen)[call], [*kind, "In the background", "failed"])

    def test_a_call_that_the_list_has_not_is_over(self):
        seen = self.talk(use(agent_of("one", A), agent_of("two", B)), ENDED, {"rest": 0.5}, tasks=[{"text": f"Background tasks (1):\n- {JOB}: Other (running)"}])
        self.assertEqual(self.rows(seen), {**{each: ["local_agent", "Working", "In the background", "ended"] for each in ("one", "two")}, JOB: ["local_bash", "In the background"]})

    def test_a_stop_leaves_what_the_list_still_has(self):
        """One that was asked for in the background goes on after the turn is cancelled. Of one that is not there nobody says that it was done."""
        for tasks, end in (([listed(A)], "In the background"), ([NONE], "stopped")):
            with self.subTest(end):
                seen = self.talk(use(agent_of("one", A, run_in_background=True), [{"ends": "cancelled"}]), {"rest": 0.8}, tasks=tasks)
                self.assertEqual([self.rows(seen)["one"][-1], ends(seen)], [end, ["cancelled"]])

    def test_one_of_a_turn_that_kimi_began_by_itself(self):
        own = {**listed(A), "after": [*agent_of("two", B, run_in_background=True)[:2], {"sessionUpdate": "usage_update", "used": 10, "size": 100}]}
        seen = self.talk(use(agent_of("one", A, run_in_background=True)), ENDED, {"rest": 0.5}, tasks=[own, listed(B)])
        self.assertEqual([rows[-1] for rows in self.rows(seen).values()], ["ended", "In the background"])

    def test_a_result_that_says_at_once_that_it_goes_on_is_understood_too(self):
        with mock.patch.dict(os.environ, FAKE_ACP_AT_ONCE="1"):
            seen = self.talk(use(agent_of("one", A), call_of("Bash", "job", 'Tool "Bash" moved to the background.', command="make")), {"rest": 0.8}, tasks=[listed(A, JOB), listed(JOB)])
        self.assertEqual(self.rows(seen), {"one": ["local_agent", "Working", "In the background", "ended"], JOB: ["local_bash", "In the background"]})

    def test_a_message_of_the_person_does_not_wait_for_the_answer(self):
        seen = self.talk(use(agent_of("one", A)), {"rest": 0.6}, "hello", tasks=[{**NONE, "late": True}])
        self.assertEqual([text_of(seen), ends(seen), self.rows(seen)["one"][-1]], ["ACP reply: hello", ["end_turn"] * 2, "ended"])

    def test_one_that_began_after_the_question_is_not_ended_by_its_answer(self):
        seen = self.talk(use(agent_of("one", A)), {"rest": 0.6}, use(agent_of("two", B)), {"rest": 0.6}, tasks=[{**NONE, "late": True}, listed(B)])
        self.assertEqual([rows[-1] for rows in self.rows(seen).values()], ["ended", "In the background"])

    def test_a_session_that_goes_on_has_the_rows_of_what_still_works(self):
        for has_lines in (False, True):
            with self.subTest(has_lines=has_lines):
                seen = self.talk({"until": JOB}, "hello", {"rest": 0.6}, "show_tasks", session="ses-1", hasLines=has_lines, tasks=[listed(A, JOB), listed(A, JOB, B), listed(JOB, B)])
                self.assertEqual(self.rows(seen), {A: ["local_agent", "In the background", "ended"], JOB: ["local_bash", "In the background"]})
        self.assertEqual(self.rows(self.talk({"rest": 0.5}, "hello", session="ses-1")), {})

    def test_a_stop_ends_what_the_answer_waited_for(self):
        seen = self.talk(use(agent_of("one"), [{"ends": "cancelled"}]), {"rest": 0.5}, "show_tasks")
        self.assertEqual([self.rows(seen), text_of(seen)], [{"one": ["local_agent", "Working"]}, "TASKS 1"])

    def test_what_was_said_before_has_the_time_that_was_told_or_none(self):
        """Kimi tells no time, and the time of Grok is that of the first telling."""
        for provider, told, time in (("kimi", "", 0), ("grok", "1700000000123", 1700000000)):
            with self.subTest(provider):
                seen = ask("run", ACP, wanted={"provider": provider, "steps": steps_of("hello"), "session": "ses-1"}, FAKE_ACP_HISTORY="old answer", FAKE_ACP_TIME=told)
                self.assertEqual({event["past_time"] for event in seen["events"] if "past_time" in event}, {time})
                self.assertEqual([event.get("past_time") for event in seen["events"] if "old answer" in json.dumps(event) or "ACP reply" in json.dumps(event)], [time, None])


if __name__ == "__main__":
    unittest.main()
