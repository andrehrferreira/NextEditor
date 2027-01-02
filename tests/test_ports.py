"""Checks the ports of a container here (docs/specs/remote-machines.md, Ports and Life). The container of these tests is tests/fake_box.py, so
they need no Docker. Only the class TrueDockerTest starts one container of alpine, when the image is on this PC already, and takes it away.

The classes run side by side by python scripts/test.py ports, and one after the other in this folder by python -m unittest test_ports.
"""
import hashlib
import json
import os
import random
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import unittest

from editor import FOLDERS, ROOT, FolderTest, free_port, remove, wait_until

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

FLAGS = ["-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-Isrc", "-isystem", "thirdparty/nlohmann"]
LIBRARIES = ["-luser32", "-lshell32", "-lole32", "-ladvapi32", "-lws2_32"]
PROGRAMS = {
    "ports_probe.exe": ["tests/ports_probe.cpp", "src/machines/ports.cpp", "src/machines/port_rules.cpp", "src/machines/docker.cpp", "src/platform/files.cpp", "src/platform/process.cpp", "src/platform/piped_program.cpp"],
    "docker.exe": ["-municode", "tests/fake_box.cpp"],
}
BUILT = FOLDERS / f"ports-{os.getpid()}"  # each class has a process of its own
IMAGE = "alpine:3.22"
MB = 1024 * 1024
NO_WINDOW = subprocess.CREATE_NO_WINDOW


def setUpModule():
    BUILT.mkdir(parents=True, exist_ok=True)
    made = [subprocess.Popen([find_zig(), "c++", *FLAGS, *sources, *LIBRARIES, "-o", BUILT / name], cwd=ROOT) for name, sources in PROGRAMS.items()]
    if any([each.wait() for each in made]):
        raise RuntimeError("the programs of this test were not built")


def tearDownModule():
    remove(BUILT)


def read_all(connection, most=None):
    parts, size = [], 0
    while (most is None or size < most) and (part := connection.recv(65536)):
        parts.append(part)
        size += len(part)
    return b"".join(parts)


def ask(port, text, seconds=60):
    """Sends it from a thread of its own, ends its direction, and returns all that comes back."""
    with socket.create_connection(("127.0.0.1", port), 10) as connection:
        connection.settimeout(seconds)

        def send():
            try:
                connection.sendall(text)
                connection.shutdown(socket.SHUT_WR)
            except OSError:
                pass  # what comes back says it

        sender = threading.Thread(target=send, daemon=True)
        sender.start()
        back = read_all(connection)
        sender.join(seconds)
        return back


def is_open(port):
    try:
        socket.create_connection(("127.0.0.1", port), 2).close()
    except OSError:
        return False
    return True


def echo(connection):
    while part := connection.recv(65536):
        connection.sendall(part)
    connection.shutdown(socket.SHUT_WR)


def pour(connection):
    while True:
        connection.sendall(bytes(range(256)) * 128)


def take_nothing(connection):
    connection.recv(1)
    time.sleep(600)


class Probe:
    """The editor of these tests: ports_probe.exe, and the last thing that it said."""

    def __init__(self, test, words, variables):
        self.now, self.news, self.early, self.notUsed, self.isGone = {}, [], [], None, False
        self.process = subprocess.Popen([BUILT / "ports_probe.exe", *map(str, words)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", env={**os.environ, **variables}, creationflags=NO_WINDOW)
        self.reader = threading.Thread(target=self.read, daemon=True)
        self.reader.start()
        test.addCleanup(self.end)

    def read(self):
        for line in self.process.stdout:
            event = json.loads(line)
            self.isGone |= "isGone" in event
            if "notUsed" in event:
                self.notUsed = event["notUsed"]
            if "ports" in event:
                self.news += event["news"]
                self.early += [port for port in event["news"] if not event["ports"].get(str(port), {}).get("here")]
                self.now = event

    def say(self, *words):
        self.process.stdin.write(" ".join(map(str, words)) + "\n")
        self.process.stdin.flush()

    def port(self, inside):
        return self.now.get("ports", {}).get(str(inside), {})

    def here(self, inside, seconds=30):
        self.until(lambda _: self.port(inside).get("here"), seconds)
        return self.port(inside)["here"]

    def until(self, done, seconds=30):
        try:
            return wait_until(lambda: self.now and done(self.now), seconds)
        except AssertionError:
            raise AssertionError(f"it never came, and the last was {self.now}") from None

    def end(self):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()
        self.reader.join(10)
        self.process.stdin.close()
        self.process.stdout.close()


class BoxTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.box = self.folder / "box"
        self.box.mkdir()
        for name in ("nextbox-x86_64", "nextbox-aarch64"):
            self.write(name, name)
        self.inside = {}

    def serve(self, work, inside=None):
        """A server "in the container". Returns its number there."""
        server = socket.create_server(("127.0.0.1", 0), backlog=128)
        self.addCleanup(server.close)

        def one(connection):
            with connection:
                try:
                    work(connection)
                except OSError:
                    pass

        def live():
            while True:
                try:
                    connection = server.accept()[0]
                except OSError:
                    return
                threading.Thread(target=one, args=(connection,), daemon=True).start()

        threading.Thread(target=live, daemon=True).start()
        inside = inside or free_port()
        self.listen({**self.inside, inside: server.getsockname()[1]})
        return inside

    def listen(self, inside):
        self.inside = inside
        (self.box / "inside.json").write_text(json.dumps(inside), "utf-8")

    def put(self, name, content=b""):
        (self.box / name).write_bytes(content)

    def begin(self, rules=None, *context):
        if not self.inside:
            self.listen({})
        file = self.write("devcontainer.json", json.dumps(rules or {}))
        return Probe(self, [BUILT / "docker.exe", "box-1", self.folder, file, *context], {"FAKE_PYTHON": sys.executable, "FAKE_BOX": str(ROOT / "tests/fake_box.py"), "FAKE_BOX_FOLDER": str(self.box)})

    def calls(self):
        try:
            return [json.loads(line) for line in (self.box / "calls.jsonl").read_text("utf-8").splitlines()]
        except FileNotFoundError:
            return []


class CarryTest(BoxTest):
    def test_a_server_that_listens_only_inside_opens_here_with_its_number(self):
        port = self.serve(echo)
        probe = self.begin({}, "far")
        self.assertEqual(probe.here(port), port)
        self.assertEqual(ask(port, b"hello"), b"hello")
        probe.until(lambda now: probe.news == [port])
        calls = self.calls()
        self.assertEqual([call[2] for call in calls], ["exec", "version", "cp", "exec"])  # it was not in the container yet
        self.assertTrue(all(call[:2] == ["--context", "far"] for call in calls))
        self.assertRegex(calls[2][-1], r"^box-1:/\.nextbox-[0-9a-f]{16}$")
        late = self.serve(echo)
        self.assertEqual(ask(probe.here(late), b"late"), b"late")
        self.listen({late: self.inside[late]})
        probe.until(lambda now: str(port) not in now["ports"])
        self.assertFalse(is_open(port))

    def test_a_hundred_connections_at_once(self):
        probe = self.begin()
        port = probe.here(self.serve(echo))
        wrong = []

        def one():
            text = os.urandom(20000)
            try:
                back = ask(port, text)
            except OSError as problem:
                back = problem
            if back != text:
                wrong.append(back if isinstance(back, OSError) else len(back))

        for _ in range(3):
            threads = [threading.Thread(target=one) for _ in range(100)]
            [each.start() for each in threads]
            [each.join() for each in threads]
            self.assertEqual(wrong, [])
        self.assertFalse(probe.now["isOver"])

    def test_who_does_not_read_keeps_no_other_waiting(self):
        probe = self.begin()
        pours, sleeps, echoes = (probe.here(self.serve(work)) for work in (pour, take_nothing, echo))
        with socket.create_connection(("127.0.0.1", pours)) as lazy, socket.create_connection(("127.0.0.1", sleeps)) as full:
            full.settimeout(1)
            sent = 0
            with self.assertRaises(TimeoutError):  # it does not go to the memory of anyone without an end
                while sent < 64 * MB:
                    sent += full.send(bytes(65536))
            at = time.monotonic()
            for _ in range(5):
                self.assertEqual(ask(echoes, b"x" * MB), b"x" * MB)
            self.assertLess(time.monotonic() - at, 10)
            lazy.settimeout(30)
            back = read_all(lazy, 4 * MB)
            self.assertEqual(back[:4 * MB], bytes(range(256)) * (4 * MB // 256))

    def test_a_big_file_goes_both_ways_as_it_is(self):
        probe = self.begin()
        text = random.Random(1).randbytes(64 * MB)
        back = ask(probe.here(self.serve(echo)), text, 100)
        self.assertEqual((len(back), hashlib.sha256(back).hexdigest()), (len(text), hashlib.sha256(text).hexdigest()))

    def test_one_direction_ends_and_the_other_goes_on(self):
        def count(connection):
            size = len(read_all(connection))
            time.sleep(0.3)
            connection.sendall(str(size).encode())

        probe = self.begin()
        self.assertEqual(ask(probe.here(self.serve(count)), bytes(3 * MB)), str(3 * MB).encode())


class EndTest(BoxTest):
    def test_the_container_goes_away_in_the_middle(self):
        probe = self.begin()
        inside = self.serve(echo)
        port = probe.here(inside)
        with socket.create_connection(("127.0.0.1", port)) as connection:
            connection.settimeout(20)
            connection.sendall(b"a")
            self.assertEqual(connection.recv(1), b"a")
            self.put("gone")
            try:
                self.assertEqual(connection.recv(1), b"")
            except ConnectionResetError:
                pass
        now = probe.until(lambda now: now["isOver"] and now)
        self.assertEqual((now["isReady"], now["problem"]), (False, "The link to the container ended. Error response from daemon: container is not running"))
        self.assertEqual([each["here"] for each in now["ports"].values()], [])
        self.assertFalse(is_open(port))

    def test_a_nextbox_that_dies_comes_back(self):
        self.put("runs")
        probe = self.begin()
        inside = self.serve(echo)
        port = probe.here(inside)
        probe.say("run", "abc")
        wait_until(lambda: {"run": "abc"} in self.calls())
        with socket.create_connection(("127.0.0.1", port)) as connection:
            connection.settimeout(20)
            connection.sendall(b"a")
            self.assertEqual(connection.recv(1), b"a")
            self.put("die")
            try:
                self.assertEqual(connection.recv(1), b"")
            except ConnectionResetError:
                pass
        wait_until(lambda: self.calls().count({"run": "abc"}) == 2)  # the new one ends it too
        self.assertEqual(ask(probe.here(inside), b"again"), b"again")
        self.assertEqual(probe.port(inside)["here"], port)
        self.assertEqual(probe.now["runs"], {"abc": "ending"})
        (self.box / "runs").unlink()
        probe.until(lambda now: now["runs"] == {"abc": "ended"})
        self.assertEqual(probe.news, [inside])  # and is not told again

    def test_one_that_dies_again_and_again_is_let_go(self):
        probe = self.begin()
        for _ in range(4):
            self.assertFalse(probe.until(lambda now: now["isReady"] and not now["isOver"]) and probe.now["isOver"])
            self.put("die")
            wait_until(lambda: not (self.box / "die").exists())
            probe.until(lambda now: not now["isReady"] or now["isOver"])
        self.assertEqual(probe.until(lambda now: now["isOver"] and now)["problem"], "The link to the container ended. nextbox: a fault")

    def test_a_port_where_nothing_listens_any_more_is_closed_to_who_comes(self):
        inside = free_port()
        probe = self.begin({"forwardPorts": [inside]})
        self.assertEqual(ask(probe.here(inside), b"x"), b"")
        self.assertFalse(probe.port(inside)["isInside"])

    def test_garbage_from_the_other_side_ends_it(self):
        def frame(kind, number, text, size=None):
            return struct.pack("<cII", kind, number, len(text) if size is None else size) + text

        garbage = {"a kind that is not there": frame(b"Z", 1, b""), "too long": frame(b"L", 0, b"", 0xFFFFFFFF), "half a port": frame(b"L", 0, b"abc"), "a short window": frame(b"W", 1, b"a"), "a short run": frame(b"R", 1, b"a"),
                   "hello again": frame(b"H", 0, struct.pack("<I", 1)), "text": b"bash: cannot set terminal process group\n" * 50, **{f"chance {i}": random.Random(i).randbytes(100000) for i in range(3)}}
        for name, text in garbage.items():
            with self.subTest(name):
                self.put("garbage", text)
                probe = self.begin({"forwardPorts": [free_port()]})
                now = probe.until(lambda now: now["isOver"] and now)
                self.assertEqual(now["problem"], "What answers from the container is not nextbox.")
                self.assertEqual([each["here"] for each in now["ports"].values()], [0])
                probe.end()

    def test_what_belongs_to_no_connection_is_passed_over(self):
        self.put("garbage", b"".join(struct.pack("<cII", kind, number, len(text)) + text for number in (0, 7, 0xFFFFFFFF) for kind, text in ((b"D", b"x" * 900), (b"E", b""), (b"C", b"why"), (b"W", b"\xff" * 4), (b"R", b"\0\0"))))
        probe = self.begin()
        self.assertEqual(ask(probe.here(self.serve(echo)), b"good"), b"good")

    def test_one_that_speaks_otherwise_or_cannot_start(self):
        for name, text, problem in (("instead", b"Welcome to the container!\n", "What answers from the container is not nextbox."), ("no-start", b"", "nextbox does not run in the container: OCI runtime exec failed")):
            with self.subTest(name):
                self.put(name, text)
                probe = self.begin()
                self.assertTrue(probe.until(lambda now: now["isOver"] and now)["problem"].startswith(problem), probe.now)
                probe.end()


class RunTest(BoxTest):
    def shells(self):
        return [call[-1] for call in self.calls() if isinstance(call, list) and "-c" in call]

    def test_the_end_of_a_run(self):
        probe = self.begin()
        probe.until(lambda now: now["isReady"])
        probe.say("run", "abc")
        probe.until(lambda now: now["runs"] == {"abc": "ended"})
        self.put("left")
        probe.say("run", "def")
        probe.until(lambda now: now["runs"] == {"abc": "ended", "def": "left"})
        probe.say("run", "no-name")
        probe.until(lambda now: now["runs"].get("no-name") == "left")
        self.assertEqual([call for call in self.calls() if isinstance(call, dict)], [{"run": "abc"}, {"run": "def"}])
        self.assertEqual(self.shells(), [])

    def test_a_shell_ends_it_when_nextbox_does_not_answer(self):
        self.put("no-answer")
        probe = self.begin()
        probe.until(lambda now: now)
        probe.say("run", "abc")
        probe.until(lambda now: now["runs"] == {"abc": "ended"})
        self.assertEqual(self.shells(), ["abc"])

    def test_a_shell_ends_it_when_nextbox_does_not_run(self):
        self.put("no-start")
        probe = self.begin()
        probe.until(lambda now: now["isOver"])
        probe.say("run", "abc")
        probe.until(lambda now: now["runs"] == {"abc": "ended"})
        self.put("gone")
        probe.say("run", "def")
        probe.until(lambda now: now["runs"] == {"abc": "ended", "def": "left"})

    def test_it_goes_on_when_the_ports_go_away(self):
        self.put("runs")
        probe = self.begin()
        probe.until(lambda now: now["isReady"])
        probe.say("run", "abc")
        probe.say("end")
        wait_until(lambda: self.shells() == ["abc"])


class RulesTest(BoxTest):
    def test_a_port_that_is_in_use_here_opens_on_the_next_one(self):
        for family, address in ((socket.AF_INET, "127.0.0.1"), (socket.AF_INET, "0.0.0.0"), (socket.AF_INET6, "::")):
            with self.subTest(address), socket.socket(family) as other:
                other.bind((address, 0))
                other.listen()
                inside = self.serve(echo, other.getsockname()[1])
                probe = self.begin()
                here = probe.here(inside)
                self.assertGreater(here, inside)
                self.assertEqual(ask(here, b"mine"), b"mine")
                probe.end()

    def test_the_news_of_a_port_come_with_the_port(self):
        """The window looks for the port of the news in the list, and told nobody of one that was not there yet."""
        ports = [free_port() for _ in range(12)]
        for port in ports:
            self.serve(echo, port)
        probe = self.begin({})
        probe.until(lambda now: len(probe.news) == len(ports))
        self.assertEqual((sorted(probe.news), probe.early), (sorted(ports), []))

    def test_what_the_file_says(self):
        early, moved, wanted, quiet, ignored, named, other = (free_port() for _ in range(7))
        rules = {"forwardPorts": [early, "db:5432"], "appPort": f"{wanted}:{moved}",
                 "portsAttributes": {str(quiet): {"label": "Quiet", "onAutoForward": "silent"}, str(ignored): {"onAutoForward": "ignore"}, str(named): {"label": "Site", "onAutoForward": "openBrowser"}, "vite.*": {"label": "x"}},
                 "otherPortsAttributes": {"label": "Other", "onAutoForward": "notify"}}
        probe = self.begin(rules)
        self.assertEqual(probe.here(early), early)  # also before something listens inside
        self.assertEqual(probe.here(moved), wanted)
        self.assertEqual((probe.port(early)["isOfFile"], probe.port(early)["isInside"]), (True, False))
        for port in (early, quiet, ignored, named, other):
            self.serve(echo, port)
        for port in (quiet, named, other):
            self.assertEqual(ask(probe.here(port), b"x"), b"x")
        probe.until(lambda now: now["ports"][str(early)]["isInside"])
        self.assertEqual({port: probe.port(port)["label"] for port in (early, quiet, ignored, named, other)}, {early: "Other", quiet: "Quiet", ignored: "", named: "Site", other: "Other"})
        self.assertEqual(set(probe.news), {early, named, other})
        self.assertEqual((probe.port(ignored)["here"], probe.port(ignored)["isInside"]), (0, True))
        self.assertEqual(probe.notUsed, ['forwardPorts: "db:5432"', "portsAttributes.vite.*"])

        probe.say("open", ignored)  # the person has the last word
        self.assertEqual(ask(probe.here(ignored), b"x"), b"x")
        own = free_port()
        probe.say("open", ignored, own)
        probe.until(lambda now: now["ports"][str(ignored)]["here"] == own)
        self.assertEqual(ask(own, b"x"), b"x")
        with socket.create_connection(("127.0.0.1", named)) as connection:
            connection.settimeout(20)
            probe.say("close", named)
            probe.until(lambda now: now["ports"][str(named)]["here"] == 0)
            try:
                self.assertEqual(connection.recv(1), b"")
            except ConnectionResetError:
                pass
        self.assertFalse(is_open(named))
        self.serve(echo)  # a change of the list does not open it again
        time.sleep(0.5)
        self.assertEqual(probe.port(named)["here"], 0)

    def test_a_name_has_no_letters_that_are_not_seen(self):
        port = free_port()
        probe = self.begin({"portsAttributes": {str(port): {"label": "\x1b[31mA\r\nB\x00\x7f\u0085\u202eC\u200b\u2066\ufeff é\u00a0日 \U0001f600"}}})
        self.serve(echo, port)
        probe.here(port)
        self.assertEqual(probe.port(port)["label"], "[31mABC é\u00a0日 \U0001f600")

    def test_nothing_listens_for_other_computers(self):
        inside = [self.serve(echo) for _ in range(3)] + [free_port()]
        probe = self.begin({"forwardPorts": inside[3:]})
        here = [probe.here(port) for port in inside]
        lines = [line.split() for line in subprocess.run(["netstat", "-ano"], capture_output=True, text=True, errors="replace").stdout.splitlines()]
        own = [(line[0], line[1]) for line in lines if line and line[-1] == str(probe.process.pid) and line[0] in ("TCP", "UDP")]
        self.assertLessEqual({("TCP", f"127.0.0.1:{port}") for port in here}, set(own))
        self.assertEqual([each for each in own if not each[1].startswith("127.0.0.1:")], [])

    def test_ports_without_number_do_not_take_all_of_this_pc(self):
        probe = self.begin()
        server = self.serve(echo)
        true = self.inside[server]
        first = 20000 + os.getpid() % 20000
        self.listen({port: true for port in range(first, first + 100)})
        now = probe.until(lambda now: len(now["ports"]) == 100 and now)
        closed = [each for each in now["ports"].values() if not each["here"]]
        self.assertEqual(len(closed), 36)
        self.assertEqual({each["problem"] for each in closed}, {"64 ports are open already. Open this one yourself when you need it."})
        last = first + 99
        probe.say("open", last)
        self.assertEqual(ask(probe.here(last), b"x"), b"x")


class TrueDockerTest(BoxTest):
    """One container of alpine, without a network. It has our label, and goes by its number."""

    def docker(self, *words, check=True):
        said = subprocess.run([self.program, *words], capture_output=True, encoding="utf-8", errors="replace", timeout=60, creationflags=NO_WINDOW)
        if check:
            self.assertEqual(said.returncode, 0, said.stderr)
        return said.stdout.strip()

    def setUp(self):
        super().setUp()
        self.program = shutil.which("docker.exe")
        if not self.program:
            self.skipTest("Docker is not installed")
        try:
            has = subprocess.run([self.program, "image", "inspect", "--format", "{{.Os}}/{{.Architecture}}", IMAGE], capture_output=True, text=True, timeout=20, creationflags=NO_WINDOW)
        except subprocess.TimeoutExpired:
            self.skipTest("Docker does not answer")
        if has.returncode or has.stdout.strip() != "linux/amd64":
            self.skipTest(f"Docker is stopped, or the image {IMAGE} is not on this PC")
        programs = {"nextbox-x86_64": ("src/nextbox/main.zig", "x86_64"), "nextbox-aarch64": ("src/nextbox/main.zig", "aarch64"), "server": ("tests/box_server.zig", "x86_64")}
        made = [subprocess.Popen([find_zig(), "build-exe", ROOT / source, "-target", f"{processor}-linux-musl", "-O", "ReleaseSafe", "-fstrip", "-fsingle-threaded", f"-femit-bin={self.folder / name}"], cwd=self.folder) for name, (source, processor) in programs.items()]
        self.assertFalse(any([each.wait() for each in made]))
        for name in programs:
            self.assertLess((self.folder / name).stat().st_size, MB)
        self.container = self.docker("run", "--detach", "--pull", "never", "--network", "none", "--label", "nexteditor.project=test-ports", IMAGE, "sleep", "300")
        self.addCleanup(self.docker, "rm", "--force", self.container)
        self.docker("cp", "--quiet", str(self.folder / "server"), f"{self.container}:/server")
        self.docker("exec", self.container, "chmod", "755", "/server")

    def start_run(self, name):
        """Three programs, and one of them leaves its group."""
        self.docker("exec", "--detach", "--user", "nobody", "--env", f"NEXT_RUN={name}", self.container, "sh", "-c", f"sleep 401 & setsid sleep 402 & sleep 403; echo {name}")
        wait_until(lambda: len(self.sleepers()) == 3)

    def sleepers(self):
        return re.findall(r"sleep 40\d", "\n".join(line for line in self.docker("exec", self.container, "ps", "-o", "args").splitlines() if line.startswith("sleep")))

    def test_the_ports_and_the_runs_of_alpine(self):
        self.start_run("first")
        file = self.write("devcontainer.json", "{}")
        probe = Probe(self, [self.program, self.container, self.folder, file], {})
        probe.say("run", "first")  # before nextbox is there
        probe.until(lambda now: now["runs"] == {"first": "ended"} and now["isReady"])
        self.assertEqual(self.sleepers(), [])

        self.docker("exec", "--detach", self.container, "/server")
        port = probe.here(5000)
        wrong = []

        def one():
            text = os.urandom(20000)
            if ask(port, text) != text:
                wrong.append(1)

        for _ in range(3):
            threads = [threading.Thread(target=one) for _ in range(100)]
            [each.start() for each in threads]
            [each.join() for each in threads]
        self.assertEqual(wrong, [])
        text = random.Random(2).randbytes(64 * MB)
        self.assertEqual(hashlib.sha256(ask(port, text)).hexdigest(), hashlib.sha256(text).hexdigest())

        self.start_run("second")
        probe.say("run", "second")
        probe.until(lambda now: now["runs"].get("second") == "ended")
        self.assertEqual(self.sleepers(), [])

        self.docker("exec", self.container, "sh", "-c", "kill -9 $(pidof $(cd / && ls -a | grep nextbox))")
        probe.until(lambda now: not now["isReady"])
        self.assertEqual(ask(probe.here(5000), b"again"), b"again")
        self.docker("stop", "--time", "0", self.container)
        probe.until(lambda now: now["isOver"])
        self.assertFalse(is_open(port))


if __name__ == "__main__":
    unittest.main()
