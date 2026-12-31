"""Checks what the other agents may do: the links of Codex and of ACP, with the fake agents and without a window.
Builds a small probe from src/agent with zig c++.

Run from this folder: python -m unittest test_links.py
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import unittest

from editor import on_windows, remove
from test_rulebook import ROOT, zig

PLACE = ROOT / f"zig-out/tests/links-{os.getpid()}"
PROBE = PLACE / "probe.exe"
FLAGS = ["-std=c++23", "-O1", "-Wall", "-Wextra", "-Werror", "-Isrc", "-isystem", "thirdparty/nlohmann"]
if os.name == "nt":
    PLATFORM = ("agent_ceiling", "files", "json_text", "kept_process", "places", "process", "processors", "programs")
    REMOTE = ("channel", "kept_pipe")
    FLAGS += ["-target", "x86_64-windows-gnu", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-ladvapi32", "-lbcrypt", "-lntdll", "-lshell32", "-lole32", "-luser32", "-lpsapi"]
else:
    PLATFORM = ("agent_ceiling_linux", "files_linux", "json_text", "kept_process_linux", "places_linux", "process_linux", "spawn_linux", "processors_linux", "programs_linux")
    REMOTE = ()


def build(probe, source, *links):
    """A program of its own from this file of the tests and these links of src/agent, without the window."""
    probe.parent.mkdir(parents=True, exist_ok=True)
    sources = [*(f"src/agent/{name}.cpp" for name in links), *(f"src/platform/{name}.cpp" for name in PLATFORM), *(f"src/remote/{name}.cpp" for name in REMOTE)]
    subprocess.run([zig(), "c++", source, *sources, *FLAGS, "-o", probe], cwd=ROOT, check=True)

ACP, CODEX = ROOT / "tests/fake_acp.py", ROOT / "tests/fake_codex.py"


def setUpModule():
    build(PROBE, "tests/link_probe.cpp", "acp_link", "agent_link", "claude_link", "codex_link", "diff")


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
        program = self.project / ("codex.cmd" if os.name == "nt" else "codex")
        program.write_text("@echo off\n" if os.name == "nt" else "#!/bin/sh\n", encoding="utf-8")
        program.chmod(0o755)
        nothing = {name: str(self.place) for name in ("APPDATA", "USERPROFILE", "HOME")}
        path = os.pathsep.join([".", "", str(Path(os.environ["SYSTEMROOT"]) / "System32") if os.name == "nt" else "/usr/bin"])
        for command in (program.name, "codex", f"./{program.name}"):
            self.assertEqual(ask("find", command, folder=self.project, PATH=path, **nothing), {"custom": "", "codex": ""}, command)
        found = ask("find", "codex", folder=self.place, PATH=str(self.project), **nothing)
        self.assertEqual([Path(each) for each in found.values()], [program] * 2)

    @on_windows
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
        for words in ("Fully autonomous \u2014 agent decides everything without asking.", "Edits files and runs commands without asking", "Auto-approves all tools", "Never asks", "Works in the folder. Does not ask."):
            self.assertTrue(ask("never", "auto", "Auto", words)["never"], words)
        for words in ("Auto-approves edit tools", "Approve file edits in the workspace without asking.", "Changes files without asking, but asks before commands", "Edits without asking but asks for commands",
                      "Manual approvals; tools execute normally.", "Read-only planning; no tool execution.", "Prompts for approval", "Prompts for dangerous operations", ""):
            self.assertFalse(ask("never", "auto", "Auto", words)["never"], words)


class CodexTest(unittest.TestCase):
    def run_codex(self, *steps, gives=None, fails="", **wanted):
        return ask("run", CODEX, wanted={"provider": "codex", "steps": steps_of(*steps), **wanted}, FAKE_CODEX_GIVES=json.dumps(gives or {}), FAKE_CODEX_FAILS=fails)

    def test_each_mode_asks_for_its_rights(self):
        asks = "untrusted workspaceWrite user"
        for mode, free, rights, true_mode in (("default", False, asks, "default"), ("", False, asks, "default"), ("acceptEdits", False, asks, "default"), ("auto", False, "on-request workspaceWrite user", "auto"),
                                              ("plan", False, "untrusted readOnly user", "plan"), ("bypassPermissions", False, asks, "default"), ("bypassPermissions", True, "never dangerFullAccess user", "bypassPermissions")):
            with self.subTest(mode=mode, free=free):
                seen = self.run_codex("show_rights", mode=mode, canBypass=free)
                self.assertEqual(text_of(seen), "RIGHTS " + rights)
                self.assertEqual([seen["mode"], seen["told"], *told_modes(seen)], [true_mode] * 3)
                self.assertEqual(seen["modes"], ["default", "auto", "plan"])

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
        batch = tools / ("codex.cmd" if os.name == "nt" else "codex")
        batch.write_text(f'@"{sys.executable}" -X utf8 "{CODEX}" %*\n' if os.name == "nt" else f'#!/bin/sh\nexec "{sys.executable}" "{CODEX}" "$@"\n', encoding="utf-8")
        batch.chmod(0o755)
        for program in (CODEX, batch):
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
        for mode, modes, true_mode in (("default", {}, "build"), ("", {}, "build"), ("acceptEdits", {}, "build"), ("auto", {}, "build"), ("bypassPermissions", {}, "build"), ("plan", {}, "plan"),
                                       ("default", asks, "ask"), ("acceptEdits", asks, "ask"), ("plan", asks, "plan"), ("plan", {**asks, "old": True}, "plan"), ("code", asks, "code")):
            with self.subTest(mode=mode, modes=modes):
                seen = self.run_acp("show_mode", mode=mode, modes=modes)
                self.assertEqual(text_of(seen), "MODE " + true_mode)
                self.assertEqual([seen["mode"], *told_modes(seen)], [true_mode] * 2)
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
            seen = self.run_acp("show_mode", mode=mode, modes=modes, provider="kimi")
            self.assertEqual([text_of(seen), told_modes(seen)], [f"MODE {true_mode}", [true_mode]])
        by_itself = self.run_acp("go_auto", mode="default", modes=modes, provider="kimi")
        self.assertFalse(by_itself["runs"])
        self.assertIn('"Auto", which never asks', results(by_itself)[0]["result"])
        self.assertEqual(text_of(self.run_acp("show_mode", mode="auto", modes=modes, provider="kimi", canBypass=True)), "MODE auto")

    def variables(self, **wanted):
        return json.loads(text_of(self.run_acp("show_variables", **wanted)).removeprefix("VARIABLES "))

    def test_the_account_of_kimi_is_in_the_folder_that_it_looks_at(self):
        folder = str(PLACE / "account")
        self.assertEqual(Path(self.variables(provider="kimi", account=folder)["KIMI_CODE_HOME"]), Path(folder))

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


if __name__ == "__main__":
    unittest.main()
