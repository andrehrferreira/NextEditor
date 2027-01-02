"""Checks what the editor makes of devcontainer.json and what it does with the container (docs/specs/remote-machines.md, Containers). The
Docker of these tests is tests/fake_docker.cpp, so the true one of this PC is never called.

The classes run side by side by python scripts/test.py container, and one after the other in this folder by python -m unittest test_container.
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import threading
import unittest

from editor import FOLDERS, ROOT, FolderTest, remove

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

SOURCES = ["tests/container_probe.cpp", "src/machines/container.cpp", "src/machines/devcontainer.cpp", "src/machines/docker.cpp", "src/machines/port_rules.cpp", "src/platform/files.cpp", "src/platform/process.cpp"]
FLAGS = ["-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann", "-luser32", "-lshell32", "-lole32", "-ladvapi32", "-ldxgi"]
RUNS, SEES, DOCKER, VARIABLE = "runs here, not in the container", "sees a folder of this PC", "controls Docker, and so this PC", "takes a variable of this PC"
RIGHTS, RIGHT, PROTECTS, STARTS = "has all the rights of the computer of Docker", "gets a right over Linux", "changes what protects this PC", "changes how Docker starts it"
BUILDS, GIVES, SHARES, SOME = "changes how Docker builds it", "gives a folder of this PC to the image", "uses a volume that other containers can have too", "sees something of this PC"
SOCKET = "/var/run/docker.sock"
# 30 invented files: the text, what reaches out of it, and words that are among the arguments of docker, or a value of the plan.
FILES = {
    "image": ('{"image": "debian:12"}', [], ["IMAGE", "--entrypoint"]),
    "comments and last commas": ('{ // one\n "image": "a//b", /* , } */ "containerEnv": {"A": "x,}", },\n}', [], ["A=x,}"]),
    "mark at the start": ('\ufeff{"image": "a"}', [], []),
    "name": ('{"name": "Tower ${localWorkspaceFolderBasename}", "image": "a"}', [], {"name": "Tower project"}),
    "folder": ('{"image": "a", "workspaceFolder": "/src", "workspaceMount": "source=${localWorkspaceFolder},target=/src,type=bind"}', [], {"folder": "/src"}),
    "no mount": ('{"image": "a", "workspaceFolder": "/", "workspaceMount": ""}', [], {"folder": "/"}),
    "variables of the folder": ('{"image": "a", "containerEnv": {"AT": "${containerWorkspaceFolder}/x", "ID": "${devcontainerId}", "NO": "${what}"}}', [], ["AT=/workspaces/project/x", "ID=id0", "NO=${what}"]),
    "variable of the PC": ('{"image": "a", "containerEnv": {"K": "${localEnv:SECRET}"}}', [[VARIABLE, "SECRET", False]], ["K=hush"]),
    "variable with a standard": ('{"image": "a", "containerEnv": {"K": "${localEnv:NONE:http://a}"}}', [[VARIABLE, "NONE", False]], ["K=http://a"]),
    "old name of a variable": ('{"image": "a", "remoteEnv": {"K": "${env:SECRET}"}}', [[VARIABLE, "SECRET", False]], {"remoteEnv": {"K": "hush"}}),
    "variable of the container": ('{"image": "a", "remoteEnv": {"PATH": "${containerEnv:PATH}:/x", "GONE": null}}', [], {"remoteEnv": {"GONE": None, "PATH": "/usr/bin:/x"}}),
    "command here": ('{"image": "a", "initializeCommand": "npm run prepare"}', [[RUNS, 'initializeCommand: "npm run prepare"', False]], {"commands": [["initializeCommand", "npm run prepare"]]}),
    "commands inside": ('{"image": "a", "postStartCommand": "c", "onCreateCommand": ["a", "b"], "postCreateCommand": {"x": "1", "y": ["2"]}}', [], {"commands": [["onCreateCommand", ["a", "b"]], ["postCreateCommand", {"x": "1", "y": ["2"]}], ["postStartCommand", "c"]]}),
    "folder of the person": ('{"image": "a", "mounts": ["source=${localEnv:HOME}/.aws,target=/aws,type=bind"]}', [[VARIABLE, "HOME", False], [SEES, "${localEnv:HOME}/.aws", False]], ["source=D:/own-home/.aws,target=/aws,type=bind"]),
    "folder of the project": ('{"image": "a", "mounts": [{"source": "${localWorkspaceFolder}/data", "target": "/data", "type": "bind"}]}', [], []),
    "out by dots": ('{"image": "a", "mounts": ["type=bind,source=${localWorkspaceFolder}/../other,target=/o"]}', [[SEES, "${localWorkspaceFolder}/../other", False]], []),
    "socket": (f'{{"image": "a", "mounts": ["type=bind,source={SOCKET},target={SOCKET}"]}}', [[DOCKER, SOCKET, False]], []),
    "own volume": ('{"image": "a", "mounts": ["type=volume,source=m-${devcontainerId},target=/m"]}', [], ["type=volume,source=m-id0,target=/m"]),
    "shared volume": ('{"image": "a", "mounts": ["type=volume,source=all,target=/m"]}', [[SHARES, "all", False]], []),
    "volume that is a folder": ('{"image": "a", "mounts": ["type=volume,source=x-${devcontainerId},target=/m,volume-opt=device=/c"]}', [[SOME, "type=volume,source=x-${devcontainerId},target=/m,volume-opt=device=/c", False]], []),
    "comma in a mount": ('{"image": "a", "mounts": [{"type": "volume", "source": "x-${devcontainerId}", "target": "/m,source=/c"}]}', [[SOME, "type=volume,source=x-${devcontainerId},target=/m,source=/c", False]], []),
    "rights": ('{"image": "a", "privileged": true, "capAdd": ["SYS_PTRACE"], "securityOpt": ["seccomp=unconfined"]}', [[RIGHTS, "privileged: true", False], [RIGHT, "capAdd: SYS_PTRACE", False], [PROTECTS, "securityOpt: seccomp=unconfined", False]], ["--privileged", "SYS_PTRACE"]),
    "harmless arguments": ('{"image": "a", "init": true, "runArgs": ["--memory", "2g", "--cpus=2", "-e", "A=b"]}', [], ["--memory", "2g", "--cpus=2", "--init"]),
    "arguments that reach": ('{"image": "a", "runArgs": ["--network=host", "-v", "/:/pc", "--env", "SECRET", "--pid", "host", "-p=80:80"]}',
                             [[STARTS, "runArgs: --network=host", False], [STARTS, "runArgs: -v /:/pc", False], [STARTS, "runArgs: --env SECRET", False], [STARTS, "runArgs: --pid host", False], [STARTS, "runArgs: -p=80:80", False]], ["--network=host"]),
    "image among the arguments": ('{"image": "a", "runArgs": ["--init", "evil"]}', None, 'runArgs has "evil", which belongs to no option'),
    "image as an option": ('{"image": "-v/:/pc"}', None, 'The image "-v/:/pc" has no right name'),
    "build": ('{"build": {"dockerfile": "Dockerfile", "context": "..", "target": "dev", "args": {"V": "1"}, "cacheFrom": "x/y:z", "options": ["--pull", "--network=host"]}}', [[BUILDS, "build.options: --network=host", False]], {"build": ["--target", "dev", "V=1", "x/y:z", "--pull"]}),
    "build from outside": ('{"dockerFile": "Dockerfile", "context": "../.."}', [[GIVES, "../..", False]], []),
    "compose": ('{"dockerComposeFile": "c.yml", "service": "a"}', None, "This project uses Docker Compose, which NextEditor cannot start yet."),
    "features and unknown": ('{"image": "a", "features": {"node": {}}, "xyz": 1, "shutdownAction": "none", "waitFor": "postCreateCommand", "overrideCommand": false}', [], {"features": ["node"], "notUsed": ["xyz"], "stops": False, "waitFor": "postCreateCommand"}),
}
PROGRAMS = {"container_probe.exe": SOURCES, "fake_docker.exe": ["-municode", "tests/fake_docker.cpp", "src/platform/files.cpp", "src/platform/process.cpp"]}
# No PATH of a test leaves the folder of Windows out, so a docker in there is always found.
DOCKER_OF_WINDOWS = Path(os.environ["SystemRoot"]) / "System32/docker.exe"
BUILT = FOLDERS / f"container-{os.getpid()}"  # each class has a process of its own


def setUpModule():
    BUILT.mkdir(parents=True, exist_ok=True)
    made = [subprocess.Popen([find_zig(), "c++", *FLAGS[:9], *sources, *FLAGS[9:], "-o", BUILT / name], cwd=ROOT) for name, sources in PROGRAMS.items()]
    if any([each.wait() for each in made]):
        raise RuntimeError("the programs of this test were not built")


def tearDownModule():
    remove(BUILT)


class ReadTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.probe = BUILT / "container_probe.exe"

    def ask(self, question):
        self.write("question.json", json.dumps(question))
        return json.loads(subprocess.run([self.probe, self.folder / "question.json"], capture_output=True, check=True, encoding="utf-8").stdout)

    def read(self, text, label="", withoutFile=False, withoutImage=False):
        self.write("project/.devcontainer/devcontainer.json", text)
        project = self.folder / "project"
        return self.ask({"project": project.as_posix(), "file": (project / ".devcontainer/devcontainer.json").as_posix(), "label": label if isinstance(label, str) else json.dumps(label),
                         "variables": {"SECRET": "hush", "HOME": "D:/own-home"}, "withoutFile": withoutFile, "withoutImage": withoutImage})

    def test_thirty_files_are_read_as_the_reference_says(self):
        self.assertEqual(len(FILES), 30)
        for name, (text, reaches, has) in FILES.items():
            with self.subTest(name):
                plan = self.read(text)
                if reaches is None:
                    self.assertEqual(plan["problem"], has)
                    continue
                self.assertEqual((plan["problem"], plan["reaches"]), ("", reaches))
                for key, value in has.items() if isinstance(has, dict) else [("create", has)]:
                    if key in ("create", "build"):
                        self.assertLessEqual(set(value), set(plan[key]))
                    else:
                        self.assertEqual(plan[key], value)

    def test_without_what_reaches_out_none_of_it_is_left(self):
        for name, (text, reaches, _) in FILES.items():
            if not reaches or name == "build from outside":
                continue
            with self.subTest(name):
                plan = self.read(text, withoutFile=True)
                said = json.dumps([plan["create"], plan["commands"], plan["remoteEnv"], plan["build"]])
                for bad in ("hush", "own-home", "npm run prepare", "other", "docker.sock", "source=all", "volume-opt", "source=/c", "--privileged", "SYS_PTRACE", "seccomp", "host", "/:/pc", "80:80"):
                    self.assertNotIn(bad, said)
                self.assertEqual((plan["problem"], plan["reaches"]), ("", reaches))  # the question can be asked again

    def test_the_label_of_the_image_is_merged_and_asked_about(self):
        label = [{"privileged": True, "remoteUser": "node", "capAdd": ["A"], "containerEnv": {"X": "image", "Y": "image"}, "postCreateCommand": "first", "mounts": [f"type=bind,source={SOCKET},target=/s"], "entrypoint": "/begin"},
                 {"initializeCommand": "calc", "containerEnv": {"Z": "${localEnv:SECRET}"}, "unknown": 1}]
        text = '{"image": "a", "containerEnv": {"X": "file"}, "postCreateCommand": "second", "capAdd": ["A"]}'
        plan = self.read(text, label)
        self.assertEqual(plan["reaches"], [[DOCKER, SOCKET, True], [RIGHTS, "privileged: true", True], [RIGHT, "capAdd: A", True], [VARIABLE, "SECRET", True], [RIGHT, "capAdd: A", False]])
        self.assertEqual((plan["commands"], plan["remoteUser"], plan["notUsed"]), ([["postCreateCommand", "first"], ["postCreateCommand", "second"]], "node", []))
        self.assertLessEqual({"X=file", "Y=image", "Z=hush", "--privileged"}, set(plan["create"]))
        self.assertEqual(plan["create"].count("A"), 1)
        self.assertIn("/begin\nexec", plan["create"][plan["create"].index("-c") + 1])
        without = json.dumps(self.read(text, label, withoutImage=True)["create"])
        self.assertFalse([bad for bad in ("hush", "docker.sock", "--privileged") if bad in without])
        self.assertTrue(self.read(text, "{no")["problem"].startswith("The label devcontainer.metadata of the image: "))

    def test_our_label_comes_after_those_of_the_file(self):
        create = self.read('{"image": "a", "runArgs": ["--label", "nexteditor.project=1"]}')["create"]
        self.assertGreater(create.index("nexteditor.project=7"), create.index("nexteditor.project=1"))

    def test_docker_of_another_computer_is_refused(self):
        def look(host):
            return self.ask({"context": json.dumps([{"Name": "build-server", "Endpoints": {"docker": {"Host": host}}}])})["problem"]
        self.assertEqual(look("npipe:////./pipe/dockerDesktopLinuxEngine"), "")
        for host in ("ssh://someone@build", "tcp://127.0.0.1:2375", "npipe:////other/pipe/docker_engine"):
            self.assertEqual(look(host), "Docker is set to another computer (context build-server).")
        self.assertNotEqual(self.ask({"context": "nothing"})["problem"], "")


OURS, FILE = "nexteditor.project", "nexteditor.file"
ORDER = "{} >> order.txt"


class AnyWith(str):
    """Equal to each text that has this one, for a comparison that shows all of it."""
    __hash__ = str.__hash__

    def __eq__(self, other):
        return str(self) in other


class Deed:
    """One deed in a process of its own, as another window of the editor is."""

    def __init__(self, question, environment):
        self.process = subprocess.Popen([BUILT / "container_probe.exe", question], stdout=subprocess.PIPE, env=environment, encoding="utf-8")
        self.events, self.came = [], threading.Condition()
        self.reader = threading.Thread(target=self.read)
        self.reader.start()

    def read(self):
        for line in self.process.stdout:
            with self.came:
                self.events.append(json.loads(line))
                self.came.notify_all()

    def wait_for(self, key, text=""):
        def has():
            return any(key in each and text in str(each[key]) for each in self.events)
        with self.came:
            if not self.came.wait_for(has, 30):
                raise AssertionError(f"never said {key} {text}: {self.events}")
        return self

    def end(self):
        self.process.wait(60)
        self.reader.join()
        self.process.stdout.close()
        return self

    def all(self, key):
        return [each[key] for each in self.events if key in each]

    @property
    def text(self):
        return "".join(self.all("text"))

    @property
    def problem(self):
        return self.events[-1]["problem"]

    @property
    def ready(self):
        return next((each for each in self.events if "ready" in each), None)


class WorkTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.docker, self.fake = self.place / "Docker", self.place / "fake"
        (self.docker / "resources/bin").mkdir(parents=True)
        self.fake.mkdir()
        shutil.copy(BUILT / "fake_docker.exe", self.docker / "resources/bin/docker.exe")
        # Another container and another volume, which are not of the editor. No test may change them.
        self.others = {"containers": {"f" * 64: {"Id": "f" * 64, "Created": "2027", "Name": "/theirs", "Image": "sha256:theirs", "State": {"Running": True}, "Config": {"Image": "theirs", "Labels": {FILE: "1"}, "Env": []}, "Mounts": []}},
                       "volumes": {"theirs": {"Labels": {}}}}
        self.put("state.json", {**self.others, "images": {"a": {"Id": "sha256:a", "Config": {"Cmd": ["/bin/sh"]}}}})  # as Docker says one without labels
        self.addCleanup(self.others_are_as_before)

    def others_are_as_before(self):
        state = self.state()
        for part, all_ in self.others.items():
            for name, each in all_.items():
                self.assertEqual(state[part].get(name), each)

    def put(self, name, what):
        (self.fake / name).write_text(what if isinstance(what, str) else json.dumps(what), encoding="utf-8")

    def state(self):
        return json.loads((self.fake / "state.json").read_text(encoding="utf-8"))

    def ours(self, part="containers"):
        def labels(each):
            return (each["Config"] if part == "containers" else each).get("Labels") or {}
        return {name: each for name, each in self.state()[part].items() if OURS in labels(each)}

    def running(self):
        return [each["State"]["Running"] for each in self.ours().values()]

    def calls(self, *verbs):
        """What was asked of docker since the last call, without the context. Only these verbs, when there are some."""
        file = self.fake / "log.jsonl"
        all_ = [json.loads(line)[2:] for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []
        file.unlink(missing_ok=True)
        return [each for each in all_ if each and (not verbs or each[0] in verbs)]

    def changes(self):
        """The first words of the calls that change something."""
        return [" ".join(each[:2]) if each[0] in ("image", "volume") else each[0] for each in self.calls("create", "start", "stop", "rename", "rm", "build", "pull", "image", "volume") if each[1] not in ("inspect", "ls")]

    def file(self, **fields):
        self.write(".devcontainer/devcontainer.json", json.dumps({"image": "a", "userEnvProbe": "none", **fields}))

    def begin(self, deed="open", answers=(), attaches=True, stopWhen="", path=None, number=0, card=(True, True)):
        question = self.place / f"question{number}.json"
        question.write_text(json.dumps({"deed": deed, "project": self.folder.as_posix(), "file": (self.folder / ".devcontainer/devcontainer.json").as_posix(), "store": self.store.as_posix(),
                                        "attaches": attaches, "answers": list(answers), "stopWhen": stopWhen, "card": card}), encoding="utf-8")
        # Never the PATH of this PC, which has the true docker.
        windows = os.environ["SystemRoot"]
        environment = {**os.environ, "PATH": f"{path or self.docker / 'resources/bin'};{windows}\\System32;{os.path.dirname(shutil.which('git'))}", "FAKE_DOCKER": str(self.fake), "SECRET": "DOMAIN\\hush", "SECRET_TOO": "DOMAIN\\hush"}
        deed = Deed(question, environment)
        self.addCleanup(deed.process.kill)
        return deed

    def do(self, deed="open", *answers, **options):
        return self.begin(deed, answers, **options).end()

    def order(self):
        file = self.folder / "order.txt"
        text = file.read_text(encoding="utf-8") if file.exists() else ""
        file.unlink(missing_ok=True)
        return text.split()

    def all_commands(self, **other):
        self.file(**{name: ORDER.format(f"echo {name}") for name in ("postAttachCommand", "postStartCommand", "postCreateCommand", "updateContentCommand", "onCreateCommand")}, **other)


class OpenTest(WorkTest):
    def test_first_open_makes_it_and_later_ones_go_in(self):
        self.all_commands()
        first = self.do()
        self.assertEqual((first.problem, first.ready["notice"], first.ready["stops"]), ("", "", True))
        self.assertEqual(self.order(), ["onCreateCommand", "updateContentCommand", "postCreateCommand", "postStartCommand", "postAttachCommand"])
        self.assertEqual(self.changes(), ["create", "start"])
        self.assertEqual(self.running(), [True])
        second = self.do(attaches=False)
        self.assertEqual((second.problem, second.ready["ready"], second.ready["notice"]), ("", first.ready["ready"], ""))
        self.assertEqual((self.order(), self.changes()), ([], []))
        self.do("stop")
        self.calls()
        again = self.do()
        self.assertEqual((again.problem, again.ready["ready"]), ("", first.ready["ready"]))
        self.assertEqual((self.order(), self.changes()), (["postStartCommand", "postAttachCommand"], ["start"]))

    def test_an_image_that_is_not_here_is_fetched(self):
        self.file(image="far")
        self.assertEqual(self.do().problem, "")
        self.assertEqual(self.changes(), ["pull", "create", "start"])
        self.put("fail.json", {"pull": 1})
        self.file(image="farther")
        self.assertEqual(self.do("rebuild").problem, "The image was not fetched. The container of before stays.")
        self.assertEqual((self.changes(), self.running()), (["pull"], [True]))

    def test_a_command_that_fails_ends_those_after_it(self):
        self.file(onCreateCommand=ORDER.format("echo one"), updateContentCommand="echo said; exit 3", postCreateCommand=ORDER.format("echo never"), postStartCommand=ORDER.format("echo never"))
        first = self.do()
        self.assertEqual(first.problem, "updateContentCommand ended with code 3, so the commands after it did not run")
        self.assertEqual(self.order(), ["one"])
        self.assertIn("said\r\n", first.text)
        self.assertEqual(first.ready["ready"], list(self.ours())[0])  # the person can go in to see why
        self.assertIn("did not end", self.do().ready["notice"])
        self.file(onCreateCommand=ORDER.format("echo one"))
        self.assertEqual(self.do("rebuild").problem, "")
        self.assertEqual(self.do().ready["notice"], "")

    def test_parts_of_a_command_run_together_and_all_end(self):
        self.file(postCreateCommand={"a": ORDER.format("sleep 0.3; echo a"), "b": "exit 4", "c": ["sh", "-c", ORDER.format("echo 'c  d'")]}, postStartCommand=ORDER.format("echo never"))
        self.assertEqual(self.do().problem, "postCreateCommand ended with code 4, so the commands after it did not run")
        self.assertEqual(sorted(self.order()), ["a", "c", "d"])

    def test_what_is_no_command_is_said(self):
        for bad in (7, {"x": 7}, {"x": []}, {"x": {"y": "z"}}):
            with self.subTest(bad):
                self.file(postCreateCommand=bad)
                self.assertEqual(self.do().problem, "postCreateCommand is no command")
        self.assertEqual(self.changes(), [])

    def test_a_last_line_without_an_end_and_a_long_text_arrive(self):
        self.file(postCreateCommand="seq 1 60000; printf 'the last'", postStartCommand="printf 'why not' >&2; exit 1")
        text = self.do().text
        self.assertIn("\r\n59999\r\n60000\r\nthe last\r\n", text)
        self.assertIn("why not\r\n", text)

    def test_variables_reach_the_commands_and_the_terminal(self):
        self.put(".bash_profile", "export FROM_PROFILE='of the profile'\nexport LINES_TOO=\"one\ntwo=2\"\n")
        self.put(".profile", (self.fake / ".bash_profile").read_text(encoding="utf-8"))
        self.file(userEnvProbe="loginShell", containerEnv={"KEY": "a", "GONE": "x", "OWN": "${localEnv:SECRET}"}, remoteEnv={"MORE": "${containerEnv:KEY}b", "GONE": None}, postCreateCommand="echo \"<$KEY|$MORE|$GONE|$FROM_PROFILE|$OWN|$LINES_TOO>\"")
        deed = self.do("open", "yes")
        self.assertIn("<a|ab||of the profile|DOMAIN\\hush|one\r\ntwo=2>", deed.text)
        # The sh of Git gives them also by "<", and the one of Linux does not.
        self.assertTrue(any("cat /proc/self/environ |" in str(each) for each in self.calls("exec")))
        terminal = deed.ready["terminal"]
        self.assertEqual(terminal[:3], ["--context", "fake", "exec"])
        self.assertLessEqual({"--interactive", "--tty", "MORE=ab", "NEXT_RUN=run1", "--detach-keys"}, set(terminal))
        at = terminal.index(deed.ready["ready"])
        self.assertEqual(terminal[at + 1:at + 5], ["env", "-u", "GONE", "/bin/sh"])
        self.assertNotIn("of the profile", json.dumps(terminal))  # its own shell reads that

    def test_initialize_command_runs_here_and_first(self):
        for command, said in (("echo %SECRET%&& echo \"two  words\"", 'hush\r\n"two  words"\r\n'), (["git", "--version"], "git version"), ('"%SystemRoot%\\System32\\cmd.exe" /c "echo in"', "in\r\n")):
            with self.subTest(command):
                self.file(initializeCommand=command)
                deed = self.do("rebuild", "yes")
                self.assertEqual((deed.problem, deed.text), ("", AnyWith(said)))
        self.calls()
        self.file(initializeCommand="exit 5")
        self.assertEqual(self.do("rebuild", "yes").problem, "initializeCommand ended with code 5")
        self.file(initializeCommand=["no-such-program", "x"])
        self.assertIn('"no-such-program"', self.do("rebuild", "yes").problem)
        self.assertEqual(self.changes(), [])


class QuestionTest(WorkTest):
    def test_lines_that_reach_out_are_asked_about_until_they_change(self):
        self.file(containerEnv={"K": "${localEnv:SECRET}"}, runArgs=["--network=host"])
        refused = self.do("open", "no")
        self.assertEqual((refused.all("reaches"), refused.problem, refused.events[-1]["refused"], self.changes()), ([["runArgs: --network=host", "SECRET"]], "", True, []))
        self.assertEqual(len(self.do("open", "yes").all("question")), 1)
        self.assertIn("--network=host", self.calls("create")[0])
        self.assertEqual(self.do().all("question"), [])
        self.assertEqual(self.do("rebuild").all("question"), [])
        self.file(containerEnv={"K": "${localEnv:SECRET}"}, runArgs=["--network=host", "--privileged"])
        self.assertEqual(self.do("open", "no").all("reaches"), [["runArgs: --network=host", "runArgs: --privileged", "SECRET"]])
        self.assertNotIn("hush", (self.store / "containers.json").read_text(encoding="utf-8"))

    def test_another_value_of_the_same_line_is_asked_about(self):
        self.file(mounts=["type=bind,source=${localEnv:SECRET},target=/x"])
        self.assertEqual(len(self.do("open", "yes").all("question")), 1)
        kept = self.store / "containers.json"
        self.assertEqual(self.do().all("question"), [])
        every = json.loads(kept.read_text(encoding="utf-8"))
        for each in every.values():
            each["file"]["number"] = "of another value"
        kept.write_text(json.dumps(every), encoding="utf-8")
        self.assertEqual(len(self.do("open", "yes").all("question")), 1)

    def test_another_line_with_the_same_value_is_asked_about(self):
        self.file(containerEnv={"K": "${localEnv:SECRET}"})
        self.assertEqual(self.do("open", "yes").all("reaches"), [["SECRET"]])
        self.file(containerEnv={"K": "${localEnv:SECRET_TOO}"})
        self.assertEqual(self.do("open", "yes").all("reaches"), [["SECRET_TOO"]])

    def test_start_without_them_and_rebuild_asks_again(self):
        self.file(runArgs=["--network=host"], initializeCommand=ORDER.format("echo here"))
        self.assertEqual(self.do("open", "without").problem, "")
        self.assertEqual((self.order(), "--network=host" in self.calls("create")[0]), ([], False))
        self.assertEqual(self.do().all("question"), [])
        self.assertEqual(len(self.do("rebuild", "yes").all("question")), 1)
        self.assertEqual((self.order(), "--network=host" in self.calls("create")[0]), (["here"], True))

    def test_what_the_label_of_the_image_wants_is_asked_apart(self):
        self.put("state.json", {**self.others, "images": {"a": {"Id": "sha256:a", "Config": {"Labels": {"devcontainer.metadata": '[{"privileged": true}]'}}}}})
        self.file(runArgs=["--network=host"])
        deed = self.do("open", "yes", "without")
        self.assertEqual((deed.problem, deed.all("reaches")), ("", [["runArgs: --network=host"], ["privileged: true"]]))
        created = self.calls("create")[0]
        self.assertEqual(("--network=host" in created, "--privileged" in created), (True, False))
        self.assertEqual(self.do().all("question"), [])

    def test_features_are_said(self):
        self.file(features={"node": {}, "go": {}})
        self.assertEqual(self.do("open", "no").all("says"), ["This file adds 2 Features (node, go). NextEditor cannot add them yet."])

    def test_a_question_names_the_container_in_one_short_line(self):
        for name, said in (("Tower", "Tower"), ("Tower is safe.\n\nPress Yes", "Tower is safe.  Press Yes"), ("é" * 60, "é" * 30 + "..."), (None, "folder")):
            with self.subTest(name=name):
                self.file(name=name, initializeCommand="echo here") if name else self.file(initializeCommand="echo here")
                self.assertEqual(self.do("open", "no").all("says"), [f"The container of {said} reaches this PC. From .devcontainer/devcontainer.json:"])
        self.assertEqual((self.do("open", "without").problem, self.running()), ("", [True]))

    def test_stop_ends_a_question_and_a_command(self):
        self.file(runArgs=["--network=host"], onCreateCommand="echo begins; sleep 20")
        asked = self.do("open", "stop")
        self.assertEqual((asked.problem, asked.events[-1]["refused"], self.changes()), ("", False, []))
        self.assertEqual(self.do("open", "yes", stopWhen="begins").problem, "")
        self.assertIn("did not end", self.do().ready["notice"])


class CardTest(WorkTest):
    """The card of this PC is never looked at here: `card` says if it is there and if its driver is of now."""
    LACKS = {"this PC has no NVIDIA card": {"card": (False, False)}, "Docker does not run with WSL 2": {"wsl": False}, "the driver of the NVIDIA card is too old": {"card": (True, False)}}

    def open(self, gpu=None, label=None, wsl=True, **options):
        labels = {"devcontainer.metadata": json.dumps([{"hostRequirements": {"gpu": label}}])} if label is not None else None
        self.put("state.json", {**self.others, "images": {"a": {"Id": "sha256:a", "Config": {"Labels": labels}}}})
        (self.fake / "hyper-v").unlink(missing_ok=True)
        if not wsl:
            self.put("hyper-v", "")
        self.file(**({} if gpu is None else {"hostRequirements": {"gpu": gpu}}))
        self.calls()
        deed = self.do(**options)
        calls = self.calls("create", "info")
        created = [" ".join(each) for each in calls if each[0] == "create"]
        return deed, [each.count("--gpus all") for each in created], sum(each[0] == "info" for each in calls)

    def test_it_is_given_when_the_file_or_the_image_wants_it(self):
        for wants in ({"gpu": True}, {"gpu": "optional"}, {"gpu": {"cores": 8}}, {"label": True}, {"label": "optional"}, {"gpu": False, "label": True}):
            with self.subTest(wants):
                deed, given, _ = self.open(**wants)
                self.assertEqual((deed.problem, given), ("", [1]))
                self.assertNotIn("without the card", deed.text)

    def test_a_container_that_wants_none_asks_nothing(self):
        for wants in ({}, {"gpu": False}, {"gpu": "maybe"}):
            with self.subTest(wants):
                deed, given, asked = self.open(**wants, card=(False, False))
                self.assertEqual((deed.problem, given, asked), ("", [0], 0))
        self.assertIn('Not used: "hostRequirements.gpu"', deed.text)

    def test_what_is_missing_is_said_and_nothing_is_made(self):
        for lack, options in self.LACKS.items():
            for wants in ({"gpu": True}, {"label": True}, {"gpu": "optional", "label": True}, {"gpu": True, "label": "optional"}):
                with self.subTest(f"{lack} {wants}"):
                    deed, given, _ = self.open(**wants, **options)
                    self.assertEqual((given, self.ours()), ([], {}))
                    self.assertTrue(deed.problem.startswith(f"The container needs the card, and {lack}"), deed.problem)

    def test_nothing_is_fetched_for_a_card_that_is_missing(self):
        self.file(image="far", hostRequirements={"gpu": True}, initializeCommand="echo here >> order.txt")
        self.assertIn("no NVIDIA card", self.do("open", "yes", card=(False, False)).problem)
        self.assertEqual((self.changes(), self.order()), ([], []))

    def test_optional_starts_without_it_and_says_so_once(self):
        for lack, options in self.LACKS.items():
            with self.subTest(lack):
                deed, given, asked = self.open(gpu="optional", label="optional", **options)
                self.assertEqual((deed.problem, given, deed.text.count(f"The container starts without the card: {lack}")), ("", [0], 1))
                self.assertLessEqual(asked, 1)

    def test_a_container_that_is_there_is_not_looked_at_again(self):
        self.open(gpu=True)
        self.assertEqual(self.do(card=(False, False)).problem, "")
        self.assertEqual(self.calls("info", "create"), [])

    def test_an_own_line_for_it_is_not_doubled(self):
        for own in (["--gpus", "device=0"], ["--gpus=device=0"]):
            with self.subTest(own):
                self.file(hostRequirements={"gpu": True, "cpus": 4}, runArgs=own)
                self.calls()
                deed = self.do("rebuild", "yes")
                created = self.calls("create")[0]
                self.assertEqual((deed.problem, sum(each.startswith("--gpus") for each in created)), ("", 1))
                self.assertIn('Not used: "hostRequirements.cpus"', deed.text)


class LifeTest(WorkTest):
    """Rebuild, stop and take away."""

    def built(self, text="FROM a\n", **fields):
        self.write(".devcontainer/Dockerfile", text)
        self.file(image=None, build={"dockerfile": "Dockerfile"}, mounts=["type=volume,source=m-${devcontainerId},target=/m"], **fields)
        content = json.loads((self.folder / ".devcontainer/devcontainer.json").read_text(encoding="utf-8"))
        del content["image"]
        self.write(".devcontainer/devcontainer.json", json.dumps(content))

    def test_rebuild_builds_first_and_keeps_the_volumes(self):
        self.built(runArgs=["--name", "tower"])
        first = self.do("open", "yes")
        self.assertEqual((first.problem, self.changes()), ("", ["build", "volume create", "create", "start"]))
        volumes = self.ours("volumes")
        self.assertEqual(len(volumes), 1)
        self.built("FROM a\nRUN more\n", runArgs=["--name", "tower"])
        old = self.do()
        self.assertIn("older than its file", old.ready["notice"])
        self.assertEqual(self.changes(), [])
        new = self.do("rebuild")
        self.assertEqual((new.problem, [each[-1] for each in self.calls("build")]), ("", ["builder fake"]))
        self.assertEqual((list(self.ours()), self.ours("volumes"), self.running()), ([new.ready["ready"]], volumes, [True]))
        self.assertNotEqual(new.ready["ready"], first.ready["ready"])
        self.assertEqual(len(self.images()), 1)  # the one of before is gone
        self.assertEqual(self.do().ready["notice"], "")
        self.calls()
        self.do("rebuild")
        self.assertEqual(self.changes(), ["build", "stop", "rename", "create", "start", "rm", "image rm"])

    def test_a_new_one_that_fails_leaves_the_old_one(self):
        self.built()
        first = self.do().ready["ready"]
        name = self.ours()[first]["Name"]
        for verb, problem in (("build", "The image was not built. The container of before stays."), ("create", "The container did not start: Error response from daemon: no luck with create. The one of before is back."),
                              ("start", "The container did not start: Error response from daemon: no luck with start. The one of before is back.")):
            with self.subTest(verb):
                self.put("fail.json", {verb: 1})
                deed = self.do("rebuild")
                self.assertEqual((deed.problem, deed.ready), (problem, None))
                self.assertEqual([(each["Id"], each["Name"], each["State"]["Running"]) for each in self.ours().values()], [(first, name, True)])
                self.assertEqual(self.do().ready["notice"], "")

    def images(self):
        return [each for each in self.state()["images"] if each.startswith(("nexteditor", "sha256"))]

    def test_an_image_of_which_nothing_came_does_not_stay(self):
        self.built()
        self.put("fail.json", {"start": 1})
        self.assertEqual(self.do().problem, "The container did not start: Error response from daemon: no luck with start")
        self.do("takeAway")
        self.assertEqual(self.images(), [])
        self.do()
        self.built("FROM a\nRUN two\n")
        self.put("fail.json", {"start": 1})
        self.assertIn("is back", self.do("rebuild").problem)
        self.built("FROM a\nRUN three\n")
        self.assertEqual((self.do("rebuild").problem, len(self.images())), ("", 1))

    def test_stop_and_take_away_touch_only_ours(self):
        self.put("wide", "")  # also when docker gives more than it was asked for
        self.built()
        self.do()
        self.calls()
        self.assertIn("The container stopped.", self.do("stop").text)
        self.assertEqual((self.changes(), self.running()), (["stop"], [False]))
        (self.fake / "wide").unlink()
        self.assertIn("taken away", self.do("takeAway").text)
        self.assertEqual((self.ours(), len(self.ours("volumes"))), ({}, 1))
        self.assertFalse([each for each in self.state()["images"] if each.startswith("nexteditor")])
        self.do()
        self.do("takeAwayWithVolumes")
        self.assertEqual((self.ours(), self.ours("volumes")), ({}, {}))
        self.assertIn("This project has no container.", self.do("stop").text)

    def test_volumes_of_another_file_or_project_stay(self):
        self.built()
        self.do()
        state = self.state()
        labels = next(iter(self.ours("volumes").values()))["Labels"]
        for name, label in (("of-a-file", FILE), ("of-a-project", OURS)):
            self.others["volumes"][name] = state["volumes"][name] = {"Labels": {**labels, label: "another"}}
        self.put("state.json", state)
        self.do("takeAwayWithVolumes")
        self.assertEqual(sorted(self.ours("volumes")), ["of-a-file", "of-a-project"])

    def test_another_file_of_the_project_has_its_own(self):
        self.file()
        self.do()
        state = self.state()
        mine = list(self.ours())[0]
        other = json.loads(json.dumps(state["containers"][mine]))
        other["Id"], other["Config"]["Labels"][FILE] = "e" * 64, "another"
        self.others["containers"]["e" * 64] = state["containers"]["e" * 64] = other
        self.put("state.json", state)
        self.put("wide", "")  # also when docker gives more than it was asked for
        self.do("takeAway")
        self.assertEqual(list(self.ours()), ["e" * 64])


class AroundTest(WorkTest):
    """Other windows, and Docker itself."""

    def test_three_windows_at_once_make_one(self):
        self.file(onCreateCommand=ORDER.format("echo once"))
        self.put("slow.json", {"create": 700})
        deeds = [self.begin(number=each) for each in range(3)]
        for each in deeds:
            self.assertEqual(each.end().problem, "")
        self.assertEqual((len({each.ready["ready"] for each in deeds}), len(self.ours()), self.order()), (1, 1, ["once"]))
        self.assertTrue(any("Another window works on this container" in each.text for each in deeds))

    def test_another_window_comes_in_while_the_last_commands_run(self):
        self.file(postCreateCommand="echo long; while [ ! -e go ]; do sleep 0.1; done", postStartCommand="true")
        first = self.begin().wait_for("ready").wait_for("text", "long")
        second = self.do(number=1)
        self.assertEqual((second.ready["ready"], second.ready["notice"]), (first.ready["ready"], "Another window still runs the commands that set up this container"))
        self.assertIsNone(first.process.poll())
        self.write("go", "")
        self.assertEqual(first.end().problem, "")
        self.assertEqual(self.do().ready["notice"], "")
        self.assertEqual([each.name for each in self.store.iterdir()], ["containers.json"])

    @unittest.skipIf(DOCKER_OF_WINDOWS.exists(), "Docker is in the folder of Windows itself here, as on a computer of GitHub")
    def test_docker_that_is_not_there(self):
        empty = self.place / "empty"
        empty.mkdir()
        (empty / "docker.cmd").write_text("echo no", encoding="utf-8")
        self.file()
        for deed in ("open", "stop"):
            self.assertEqual(self.do(deed, path=empty).problem, "Docker is not installed.")

    def test_docker_of_another_pc_or_of_windows(self):
        self.file()
        self.put("context", "tcp://127.0.0.1:2375")
        for deed in ("open", "rebuild", "stop", "takeAway"):
            self.assertEqual(self.do(deed).problem, "Docker is set to another computer (context fake).")
        self.assertEqual(self.calls("version", "ps"), [])
        (self.fake / "context").unlink()
        self.put("windows", "")
        self.assertIn("containers of Windows", self.do().problem)
        self.assertEqual(self.changes(), [])

    def test_docker_that_is_stopped_starts_only_by_a_yes(self):
        self.file()
        self.put("stopped", "")
        self.assertEqual(self.do().problem, "Docker does not run. Start it and try again.")
        shutil.copy(BUILT / "fake_docker.exe", self.docker / "Docker Desktop.exe")
        self.assertEqual(self.do("stop").problem, "Docker does not run.")
        no = self.do("open", "no")
        self.assertEqual((no.all("question"), no.problem, (self.fake / "stopped").exists()), (["startDocker"], "", True))
        yes = self.do("open", "yes")
        self.assertEqual((yes.problem, self.running()), ("", [True]))


if __name__ == "__main__":
    unittest.main()
