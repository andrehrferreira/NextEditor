"""Checks the terminal in the container of a project in the window (docs/specs/remote-machines.md, Containers): menu, questions and who may
answer them. Docker of these tests is tests/fake_docker.cpp, so the true one of this PC is never called. The layer under it is in
test_container.py.

Build first (zig build), then: python -m unittest test_container_window.py
"""
import json
import os
import shutil
import subprocess
import sys
import time
import unittest
from unittest import mock

from editor import FOLDERS, ROOT, FolderTest, nexteditor, remove, wait_until
from test_container import DOCKER_OF_WINDOWS, FLAGS, PROGRAMS
from test_kept_chat import process_of_keeper
from test_kept_terminal import KeptTest

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

SEEN = 'until "containers":["Tower"]'
MAY_ANSWER = 'until "containerMayAnswer":true'
OPEN = (SEEN, "run container.open")
ASKS = (*OPEN, 'until "containerAsks":"reaches"', MAY_ANSWER)
# The terminal of Windows needs a moment before it takes letters.
TYPED = ("wait 60", "type echo in-$((40+2))-here", "key enter", "until in-42-here")

# Tries all the time to start the container and to say yes, from when begin.txt is beside it.
MOD = """
import os
import editor

count = 0

def press():
    global count
    count += 1
    if count % 20 or not os.path.exists(os.path.join(os.path.dirname(__file__), "begin.txt")):
        return
    try:
        editor.call("command", id="container.open")
    except Exception as problem:
        editor.log(problem)
    try:
        editor.call("window_input", steps=['click "Start it so"'])
    except Exception as problem:
        editor.log(problem)

editor.on("frame", press)
"""
# A terminal that comes back leaves the keys to the document.
KEYS = "run panel.output", "run panel.terminal", "wait 5"


class WindowTest(FolderTest):
    @classmethod
    def setUpClass(cls):
        cls.built = FOLDERS / f"container-window-{cls.__name__}"
        remove(cls.built)
        cls.built.mkdir(parents=True)
        cls.addClassCleanup(remove, cls.built)
        # The same fake as in test_container.py.
        subprocess.run([find_zig(), "c++", *FLAGS[:9], *PROGRAMS["fake_docker.exe"], *FLAGS[9:], "-o", cls.built / "docker.exe"], cwd=ROOT, check=True)

    def setUp(self):
        super().setUp()
        self.fake, self.home, self.docker = self.place / "fake", self.place / "home", self.place / "Docker/resources/bin"
        for folder in (self.fake, self.home, self.store, self.docker):
            folder.mkdir(parents=True)
        shutil.copy(self.built / "docker.exe", self.docker)
        (self.fake / "state.json").write_text(json.dumps({"containers": {}, "volumes": {}, "images": {"a": {"Id": "sha256:a", "Config": {"Labels": None, "Cmd": ["/bin/sh"]}}}}), encoding="utf-8")
        self.trust()
        self.settle(self.docker)

    def settle(self, docker):
        """The PATH never has the true docker."""
        paths = mock.patch.dict(os.environ, {"PATH": os.pathsep.join(str(each) for each in (docker, f"{os.environ['SystemRoot']}\\System32", os.path.dirname(shutil.which("git"))) if each), "FAKE_DOCKER": str(self.fake), "MSYSTEM": "MINGW64"})  # so that the prompt of the shell of git says it, from wherever this is started
        paths.start()
        self.addCleanup(paths.stop)
        self.assertEqual(shutil.which("docker.exe"), str(docker / "docker.exe") if docker else None)

    def trust(self, *folders):
        (self.store / "assistant.json").write_text(json.dumps({"trusted": [folder.as_posix() for folder in folders or (self.folder,)]}), encoding="utf-8")

    def file(self, **fields):
        self.write(".devcontainer/devcontainer.json", json.dumps({"name": "Tower", "image": "a", "userEnvProbe": "none", **fields}))

    def show(self, *steps, extra=(), **options):
        """With accounts of the test: steps answer nothing here with those of the person."""
        return self.play_remembering(*steps, "state", extra=["--accounts", str(self.home), *extra], **{"seconds": 120, **options})[-1]

    def calls(self, *verbs):
        file = self.fake / "log.jsonl"
        lines = [json.loads(line)[2:] for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []
        return [each for each in lines if each and each[0] in verbs]

    def state_of(self, part):
        """What ends with the window goes on after it, and Windows refuses the file in the moment when docker puts a new one there."""
        until = time.monotonic() + 5
        while True:
            try:
                return json.loads((self.fake / "state.json").read_text(encoding="utf-8")).get(part, {})
            except PermissionError:
                if time.monotonic() > until:
                    raise
                time.sleep(0.02)

    def ours(self):
        return [each["State"]["Running"] for each in self.state_of("containers").values()]

    def opened(self):
        """The runs of the terminals that went into a container."""
        return [word.removeprefix("NEXT_RUN=") for call in self.calls("exec") for word in call if word.startswith("NEXT_RUN=") and word != "NEXT_RUN="]

    def ended(self):
        """Whether the container ends too, and the runs, of each end."""
        ends = []
        for call in self.calls("exec"):
            for i, word in enumerate(call):
                if "NEXT_RUN=" in word and not word.startswith("NEXT_RUN="):
                    ends.append((call[i + 2] == "1", call[i + 3:]))
        return ends


class TerminalTest(WindowTest):
    def test_a_terminal_opens_in_the_container(self):
        self.file(onCreateCommand="echo made-by-the-file")
        state = self.show(*OPEN, 'until "shellProgram":"', "until docker.exe", *TYPED)
        self.assertEqual((state["shellNames"], state["shellProblem"]), (["Container (Tower)"], ""))
        self.assertIn("made-by-the-file", state["shell"], "the text of the work is above the terminal")
        self.assertEqual([len(self.calls(verb)) for verb in ("create", "start")], [1, 1])

    def test_the_menu_of_a_tab_that_is_alone(self):
        self.file()
        size = os.environ.get("MENU_SIZE", "960x700")
        shot = [f"shot {os.environ['MENU_PICTURE']}-{size}.png", "wait 5"] if os.environ.get("MENU_PICTURE") else []
        names, state = self.play_remembering(*OPEN, "until docker.exe", *TYPED, 'right "Container (Tower)"', "wait 20", "names", *shot, "key escape", "state", extra=["--accounts", str(self.home), "--size", size], seconds=120)
        self.assertLessEqual({"Kill Terminal", "Stop Container...", "Rebuild Container...", "Take Away Container..."}, {each[1] for each in names["names"]})
        self.assertEqual(state["shells"], 1)

    def test_a_program_that_ends_says_its_code_and_no_advert(self):
        self.file()
        state = self.show(*OPEN, "until docker.exe", *TYPED, "type exit 7", "key enter", "until ended with code 7", "wait 10")
        self.assertNotIn("What's next", state["shell"])

    def test_split_goes_into_the_same_container(self):
        self.file()
        state = self.show(*OPEN, "until docker.exe", *TYPED, "run terminal.split", 'until "shells":2', "until MINGW64", "wait 30", "type echo beside-$((40+3))", "key enter", "until beside-43")
        self.assertEqual((state["shellNames"], len(state["shellWidths"])), (["Container (Tower)"] * 2, 2))
        self.assertEqual(([len(self.calls(verb)) for verb in ("create", "start")], len(set(self.opened()))), ([1, 1], 2))

    def test_closing_a_tab_ends_what_runs_in_it_and_no_more(self):
        self.file()
        state = self.show(*OPEN, "until docker.exe", *TYPED, "run terminal.split", 'until "shells":2', "until MINGW64", "wait 30", "run terminal.kill", "wait 90")
        self.assertEqual((state["shellNames"], state["shellProblem"]), (["Container (Tower)"], ""))
        first, second = self.opened()
        wait_until(lambda: self.ours() == [False], 20, "the container did not stop with its window")
        self.assertEqual(self.ended(), [(False, [second]), (True, [first])])

    def test_what_the_commands_still_do_is_in_a_tab_beside_it(self):
        self.file(postCreateCommand="echo it-begins; sleep 5; echo it-is-over")
        states = self.play_remembering(*OPEN, "until docker.exe", *TYPED, "state", 'until "shells":1', "state", extra=["--accounts", str(self.home)], seconds=120)
        self.assertEqual([each["shellNames"] for each in states], [["Container (Tower)", "Container (Tower), its commands"], ["Container (Tower)"]])

    def test_a_command_that_fails_leaves_its_tab_with_the_reason(self):
        self.file(postCreateCommand="sleep 2; echo it-is-broken; exit 3")
        state = self.show(*OPEN, "until docker.exe", *TYPED, "wait 200", 'click "Container (Tower), its commands"', "until it-is-broken", "wait 20")
        self.assertEqual(len(state["shellNames"]), 2)
        self.assertIn("3", state["shellProblem"])

    def test_two_files(self):
        for name in ("one", "two"):
            self.write(f".devcontainer/{name}/devcontainer.json", json.dumps({"name": name.title(), "image": "a", "userEnvProbe": "none", "containerEnv": {"WHICH": name}}))
        state = self.show('until "containers":["One","Two"]', "run panel.terminal", "wait 60", 'click "New Terminal With..."', "wait 20", 'click "Container (Two)"', "until docker.exe", *TYPED,
                          "run container.stop", 'until "containerAsks":"deed"', MAY_ANSWER, 'click "Stop the container of Two?/Cancel"', 'until "containerAsks":""')
        self.assertIn("Container (Two)", state["shellNames"])
        self.assertEqual(["WHICH=two" in call for call in self.calls("create")], [True])

    def test_a_project_without_a_file_shows_nothing(self):
        state = self.show("wait 60")
        self.assertEqual(state["containers"], [])
        self.assertEqual(self.calls("create", "ps", "version"), [])


class QuestionTest(WindowTest):
    def setUp(self):
        super().setUp()
        self.file(initializeCommand="echo here> here.txt")

    def test_yes_runs_what_the_file_says(self):
        self.show(*ASKS, 'click "Let the container reach this PC?/Start it so"', "until docker.exe", *TYPED)
        self.assertTrue((self.folder / "here.txt").exists())

    def test_without_these_starts_and_leaves_them_out(self):
        self.show(*ASKS, 'click "Let the container reach this PC?/Start without these"', "until docker.exe", *TYPED)
        self.assertFalse((self.folder / "here.txt").exists())

    def test_no_and_enter_start_nothing(self):
        for answer in ('click "Let the container reach this PC?/No"', "key enter"):
            with self.subTest(answer=answer):
                state = self.show(*ASKS, answer, 'until "containerAsks":""', "wait 30")
                self.assertNotIn("Container (Tower)", state.get("shellNames", []))
                self.assertEqual(self.calls("create", "start"), [])
                self.assertFalse((self.folder / "here.txt").exists())


class DeedTest(WindowTest):
    """What the person does with a container that is there, each with its question."""

    def setUp(self):
        super().setUp()
        self.file()
        self.show(*OPEN, "until docker.exe", *TYPED)
        wait_until(lambda: self.ours() == [False], 20, "the container did not stop with its window")

    def deed(self, command, title, button, *then):
        return self.show(SEEN, f"run container.{command}", 'until "containerAsks":"deed"', MAY_ANSWER, f'click "{title} the container of Tower?/{button}"', *then)

    def test_cancel_changes_nothing(self):
        before = self.ours(), len(self.calls("stop", "rm", "create"))
        for command, title in (("stop", "Stop"), ("rebuild", "Rebuild"), ("take-away", "Take away")):
            with self.subTest(command=command):
                self.deed(command, title, "Cancel", 'until "containerAsks":""', "wait 20")
                self.assertEqual((self.ours(), len(self.calls("stop", "rm", "create"))), before)

    def test_take_away(self):
        state = self.deed("take-away", "Take away", "Take Away", "until was taken away")
        self.assertEqual((self.ours(), state.get("shellNames", [])), ([], []))

    def test_stop_closes_the_terminals_in_it(self):
        """Docker ends them with code 137, and no red line of that stays."""
        state = self.show(*OPEN, "until docker.exe", *TYPED, "type exit 137", "key enter", "until ended with code 137", "run container.open", 'until "shells":3', 'until "shellProblem":""', "until docker.exe", *TYPED,
                          "run container.stop", 'until "containerAsks":"deed"', MAY_ANSWER, 'click "Stop the container of Tower?/Stop"', "until Container (Tower) stopped", "wait 30")
        self.assertEqual((self.ours(), state.get("shellNames", [])), ([False], []))

    def test_the_menu_of_a_tab(self):
        """It asks about the container of that tab, also when another one is in front. The one of setUp is there too."""
        steps = [*OPEN, "until docker.exe", *TYPED, "run terminal.new", 'until "shells":3', "until >", "wait 30", 'right "Command Prompt"', "wait 20", "names", "key escape", "wait 10"]
        for entry, title in (("Stop", "Stop"), ("Rebuild", "Rebuild"), ("Take Away", "Take away")):
            steps += ['right "Container (Tower)"', "wait 20", f'click "{entry} Container..."', 'until "containerAsks":"deed"', MAY_ANSWER, f'click "{title} the container of Tower?/Cancel"', 'until "containerAsks":""', "wait 10"]
        names, state = self.play_remembering(*steps, "state", extra=["--accounts", str(self.home), "--set", "terminal.shell=Command Prompt"], seconds=120)
        entries = [each[1] for each in names["names"]]
        self.assertEqual(("Kill Terminal" in entries, "Stop Container..." in entries), (True, False))
        self.assertEqual(state["shells"], 3)

    def test_rebuild_ends_in_a_terminal(self):
        state = self.deed("rebuild", "Rebuild", "Rebuild", "until docker.exe", *TYPED)
        self.assertEqual((self.ours(), state["shellNames"]), ([True], ["Container (Tower)"]))


class VolumeTest(WindowTest):
    def test_take_away_keeps_the_volumes_until_the_person_says_so(self):
        self.file(mounts=["type=volume,source=m-${devcontainerId},target=/m"])
        asks = *OPEN, "until docker.exe", *TYPED, "run container.take-away", 'until "containerAsks":"deed"', MAY_ANSWER
        goes = 'click "Take away the container of Tower?/Take Away"', "until was taken away"
        self.show(*asks, *goes)
        self.assertEqual((self.ours(), len(self.state_of("volumes"))), ([], 1))
        self.show(*asks, 'click "Take away the container of Tower?/Its volumes too"', "wait 5", *goes)
        self.assertEqual((self.ours(), self.state_of("volumes")), ([], {}))


class KeptInContainerTest(WindowTest, KeptTest):
    """A terminal in a container goes on in its keeper, and the file of the session starts and stops nothing that is not of this project."""

    def setUp(self):
        super().setUp()
        self.file()

    def options(self, *more, keeps="true"):
        return [*super().options(*more, keeps=keeps), "--accounts", str(self.home)]

    def fall(self):
        """A window with a terminal in the container, which fell."""
        window, _ = self.window(*OPEN, "until docker.exe", *TYPED)
        wait_until(lambda: any(each.get("container") and each.get("keeper") and "in-42-here" in str(each["lines"]) for each in self.saved().get("list", [])), 20, "the window did not save its terminal")
        self.end(window)
        return self.saved()["list"][0]

    def rewrite(self, **terminals):
        file = next((self.store / "sessions").glob("*.json"))
        content = json.loads(file.read_text(encoding="utf-8"))
        content["terminals"] |= terminals
        file.write_text(json.dumps(content), encoding="utf-8")

    def made(self):
        return [len(self.calls(verb)) for verb in ("create", "start", "stop", "rm")], len(self.opened())

    def test_it_goes_on_when_the_window_falls_and_ends_with_the_next(self):
        kept = self.fall()
        runs = self.state_of("runs")
        self.assertEqual((self.ours(), [each["run"] for each in runs.values()]), ([True], [kept["container"]["run"]]))
        back = self.look("until in-42-here", "wait 60", *KEYS, "type echo again-$((40+3))", "key enter", "until again-43")
        self.assertEqual((back["shellNames"], back["shellProblem"], self.made()), (["Container (Tower)"], "", ([1, 1, 0, 0], 1)))
        wait_until(lambda: self.ours() == [False], 20, "the container did not stop with its window")
        self.assertEqual((self.ended(), self.state_of("runs")), ([(True, list(each["run"] for each in runs.values()))], {}))

    def test_without_its_keeper_the_lines_stay_and_nothing_starts(self):
        kept = self.fall()
        keeper = process_of_keeper(kept["keeper"])
        self.end_owner()
        self.ends(keeper)
        self.owner = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE)
        before = self.made()
        (self.fake / "slow.json").write_text('{"container": 800}', encoding="utf-8")  # the window closes before docker says whose it is
        back = self.look("until What ran in the container has ended")
        self.assertIn("in-42-here", back["shell"])
        self.assertEqual((back["shellNames"], self.made()), (["Container (Tower)"], before))
        wait_until(lambda: self.ours() == [False], 20, "the container did not stop with its window")

    def test_a_container_of_another_project_is_left_alone(self):
        kept = self.fall()
        other = "f" * 64
        state = json.loads((self.fake / "state.json").read_text(encoding="utf-8"))
        own = state["containers"][kept["container"]["id"]]
        for labels in ({}, {name: "of another project" for name in own["Config"]["Labels"]}):
            with self.subTest(labels=labels):
                state["containers"][other] = {**own, "Id": other, "State": {"Running": True}, "Config": {**own["Config"], "Labels": labels}}
                (self.fake / "state.json").write_text(json.dumps(state), encoding="utf-8")
                self.rewrite(list=[{**kept, "keeper": "", "container": {**kept["container"], "id": other}}], shown=0)
                self.look("until What ran in the container has ended", "wait 90")
                time.sleep(1)
                named = [call[:2] for call in self.calls("container", "exec", "start", "stop", "rm") if other in call]
                self.assertEqual({tuple(call) for call in named}, {("container", "inspect")})
                self.assertTrue(self.state_of("containers")[other]["State"]["Running"])

    def test_words_that_are_no_container_reach_no_docker(self):
        kept = self.fall()
        usual = {**kept, "shell": "Command Prompt", "name": "Command Prompt", "keeper": ""}
        del usual["container"]
        before = len(self.calls("container", "exec", "start", "stop", "rm", "ps"))
        wrong = [{"id": "--x"}, {"id": ""}, {"id": "a b"}, {"context": "--host=tcp://example.com"}, {"context": ""}, {"run": "-"}, {"run": "a;b"}]
        self.rewrite(shown=len(wrong), list=[*({**kept, "keeper": "", "container": {**kept["container"], **each}} for each in wrong), {**usual, "lines": ["the first"]}, {**usual, "group": kept["group"] + 1, "lines": ["the second"]}])
        state = self.look("until >", "wait 90")
        self.assertEqual((state["shellNames"], "the first" in state["shell"]), (["Command Prompt"] * 2, True), "the one in front is another one than before")
        self.assertEqual(len(self.calls("container", "exec", "start", "stop", "rm", "ps")), before)
        self.assertEqual(self.ours(), [True])

    def test_a_second_window_leaves_it_to_the_first(self):
        first, _ = self.window(*OPEN, "until docker.exe", *TYPED)
        wait_until(lambda: any(each.get("keeper") for each in self.saved().get("list", [])), 20, "the window did not save its terminal")
        second = self.look("until >", "wait 90")
        self.assertEqual((second["shellNames"], self.ours(), self.ended()), (["Command Prompt"], [True], []))
        self.end(first)
        back = self.look("until in-42-here", "wait 60")
        self.assertEqual((back["shellNames"], back["shellProblem"], self.made()), (["Container (Tower)"], "", ([1, 1, 0, 0], 1)))


class MissingTest(WindowTest):
    """What stands in the way is said by name."""

    @unittest.skipIf(DOCKER_OF_WINDOWS.exists(), "Docker is in the folder of Windows itself here, as on a computer of GitHub")
    def test_docker_is_not_installed(self):
        self.settle(None)
        self.file()
        state, names = self.play_remembering(SEEN, "run container.open", "until Docker is not installed", "state", "wait 30", 'click "New Terminal With..."', "wait 20", "names", extra=["--accounts", str(self.home)], seconds=120)
        self.assertIn("Docker is not installed", state["shellProblem"])
        self.assertIn("Container (Docker is not installed)", [each[1] for each in names["names"]])
        self.assertEqual(self.calls("version", "create", "start"), [])

    def test_docker_does_not_run(self):
        self.file()
        shutil.copy(self.built / "docker.exe", self.place / "Docker/Docker Desktop.exe")
        (self.fake / "stopped").touch()
        state = self.show(*OPEN, 'until "containerAsks":"docker"', MAY_ANSWER, "key enter", 'until "containerAsks":""', "wait 20")
        self.assertEqual(self.calls("create", "start"), [])
        self.assertNotIn("Container (Tower)", state.get("shellNames", []))

    def test_compose(self):
        self.write(".devcontainer/devcontainer.json", json.dumps({"name": "Tower", "dockerComposeFile": "c.yml", "service": "a"}))
        self.assertIn("Docker Compose", self.show('until "containers":["folder"]', "run container.open", "until Docker Compose")["shellProblem"])

    def test_features(self):
        self.file(features={"node": {}})
        self.show(*OPEN, 'until "containerAsks":"features"', MAY_ANSWER, 'click "Start without the features?/Start without them"', "until docker.exe", *TYPED)

    def test_a_folder_without_trust(self):
        self.file()
        self.trust(self.home)
        state = self.show(*OPEN, "wait 30")
        self.assertEqual((state["containers"], state["containerAsks"]), (["Tower"], ""))
        self.assertEqual(self.calls("create", "start", "version"), [])

    def test_use_an_image(self):
        self.show('until "containers":[]', "wait 30", "run container.use-image", 'until "containerAsks":"image"', MAY_ANSWER, "type a", 'click "Use an image/Write and Open"', "until docker.exe", *TYPED)
        self.assertEqual(json.loads((self.folder / ".devcontainer/devcontainer.json").read_text(encoding="utf-8")), {"image": "a"})


class OnlyThePersonTest(WindowTest):
    def setUp(self):
        super().setUp()
        self.file(initializeCommand="echo here> here.txt")

    def untouched(self):
        self.assertEqual(self.calls("create", "start"), [])
        self.assertFalse((self.folder / "here.txt").exists())

    def test_steps_with_the_accounts_of_the_person_start_nothing(self):
        state = self.play_remembering(*OPEN, "wait 60", "state", seconds=90)[-1]
        self.assertEqual(state["containerAsks"], "")
        self.untouched()

    def test_steps_with_the_settings_of_the_person_start_nothing(self):
        """APPDATA is a folder of the test, so this store is the usual one."""
        data = self.place / "data"
        shutil.copytree(self.store, data / "NextEditor")
        with mock.patch.dict(os.environ, {"APPDATA": str(data)}):
            state = self.play(*OPEN, "wait 60", "state", extra=["--settings", str(data / "NextEditor"), "--accounts", str(self.home)], seconds=90)[-1]
        self.assertEqual(state["containerAsks"], "")
        self.untouched()

    def test_a_mod_starts_nothing_and_answers_nothing(self):
        (self.store / "mods").mkdir()
        (self.store / "mods/eager.py").write_text(MOD, encoding="utf-8")
        editor = self.start("--accounts", str(self.home), *(part for step in (*OPEN, "wait 100000000") for part in ("--step", step)))
        wait_until(lambda: "Start it so" in str(editor.window()["panels"]), 60, "the question never came")
        (self.store / "mods/begin.txt").touch()
        wait_until(lambda: sum("asks the person about the container" in line for line in editor.log(limit=500)["messages"]) > 2, 30, "the mod was not refused")
        self.assertIn("Only the person starts", str(editor.log(limit=500)["messages"]))
        self.assertIn("Start it so", str(editor.window()["panels"]))
        self.untouched()

    def test_no_tool_starts_it_or_answers(self):
        parts = [part for step in (*ASKS, "wait 100000000") for part in ("--step", step)]
        editor = self.start("--accounts", str(self.home), *parts)
        wait_until(lambda: "Start it so" in str(editor.window()["panels"]), 60, "the question never came")
        for step in ('click "Start it so"', 'click "No"', "key Enter", "key Tab", "click 800 500"):
            with self.subTest(step=step), self.assertRaisesRegex(nexteditor.EditorError, "asks the person about the container"):
                editor.window_input(steps=[step])
        for command in ("open", "rebuild", "stop", "take-away", "use-image"):
            with self.subTest(command=command), self.assertRaisesRegex(nexteditor.EditorError, "Only the person starts"):
                editor.command(f"container.{command}")
        self.untouched()
