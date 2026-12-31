"""A push of the project with its submodules: the deepest first, only what is committed, never with force, and each repository
that cannot go is told by its name.

There is no network. The remotes are repositories in the folder of the test, github.com is a small server on this computer that
gives no login, and the configuration of git of the person is left out, so that no key and no login of theirs is used.
"""
import json
import os
from pathlib import Path
import shlex
import shutil
import socket
import ssl
import subprocess
import sys
import threading
import time
import unittest
from unittest import mock

from editor import FolderTest, nexteditor, wait_until
from test_agent import ASKS, ENDS, AgentTest, own
import test_ssh
from test_ssh import ASKS as KEY_IS_ASKED
from test_ssh import SERVER, TOOLS, answer

HOOK = "#!/bin/sh\n"
READ = 'until "branch":"main"'  # the commands of git are there when the editor has read the repository


class PushTest(FolderTest):
    """The project holds "core", "tools" and "vendor/thing", and "tools" holds "shapes". Each one has its remote."""
    NAMES = ("tools/shapes", "core", "tools", "vendor/thing", "folder")  # as they are pushed, the project last

    def setUp(self):
        super().setUp()
        config = self.place / "gitconfig"
        environment = mock.patch.dict(os.environ, GIT_CONFIG_GLOBAL=str(config), GIT_CONFIG_NOSYSTEM="1")
        environment.start()
        self.addCleanup(environment.stop)
        for name, value in {"user.name": "t", "user.email": "t@example.com", "protocol.file.allow": "always", "init.defaultBranch": "main", "core.autocrlf": "false"}.items():
            self.git(self.place, "config", "--global", name, value)
        for name in ("shapes", "tools", "core", "thing"):
            self.make(name, {"shapes": "shapes"} if name == "tools" else {})
        self.make("folder", {"core": "core", "tools": "tools", "vendor/thing": "thing"}, self.folder)
        self.git(self.folder, "submodule", "update", "-q", "--init", "--recursive")
        for name in self.NAMES[:-1]:
            self.git(self.folder / name, "checkout", "-q", "main")

    def git(self, folder, *arguments, check=True):
        done = subprocess.run(["git", "-C", str(folder), *arguments], capture_output=True, encoding="utf-8", stdin=subprocess.DEVNULL)
        if check and done.returncode:
            raise AssertionError(f"git {arguments}: {done.stdout}{done.stderr}")
        return done.stdout.strip()

    def remote(self, name):
        return self.place / "remotes" / f"{Path(name).name}.git"

    def make(self, name, submodules, folder=None):
        folder = folder or self.place / "sources" / name
        self.git(self.place, "init", "-q", "--bare", str(self.remote(name)))
        self.git(self.place, "init", "-q", str(folder))
        for path, source in submodules.items():
            self.git(folder, "submodule", "add", "-q", self.remote(source).as_posix(), path)
        self.git(folder, "commit", "-q", "--allow-empty", "-m", "begin")
        self.git(folder, "remote", "add", "origin", self.remote(name).as_posix())
        self.git(folder, "push", "-q", "-u", "origin", "main")

    def commit(self, name, file="work.txt"):
        """A commit in the repository of this name, with the new commits of its submodules."""
        folder = self.at(name)
        (folder / file).write_text(f"{name} {time.time_ns()}", encoding="utf-8")
        self.git(folder, "add", "-A")
        self.git(folder, "commit", "-q", "-m", "work")

    def commit_all(self):
        for name in ("tools/shapes", "tools", "core", "folder"):
            self.commit(name)

    def at(self, name):
        return self.folder if name == "folder" else self.folder / name

    def arrived(self, *names):
        """Which ones have on the remote what is here."""
        return [name for name in names or self.NAMES if self.git(self.remote(name), "rev-parse", "main") == self.git(self.at(name), "rev-parse", "HEAD")]

    def hook(self, folder, name, text):
        file = Path(folder) / "hooks" / name
        file.parent.mkdir(exist_ok=True)
        file.write_text(HOOK + text, encoding="utf-8", newline="\n")
        file.chmod(0o755)  # git runs no hook without it on Linux

    def refuse(self, name):
        self.hook(self.remote(name), "pre-receive", "echo not today >&2; exit 1\n")

    def push(self, **options):
        """What the tool answers, and the line of each repository by its name."""
        self.editor = self.start()
        return self.again(**options)

    def again(self, **options):
        said = self.editor.push_all(**options)
        return said, dict(line.split(": ", 1) for line in said["repositories"])

    def log(self):
        return "\n".join(self.editor.log(limit=1000)["messages"])


class OrderTest(PushTest):
    def test_deepest_first_and_nothing_of_the_others(self):
        self.commit_all()
        (self.folder / "core/draft.txt").write_text("draft", encoding="utf-8")
        before = self.git(self.remote("vendor/thing"), "rev-parse", "main")
        said, lines = self.push()
        self.assertTrue(said["ok"], said)
        self.assertEqual(list(lines), ["tools/shapes", "core", "tools", "vendor/thing", "folder"])
        self.assertEqual(lines["tools/shapes"], "1 commit went to origin/main")
        self.assertEqual(lines["core"], "1 commit went to origin/main. Not committed, so not sent: draft.txt")
        self.assertEqual(lines["vendor/thing"], "nothing to send")
        self.assertEqual(self.arrived(), list(self.NAMES))
        self.assertEqual(self.git(self.remote("vendor/thing"), "rev-parse", "main"), before)
        log = self.log()
        places = [log.index(f"Sending 1 commit of {name} ") for name in ("tools/shapes", "core", "tools", "folder")]
        self.assertEqual(places, sorted(places))
        self.assertNotIn("Sending 1 commit of vendor", log)
        said, lines = self.again()
        self.assertTrue(said["ok"])
        self.assertEqual(set(lines.values()), {"nothing to send", "nothing to send. Not committed, so not sent: draft.txt"})

    def test_rehearsal_sends_nothing(self):
        self.commit_all()
        said, lines = self.push(rehearsal=True)
        self.assertEqual((said["ok"], said["rehearsal"]), (True, True))
        self.assertEqual([lines[name] for name in self.NAMES if name != "vendor/thing"], ["1 commit would go to origin/main"] * 4)
        self.assertEqual(self.arrived(), ["vendor/thing"])
        state = self.editor.push_state()
        self.assertIn("core: 1 commit to send to origin/main", state["repositories"])
        self.assertTrue(state["last"]["rehearsal"])

    def test_never_forced(self):
        other = self.place / "other"
        for name in ("core", "tools"):
            self.git(self.place, "clone", "-q", str(self.remote(name)), str(other / name))
            self.git(other / name, "commit", "-q", "--allow-empty", "-m", "of somebody else")
            self.git(other / name, "push", "-q")
            self.git(self.folder / name, "config", "remote.origin.push", "+refs/heads/*:refs/heads/*")
            self.git(self.folder / name, "config", "push.default", "matching")
        self.git(self.folder / "tools", "fetch", "-q")
        before = [self.git(self.remote(name), "rev-parse", "main") for name in ("core", "tools")]
        self.commit_all()
        said, lines = self.push()
        self.assertFalse(said["ok"])
        self.assertEqual(lines["core"], "not sent: the remote has commits that are not here. Pull first; nothing was forced")
        self.assertEqual(lines["tools"], "not sent: origin/main has 1 commit that is not here. Pull first")
        self.assertIn("because its submodule", lines["folder"])
        self.assertEqual([self.git(self.remote(name), "rev-parse", "main") for name in ("core", "tools")], before)
        self.assertEqual(self.arrived("tools/shapes"), ["tools/shapes"])


class HeldTest(PushTest):
    def test_one_that_fails_holds_only_those_around_it(self):
        self.commit_all()
        self.refuse("tools/shapes")
        said, lines = self.push()
        self.assertFalse(said["ok"])
        self.assertIn("not sent: the remote refused it: [remote rejected] (pre-receive hook declined). It said: not today", lines["tools/shapes"])
        self.assertEqual(lines["tools"], "not sent, because its submodule tools/shapes was not")
        self.assertEqual(lines["core"], "1 commit went to origin/main")
        self.assertEqual(lines["folder"], "not sent, because its submodule tools/shapes was not")  # the one to look at, and not the one between them
        self.assertEqual(self.arrived(), ["core", "vendor/thing"])
        self.assertIn("not today", json.dumps(said["output"]["tools/shapes"]))

    def test_holder_without_commits_still_holds_the_project_back(self):
        self.commit("tools/shapes")
        self.commit("folder")
        self.refuse("tools/shapes")
        _, lines = self.push()
        self.assertEqual((lines["tools"].split(".")[0], lines["folder"]), ("nothing to send", "not sent, because its submodule tools/shapes was not"))
        self.assertEqual(self.arrived("folder"), [])

    def test_what_git_cannot_know_is_said_and_not_guessed(self):
        for name in ("tools/shapes", "core", "tools"):
            self.commit(name)
        self.git(self.folder / "tools/shapes", "checkout", "-q", "--detach")
        self.git(self.folder / "tools/shapes", "branch", "-q", "-D", "main")
        self.git(self.folder / "core", "checkout", "-q", "-b", "idea")
        self.git(self.folder / "tools", "remote", "remove", "origin")
        self.git(self.folder / "vendor/thing", "checkout", "-q", "--detach")  # as git leaves it, with nothing of its own
        _, lines = self.push()
        self.assertIn("outside of a branch (detached HEAD), with 1 commit that no branch of the remote has", lines["tools/shapes"])
        self.assertIn("the branch idea has no upstream", lines["core"])
        self.assertIn("it has no remote", lines["tools"])
        self.assertEqual(lines["vendor/thing"], "nothing to send")
        self.assertEqual([self.git(self.remote(name), "for-each-ref", "--format=%(refname)") for name in ("core", "tools", "tools/shapes")], ["refs/heads/main"] * 3)

    def test_commit_of_a_submodule_that_no_remote_has(self):
        self.git(self.folder / "core", "checkout", "-q", "-b", "side")
        self.commit("core")
        self.commit("folder")
        self.git(self.folder / "core", "checkout", "-q", "main")
        _, lines = self.push()
        self.assertEqual(lines["core"], "nothing to send")
        self.assertIn("not sent: it names a commit that no remote has, of core", lines["folder"])
        self.assertEqual(self.arrived("folder"), [])


class HookTest(PushTest):
    def test_hook_before_the_push_runs_and_says_no(self):
        self.commit("core")
        self.commit("folder")
        self.hook(self.folder / ".git", "pre-push", "echo the checks are red; exit 1\n")
        said, lines = self.push()
        self.assertEqual(lines["folder"], "not sent: the pre-push hook refused it")
        self.assertIn("the checks are red", said["output"]["folder"])
        self.assertEqual(self.arrived("core", "folder"), ["core"])

    def test_connection_stays_awake_while_the_hook_runs(self):
        """A server closes one that is quiet for minutes, and git connects before the hook."""
        notes = self.place / "ssh.txt"
        (self.place / "own tools").mkdir()
        ssh = self.place / "own tools/ssh"
        ssh.write_text(f"#!/bin/sh\necho \"$*\" >> {shlex.quote(notes.as_posix())}\nexec git receive-pack {shlex.quote(self.remote('folder').as_posix())}\n", encoding="utf-8", newline="\n")
        ssh.chmod(0o755)  # as Linux wants it
        self.git(self.place, "config", "--global", "core.sshCommand", f"'{ssh.as_posix()}' -i own-key")
        self.git(self.folder, "remote", "set-url", "origin", "git@example.com:owner/folder.git")
        self.commit("folder")
        said, _ = self.push()
        self.assertTrue(said["ok"], said)
        self.assertEqual(self.arrived("folder"), ["folder"])
        self.assertTrue(notes.read_text(encoding="utf-8").startswith("-i own-key -o ServerAliveInterval=30 "), notes.read_text(encoding="utf-8"))

    def test_long_hook_is_followed_and_stopped(self):
        self.commit("folder")
        beat = self.place / "beat.txt"
        self.hook(self.folder / ".git", "pre-push", f"echo check 1 of 900\nfor i in $(seq 900); do echo $i >> {shlex.quote(beat.as_posix())}; sleep 0.2; done\n")
        self.editor = self.start("--set", "remote.patience=5")
        self.assertTrue(self.editor.push_all()["running"])  # on a busy computer it answers before the repositories are read
        wait_until(lambda: any(line.startswith("folder: git and its hooks are running") for line in self.editor.push_state()["repositories"]), problem="the push of the project never began")
        wait_until(lambda: "folder: check 1 of 900" in self.log(), problem="the words of the hook never came")
        with self.assertRaisesRegex(nexteditor.EditorError, "running already"):
            self.editor.push_all()
        self.assertTrue(self.editor.push_state()["running"])
        self.editor.command("git.push-stop")
        said = wait_until(lambda: (state := self.editor.push_state()) and not state["running"] and state, problem="the push did not stop")
        self.assertIn("stopped in the middle", json.dumps(said["last"]["repositories"]))
        beats = beat.read_text(encoding="utf-8")
        time.sleep(1)
        self.assertEqual(beat.read_text(encoding="utf-8"), beats, "the hook still runs")
        self.assertEqual(self.arrived("folder"), [])


class RuleTest(PushTest):
    def rules(self, **kinds):
        self.write(".claude/settings.json", json.dumps({"permissions": kinds}))

    def test_rules_about_git_push_are_also_about_the_tool(self):
        self.commit("core")
        editor = self.editor = self.start()
        for rule in ("Bash(git push:*)", "Bash(git push *)", "Bash(git *)", "PowerShell(git push)", "Bash"):
            with self.subTest(rule=rule):
                self.rules(deny=[rule])
                with self.assertRaisesRegex(nexteditor.EditorError, "denies git push"):
                    editor.push_all()
                with self.assertRaisesRegex(nexteditor.EditorError, "denies git push"):
                    editor.push_all(rehearsal=True)
        self.rules(ask=["Bash(git push *)"])
        with self.assertRaisesRegex(nexteditor.EditorError, "asks the person before each git push"):
            editor.push_all()
        self.assertEqual(self.arrived("core"), [])
        with self.assertRaisesRegex(nexteditor.EditorError, "Use the tool push_all"):
            editor.command("git.push-all")
        self.rules(deny=["Bash(git push --force *)", "Read(git push)"], ask=["Bash(git push *)", "mcp__nexteditor__push_all"])
        self.assertTrue(self.again()[0]["ok"])
        self.assertEqual(self.arrived("core"), ["core"])


class PageTest(PushTest):
    def test_page_shows_the_commits_and_pushes_them(self):
        self.commit_all()
        self.commit("core")
        self.refuse("tools")
        picture = self.place / "page.png"
        after = self.place / "after.png"
        states = self.play("run side.changes", "see Push All (5)", "wait 30", f"shot {picture}", "names", 'click "Push All (5)"', "until 2 repositories sent, 2 not. Sent: tools/shapes, core. Not sent: tools, folder",
                           "names", "wait 400", f"shot {after}", "wait 10", "names", "state")
        names = json.dumps(states[0])
        for name in ("tools/shapes: 1 commit", "core: 2 commits", "tools: 1 commit", "folder: 1 commit"):
            self.assertIn(name, names)
        self.assertNotIn("vendor", names)
        for shown in map(json.dumps, states[1:3]):  # at the end of the push, and after git looked again
            for name in ("not sent, because its submodule tools was not", "core: 2 commits sent", "tools/shapes: 1 commit sent", "Push All (2)", "not today"):
                self.assertIn(name, shown)
        self.assertEqual(self.arrived(), ["tools/shapes", "core", "vendor/thing"])
        for file in (picture, after):
            self.assertTrue(file.is_file())
            if keep := os.environ.get("NEXTEDITOR_PICTURES"):
                shutil.copy(file, keep)

    def test_command_of_the_palette(self):
        self.commit("core")
        states = self.play(READ, "run git.push-all", "until 1 repository sent: core", "names", "state")
        self.assertNotIn("Push All (", json.dumps(states[0]), "what went is offered again")
        self.assertEqual(self.arrived("core"), ["core"])
        self.assertFalse(states[-1].get("error"))


class QuestionTest(AgentTest):
    def test_agent_is_asked_as_for_a_git_push(self):
        """In the mode that edits alone too, and in the plan mode it does not go. The folder is in no repository, so nothing could go."""
        done = self.talk(own("push_all"), ASKS, "see What is committed goes to the remotes, and that cannot be taken back", "state", 'click "No"', ENDS, extra=("--set", "agent.permission=Edit automatically"))
        self.assertEqual((done[0]["agentWaiting"], done[0]["agentSteps"]), (1, ["mcp__nexteditor__push_all asking"]))
        self.assertEqual(done[0]["agentQuestion"], "Push this project and its submodules?")
        self.assertEqual(done[-1]["agentSteps"], ["mcp__nexteditor__push_all refused"])
        refused = self.talk(own("push_all"), ENDS, extra=("--set", "agent.permission=Plan mode"))[-1]
        self.assertEqual((refused["agentWaiting"], refused["agentSteps"]), (0, ["mcp__nexteditor__push_all refused"]))


class RequestTest(AgentTest, PushTest):
    def test_one_yes_sends_the_project_and_its_submodules(self):
        self.commit_all()
        done = self.talk(own("push_all"), ASKS, 'click "Yes"', "until 4 repositories sent: tools/shapes, core, tools, folder", ENDS)[-1]
        self.assertEqual(self.arrived(), list(self.NAMES))
        self.assertIn("folder: 1 commit went to origin/main", done["agentLast"])


class WithoutLogin:
    """Stands for github.com behind a proxy, and asks everybody for a login."""

    def __init__(self, folder):
        import datetime

        from cryptography import x509
        from cryptography.hazmat.primitives import hashes, serialization
        from cryptography.hazmat.primitives.asymmetric import ec
        key, name, now = ec.generate_private_key(ec.SECP256R1()), x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME, "github.com")]), datetime.datetime.now(datetime.UTC)
        certificate = x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key()).serial_number(1).not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=1)).sign(key, hashes.SHA256())
        file = folder / "github.pem"
        file.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption()) + certificate.public_bytes(serialization.Encoding.PEM))
        self.context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        self.context.load_cert_chain(file)
        self.listener = socket.create_server(("127.0.0.1", 0))
        self.port = self.listener.getsockname()[1]
        self.asked = []
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                wire, _ = self.listener.accept()
            except OSError:
                return
            threading.Thread(target=self.answer, args=(wire,), daemon=True).start()

    @staticmethod
    def request(wire):
        text = b""
        while b"\r\n\r\n" not in text:
            block = wire.recv(4096)
            if not block:
                return ""
            text += block
        return text.decode("latin-1")

    def answer(self, wire):
        try:
            self.request(wire)
            wire.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
            with self.context.wrap_socket(wire, server_side=True) as inside:
                while text := self.request(inside):
                    self.asked.append(text)
                    inside.sendall(b'HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm="GitHub"\r\nContent-Length: 0\r\n\r\n')
        except OSError:
            pass


@unittest.skipUnless(test_ssh.importlib.util.find_spec("cryptography"), "the server of the test needs the package cryptography")
class HttpsTest(PushTest):
    SERVER = "git@github.com:owner/core.git".partition(":")[0]

    def setUp(self):
        super().setUp()
        self.github = WithoutLogin(self.place)
        self.addCleanup(self.github.listener.close)
        for name, value in {"http.proxy": f"http://127.0.0.1:{self.github.port}", "http.sslVerify": "false"}.items():
            self.git(self.place, "config", "--global", name, value)
        self.address = "https://github.com/owner/core.git".replace("//", "//someone:it's-secret@")
        self.git(self.folder / "core", "remote", "set-url", "origin", self.address)
        self.commit("core")
        self.commit("folder")

    def stand_for_ssh(self, script):
        file = self.place / "ssh.py"
        file.write_text(script, encoding="utf-8")
        self.git(self.place, "config", "--global", "core.sshCommand", f"'{Path(sys.executable).as_posix()}' '{file.as_posix()}'")
        self.git(self.place, "config", "--global", "ssh.variant", "simple")

    def test_same_repository_of_github_goes_by_ssh(self):
        notes = self.place / "ssh.txt"
        self.stand_for_ssh(f"import subprocess, sys\nopen({str(notes)!r}, 'a').write(' '.join(sys.argv[1:]) + '\\n')\nsys.exit(subprocess.run(['git', 'receive-pack', {str(self.remote('core'))!r}]).returncode)\n")
        for given in ("url", "short", "pushurl", "login"):
            with self.subTest(given=given):
                if given == "short":  # git makes it the whole address, and that is not what stands in the settings
                    self.git(self.place, "config", "--global", f"url.{self.address.removesuffix('owner/core.git')}.insteadOf", "gh:")
                    self.git(self.folder / "core", "remote", "set-url", "origin", "gh:owner/core.git")
                    self.commit("core")
                if given == "pushurl":  # one that the person gave only for the push
                    self.git(self.folder / "core", "config", "remote.origin.pushurl", "gh:owner/core.git")
                    self.commit("core")
                if given == "login":  # it has the password, and the hook shows what it got
                    self.git(self.folder / "core", "config", "remote.origin.pushurl", self.address)
                    hook = self.folder / ".git/modules/core/hooks/pre-push"
                    hook.parent.mkdir(exist_ok=True)
                    hook.write_text("#!/bin/sh\nenv | grep ^GIT_CONFIG_VALUE >&2\n", encoding="utf-8", newline="\n")
                    hook.chmod(0o755)
                    self.commit("core")
                before = (self.folder / ".git/modules/core/config").read_text(encoding="utf-8")
                said, lines = self.push()
                self.assertTrue(said["ok"], said)
                self.assertTrue(lines["core"].startswith("1 commit went to origin/main, by git@github.com:owner/core.git because git has no login"), lines["core"])
                self.assertEqual(self.arrived("core"), ["core"])
                self.assertEqual((self.folder / ".git/modules/core/config").read_text(encoding="utf-8"), before)
                self.assertNotIn("secret", json.dumps(said) + self.log())
        self.assertEqual(notes.read_text(encoding="utf-8").splitlines(), [f"{self.SERVER} git-receive-pack 'owner/core.git'"] * 4)
        self.assertIn("=https://github.com/owner/core.git", self.log())

    def test_says_what_to_do_when_neither_works(self):
        self.stand_for_ssh(f"import sys\nsys.exit('{self.SERVER}: Permission denied (publickey).')\n")
        began = time.monotonic()
        said, lines = self.push()
        self.assertLess(time.monotonic() - began, 30)
        self.assertFalse(said["ok"])
        self.assertIn("git has no login that may write to https://github.com/owner/core.git, and the push with git@github.com:owner/core.git in its place failed too: the server did not accept the SSH key", lines["core"])
        self.assertIn("because its submodule core was not", lines["folder"])
        self.git(self.folder / "core", "remote", "set-url", "origin", "https://git.example.com/owner/core.git")
        _, lines = self.again()
        self.assertIn("git has no login that may write to https://git.example.com/owner/core.git. Push it once in the terminal to log in", lines["core"])
        with (self.folder / ".git/modules/core/config").open("ab") as file:
            file.write(b'[remote "origin"]\n\tpushurl = https://x:\xff@github.com/owner/core.git\n')
        _, lines = self.again()
        self.assertIn("git has no login that may write to https://github.com/owner/core.git. Push it once in the terminal to log in", lines["core"])
        self.git(self.folder / "core", "config", "--unset-all", "remote.origin.pushurl")
        for address in ("https://github.com/owner/core", "https://github.com/owner/core-mirror"):  # what changes the first would change the second
            self.git(self.folder / "core", "config", "--add", "remote.origin.pushurl", address)
        _, lines = self.again()
        self.assertIn("git has no login that may write to https://github.com/owner/core. Push it once in the terminal to log in", lines["core"])


@unittest.skipUnless(TOOLS, "the ssh of Git is not on this computer")
@unittest.skipUnless(test_ssh.importlib.util.find_spec("cryptography"), "the server of the test needs the package cryptography")
class PassphraseTest(PushTest):
    def setUp(self):
        super().setUp()
        self.key = self.place / "home/.ssh/id_ed25519"
        self.key.parent.mkdir(parents=True)
        subprocess.run([str(TOOLS / "ssh-keygen.exe"), "-q", "-t", "ed25519", "-N", "pass-of-a-test", "-C", "test", "-f", str(self.key)], check=True, capture_output=True)
        server = " ".join(f'"{Path(each).as_posix()}"' for each in (sys.executable, SERVER, f"{self.key}.pub", self.key.parent / "server", Path(shutil.which("git")).parent))
        self.git(self.place, "config", "--global", "core.sshCommand", f"ssh -F none -i '{self.key.as_posix()}' -o IdentitiesOnly=yes -o StrictHostKeyChecking=accept-new -o UserKnownHostsFile='{self.key.parent.as_posix()}/hosts' -o ProxyCommand='{server}'")
        for name in self.NAMES:
            self.git(self.at(name), "remote", "set-url", "origin", f"git@local:{self.remote(name).as_posix()}")
        self.commit_all()

    def test_one_question_for_all(self):
        self.play_remembering(READ, "run git.push-all", KEY_IS_ASKED, *answer("pass-of-a-test"), "until 4 repositories sent", seconds=180)
        self.assertEqual(self.arrived(), list(self.NAMES))
        log = next((self.store / "reports/logs").glob("editor_*.log")).read_text(encoding="utf-8")  # the state has only the last lines
        self.assertEqual(log.count("went to ssh.exe"), 4)

    def test_no_answer_is_not_asked_again(self):
        states = self.play_remembering(READ, "run git.push-all", KEY_IS_ASKED, "wait 10", "key escape", "until 0 repositories sent, 4 not", "state", seconds=180)
        self.assertEqual(self.arrived(), ["vendor/thing"])
        self.assertIn("core: not sent: the passphrase of the SSH key was not given", states[-1]["lines"])


if __name__ == "__main__":
    unittest.main()
