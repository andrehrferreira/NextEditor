"""The passphrases of SSH keys: typed once in the editor, they open the key for every git that the editor starts, until they
expire or are locked, in all the windows and after a restart. They never reach the log, a program that is not ssh, or a file
that Windows did not encrypt.

There is no network: git push goes through the ssh of Git to fake_ssh_server.py, which writes into a repository of the test. It
only lets the key in after a signature, so a push that works had the passphrase. Everything stays in zig-out/tests.
"""
import ctypes
import importlib.util
import json
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import time
import unittest
from unittest import mock

from editor import FolderTest, nexteditor, wait_until

SERVER = Path(__file__).resolve().parent / "fake_ssh_server.py"
TOOL = ".nexteditor/tools/ssh_try.py"
# Run by the editor as a child, as an agent or the terminal runs git. A file of the folder says what each run does.
SCRIPT = r'''"""ssh try"""
import json, os, re, subprocess, time
from pathlib import Path

here = Path(__file__).resolve().parents[2]
conf = json.loads((here / "ssh.json").read_text(encoding="utf-8"))
results = here / "results.jsonl"
run = len(results.read_text(encoding="utf-8").splitlines()) + 1 if results.exists() else 1
key = Path(conf["key"])
result = {}


def program(line, seconds=60, **variables):
    done = subprocess.run(line, stdin=subprocess.DEVNULL, capture_output=True, encoding="utf-8", env=dict(os.environ, **variables), timeout=seconds)
    return done.returncode, done.stdout, done.stderr


for step in conf["runs"][run - 1]:
    if step in ("push", "stop"):
        ssh = f"ssh -F none -i '{key.as_posix()}' -o IdentitiesOnly=yes -o StrictHostKeyChecking={conf['hosts']} -o UserKnownHostsFile='{key.parent.as_posix()}/hosts' -o ProxyCommand='{conf['server']}'"
        git = ["git", "-c", "user.name=t", "-c", "user.email=t@example.com"]
        program([*git, "commit", "-q", "--allow-empty", "-m", f"run {run}"])
        push = [*git, "push", f"git@local:{conf['remote']}", f"HEAD:refs/heads/run{run}"]
        if step == "push":
            result["push"] = program(push, GIT_SSH_COMMAND=ssh)
            continue
        asking = subprocess.Popen(push, stdin=subprocess.DEVNULL, env=dict(os.environ, GIT_SSH_COMMAND=ssh))
        until = time.monotonic() + 60
        while not (here / "stop.png").exists() and time.monotonic() < until:  # somebody stops it while ssh asks
            time.sleep(0.05)
        (here / "stop.png").unlink()
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(asking.pid)], capture_output=True)
    elif step == "add":
        agent, socket = str(Path(conf["tools"]) / "ssh-agent.exe"), (here / "agent.sock").as_posix()  # one of the test
        own = {"SSH_AUTH_SOCK": socket, "SSH_AGENT_PID": re.search(r"SSH_AGENT_PID=(\d+)", program([agent, "-a", socket, "-s"])[1])[1]}
        result["add"] = program([str(Path(conf["tools"]) / "ssh-add.exe"), str(key)], **own)
        program([agent, "-k"], **own)
        result["public"] = program([str(Path(conf["tools"]) / "ssh-keygen.exe"), "-y", "-f", str(key)])
    elif step == "direct":  # what only ssh may do
        ask = [os.environ["SSH_ASKPASS"], f"Enter passphrase for key '{key.as_posix()}': "]
        result["direct"] = [program(ask), program(ask, NEXTEDITOR_SSH_TOKEN="0" * 64), program(ask, NEXTEDITOR_SSH_TOKEN="")]
    elif step == "change":  # the same key with another passphrase
        key.write_bytes((key.parent / "changed").read_bytes())
    elif step == "forget-server":
        (key.parent / "hosts").unlink()
with results.open("a", encoding="utf-8") as file:
    file.write(json.dumps(result) + "\n")
print(f"ssh-test run {run} ended")
'''


def git_tools():
    """The folder of the ssh of Git, beside git.exe."""
    git = shutil.which("git")
    for folder in Path(git).resolve().parents if git else []:
        if (folder / "usr/bin/ssh-add.exe").is_file():
            return folder / "usr/bin"
    return None


class Blob(ctypes.Structure):
    _fields_ = (("size", ctypes.c_uint32), ("data", ctypes.c_void_p))


def by_windows(function, raw):
    """CryptProtectData or CryptUnprotectData, which any program of this user can call."""
    text = ctypes.create_string_buffer(raw, len(raw))
    given, made = Blob(len(raw), ctypes.addressof(text)), Blob()
    if not getattr(ctypes.windll.crypt32, function)(ctypes.byref(given), None, None, None, None, 1, ctypes.byref(made)):
        raise ctypes.WinError()
    result = ctypes.string_at(made.data, made.size)
    ctypes.windll.kernel32.LocalFree(ctypes.c_void_p(made.data))
    return result


TOOLS = git_tools()
RUN, ASKS = f"run {TOOL}", 'until "sshAsks":true'


def answer(typed):
    return "wait 10", f"type {typed}", "key enter"


def ended(run):
    """Also the editor knows that it ended: while the tool runs, its command stops it."""
    return f'until ssh-test run {run} ended","Ssh try is done'


@unittest.skipUnless(TOOLS, "the ssh of Git is not on this computer")
@unittest.skipUnless(importlib.util.find_spec("cryptography"), "the server of the test needs the package cryptography")
class SshTest(FolderTest):
    """What the classes here share. The names of the tests are short: ssh cuts the path of a key at 100 characters."""

    def prepare(self, *runs, hosts="accept-new"):
        self.passphrase, self.other = "pass-" + secrets.token_hex(8), "pass-" + secrets.token_hex(8)
        self.key = self.place / "home" / ".ssh" / "id_ed25519"
        self.assertLessEqual(len(self.key.as_posix()), 100, "ssh cuts the path of a key at 100 characters in its question, so the name of the test has to be shorter")
        self.key.parent.mkdir(parents=True)
        keygen = str(TOOLS / "ssh-keygen.exe")
        subprocess.run([keygen, "-q", "-t", "ed25519", "-N", self.passphrase, "-C", "test", "-f", str(self.key)], check=True, capture_output=True)
        changed = self.key.parent / "changed"
        shutil.copy(self.key, changed)
        subprocess.run([keygen, "-q", "-p", "-P", self.passphrase, "-N", self.other, "-f", str(changed)], check=True, capture_output=True)
        self.remote, self.file = self.place / "remote.git", self.store / "ssh-keys.dat"
        self.fill(self.folder, self.remote, runs, hosts)

    def fill(self, folder, remote, runs, hosts="accept-new"):
        for line in (["init", "-q", "--bare", str(remote)], ["init", "-q", str(folder)]):
            subprocess.run(["git", *line], check=True, capture_output=True)
        server = " ".join(f'"{Path(each).as_posix()}"' for each in (sys.executable, SERVER, f"{self.key}.pub", self.key.parent / "server", Path(shutil.which("git")).parent))
        with mock.patch.object(self, "folder", folder):
            self.write("ssh.json", json.dumps({"tools": str(TOOLS), "key": str(self.key), "remote": remote.as_posix(), "server": server, "hosts": hosts, "runs": runs}))
            self.write(TOOL, SCRIPT)

    def other_window(self, *runs):
        """A window with another folder and the same store, which uses the same key."""
        folder, self.other_remote = self.place / "other", self.place / "other.git"
        self.fill(folder, self.other_remote, runs)
        with mock.patch.object(self, "folder", folder):
            return self.start()

    def window_that(self, *steps):
        """The window of the test, which stays open after the steps."""
        return self.start(*[word for step in (*steps, "wait 1000000") for word in ("--step", step)])

    def waits_for(self, editor, text, times=1):
        wait_until(lambda: json.dumps(editor.log(limit=500)).count(text) >= times, problem=f"the log never said: {text}")

    def is_asking(self, editor):
        try:
            editor.window_input(steps=["wait 1"])
        except nexteditor.EditorError as error:
            return "only the person types" in str(error)
        return False

    def in_file(self):
        """What the file has, which Windows opens for this user."""
        lines = by_windows("CryptUnprotectData", self.file.read_bytes()).decode().split("\n")
        self.assertEqual((len(lines), lines[-1]), (5, ""))
        return lines[0], int(lines[1]), int(lines[2]), lines[3]

    def put_in_file(self, typed, until):
        self.store.mkdir(exist_ok=True)
        self.file.write_bytes(by_windows("CryptProtectData", f"{self.key.as_posix()}\n{typed}\n{until}\n{self.passphrase}\n".encode()))

    def results(self):
        file = self.folder / "results.jsonl"
        return [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []

    def pushed(self, remote=None):
        done = subprocess.run(["git", "-C", str(remote or self.remote), "for-each-ref", "--format=%(refname:short)"], capture_output=True, encoding="utf-8", check=True)
        return done.stdout.split()

    def asks(self, states):
        return [(state["sshAsks"], state["sshKept"]) for state in states]

    def assert_never_written(self, *said):
        """Not in a file of the folder, of the store or of the reports, and not in what the editor or a program said."""
        words = [self.passphrase, self.other]
        self.assertTrue([path for path in self.store.rglob("*") if path.is_file()], "the editor kept nothing, so there is nothing to look at")
        written = [path for path in self.place.rglob("*") if path.is_file() and path.parent != self.key.parent and any(word.encode() in path.read_bytes() for word in words)]
        self.assertEqual(written, [])
        for word in words:
            self.assertNotIn(word, json.dumps([said, self.results()]))


@unittest.skipUnless(TOOLS, "the ssh of Git is not on this computer")
@unittest.skipUnless(importlib.util.find_spec("cryptography"), "the server of the test needs the package cryptography")
class SshVaultTest(SshTest):
    def test_typed_once(self):
        self.prepare(["push"], ["push"], ["push"])
        states = self.play_remembering(RUN, ASKS, "state", *answer(self.passphrase), ended(1), "state", RUN, ended(2), "state",
                                       "run ssh.lock", RUN, ASKS, "state", "key escape", ended(3), "state", "names")
        self.assertEqual(self.asks(states[:5]), [(True, 0), (False, 1), (False, 1), (True, 0), (False, 0)])
        self.assertEqual([each["push"][0] == 0 for each in self.results()], [True, True, False], self.results())
        self.assertEqual(self.pushed(), ["run1", "run2"])
        self.assert_never_written(states)

    def test_before_a_push(self):
        self.prepare(["push"])
        with mock.patch.dict(os.environ, USERPROFILE=str(self.place / "home")):
            states = self.play_remembering("run ssh.unlock", ASKS, "state", *answer(self.passphrase), 'until "sshKept":1', "state", RUN, ended(1), "state")
        self.assertEqual(self.asks(states), [(True, 0), (False, 1), (False, 1)])
        self.assertEqual(self.pushed(), ["run1"])
        self.assert_never_written(states)

    def test_pull(self):
        """The Pull of the Source Control asks in the same box, once, and gets the commits."""
        self.prepare()
        other = self.place / "theirs"
        ssh = (f"ssh -F none -i '{self.key.as_posix()}' -o IdentitiesOnly=yes -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile='{self.key.parent.as_posix()}/hosts'"
               f" -o ProxyCommand='{json.loads((self.folder / 'ssh.json').read_text(encoding='utf-8'))['server']}'")

        def git(folder, *arguments):
            subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com", *arguments], cwd=folder, check=True, capture_output=True)

        git(self.folder, "commit", "-q", "--allow-empty", "-m", "First")
        git(self.folder, "remote", "add", "origin", str(self.remote)), git(self.folder, "push", "-q", "-u", "origin", "HEAD:refs/heads/trunk")
        git(self.place, "clone", "-q", "-b", "trunk", str(self.remote), str(other))
        git(self.folder, "remote", "set-url", "origin", f"git@local:{self.remote.as_posix()}"), git(self.folder, "config", "core.sshCommand", ssh)
        pull = "run side.changes", "see side/Pull", 'click "side/Pull"'
        for number in 1, 2:
            (other / f"{number}.txt").write_text("one\n", encoding="utf-8")
            git(other, "add", "--all"), git(other, "commit", "-q", "-m", f"Theirs {number}")
            git(other, "push", "-q", "origin", "HEAD:refs/heads/trunk")
            states = self.play_remembering(*pull, *((ASKS, "state", *answer(self.passphrase)) if number == 1 else ()), f"see side/Theirs {number}", "run side.files", f"see side/{number}.txt", "state")
            self.assertEqual(self.asks(states), [(True, 0), (False, 1)] if number == 1 else [(False, 1)])
            self.assertTrue((self.folder / f"{number}.txt").exists())
        self.assert_never_written(states)

    def test_wrong_one(self):
        self.prepare(["push"])
        states = self.play_remembering(RUN, ASKS, *answer("not-" + self.passphrase), "until Wrong passphrase", "state", *answer(self.passphrase), ended(1), "state")
        self.assertEqual(self.asks(states), [(True, 0), (False, 1)])
        self.assertEqual(self.pushed(), ["run1"])
        self.assert_never_written(states)

    def test_expires(self):
        self.prepare(["push"], ["push"])
        states = self.play_remembering(RUN, ASKS, *answer(self.passphrase), ended(1), "until expired and was forgotten", "state", RUN, ASKS, "key escape", ended(2), "state",
                                       extra=["--set", "ssh.unlock-hours=0.001"])
        self.assertEqual(self.asks(states), [(False, 0), (False, 0)])
        self.assertIn("An SSH passphrase expired and was forgotten. The next push asks for it again", states[0]["lines"])
        self.assertEqual(self.pushed(), ["run1"])
        self.assert_never_written(states)

    def test_kept_but_wrong(self):
        self.prepare(["push"], ["change", "push"])
        states = self.play_remembering(RUN, ASKS, *answer(self.passphrase), ended(1), RUN, ASKS, "state", *answer(self.other), ended(2), "state")
        self.assertEqual(self.asks(states), [(True, 0), (False, 1)])
        self.assertEqual(sum("went to ssh.exe" in line for line in states[-1]["lines"]), 3)  # one push, the one that failed, and the new one
        self.assertEqual(self.pushed(), ["run1", "run2"])
        self.assert_never_written(states)

    def test_unknown_server(self):
        self.prepare(["push"], ["forget-server", "push"], ["forget-server", "push"], hosts="ask")
        states = self.play_remembering(RUN, ASKS, *answer("yes"), 'until "sshQuestion":"ssh.exe: Enter passphrase', *answer(self.passphrase), ended(1),
                                       RUN, ASKS, "state", *answer("yes"), ended(2), RUN, ASKS, *answer("no"), ended(3), "state")
        self.assertEqual(self.asks(states), [(True, 1), (False, 1)])
        self.assertEqual(self.pushed(), ["run1", "run2"])
        self.assert_never_written(states)

    def test_only_ssh(self):
        self.prepare(["push"], ["direct"], ["add"])
        states = self.play_remembering(RUN, ASKS, *answer(self.passphrase), ended(1), RUN, ended(2), "state",
                                       RUN, ASKS, "state", "key escape", 'until "sshQuestion":"ssh-keygen.exe', "state", "key escape", ended(3), "state")
        self.assertEqual(self.asks(states), [(False, 1), (True, 1), (True, 1), (False, 1)])
        _, direct, others = self.results()
        self.assertEqual([(code, out) for code, out, _ in direct["direct"]], [(1, "")] * 3)
        for words, (_, _, said) in zip(("only the ssh", "the secret is wrong", "only runs inside"), direct["direct"], strict=True):
            self.assertIn(words, said)
        self.assertNotIn(0, [others["add"][0], others["public"][0]])
        self.assert_never_written(states)

    def test_stopped_push(self):
        self.prepare(["stop"], ["stop"], ["push"])
        stop = f"shot {(self.folder / 'stop.png').as_posix()}"  # the picture tells the script that ssh asked
        states = self.play_remembering(RUN, ASKS, stop, ended(1), 'until "sshAsks":false', "state",
                                       # The rest of a passphrase never goes to what is behind the box, so it stays while there is something typed.
                                       RUN, ASKS, "wait 10", f"type {self.passphrase}", "wait 5", stop, ended(2), 'until "sshEnded":true', "wait 20", "state", "key enter", 'until "sshKept":1', RUN, ended(3), "state")
        self.assertEqual(self.asks(states), [(False, 0), (True, 0), (False, 1)])
        self.assertEqual(self.pushed(), ["run3"])
        self.assert_never_written(states)

    def test_agent_is_kept_out(self):
        self.prepare(["push"], ["push"], ["push"])
        steps = [RUN, ASKS, *answer(self.passphrase), ended(1), "wait 1000000"]
        editor = self.start(*[word for step in steps for word in ("--step", step)])
        wait_until(lambda: json.dumps(editor.log()).count("Ssh try is done") == 1, problem="the first push never ended")
        editor.command(TOOL)
        wait_until(lambda: json.dumps(editor.log()).count("Ssh try is done") == 2, problem="the second push never ended")
        said = [getattr(editor, name)() for name in ("status", "log", "window", "documents", "settings")]
        self.assertIn("The passphrase of id_ed25519 went to ssh.exe", json.dumps(said))
        editor.command("ssh.lock")
        editor.command(TOOL)
        wait_until(lambda: self.is_asking(editor), problem="an agent could type while the editor asks for a passphrase")
        self.assertEqual(self.pushed(), ["run1", "run2"])
        self.assert_never_written(said)


@unittest.skipUnless(TOOLS, "the ssh of Git is not on this computer")
@unittest.skipUnless(importlib.util.find_spec("cryptography"), "the server of the test needs the package cryptography")
class SshFileTest(SshTest):
    """What is kept, in the one file of all the windows."""

    def test_after_a_restart(self):
        self.prepare(["push"], ["push"], ["push"])
        states = self.play_remembering(RUN, ASKS, *answer(self.passphrase), ended(1), "state")
        kept = self.in_file()
        key, typed, until, passphrase = kept
        self.assertEqual((Path(key), until - typed, passphrase), (self.key, 24 * 3600, self.passphrase))
        self.assertLess(abs(time.time() - typed), 60)
        # Neither a restart, nor a push, nor another number of hours changes the time.
        states += self.play_remembering("state", RUN, ended(2), "state", extra=["--set", "ssh.unlock-hours=12"])
        self.assertEqual(self.asks(states), [(False, 1)] * 3)
        self.assertEqual(self.in_file(), kept)
        clock = time.strftime("%H:%M", time.localtime(until))
        self.assertRegex(json.dumps(states[1]["lines"]), f"SSH key id_ed25519 is unlocked until [A-Za-z ]*{clock}")
        states += self.play_remembering("run ssh.lock", "state", RUN, ASKS, "key escape", ended(3))
        self.assertFalse(self.file.exists())
        self.assertEqual(self.pushed(), ["run1", "run2"])
        self.assert_never_written(states)

    def test_all_windows(self):
        self.prepare(["push"])
        other = self.other_window(["push"], ["push"])
        here = self.window_that(RUN, ASKS, *answer(self.passphrase))
        self.waits_for(other, "SSH key id_ed25519 is unlocked until")
        other.command(TOOL)
        self.waits_for(other, "Ssh try is done")
        self.assertEqual(self.pushed(self.other_remote), ["run1"])
        self.waits_for(here, "Ssh try is done")
        here.command("ssh.lock")
        self.assertFalse(self.file.exists())
        other.command(TOOL)
        wait_until(lambda: self.is_asking(other), problem="the other window still had the passphrase")
        self.waits_for(other, "forgotten in another window")
        self.assertEqual(self.pushed(self.other_remote), ["run1"])
        self.assert_never_written(here.log(limit=500), other.log(limit=500))

    def test_one_answer_for_two(self):
        self.prepare(["push"])
        other = self.other_window(["push"])
        other.command(TOOL)
        wait_until(lambda: self.is_asking(other), problem="the other window never asked")
        here = self.window_that(RUN, ASKS, *answer(self.passphrase))
        for editor, remote in ((here, self.remote), (other, self.other_remote)):
            self.waits_for(editor, "Ssh try is done")
            self.assertEqual(self.pushed(remote), ["run1"])
        self.assertFalse(self.is_asking(other))
        self.assert_never_written(here.log(limit=500), other.log(limit=500))

    def test_forgotten_in_all(self):
        self.prepare(["change", "push"])
        now = int(time.time())
        self.put_in_file(now - 60, now + 600)
        other = self.other_window()
        self.waits_for(other, "SSH key id_ed25519 is unlocked until")
        states = self.play_remembering(RUN, ASKS, "state", "key escape", ended(1))
        self.assertEqual(self.asks(states), [(True, 0)])
        self.waits_for(other, "forgotten in another window")
        self.assertFalse(self.file.exists())

    def test_over_is_deleted(self):
        self.prepare(["push"])
        now, day = int(time.time()), 24 * 3600
        self.put_in_file(now - 60, now - 60 + day)
        self.assertEqual(self.asks(self.play_remembering("state")), [(False, 1)])
        for name, typed, until in (("expired while closed", now - day, now - 1), ("typed later than now", now + 3600, now + 7200), ("longer than a day", now - 60, now + day)):
            with self.subTest(name):
                self.put_in_file(typed, until)
                self.assertEqual(self.asks(self.play_remembering("until expired and was forgotten", "wait 60", "state")), [(False, 0)])
                self.assertFalse(self.file.exists())
        self.put_in_file(now - day, now - 1)
        self.assertEqual(self.asks(self.play_remembering(RUN, ASKS, "state", "key escape", ended(1))), [(True, 0)])

    def test_broken_file(self):
        self.prepare(["push"], ["push"])
        now = int(time.time())
        self.put_in_file(now - 60, now + 600)
        whole = self.file.read_bytes()
        for broken in (whole[:-1] + bytes([whole[-1] ^ 1]), whole[:40], b"\0" * 5000, by_windows("CryptProtectData", b"\n\n9" + b"9" * 40)):
            self.file.write_bytes(broken)
            self.assertEqual(self.asks(self.play_remembering("wait 60", "state")), [(False, 0)])
            self.assertFalse(self.file.exists())
        self.file.write_bytes(b"")
        states = self.play_remembering(RUN, ASKS, *answer(self.passphrase), ended(1), "state")
        self.assertEqual(self.asks(states), [(False, 1)])
        self.assertEqual(self.in_file()[3], self.passphrase)

    def test_unwritable_file(self):
        self.prepare(["push"], ["push"])
        (self.file / "in the way").mkdir(parents=True)
        states = self.play_remembering(RUN, ASKS, *answer(self.passphrase), ended(1), RUN, ended(2), "state")
        self.assertEqual(self.asks(states), [(False, 1)])
        self.assertIn("could not be written, so only this window keeps them", json.dumps(states[-1]["lines"]))
        self.assertEqual(self.pushed(), ["run1", "run2"])
        self.assert_never_written(states)
