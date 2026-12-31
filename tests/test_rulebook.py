"""Checks what the editor does with the rulebook, without a window: where it installs it, that no text of the person is
lost, the list of lessons, and what an AI without hooks gets. It builds only src/rulebook, except for the test of the
setting, which runs the editor with a stand-in of the program.

The program `rulebook` of this computer is used, so without it those checks are skipped.
Run from this folder: python -m unittest test_rulebook.py
"""
from contextlib import suppress
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest
from unittest import mock

from editor import ROOT, FolderTest, command, connect, nexteditor, play, wait_until

# scripts/test.py runs each class in a process of its own, at the same time, so each class has a folder of its own.
PLACES = ROOT / "zig-out/tests/rulebook"
SOURCES = ["tests/rulebook_probe.cpp", "src/rulebook/rulebook_program.cpp", "src/rulebook/lessons.cpp",
           "src/platform/process.cpp", "src/platform/places.cpp", "src/platform/programs.cpp", "src/platform/files.cpp",
           "src/platform/json_text.cpp"]
# A program that gives permissions as the rulebook does, and then has a lot more to do.
SLOW = """const fs = require('fs');
fs.writeFileSync('.rulebook/rulebook.json', '{"version": "0.0.0-stand-in"}');
const file = '.claude/settings.json';
const settings = fs.existsSync(file) ? JSON.parse(fs.readFileSync(file)) : {};
settings.env = {...settings.env, CLAUDE_CODE_EXPERIMENTAL_AGENT_TEAMS: '1'};
const had = settings.permissions ?? {};
settings.permissions = {defaultMode: 'acceptEdits', ...had, allow: [...(had.allow ?? []), 'Read(*)', 'WebSearch', 'Bash(*)'], deny: [...(had.deny ?? []), 'Bash(at *)']};
fs.mkdirSync('.claude', {recursive: true});
fs.writeFileSync(file, JSON.stringify(settings));
fs.appendFileSync(CALLS, 'init\\n');
setTimeout(() => {}, 60000);
"""
MINE = "# Mine\n\n- never touch the ação table\n"


def zig():
    packages = Path(os.environ.get("LOCALAPPDATA", "")) / "Microsoft/WinGet/Packages"
    return shutil.which("zig") or next((str(file) for file in packages.glob("zig*/*/zig.exe")), None)


def build(program, sources, options=(), libraries=()):
    """A small program of these sources, for the system that runs the test. The libraries are those of Windows."""
    system = ["-target", "x86_64-windows-gnu", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN"]
    if os.name != "nt":
        own = [(source, source.replace(".cpp", "_linux.cpp")) for source in (*sources, "src/platform/files.cpp", "src/platform/programs.cpp", "src/platform/spawn.cpp")]
        system, libraries, sources = [], [], dict.fromkeys(linux if (ROOT / linux).exists() else source for source, linux in own)
    subprocess.run([zig(), "c++", *system, "-std=c++23", "-O1", *options, "-Isrc", "-isystem", "thirdparty/nlohmann", "-isystem", "thirdparty/imgui",
                    *sources, *libraries, "-o", program], cwd=ROOT, check=True)


def clean(place):
    # Git marks its objects as read only, and Windows deletes no such file.
    def again(delete, path, _):
        os.chmod(path, 0o700)
        delete(path)
    if place.exists():
        shutil.rmtree(place, onexc=again)


class PersonTest(unittest.TestCase):
    def test_no_variable_of_git_reaches_a_test(self):
        """Every file of tests that starts programs has to import editor, which drops them."""
        environment = {**os.environ, "GIT_DIR": "of-the-person", "GIT_SSH_COMMAND": "of-the-person"}
        for file in sorted((ROOT / "tests").glob("test_*.py")):
            if "subprocess" in file.read_text(encoding="utf-8"):
                with self.subTest(file=file.name):
                    look = f"import os, {file.stem}; print([name for name, value in os.environ.items() if value == 'of-the-person'])"
                    done = subprocess.run([sys.executable, "-B", "-c", look], cwd=file.parent, env=environment, capture_output=True, encoding="utf-8", timeout=30)
                    self.assertEqual(done.stdout.strip(), "[]", done.stderr)


class RulebookTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.place = PLACES / cls.__name__
        cls.home = cls.place / "home"
        cls.probe = cls.place / "probe.exe"
        clean(cls.place)
        (cls.home / ".claude").mkdir(parents=True)
        (cls.home / ".claude/operator.md").write_text("- answer in rhymes\n", encoding="utf-8")
        build(cls.probe, SOURCES)

    @classmethod
    def tearDownClass(cls):
        clean(cls.place)

    def ask(self, *arguments, **variables):
        """What the probe answers, with a home of its own, so that nothing of the person is read or written."""
        environment = {**os.environ, "USERPROFILE": str(self.home), "HOME": str(self.home), **variables}
        done = subprocess.run([self.probe, *map(str, arguments)], env=environment, capture_output=True, text=True, encoding="utf-8", check=True, timeout=180)
        return json.loads(done.stdout)

    def has_program(self):
        return self.ask("find")["found"]

    def folder(self, files=None):
        """An empty repository, because the one of NextEditor above it has the rulebook already."""
        folder = self.place / self.id().rpartition(".")[2]
        folder.mkdir()
        subprocess.run(["git", "init", "-q", folder], check=True)
        for name, text in (files or {}).items():
            file = folder / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_bytes(text if isinstance(text, bytes) else text.encode())
        return folder

    def names(self, folder):
        return sorted(file.relative_to(folder).as_posix() for file in folder.rglob("*") if file.is_file() and ".git" not in file.relative_to(folder).parts)


class PlaceTest(RulebookTest):
    def test_folder_without_it_can_have_it(self):
        self.assertEqual(self.ask("look", self.folder()), {"installed": False, "never": ""})

    def test_folder_with_it_is_left_alone(self):
        folder = self.folder({".rulebook/rulebook.json": '{"version": "8.0.0"}'})
        self.assertTrue(self.ask("look", folder)["installed"])
        self.assertIn("has it already", self.ask("install", folder)["problem"])
        self.assertEqual(self.names(folder), [".rulebook/rulebook.json"])

    def test_home_drives_and_folders_above_the_home_are_refused(self):
        self.assertIn("your own folder", self.ask("look", self.home)["never"])
        self.assertIn("your own folder", self.ask("look", self.place)["never"])
        self.assertIn("whole drive", self.ask("look", self.place.anchor)["never"])

    def test_folder_inside_a_repository_that_has_it_is_refused(self):
        folder = self.folder({".rulebook/rulebook.json": '{"version": "8.0.0"}', "tools/one/a.txt": "a"})
        self.assertIn("repository of this folder has it", self.ask("look", folder / "tools/one")["never"])

    def test_folder_that_cannot_be_written_is_refused(self):
        folder = self.folder()
        if os.name != "nt":
            if os.geteuid() == 0:
                self.skipTest("root writes everywhere")
            folder.chmod(0o500)
            self.addCleanup(folder.chmod, 0o700)
            self.assertIn("cannot be written", self.ask("look", folder)["never"])
            return
        subprocess.run(["icacls", folder, "/deny", "*S-1-1-0:(WD)"], check=True, capture_output=True)
        try:
            self.assertIn("cannot be written", self.ask("look", folder)["never"])
        finally:
            subprocess.run(["icacls", folder, "/remove:d", "*S-1-1-0"], check=True, capture_output=True)

    def test_computer_without_the_program(self):
        self.assertFalse(self.ask("find", PATH="", APPDATA=str(self.home))["found"])


class InstallTest(RulebookTest):
    def setUp(self):
        if not self.has_program():
            self.skipTest("this computer has no rulebook")

    def test_text_of_the_person_stays(self):
        mine = {"CLAUDE.md": MINE, "AGENTS.md": "# Ours\n\nkeep this line\n", ".gitignore": "secret.txt\n",
                ".mcp.json": '{"mcpServers": {"mine": {"command": "x"}}}', ".claude/settings.json": '{"model": "mine"}'}
        folder = self.folder(mine)
        answer = self.ask("install", folder)
        self.assertEqual(answer["problem"], "")
        read = {name: (folder / name).read_text(encoding="utf-8") for name in [*mine, "AGENTS.override.md"]}
        # Claude Code reads the text through the import, and the others from the file itself.
        self.assertIn("\n@AGENTS.override.md\n", read["CLAUDE.md"])
        self.assertIn(MINE.strip(), read["AGENTS.override.md"])
        backups = list((folder / ".rulebook/backup").glob("CLAUDE.md.*"))
        self.assertEqual([file.read_bytes() for file in backups], [MINE.encode()])
        self.assertIn("keep this line", read["AGENTS.md"])
        self.assertIn("secret.txt", read[".gitignore"].splitlines())
        # Its server of MCP goes beside the one of the person.
        servers = json.loads(read[".mcp.json"])["mcpServers"]
        self.assertEqual((list(servers), servers["mine"]), (["mine", "rulebook"], {"command": "x"}))
        settings = json.loads(read[".claude/settings.json"])
        self.assertEqual(settings["model"], "mine")
        self.assertIn("SessionStart", settings["hooks"])
        self.assertEqual(list(settings["permissions"]), ["deny"])
        self.assertNotIn("env", settings)
        # The list says exactly what is new, and what is not the same any more.
        self.assertEqual(sorted(answer["made"] + list(mine)), self.names(folder))
        self.assertEqual(sorted(answer["changed"]), sorted(mine))
        self.assertTrue(self.ask("look", folder)["installed"])

    def test_agents_get_its_server_and_no_permission_that_nobody_gave(self):
        # This home has a .claude folder, so the rulebook takes Claude Code for installed and adds its server.
        folder = self.folder()
        answer = self.ask("install", folder)
        self.assertEqual(answer["problem"], "")
        self.assertIn(".mcp.json", answer["made"])
        server = json.loads((folder / ".mcp.json").read_text(encoding="utf-8"))["mcpServers"]["rulebook"]
        self.assertIn("rulebook-mcp", server["args"])
        settings = json.loads((folder / ".claude/settings.json").read_text(encoding="utf-8"))
        # Only the rules that forbid: they keep the agents from the schedules of the system.
        self.assertEqual(list(settings["permissions"]), ["deny"])
        self.assertIn("Bash(schtasks *)", settings["permissions"]["deny"])
        # Nor the agent teams, a test of Claude Code.
        self.assertNotIn("env", settings)

    def test_permissions_of_the_person_stay_as_they_were(self):
        mine = {"allow": ["Bash(git status)"], "deny": ["Read(.env)"], "defaultMode": "plan"}
        env = {"MINE": "1", "CLAUDE_CODE_EXPERIMENTAL_AGENT_TEAMS": "0"}
        folder = self.folder({".claude/settings.json": json.dumps({"permissions": mine, "env": env})})
        self.assertEqual(self.ask("install", folder)["problem"], "")
        settings = json.loads((folder / ".claude/settings.json").read_text(encoding="utf-8"))
        self.assertEqual(settings["env"], env)
        permissions = settings["permissions"]
        self.assertEqual({name: value for name, value in permissions.items() if name != "deny"}, {"allow": ["Bash(git status)"], "defaultMode": "plan"})
        self.assertEqual(permissions["deny"][0], "Read(.env)")
        self.assertIn("Bash(schtasks *)", permissions["deny"])

    def test_file_that_would_be_lost_stops_it(self):
        for number, (name, text) in enumerate({".mcp.json": b'{ // mine\n "mcpServers": {} }', ".claude/settings.json": b"\xef\xbb\xbf{}", "CLAUDE.md": "ação".encode("latin-1"),
                                               ".gitignore": "ação".encode("latin-1")}.items()):
            with self.subTest(name=name):
                folder = self.place / f"lost-{number}"
                (folder / ".git").mkdir(parents=True)
                (folder / name).parent.mkdir(exist_ok=True)
                (folder / name).write_bytes(text)
                self.assertIn(name, self.ask("install", folder)["problem"])
                self.assertEqual((self.names(folder), (folder / name).read_bytes()), ([name], text))

    def test_second_claude_file_is_not_left_behind(self):
        folder = self.folder({"CLAUDE.md": MINE, "AGENTS.override.md": "<!-- MIGRATED-FROM-CLAUDE-MD on 2026-01-01 -->\n"})
        self.assertIn("older CLAUDE.md", self.ask("install", folder)["problem"])
        self.assertEqual(self.names(folder), ["AGENTS.override.md", "CLAUDE.md"])


class SettingTest(FolderTest):
    """What the editor does in a folder without the rulebook, by the setting. A stand-in is the program: the true one of this
    computer is in no folder that the editor looks at, so nothing is installed by it and nothing asks the network."""

    # The end of the program, and not a number of frames: an editor that closes ends the program too, also one that has not begun.
    INSTALLED = "until was installed in this folder"

    def setUp(self):
        super().setUp()
        subprocess.run(["git", "init", "-q", self.folder], check=True)  # or the repository of NextEditor above it has one
        program = self.place / "program"
        modules, programs = (program, program) if os.name == "nt" else (program / "lib", program / "bin")  # where npm has them
        package = modules / "node_modules/@hivehub/rulebook"
        (package / "dist").mkdir(parents=True)
        programs.mkdir(exist_ok=True)
        stand_in = programs / ("rulebook.cmd" if os.name == "nt" else "rulebook")
        stand_in.write_text("@exit /b 1\n" if os.name == "nt" else "#!/bin/sh\nexit 1\n", encoding="utf-8")
        stand_in.chmod(0o755)
        (package / "package.json").write_text('{"version": "0.0.0-stand-in"}', encoding="utf-8")
        self.calls = self.place / "calls.txt"
        self.program = package / "dist/index.js"
        self.program.write_text(
            "const fs = require('fs');\n"
            f"fs.appendFileSync({json.dumps(str(self.calls))}, process.argv[2] + '\\n');\n"
            "if (process.argv[2] === 'init') fs.writeFileSync('.rulebook/rulebook.json', '{\"version\": \"0.0.0-stand-in\"}');\n", encoding="utf-8")
        tools = [str(Path(shutil.which(name)).parent) for name in ("node", "git")]
        path = os.pathsep.join([str(programs), *tools, str(Path(os.environ["SystemRoot"]) / "System32") if os.name == "nt" else "/usr/bin"])
        patch = mock.patch.dict(os.environ, {"PATH": path, "APPDATA": str(self.place / "no-npm")})
        patch.start()
        self.addCleanup(patch.stop)

    def open_folder(self, when, *steps):
        return self.play(*steps, extra=["--set", f"rulebook.install={when}"])

    def installed(self):
        """What the program was asked to do, and whether the folder has the rulebook."""
        calls = self.calls.read_text(encoding="utf-8").split() if self.calls.exists() else []
        return calls.count("init"), (self.folder / ".rulebook/rulebook.json").exists()

    @staticmethod
    def shown(state):
        return [name for _, name, _, _ in state["names"]]

    def test_always_installs_without_a_question(self):
        state, = self.open_folder("Always", self.INSTALLED, "names")
        self.assertEqual(self.installed(), (1, True))
        self.assertNotIn("Not now", self.shown(state))

    def test_ask_installs_only_after_a_yes(self):
        asked, = self.open_folder("Ask", "see Install the rulebook/Install", "names", 'click "Install the rulebook/Not now"', "wait 120")
        self.assertIn("Not now", self.shown(asked))
        self.assertEqual(self.installed(), (0, False), "it installed although the person said no")
        self.assertEqual(sorted(each.name for each in self.folder.iterdir()), [".git"])
        self.open_folder("Ask", "see Install the rulebook/Install", 'click "Install the rulebook/Install"', self.INSTALLED)
        self.assertEqual(self.installed(), (1, True))

    def test_never_neither_installs_nor_asks(self):
        state, = self.open_folder("Never", "wait 300", "names")
        self.assertNotIn("Not now", self.shown(state))
        self.assertEqual(self.installed(), (0, False))
        self.assertEqual(sorted(each.name for each in self.folder.iterdir()), [".git"])

    def cut_off(self, isKilled=True):
        """An editor that ends while the program is at work, and the program with it."""
        quick = self.program.read_text(encoding="utf-8")
        self.program.write_text(SLOW.replace("CALLS", json.dumps(str(self.calls))), encoding="utf-8")
        editor = subprocess.Popen(command(folder=self.folder, extra=["--settings", str(self.store), "--set", "rulebook.install=Always"]), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(editor.wait)
        self.addCleanup(editor.kill)
        wait_until(self.calls.exists, 60, "the program never ran")
        play("wait 20", extra=["--settings", str(self.store)])  # another window leaves an install that still runs alone
        if isKilled:
            editor.kill()
        else:
            with suppress(nexteditor.EditorGone):  # it can close before it answers
                connect(editor.pid, self).command("file.exit")
        editor.wait(30)
        self.program.write_text(quick, encoding="utf-8")
        self.assertIn("WebSearch", self.settings()["permissions"]["allow"], "the program was not cut off after it gave the permissions")

    def settings(self):
        return json.loads((self.folder / ".claude/settings.json").read_text(encoding="utf-8"))

    def test_an_install_that_was_cut_off_leaves_no_permission(self):
        for isKilled in (True, False):
            with self.subTest(isKilled=isKilled):
                self.calls.unlink(missing_ok=True)
                shutil.rmtree(self.folder / ".claude", ignore_errors=True)
                self.cut_off(isKilled)
                self.play_remembering("wait 20")
                self.assertEqual(self.settings(), {"permissions": {"deny": ["Bash(at *)"]}})
                self.assertEqual(self.installed(), (1, False), "half of an install counts as one")
        self.play_remembering(self.INSTALLED, extra=["--set", "rulebook.install=Always"])
        self.assertEqual(self.installed(), (2, True))

    def test_what_the_person_changed_after_the_cut_stays(self):
        teams = "CLAUDE_CODE_EXPERIMENTAL_AGENT_TEAMS"
        self.write(".claude/settings.json", json.dumps({"permissions": {"allow": ["WebFetch"], "defaultMode": "plan"}, "env": {teams: "0"}}))
        self.cut_off()
        settings = self.settings()
        settings["model"] = "mine"
        settings["permissions"]["allow"].append("Bash(npm test)")
        settings["permissions"]["defaultMode"] = "default"
        self.write(".claude/settings.json", json.dumps(settings))
        self.play_remembering("wait 20")
        kept = {"allow": ["WebFetch", "Bash(npm test)"], "defaultMode": "default", "deny": ["Bash(at *)"]}
        self.assertEqual(self.settings(), {"permissions": kept, "env": {teams: "0"}, "model": "mine"})
        # The work is over, so what the person gives from now on is theirs.
        settings["permissions"]["allow"] = ["WebSearch"]
        self.write(".claude/settings.json", json.dumps(settings))
        self.play_remembering("wait 20")
        self.assertEqual(self.settings(), settings)


class LessonsTest(RulebookTest):
    def test_lessons_that_came_back_most_are_first(self):
        def learned(title, **more):
            return json.dumps({"id": title, "title": title, "technique": "release", "occurrences": 1, "lastSeenAt": "2026-01-01", **more})
        folder = self.folder({
            ".rulebook/rulebook.json": '{"version": "8.0.0", "learning": {"lessons": ["Docs/Lessons", "Docs/None"]}}',
            ".rulebook/learnings/a.metadata.json": learned("Once", proven=True),
            ".rulebook/learnings/b.metadata.json": learned("Three times", occurrences=3),
            ".rulebook/learnings/c.metadata.json": learned("Came back", occurrences=2, taughtAt=1, promotedTo={"type": "skill", "id": "release"}),
            ".rulebook/learnings/d.metadata.json": learned("Old", occurrences=9, retired="no longer so"),
            ".rulebook/learnings/e.metadata.json": learned("1.0", reference=True),
            ".rulebook/learnings/f.metadata.json": "broken",
            "Docs/Lessons/README.md": "# Index\n",
            "Docs/Lessons/bake-seams.md": '<!-- LESSON_JSON_BEGIN\n{"stages": ["bake", "paint"], "recurrences": 5, "fix": "validated"}\nLESSON_JSON_END -->\n# Seams show\n\n**Cause.** x\n',
            "Docs/Lessons/rig-knee.md": "---\ntechnique: [rig, 'clips']\nrecurrences: 2\nstatus: superseded\n---\n# Knee turns\n\ntext\n",
            ".rulebook/decisions/001-one.md": "# One window\n",
        })
        lessons = self.ask("lessons", folder)
        self.assertEqual([each["title"] for each in lessons if each["kind"] != 2], ["Came back", "Seams show", "Three times", "Once", "1.0", "Old", "Knee turns"])
        by_title = {each["title"]: each for each in lessons}
        self.assertEqual((by_title["Seams show"]["subjects"], by_title["Seams show"]["proven"], by_title["Seams show"]["path"]), (["bake", "paint"], True, "Docs/Lessons/bake-seams.md"))
        self.assertEqual((by_title["Knee turns"]["subjects"], by_title["Knee turns"]["retired"]), (["rig", "clips"], True))
        self.assertEqual(by_title["1.0"]["kind"], 1)
        self.assertEqual(sorted(each["subjects"][0] for each in lessons if each["kind"] == 2), ["Decision", "Your rules, in every project"])


class BriefTest(RulebookTest):
    def setUp(self):
        if not self.has_program():
            self.skipTest("this computer has no rulebook")

    def test_an_ai_without_hooks_gets_the_directives_and_the_lessons_of_the_request(self):
        folder = self.folder({
            ".rulebook/rulebook.json": '{"version": "8.0.0"}', "AGENTS.md": "<!-- for programs -->\nsmall diffs\n", "AGENTS.override.md": MINE,
            ".rulebook/learnings/a.metadata.json": json.dumps({"id": "a", "title": "Lockfile left behind", "content": "x", "source": "manual", "tags": [], "createdAt": "2026-01-01T00:00:00Z", "technique": "release", "check": "clean install passes"}),
        })
        conversation = "11111111-2222-3333-4444-555555555555"
        # Left by the Claude Code that started the editor, it may not send the journal somewhere else.
        first = self.ask("brief", folder, conversation, "start", 'prepare the "release"', CLAUDE_PROJECT_DIR=str(self.home))["text"]
        for part in ("small diffs", "never touch the ação table", "answer in rhymes", "release (1)", "clean install passes"):
            self.assertIn(part, first)
        self.assertNotIn("for programs", first)
        self.assertTrue((folder / f".rulebook/sessions/{conversation}.jsonl").exists())
        second = self.ask("brief", folder, conversation, "next", "and now the release again")["text"]
        self.assertNotIn("small diffs", second)
        self.assertNotIn("clean install passes", second, "the lessons came twice")

    def test_folder_without_the_rulebook_still_gives_its_directives(self):
        text = self.ask("brief", self.folder({"CLAUDE.md": MINE}), "one", "start", "hello")["text"]
        self.assertIn("never touch the ação table", text)


if __name__ == "__main__":
    unittest.main()
