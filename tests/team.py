"""What the tests of the network of a team share: computers of it, each with a store, a host and a window of its own on this one.

    class BoardTest(TeamTest):
        def test_what_the_page_shows(self):
            pc = self.pc("one")                                      # a host with fake_nextlink.py
            self.make(pc)                                            # as the button that the person pressed
            self.board(pc, lambda board: board["link"] == "on")
"""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import time
import uuid

from editor import PROGRAM, nexteditor, wait_until
from host import HOST, ON, HostLine, HostTest, is_open
from test_ssh import by_windows

FAKE, WINDOW = (Path(__file__).with_name(name) for name in ("fake_nextlink.py", "fake_window.py"))
HIDE = subprocess.CREATE_NO_WINDOW
SERVER, LETTERS = "relay.example.com", "K7QM-4TZP-9XWD-2HNC"
# In two parts, so that nobody takes it for a true one.
PASSWORD = "the-password" + "-of-a-test"


NETWORK, HERS, HIS, KNOCK = "ab" * 32, "cd" * 32, "ef" * 32, "0c" * 16  # as fake_nextlink.py has them


HERE = "127.0.0.1"
# The true programs, for tests/test_team_net.py: where each one is without a variable that says it, and what makes it.
PROGRAMS = {
    "NEXTLINK": ("zig-out/bin/nextlink.exe", "cargo build --release in link/"),
    "NEXTDOOR": ("zig-out/link/release/nextdoor.exe", "cargo build --release in link/"),
    "IROH_RELAY": ("zig-out/team-net/**/iroh-relay.exe", "cargo install iroh-relay, as link/README.md says"),
}


def programs():
    """The true programs by the names of their variables, without those that are not there."""
    root = Path(__file__).parents[1]
    found = {name: Path(os.environ[name]) if os.environ.get(name) else next(root.glob(place), None) for name, (place, _) in PROGRAMS.items()}
    return {name: (root / path).resolve() for name, path in found.items() if path and (root / path).is_file()}


def missing():
    """Which of them are not there, and what makes them. Empty when all are."""
    return ", ".join(f"no {name} ({made})" for name, (_, made) in PROGRAMS.items() if name not in programs())


def free_port():
    with socket.socket() as one:
        one.bind((HERE, 0))
        return one.getsockname()[1]


def listens(port):
    try:
        socket.create_connection((HERE, port), 1).close()
        return True
    except OSError:
        return False


class Server:
    """A program of the server of a team that listens on this computer only. After `end` it can `start` again, as the same one."""

    def __init__(self, test, name, option, config):
        self.test, self.port, self.log = test, free_port(), test.place / f"{name.lower()}.log"
        self.line = [programs()[name], option, test.place / f"{name.lower()}.toml"]
        self.line[-1].write_text(config.format(listen=f"{HERE}:{self.port}"), encoding="utf-8")
        self.process = None
        test.addCleanup(self.end)
        self.start()

    def start(self):
        with open(self.log, "ab") as log:
            self.process = subprocess.Popen(self.line, stdin=subprocess.DEVNULL, stdout=log, stderr=log, creationflags=HIDE)
        wait_until(lambda: listens(self.port) or self.process.poll() is not None, 10, f"{self.line[0].name} does not listen")
        self.test.assertIsNone(self.process.poll(), self.log.read_text(encoding="utf-8"))

    def end(self):
        if self.process:
            self.process.kill()
            self.process.wait()


class Door(Server):
    """The door of the server. Its address is what a person types as the server."""

    def __init__(self, test):
        self.asks = free_port()
        super().__init__(test, "NEXTDOOR", "--config", f'listen = "{{listen}}"\nstore = "{(test.place / "door").as_posix()}"\nrelay_asks = "{HERE}:{self.asks}"\n')
        self.address = f"{HERE}:{self.port}"
        said = self.log.read_text(encoding="utf-8").splitlines()
        self.password = next(line.removeprefix("password: ").strip() for line in said if line.startswith("password: "))


class Relay(Server):
    """The relay, which asks the door who may use it."""

    def __init__(self, test, door):
        super().__init__(test, "IROH_RELAY", "--config-path", f'http_bind_addr = "{{listen}}"\nenable_metrics = false\naccess.http.url = "http://{HERE}:{door.asks}/relay"\n')
        self.url = f"http://{HERE}:{self.port}"


def sealed(text):
    """As the page gives a password or a code to the host."""
    return by_windows("CryptProtectData", text.encode()).hex()


def unsealed(text):
    """The code as the page reads it."""
    return by_windows("CryptUnprotectData", bytes.fromhex(text)).decode()


class Pc:
    """One computer of the team. What it has is in its store, so `start` after `end` is the same one again."""

    def __init__(self, test, name, link=FAKE):
        self.test, self.name, self.link = test, name, link
        self.store, self.room = test.place / name / "store", test.place / name / "link"
        self.room.mkdir(parents=True)
        self.process = self.page = None
        self.open_window()

    def open_window(self):
        """The program that stands for the window of the editor. It is a new one after the last was closed."""
        self.window = subprocess.Popen([sys.executable, "-B", str(WINDOW)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", creationflags=HIDE)
        for close in (self.window.stdout.close, self.window.stdin.close, self.window.wait, self.window.kill):
            self.test.addCleanup(close)
        self.test.assertEqual(self.window.stdout.readline().strip(), "ready")

    def close_window(self):
        self.page.disconnect()
        self.window.kill()
        self.window.wait()

    def start(self, *extra, on=True):
        line = [str(HOST), "--store", str(self.store), "--editor", str(PROGRAM), "--owner", str(os.getpid()), "--hidden", *ON, *(("--set", "team.enabled=true") if on else ()), "--nextlink", str(self.link), *extra]
        self.process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env={**os.environ, "FAKE_NEXTLINK": str(self.room)})
        self.test.addCleanup(self.process.wait)
        self.test.addCleanup(self.process.kill)
        self.page = self.line("window", self.window.pid)
        return self

    def line(self, role=None, process=None):
        line = HostLine(self.store, role, process)
        self.test.addCleanup(line.disconnect)
        return line

    def end(self):
        """The host falls, and what it started with it."""
        self.page.disconnect()
        self.process.kill()
        self.process.wait()
        wait_until(lambda: not is_open(self.store), 10, "the host did not end")

    # ─── What the window does ────────────────────────────────────────────

    def press(self):
        """The number of a button that the person pressed just now."""
        number = uuid.uuid4().hex
        self.window.stdin.write(number + "\n")
        self.window.stdin.flush()
        self.test.assertEqual(self.window.stdout.readline().strip(), "ok")
        return number

    def board(self):
        return self.page.call("team.board")

    def later(self, operation, /, **fields):
        """A press whose answer comes later: the Future of it."""
        line, press = self.line("window", self.window.pid), self.press()
        pool = ThreadPoolExecutor(1)
        self.test.addCleanup(pool.shutdown)
        return pool.submit(line.call, operation, press=press, **fields)

    # ─── The stand-in for nextlink ───────────────────────────────────────

    def tell(self, **order):
        """What fake_nextlink.py has to do now."""
        with open(self.room / "orders.jsonl", "a", encoding="utf-8") as file:
            file.write(json.dumps(order) + "\n")

    def says(self, what, /, **fields):
        self.tell(say={"is": what, **fields})

    def got(self, do=None):
        """The orders that it had from the host, the oldest first. None of them gives its starts."""
        file = self.room / "got.jsonl"
        lines = [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []
        return [line for line in lines if line.get("do") == do]

    def starts(self):
        """How often its stand-in was started."""
        return len(self.got())

    def folder(self):
        return self.store / "host/team"

    def network(self):
        """The folder of its network, when it is in one."""
        return next((each for each in self.folder().glob("*") if len(each.name) == 64), None)

    def logged(self):
        return (self.store / "host/log.txt").read_text(encoding="utf-8")


class TeamTest(HostTest):
    def pc(self, name="one", *extra, **options):
        return Pc(self, name).start(*extra, **options)

    def press(self, pc, operation, /, **fields):
        """The operation with the number of a true press."""
        return pc.page.call(operation, press=pc.press(), **fields)

    def make(self, pc, name="Rui", password=PASSWORD, server=SERVER):
        return self.press(pc, "team.make", name=name, server=server, sealed=sealed(password))

    def enter(self, pc, name="Bia", code=f"{SERVER}/{LETTERS}"):
        return self.press(pc, "team.enter", name=name, sealed=sealed(code))

    def refused(self, sentence, work, *given, **fields):
        with self.assertRaises(nexteditor.EditorError) as raised:
            work(*given, **fields)
        self.assertIn(sentence, str(raised.exception))

    def orders(self, pc, do, count=1, seconds=10):
        """The orders of this kind, when there are so many."""
        wait_until(lambda: len(pc.got(do)) >= count, seconds, f"{pc.name} never said {do} {count} times")
        return pc.got(do)

    def board(self, pc, until, seconds=20):
        """The board of the page, when it is as the test wants it."""
        give_up = time.monotonic() + seconds
        while not until(board := pc.board()):
            self.assertLess(time.monotonic(), give_up, f"The board of {pc.name} never came to that: {board}")
            time.sleep(0.05)
        return board
