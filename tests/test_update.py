"""Checks nextupdate.exe: the new build takes the place of the one in use, and everything that was open comes back.

Build first (zig build), then: python -m unittest test_update.py
"""
import contextlib
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import threading
import time
import unittest

from editor import (
    HIDDEN,
    PROGRAM,
    FolderTest,
    connect,
    nexteditor,
    on_windows,
    play,
    remove,
    wait_until,
)
from fake_claude import GO_ON
from test_agent import CLAUDE, ENDS, OPEN, SEND, AgentTest, agent, say

# Without --size, which would choose the size and leave the place to Windows.
UNSIZED = [each for i, each in enumerate(HIDDEN) if each != "--size" and (i == 0 or HIDDEN[i - 1] != "--size")]
CLOSE, QUERY_END, END = 0x10, 0x11, 0x16  # messages of Windows to a window
NOT_COPIED = shutil.ignore_patterns("*.pdb", "reports-of-checks")


def end(process):
    try:
        os.kill(process, signal.SIGTERM)
    except OSError:
        pass  # it closed by itself


def send(process, message, wide=0):
    """Sends a message to the window of an editor and waits for the answer."""
    user, window, owner, answer = ctypes.WinDLL("user32"), None, ctypes.c_ulong(), ctypes.c_size_t()
    user.FindWindowExW.restype = ctypes.c_void_p
    user.FindWindowExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p]
    user.GetWindowThreadProcessId.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    user.SendMessageTimeoutW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_size_t, ctypes.c_ssize_t, ctypes.c_uint, ctypes.c_uint, ctypes.c_void_p]
    while window := user.FindWindowExW(None, window, "NextEditor", None):
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value == process:
            if not user.SendMessageTimeoutW(window, message, wide, 0, 0, 10000, ctypes.byref(answer)):
                raise AssertionError(f"the editor {process} did not answer to the message {message:#x}")
            return answer.value
    raise AssertionError(f"the editor {process} has no window")


def hold(process, seconds):
    """Stops a program for a while, as a computer with too much to do."""
    kernel, system = ctypes.WinDLL("kernel32"), ctypes.WinDLL("ntdll")
    kernel.OpenProcess.restype = ctypes.c_void_p
    for call in (system.NtSuspendProcess, system.NtResumeProcess, kernel.CloseHandle):
        call.argtypes = [ctypes.c_void_p]
    handle = kernel.OpenProcess(0x800, False, process)
    system.NtSuspendProcess(handle)
    time.sleep(seconds)
    system.NtResumeProcess(handle)
    kernel.CloseHandle(handle)


@contextmanager
def held_at_its_end(process, end=end):
    """Ends a program and holds it when it runs nothing any more, but Windows did not take it away yet. A debugger can do that."""
    kernel, event = ctypes.WinDLL("kernel32", use_last_error=True), (wintypes.DWORD * 64)()  # DEBUG_EVENT: the kind, the process, the thread, and from the fifth what it is about
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    began, ended, library, breakpoint_ = 3, 5, 6, 0x80000003

    def until(kind):
        while True:
            if not kernel.WaitForDebugEvent(event, 20000):
                raise ctypes.WinError(ctypes.get_last_error())
            if event[0] == kind:
                return
            go_on()

    def go_on():
        if event[0] in (began, library):  # they come with the file, which would stay open
            kernel.CloseHandle(event[4] | event[5] << 32)
        # The breakpoint is of the debugger. Any other exception is for the program itself.
        kernel.ContinueDebugEvent(event[1], event[2], 0x10002 if event[4] == breakpoint_ else 0x80010001)

    if not kernel.DebugActiveProcess(process):
        raise ctypes.WinError(ctypes.get_last_error())
    until(began)
    go_on()
    end(process)
    until(ended)
    try:
        yield
    finally:
        go_on()


def program_of(process):
    """The path of a program that runs, empty when it ended."""
    kernel = ctypes.WinDLL("kernel32")
    kernel.OpenProcess.restype = ctypes.c_void_p
    kernel.QueryFullProcessImageNameW.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_wchar_p, ctypes.c_void_p]
    kernel.CloseHandle.argtypes = [ctypes.c_void_p]
    path, size = ctypes.create_unicode_buffer(1024), ctypes.c_ulong(1024)
    if handle := kernel.OpenProcess(0x1000, False, process):
        kernel.QueryFullProcessImageNameW(handle, 0, path, ctypes.byref(size))
        kernel.CloseHandle(handle)
    return path.value


@on_windows
class InstalledTest(FolderTest):
    """An editor in app/current, and the folder of the builds as `zig build` leaves it."""

    def setUp(self):
        super().setUp()
        self.current, self.build = self.place / "app/current", self.place / "zig-out/bin"
        self.write("notes.txt", "one\ntwo\n")
        self.put(self.current, hours_ago=2)

    def put(self, folder, hours_ago):
        shutil.copytree(PROGRAM.parent, folder, ignore=NOT_COPIED)
        self.date(folder / "nexteditor.exe", hours_ago)

    def date(self, file, hours_ago):
        then = time.time() - hours_ago * 3600
        os.utime(file, (then, then))

    def open(self, folder=None, extra=(), began_in=None):
        line = [str(self.current / "nexteditor.exe"), str(folder or self.folder), *HIDDEN, "--settings", str(self.store), *extra]
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, cwd=began_in)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return connect(process.pid, self)

    def updater_ended(self):
        """An editor that closes before the updater heard from it looks like a broken build, and then the updater opens one more."""
        file = self.place / "app/nextupdate.exe"
        try:
            file.open("r+b").close()  # Windows does not let anybody write to a program that runs
        except PermissionError:
            return False
        return True

    def opened_again(self, before, folder=None):
        """The editor that has the folder open now, which is not the one of before."""
        def look():
            found = None
            for editor, state in nexteditor.ask_all("Test"):  # a window of another check that does not answer holds up nothing
                if not found and editor.process not in {each.process for each in before} and nexteditor.is_same(state["folder"], folder or self.folder):
                    found = editor
                else:
                    editor.disconnect()
            return found
        editor = wait_until(look, 50, "the editor did not open again")
        self.addCleanup(self.close, editor)
        wait_until(self.updater_ended, 50, "the updater did not end")
        return editor

    def close(self, editor):
        editor.disconnect()
        end(editor.process)
        wait_until(lambda: editor.process not in nexteditor.processes(), 10)
        time.sleep(0.2)  # Windows still holds its files for a moment

    def newer_build(self):
        self.put(self.build, hours_ago=1)

    def session_file(self, folder=None):
        """The file of the session of a folder, with the name that the editor gives it."""
        folder = folder or self.folder
        path = folder.resolve().as_posix().lower()
        number = 14695981039346656037
        for letter in path.encode("utf-8"):
            number = ((number ^ letter) * 1099511628211) % 2**64
        return self.store / "sessions" / f"{folder.name}-{number:016x}.json"

    def leave_unsaved(self, editor):
        editor.change_code(path="notes.txt", changes=[{"old": "two", "new": "not saved"}], show=True)


class UpdateTest(InstalledTest):
    def test_new_build_takes_the_place_and_the_work_comes_back(self):
        self.newer_build()
        editor = self.open()
        self.leave_unsaved(editor)
        wait_until(lambda: "newBuild" in editor.status(), 10, "the new build was not seen")
        editor.command("app.restart")
        again = self.opened_again([editor])
        self.assertEqual(again.read("notes.txt"), "one\nnot saved\n\n")
        self.assertEqual((self.folder / "notes.txt").read_text(), "one\ntwo\n")
        self.assertNotIn("newBuild", again.status())
        self.assertEqual((self.current / "nexteditor.exe").stat().st_mtime, (self.build / "nexteditor.exe").stat().st_mtime)

    def test_new_build_takes_the_place_of_an_editor_that_began_in_its_own_folder(self):
        """As the Explorer starts it. Windows does not move the folder that any program is in, such as the updater or a shell."""
        self.newer_build()
        editor = self.open(began_in=self.current)
        wait_until(lambda: "newBuild" in editor.status(), 10)
        editor.command("app.restart")
        again = self.opened_again([editor])
        self.assertFalse([line for line in again.log()["messages"] if "could not be moved" in line])
        self.assertEqual((self.current / "nexteditor.exe").stat().st_mtime, (self.build / "nexteditor.exe").stat().st_mtime)

    def test_build_that_does_not_open_is_taken_out(self):
        self.newer_build()
        shutil.copy(PROGRAM.parent / "nextupdate.exe", self.build / "nexteditor.exe")  # a program that ends at once
        self.date(self.build / "nexteditor.exe", 1)
        before = (self.current / "nexteditor.exe").stat().st_mtime
        editor = self.open()
        self.leave_unsaved(editor)
        wait_until(lambda: "newBuild" in editor.status(), 10)
        editor.command("app.restart")
        again = self.opened_again([editor])
        self.assertEqual((self.current / "nexteditor.exe").stat().st_mtime, before)
        self.assertIn("not saved", again.read("notes.txt"))
        self.assertTrue(any("The new build was taken out" in line for line in again.log()["messages"]), again.log())

    def test_restart_without_a_new_build_only_opens_again(self):
        editor = self.open()
        self.leave_unsaved(editor)
        editor.command("app.restart")
        self.assertIn("not saved", self.opened_again([editor]).read("notes.txt"))
        self.assertFalse((self.place / "app/previous").exists())

    def test_answer_arrives_also_when_the_restart_takes_long(self):
        editor = self.open()

        def hold_at_the_start():
            wait_until((self.place / "app/nextupdate.exe").exists, 20)  # the editor copies it in the frame of the command
            hold(editor.process, 1.5)
        holder = threading.Thread(target=hold_at_the_start)
        holder.start()
        self.addCleanup(holder.join)
        self.assertIn("folder", editor.command("app.restart"))
        self.opened_again([editor])

    def test_window_comes_back_in_the_same_place_with_its_tabs(self):
        """The file is as the builds from before the
        groups of tabs wrote it, with the chat as a panel and the front tab by its place, so the first restart after an update reads it."""
        self.write("other.txt", "three\n")
        file = self.session_file()
        file.parent.mkdir(parents=True)
        panels = {"side": True, "bottom": False, "agent": True, "view": 0, "tab": 2, "sideWidth": 280, "bottomHeight": 260, "agentWidth": 480}
        tabs = [{"name": "other.txt", "cursor": [0, 0], "scroll": 0}, {"name": "notes.txt", "cursor": [0, 0], "scroll": 0}]
        old = {"window": {"place": [210, 170, 1530, 1010], "maximized": False}, "panels": panels, "openFolders": [], "active": 1, "tabs": tabs}
        file.write_text(json.dumps(old), encoding="utf-8")
        line = [str(self.current / "nexteditor.exe"), str(self.folder), *UNSIZED, "--settings", str(self.store)]
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editor = connect(process.pid, self)
        first = editor.window()
        editor.command("app.restart")
        again = self.opened_again([editor])
        second = again.window()
        self.assertEqual((first["place"], first["maximized"], first["document"]), ([210, 170, 1530, 1010], False, "notes.txt"))
        self.assertEqual((second["place"], second["maximized"], second["document"]), (first["place"], False, "notes.txt"))

    def test_every_window_comes_back(self):
        self.newer_build()
        other = self.place / "other folder"
        other.mkdir()
        editors = [self.open(), self.open(other)]
        wait_until(lambda: "newBuild" in editors[0].status(), 10)
        editors[0].command("app.restart")
        self.opened_again(editors)
        self.opened_again(editors, other)

    def test_windows_without_a_folder_come_back_after_a_new_build(self):
        self.newer_build()
        files = [str(self.write(name, name)).replace("\\", "/") for name in ("one.txt", "two.txt")]
        editors = []
        for file in files:
            line = [str(self.current / "nexteditor.exe"), "--empty", *HIDDEN, "--settings", str(self.store)]
            process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.addCleanup(process.wait)
            self.addCleanup(process.kill)
            editors.append(connect(process.pid, self))
            editors[-1].open(path=file)
        before = {editor.process for editor in editors}
        wait_until(lambda: "newBuild" in editors[1].status(), 10)
        editors[1].command("app.restart")

        def texts():
            entries = {}
            for file in (self.store / "windows").iterdir():
                try:
                    entries[file.read_text(encoding="utf-8")] = int(file.name)
                except (FileNotFoundError, PermissionError, ValueError):
                    pass
            return entries if set(entries) == {"", "--empty=2"} and not before & set(entries.values()) and set(entries.values()) <= set(nexteditor.processes()) else None
        entries = wait_until(texts, 50, "they did not open again")
        again = [connect(entries[text], self) for text in ("", "--empty=2")]
        for editor in again:
            self.addCleanup(self.close, editor)
        wait_until(self.updater_ended, 50, "the updater did not end")
        self.assertEqual([[Path(each["path"]).name for each in editor.documents()] for editor in again], [["one.txt"], ["two.txt"]])


class WorkingWindowsTest(InstalledTest, AgentTest):
    """Two windows, each with Claude in the middle of its work. The first one opens the second, as an agent or a person in a
    terminal does, so Windows puts the second with the programs that end together with the first."""
    WORK = agent("castle", seconds=300) + "|say begun|pause 300"

    def setUp(self):
        super().setUp()
        self.other = self.place / "other folder"
        self.other.mkdir()
        for folder in (self.folder, self.other):
            (folder / "t").write_text(self.WORK, encoding="utf-8")
            (folder / "notes.txt").write_text("one\ntwo\n", encoding="utf-8", newline="\n")

    def line(self, folder, *steps, extra=()):
        line = [str(self.current / "nexteditor.exe"), str(folder), *UNSIZED, *self.options(*extra)]
        for step in ("wait 20", *steps, "open notes.txt", "run agent.focus", "wait 5", "type do t", SEND, "wait 1000000"):
            line += ["--step", step]
        return line

    def open_both(self):
        """The second goes on when the first ends, because it is opened apart, as every window that a person can see."""
        (self.folder / "other.py").write_text(f"import subprocess\nsubprocess.Popen({self.line(self.other, extra=['--apart'])!r})\n", encoding="utf-8")
        (self.folder / "other.cmd").write_text(f'@"{sys.executable}" other.py\n', encoding="utf-8")
        process = subprocess.Popen(self.line(self.folder, "run panel.terminal", "wait 60", "type .\\other.cmd", "key enter"), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editors = [connect(process.pid, self), self.opened_first(self.other)]
        for folder in (self.folder, self.other):
            wait_until(lambda folder=folder: [each["name"] for each in self.kept(folder).get("lost", [])] == ["castle"], 30, "Claude did not begin")
        return editors

    def opened_first(self, folder):
        editor = wait_until(lambda: self.having(folder), 50, "the second editor did not open")
        self.addCleanup(self.close, editor)
        return editor

    def having(self, folder):
        try:
            return nexteditor.connect(folder=folder, client="Test")
        except nexteditor.EditorError:
            return None

    def kept(self, folder):
        """The conversation of a folder, as the editor remembers it."""
        try:
            projects = self.stored()["projects"]
        except (FileNotFoundError, PermissionError, KeyError):
            return {}
        return next((project["open"][0] for name, project in projects.items() if project["open"] and name.lower() == folder.resolve().as_posix().lower()), {})

    def living(self):
        """The programs of this check that run now, with the seconds that they worked: one without any never got its turn."""
        ask = "Get-CimInstance Win32_Process -Filter \"Name like 'python%' or Name like 'next%'\" | ForEach-Object { '{0} {1} {2:HH:mm:ss} {3:n1}s {4}' -f $_.ProcessId, $_.ParentProcessId, $_.CreationDate, (($_.KernelModeTime + $_.UserModeTime) / 1e7), $_.CommandLine }"
        lines = subprocess.run(["powershell", "-NoProfile", "-Command", ask], capture_output=True, encoding="utf-8", errors="replace", timeout=60).stdout.splitlines()
        return [line[:240] for line in lines if self.place.name in line]

    def went_on(self, folder, session):
        """What the editor said to Claude for the person, in the same conversation."""
        def look():
            texts = self.texts(session)
            return any(text.startswith(GO_ON) for text in texts) and texts
        try:
            texts = wait_until(look, 60)
        except AssertionError:
            editor = self.having(folder)
            found = {"texts": self.texts(session), "kept": self.kept(folder), "log": editor and editor.log(limit=40)["messages"], "Claude": (self.home / ".claude/steps.txt").read_text(encoding="utf-8").splitlines(), "processes": self.living()}
            raise AssertionError(f"the work in {folder.name} did not go on:\n" + "\n".join(f"  {name}: {value}" for name, value in found.items())) from None
        self.assertTrue(any("ended before their work was done" in text and "castle" in text for text in texts), texts)

    def test_restart_without_a_new_build_leaves_the_other_window_alone(self):
        first, second = self.open_both()
        session = self.kept(self.folder)["session"]
        first.command("app.restart")
        self.opened_again([first, second])
        self.went_on(self.folder, session)
        self.assertEqual(second.status()["process"], second.process)
        self.assertEqual(self.kept(self.other)["working"], True)

    def test_new_build_brings_both_back_and_both_go_on(self):
        self.newer_build()
        editors = self.open_both()
        sessions = [self.kept(folder)["session"] for folder in (self.folder, self.other)]
        editors[1].change_code(path="notes.txt", changes=[{"old": "two", "new": "not saved"}], show=True)
        before = editors[1].window()
        wait_until(lambda: "newBuild" in editors[0].status(), 10)
        editors[0].command("app.restart")
        self.opened_again(editors)
        second = self.opened_again(editors, self.other)
        for folder, session in zip((self.folder, self.other), sessions, strict=True):
            self.went_on(folder, session)
        after = second.window()
        self.assertEqual((after["place"], after["maximized"], after["document"]), (before["place"], before["maximized"], before["document"]))
        self.assertEqual(second.read("notes.txt"), "one\nnot saved\n\n")

    def test_window_that_was_ended_goes_on_when_it_is_opened_by_hand(self):
        _, second = self.open_both()
        session = self.kept(self.other)["session"]
        self.close(second)  # as Windows ends it, without a word to the editor
        again = self.open(self.other, extra=self.options()[:4])
        self.went_on(self.other, session)
        self.assertEqual([entry.name for entry in (self.store / "windows").iterdir() if entry.name == str(second.process)], [], again.status())

    def begin_again(self, before, held):
        """Ends the window as Windows does and opens it again, where Claude does not take what it is told while it is held."""
        holds, steps = self.home / ".claude/holds", self.home / ".claude/steps.txt"
        said = steps.read_text(encoding="utf-8").count("was sent a message")
        self.close(before)
        holds.touch() if held else holds.unlink(missing_ok=True)  # only now, or the one that ended takes the message at its end
        again = self.open(extra=self.options()[:4])
        wait_until(lambda: steps.read_text(encoding="utf-8").count("was sent a message") == said + 1, 60, "nothing was said to Claude")
        return again

    def test_window_that_ends_again_before_claude_took_the_message_still_knows_what_was_lost(self):
        process = subprocess.Popen(self.line(self.folder), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editor = connect(process.pid, self)

        def names():
            return [each["name"] for each in self.kept(self.folder).get("lost", [])]
        wait_until(lambda: names() == ["castle"], 30, "Claude did not begin")
        session = self.kept(self.folder)["session"]
        editor = self.begin_again(editor, held=True)
        time.sleep(3)  # it writes what it remembers each second
        self.assertEqual((names(), self.kept(self.folder)["working"]), (["castle"], True))
        self.begin_again(editor, held=False)
        self.went_on(self.folder, session)
        wait_until(lambda: names() == [], 10, "Claude was told, and the editor would tell it again")
        texts = self.texts(session)
        self.assertEqual([len([text for text in texts if text.startswith(words)]) for words in (GO_ON, "<system-reminder>These agents ended")], [1, 1], texts)

    def test_both_go_on_after_the_computer_went_down(self):
        editors = self.open_both()
        sessions = [self.kept(folder)["session"] for folder in (self.folder, self.other)]
        for editor in editors:
            self.close(editor)
        process = subprocess.Popen([str(self.current / "nexteditor.exe"), *UNSIZED, *self.options("--apart")], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        for folder in (self.folder, self.other):
            self.opened_first(folder)
        for folder, session in zip((self.folder, self.other), sessions, strict=True):
            self.went_on(folder, session)


class TwoWithoutAFolderTest(AgentTest):
    def test_each_window_without_a_folder_has_its_own_conversations(self):
        (self.home / ".mcp.json").write_text("{}", encoding="utf-8")  # another folder with this file is asked about first
        words = {"--empty": "first", "--empty=2": "second"}
        for number, word in words.items():
            self.assertEqual(play(*OPEN, *say(f"say {word}"), ENDS, "state", extra=self.options(number))[-1]["agentLast"], word)
        self.assertEqual(sorted(name.rpartition("/")[2] for name in self.stored()["projects"]), ["home", "home (2)"])
        for number, word in words.items():
            self.assertEqual(play(*OPEN, "wait 20", "state", extra=self.options(number))[-1]["agentLast"], word)


class LateServerTest(FolderTest):
    """The Claude of the checks says why it ends, instead of waiting for ever for a program that does not answer."""
    def test_fake_claude_ends_when_the_server_does_not_answer(self):
        self.write("home/fake.json", '{"in": true, "serverStartsIn": 1}')
        servers = {"mcpServers": {"nexteditor": {"command": sys.executable, "args": ["-c", "import time; time.sleep(60)"]}}}
        lines = [{"type": "control_request", "request_id": "1", "request": {"subtype": "initialize"}}, {"type": "user", "uuid": "1", "message": {"content": [{"type": "text", "text": "say hi"}]}}]
        process = subprocess.Popen([sys.executable, "-B", str(CLAUDE), "--mcp-config", json.dumps(servers)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8",
                                   env={**os.environ, "CLAUDE_CONFIG_DIR": str(self.folder / "home")}, cwd=self.folder)
        self.addCleanup(process.communicate)
        self.addCleanup(process.kill)
        process.stdin.write("".join(json.dumps(each) + "\n" for each in lines))
        process.stdin.flush()
        self.assertEqual(process.wait(30), 1)
        self.assertIn("without an answer to initialize", process.stderr.read())


class ReturnTest(InstalledTest):
    """Windows that ended without a person who closed them. The next one that a person opens brings all of them back. A window of a
    person has the option --apart here, because nobody sees the windows of a check."""

    def setUp(self):
        super().setUp()
        self.addCleanup(self.end_all)
        self.folders = {}
        for i, name in enumerate(("killed", "crashed", "shut down", "closed")):
            self.folders[name] = folder = self.place / name
            folder.mkdir()
            for file in ("a.txt", "b.txt"):
                (folder / file).write_text(name, encoding="utf-8")
            place = [100 + 40 * i, 60 + 30 * i, 1500 + 20 * i, 900 + 10 * i]
            tabs = [{"name": name, "cursor": [0, i], "scroll": 0} for name in ("a.txt", "b.txt")]
            panels = {"side": True, "bottom": False, "view": 0, "tab": 2, "sideWidth": 280 + i, "bottomHeight": 260}
            file = self.session_file(folder)
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(json.dumps({"window": {"place": place, "maximized": i == 1}, "panels": panels, "openFolders": [], "active": i % 2, "tabs": tabs}), encoding="utf-8")

    def entries(self):
        """What each window says that it has open, by its process."""
        folder, entries = self.store / "windows", {}
        for file in folder.iterdir() if folder.exists() else ():
            try:
                if file.name.isdigit():
                    entries[int(file.name)] = file.read_text(encoding="utf-8")
            except (FileNotFoundError, PermissionError):
                pass  # it is closing, or being written
        return entries

    def end_all(self):
        for process in set(self.entries()) & set(nexteditor.processes()):
            end(process)
        wait_until(lambda: not set(self.entries()) & set(nexteditor.processes()), 10)
        time.sleep(0.2)  # Windows still holds their files for a moment

    def begin(self, folder=None, *extra):
        """A window that a person opens, or without a folder the icon. Its first process may end at once, when it opens apart."""
        line = [str(self.current / "nexteditor.exe"), *([str(folder)] if folder else []), *UNSIZED, "--settings", str(self.store), *extra]
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process

    def person(self, folder=None):
        return self.begin(folder, "--apart")

    def window(self, folder):
        process = self.begin(folder)
        return connect(process.pid, self)

    def are_open(self, *folders):
        """Waits until exactly these folders are open, each one in a window that answers. Returns the editors, by folder. None is the
        first window without a folder, and "--empty=2" the second."""
        texts = {folder: folder.resolve().as_posix() if isinstance(folder, Path) else folder or "" for folder in folders}
        wanted = sorted(texts.values())

        def look():
            running = set(nexteditor.processes())
            entries = self.entries()
            return set(entries) <= running and sorted(entries.values()) == wanted
        try:
            wait_until(look, 40)
        except AssertionError:
            self.fail(f"not open as expected. {self.seen(wanted)}")
        time.sleep(1)  # one more would come now
        self.assertTrue(look(), self.seen(wanted))
        editors = {}
        for process, text in self.entries().items():
            editors[text] = connect(process, self)
            self.assertEqual(Path(editors[text].status()["folder"] or "").as_posix(), Path("" if text.startswith("--") else text).as_posix())
        return {folder: editors[text] for folder, text in texts.items()}

    def seen(self, wanted):
        """Which windows there are and which there should be, for the message of a check that failed."""
        running, entries = set(nexteditor.processes()), self.entries()
        lines = [f"Wanted: {wanted}"]
        for process in sorted(set(entries) | {each for each in running if Path(program_of(each)).is_relative_to(self.place)}):
            says = repr(entries[process]) if process in entries else "no entry"
            lines.append(f"{process}: {says}, {'answers' if process in running else 'has no pipe'}, {program_of(process) or 'no such process'}")
        for log in sorted(self.store.glob("reports/**/*.txt")):
            lines.append(f"{log.relative_to(self.store)}: {log.read_text(encoding='utf-8', errors='replace').strip()[-300:]!r}")
        return "\n".join(lines)

    def is_gone(self, process):
        """Waits for the end of the process itself. Its pipe can be gone before that, and Windows holds its files and its folder until then."""
        try:
            import _winapi
            handle = _winapi.OpenProcess(_winapi.SYNCHRONIZE, False, process)
        except OSError:
            return
        try:
            self.assertEqual(_winapi.WaitForSingleObject(handle, 20000), _winapi.WAIT_OBJECT_0, "it did not close")
        finally:
            _winapi.CloseHandle(handle)

    def end_each_in_its_way(self):
        """Four windows. Returns how each of the three that come back looked."""
        crashed = self.begin(self.folders["crashed"], "--step", "wait 200", "--step", "until \"document\":\"b.txt\"", "--step", "wait 200", "--step", "break memory")
        killed, down, closed = (self.window(self.folders[name]) for name in ("killed", "shut down", "closed"))
        looks = {name: editor.window() for name, editor in (("killed", killed), ("shut down", down))}
        time.sleep(1.5)  # the session is written once in a second
        crashed.wait(60)
        send(closed.process, CLOSE)
        self.is_gone(closed.process)
        self.assertEqual(send(down.process, QUERY_END), 1)
        send(down.process, END, 1)
        self.is_gone(down.process)
        end(killed.process)
        self.is_gone(killed.process)
        self.assertEqual(sorted(self.entries().values()), sorted(self.folders[name].resolve().as_posix() for name in ("killed", "crashed", "shut down")))
        return looks

    def test_all_come_back_except_the_one_that_was_closed(self):
        looks = self.end_each_in_its_way()
        self.person()
        editors = self.are_open(*(self.folders[name] for name in ("killed", "crashed", "shut down")))
        for name, look in looks.items():
            again = editors[self.folders[name]].window()
            for part in ("place", "maximized", "document"):
                self.assertEqual(again[part], look[part], f"{part} of {name}")
        again = editors[self.folders["crashed"]].window()
        self.assertEqual((again["place"], again["maximized"], again["document"]), ([140, 90, 1520, 910], True, "b.txt"))

    def test_they_come_back_with_the_folder_that_was_asked_for(self):
        self.end_each_in_its_way()
        self.person(self.folder)
        self.are_open(self.folder, *(self.folders[name] for name in ("killed", "crashed", "shut down")))

    def test_they_come_back_also_when_the_folder_that_was_asked_for_is_open(self):
        kept, other = self.window(self.folder), self.window(self.folders["killed"])
        end(other.process)
        self.is_gone(other.process)
        self.person(self.folder)
        editors = self.are_open(self.folder, self.folders["killed"])
        self.assertEqual(editors[self.folder].status()["process"], kept.process)

    def test_windows_that_start_together_open_each_folder_once(self):
        for editor in [self.window(self.folders[name]) for name in ("killed", "shut down")]:
            end(editor.process)
            self.is_gone(editor.process)
        for folder in (self.folder, self.folder, self.folders["killed"], None):
            self.person(folder)
        self.are_open(self.folder, self.folders["killed"], self.folders["shut down"])

    def test_a_number_that_another_program_has_now_is_not_a_window(self):
        other = self.window(self.folder)
        windows = self.store / "windows"
        (windows / str(os.getpid())).write_text(self.folders["killed"].as_posix(), encoding="utf-8")
        shutil.copy(windows / str(other.process), windows / "1")  # a system process, and a folder that is open
        second = self.window(self.folders["shut down"])
        entry = windows / str(second.process)
        entry.write_text(self.folders["crashed"].as_posix(), encoding="utf-8")
        os.utime(entry, (time.time() - 3600,) * 2)  # from before this editor began
        self.person(self.folder)
        self.are_open(self.folder, self.folders["killed"], self.folders["crashed"])

    def test_a_folder_that_is_gone_is_forgotten(self):
        editor = self.window(self.folders["killed"])
        end(editor.process)
        self.is_gone(editor.process)
        remove(self.folders["killed"])  # an antivirus or git can hold it a moment longer
        self.person(self.folder)
        self.are_open(self.folder)

    def test_a_window_without_a_folder_comes_back(self):
        editor = connect(self.begin(None, "--empty").pid, self)
        end(editor.process)
        self.is_gone(editor.process)
        self.person(self.folder)
        self.are_open(self.folder, None)

    def test_the_icon_opens_another_window_when_the_last_folder_is_open(self):
        kept = self.window(self.folder)
        time.sleep(6)  # two clicks, one after the other, are for one window
        self.person()
        editors = self.are_open(self.folder, None)
        self.assertEqual(editors[self.folder].process, kept.process)
        time.sleep(6)
        self.person()
        again = self.are_open(self.folder, None, "--empty=2")
        self.assertEqual((again[self.folder].process, again[None].process), (kept.process, editors[None].process))
        self.person()  # a double click
        self.assertEqual(self.are_open(self.folder, None, "--empty=2")["--empty=2"].process, again["--empty=2"].process)

    def test_the_icon_opens_another_window_when_only_another_folder_is_open(self):
        kept = self.window(self.folder)
        last = self.window(self.folders["closed"])
        send(last.process, CLOSE)
        self.is_gone(last.process)
        time.sleep(6)
        self.person()
        self.assertEqual(self.are_open(self.folder, None)[self.folder].process, kept.process)

    def names(self, editor):
        return [Path(each["path"]).name for each in editor.documents()]

    def test_two_windows_without_a_folder_keep_their_own_work(self):
        files = [str(self.write(name, name)).replace("\\", "/") for name in ("one.txt", "two.txt")]
        windows = []
        for file in files:
            windows.append(connect(self.begin(None, "--empty").pid, self))
            windows[-1].open(path=file)
        self.assertEqual(sorted(self.entries().values()), ["", "--empty=2"])
        self.assertTrue(all(self.kept_file(name, text) for name, text in (("no-folder", "one.txt"), ("no-folder-2", "two.txt"))))
        for editor in windows:
            end(editor.process)
            self.is_gone(editor.process)
        self.person(self.folder)
        editors = self.are_open(self.folder, None, "--empty=2")
        self.assertEqual([self.names(editors[key]) for key in (None, "--empty=2")], [[Path(file).name] for file in files])

    def kept_file(self, name, text):
        """Waits until the session of that name speaks of a text."""
        file = self.store / "sessions" / f"{name}.json"
        return wait_until(lambda: file.exists() and text in file.read_text(encoding="utf-8"), 10)

    def test_new_window_keeps_only_what_is_not_saved(self):
        clean, changed = (str(self.write(name, "one\n")).replace("\\", "/") for name in ("clean.txt", "changed.txt"))
        file = self.store / "sessions/no-folder.json"
        place = [120, 90, 1520, 910]
        file.write_text(json.dumps({"window": {"place": place, "maximized": False}, "panels": {"side": False}, "openFolders": [], "active": 0,
                                    "tabs": [{"name": clean}, {"name": changed, "unsaved": "not saved", "version": ""}], "terminals": {"list": [{"shell": "cmd"}]}}), encoding="utf-8")
        editor = connect(self.begin(None, "--new-window").pid, self)
        self.assertEqual((self.names(editor), editor.read(changed)), (["changed.txt"], "not saved\n"))
        self.assertEqual(editor.window()["place"], place)
        kept = json.loads(file.read_text(encoding="utf-8"))
        self.assertEqual([each["name"] for each in kept["tabs"]], [changed])
        self.assertEqual(kept.get("terminals", {}).get("list", []), [])
        second = connect(self.begin(None, "--new-window").pid, self)
        self.assertEqual((self.names(second), sorted(self.entries().values())), ([], ["", "--empty=2"]))

    def test_new_window_after_one_that_was_cut_off_is_that_one(self):
        file = str(self.write("one.txt", "one")).replace("\\", "/")
        editor = connect(self.begin(None, "--empty").pid, self)
        editor.open(path=file)
        self.kept_file("no-folder", "one.txt")
        end(editor.process)
        self.is_gone(editor.process)
        self.begin(None, "--new-window", "--apart")
        self.assertEqual(self.names(self.are_open(None)[None]), ["one.txt"])

    def shut(self, editor):
        """As the person closes it."""
        send(editor.process, CLOSE)
        self.is_gone(editor.process)

    def first_recent(self):
        return json.loads((self.store / "recent.json").read_text(encoding="utf-8"))[0]

    def test_the_icon_opens_what_the_last_window_had(self):
        empty = connect(self.begin().pid, self)  # nothing was opened before
        self.assertEqual(empty.status()["folder"], "")
        file = str(self.write("one.txt", "one")).replace("\\", "/")
        empty.open(path=file)
        folder = self.window(self.folder)
        self.shut(folder)
        self.shut(empty)
        self.assertEqual(self.first_recent(), "--empty")
        self.person()
        empty = self.are_open(None)[None]
        self.assertEqual(self.names(empty), ["one.txt"])
        folder = self.window(self.folder)
        self.shut(empty)
        self.shut(folder)
        self.person()
        self.are_open(self.folder)

    def test_the_icon_opens_the_second_window_without_a_folder_when_it_closed_last(self):
        windows = [connect(self.begin(None, "--new-window").pid, self) for _ in range(2)]
        for editor in windows:
            self.shut(editor)
        self.assertEqual(self.first_recent(), "--empty=2")
        self.person()
        self.are_open("--empty=2")

    def test_new_window_stays_beside_the_one_that_opened_it(self):
        editor = self.window(self.folder)
        editor.command("file.new-window")
        editors = self.are_open(self.folder, None)
        self.assertEqual(editors[self.folder].process, editor.process)
        editors[None].command("file.new-window")
        self.are_open(self.folder, None, "--empty=2")["--empty=2"].command("file.new-window")  # its own number does not go on
        self.are_open(self.folder, None, "--empty=2", "--empty=3")

    def test_close_folder_goes_to_a_window_without_one(self):
        editor = self.window(self.folder)
        self.leave_unsaved(editor)
        editor.command("file.close-folder")
        wait_until(lambda: "asksThePerson" in editor.status(), 10)
        time.sleep(1)
        self.assertEqual(list(self.entries()), [editor.process])
        editor.save()
        self.shut(editor)
        editor = self.window(self.folder)
        with contextlib.suppress(nexteditor.EditorGone):  # it can be gone before it answers
            editor.command("file.close-folder")
        self.is_gone(editor.process)
        self.assertEqual(self.names(self.are_open(None)[None]), [])
        self.assertEqual(self.first_recent(), "--empty")  # the window that closed did not write after the new one

    def test_shutdown_that_was_cancelled_changes_nothing(self):
        editor = self.window(self.folder)
        self.assertEqual(send(editor.process, QUERY_END), 1)
        send(editor.process, END, 0)
        self.assertEqual(editor.status()["process"], editor.process)
        send(editor.process, CLOSE)
        self.is_gone(editor.process)
        self.assertEqual(self.entries(), {})

    def question(self):
        """The window that asks if an editor of this test opens again after a crash, and its process. Never one of the person."""
        user = ctypes.WinDLL("user32")
        user.FindWindowExW.restype = ctypes.c_void_p
        user.FindWindowExW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p]
        user.GetWindowThreadProcessId.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        window, owner = None, ctypes.c_ulong()
        while window := user.FindWindowExW(None, window, "#32770", "NextEditor"):
            user.GetWindowThreadProcessId(window, ctypes.byref(owner))
            if program_of(owner.value).lower().startswith(str(self.place).lower()):
                return window, owner.value
        return None

    def crash_in_sight(self, folder):
        """The question comes only for a window that a person can see, so this one is on the screen for a moment."""
        line = [str(self.current / "nexteditor.exe"), str(folder), "--github", "off", "--set", "rulebook.install=Never", "--claude", "off", "--accounts", str(self.place / "home"),
                "--settings", str(self.store), "--step", "wait 20", "--step", "break memory"]
        # One that forgets its --settings would open what the person has open.
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env={**os.environ, "APPDATA": str(self.place / "not used")})
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        window, reporter = wait_until(self.question, 40, "the question did not come")
        self.addCleanup(end, reporter)
        self.assertEqual(list(self.entries().values()), [folder.resolve().as_posix()])
        return window, reporter

    def press(self, window, button):
        user = ctypes.WinDLL("user32")
        user.PostMessageW.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_size_t, ctypes.c_ssize_t]
        user.PostMessageW(window, 0x111, button, 0)

    def test_after_a_crash_the_person_says_yes(self):
        window, _ = self.crash_in_sight(self.folders["crashed"])
        crashed = set(self.entries())
        self.press(window, 6)  # the button Yes
        wait_until(lambda: self.entries() and not crashed & set(self.entries()), 40, "it did not open again with its settings")
        again = self.are_open(self.folders["crashed"])[self.folders["crashed"]]
        self.assertEqual(again.window()["document"], "b.txt")
        self.assertFalse((self.place / "not used").exists())

    def test_after_a_crash_the_person_says_no(self):
        window, _ = self.crash_in_sight(self.folders["crashed"])
        self.press(window, 7)  # the button No
        wait_until(lambda: not self.entries(), 20, "it was not forgotten")
        self.person(self.folder)
        self.are_open(self.folder)
        again = self.window(self.folders["crashed"])
        self.assertEqual(again.window()["document"], "b.txt")

    def test_after_a_crash_nobody_answers(self):
        _, reporter = self.crash_in_sight(self.folders["crashed"])
        end(reporter)
        wait_until(lambda: not self.question(), 10)
        self.person(self.folder)
        self.are_open(self.folder, self.folders["crashed"])

    def test_a_window_that_windows_still_takes_down_comes_back(self):
        """On a full computer this takes seconds. Here a debugger holds the process in its last moment."""
        editor = self.window(self.folders["crashed"])
        with held_at_its_end(editor.process):
            self.person(self.folder)
            self.are_open(self.folder, self.folders["crashed"])

    def test_a_window_that_was_closed_stays_closed_while_windows_takes_it_down(self):
        editor = self.window(self.folders["closed"])
        with held_at_its_end(editor.process, lambda process: threading.Thread(target=send, args=(process, CLOSE), daemon=True).start()):
            self.person(self.folder)
            self.are_open(self.folder)

    def test_entry_that_a_program_reads_goes_away_after_it(self):
        """Windows does not delete a file that somebody reads, such as another window, a check or an antivirus."""
        killed = self.window(self.folder)
        end(killed.process)
        self.is_gone(killed.process)
        with (self.store / "windows" / str(killed.process)).open("rb"):
            self.person(self.folder)
            wait_until(lambda: len(self.entries()) == 2, 40, "the next window did not open")
            time.sleep(0.3)
        self.are_open(self.folder)

    def test_window_that_closes_while_a_program_reads_its_entry_stays_closed(self):
        closed = self.window(self.folders["closed"])
        with (self.store / "windows" / str(closed.process)).open("rb"):
            send(closed.process, CLOSE)
            time.sleep(1)  # the window is gone at once, and its process waits for the file
        self.is_gone(closed.process)
        self.person(self.folder)
        self.are_open(self.folder)

    def test_text_that_was_not_saved_comes_back_after_a_shutdown(self):
        editor = self.window(self.folder)
        self.leave_unsaved(editor)
        self.assertEqual(send(editor.process, QUERY_END), 1)
        send(editor.process, END, 1)  # at once, before the second in which the session is written
        self.is_gone(editor.process)
        self.person()
        self.assertEqual(self.are_open(self.folder)[self.folder].read("notes.txt"), "one\nnot saved\n\n")

    def test_new_build_opens_nothing_twice(self):
        self.newer_build()
        cut = self.window(self.folders["killed"])
        end(cut.process)
        self.is_gone(cut.process)
        editors = [self.window(self.folder), self.window(self.folders["shut down"])]
        wait_until(lambda: "newBuild" in editors[0].status(), 10)
        editors[0].command("app.restart")
        self.opened_again(editors)
        self.person(self.folder)
        self.are_open(self.folder, self.folders["shut down"], self.folders["killed"])

    def test_build_that_a_person_starts_opens_the_installed_editor(self):
        self.newer_build()

        def start(*extra):
            line = [str(self.build / "nexteditor.exe"), str(self.folder), *UNSIZED, "--settings", str(self.store), *extra]
            process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            self.addCleanup(process.wait)
            self.addCleanup(process.kill)
            return process

        def opened():
            [process] = self.are_open(self.folder).values()
            return Path(program_of(process.process)).parent, process.process

        first = start("--apart")
        folder, process = opened()
        self.assertEqual((folder, first.wait(20)), (self.current, 0))
        end(process)
        self.is_gone(process)
        start()  # the hidden editor of an agent, which works for a check of that build
        folder, process = opened()
        self.assertEqual(folder, self.build)
        end(process)
        self.is_gone(process)
        shutil.rmtree(self.current)
        start("--apart")
        self.assertEqual(opened()[0], self.build)


class StartMenuTest(InstalledTest):
    """The search of Windows finds the editor by its shortcut. The one of the person is only looked at."""
    OF_PERSON = Path(os.environ.get("APPDATA", "")) / "Microsoft/Windows/Start Menu/Programs/NextEditor.lnk"
    READ = """$file = Get-Item $env:SHORTCUT; $link = (New-Object -ComObject WScript.Shell).CreateShortcut($file.FullName)
        $id = (New-Object -ComObject Shell.Application).Namespace($file.DirectoryName).ParseName($file.Name).ExtendedProperty('System.AppUserModel.ID')
        ConvertTo-Json @($link.TargetPath, $link.WorkingDirectory, $link.IconLocation, "$id", $link.Arguments)"""
    WRITE = """$link = (New-Object -ComObject WScript.Shell).CreateShortcut($env:SHORTCUT)
        $link.TargetPath = "$env:SystemRoot\\notepad.exe"; $link.WorkingDirectory = $env:SystemRoot; $link.Arguments = '--empty'; $link.Save()"""

    def setUp(self):
        super().setUp()
        self.menu = self.place / "menu"
        self.shortcut = self.menu / "NextEditor.lnk"

    def shell(self, script):
        done = subprocess.run(["powershell", "-NoProfile", "-Command", script], env={**os.environ, "SHORTCUT": str(self.shortcut)}, capture_output=True, encoding="utf-8", errors="replace", check=False)
        self.assertEqual((done.returncode, done.stderr), (0, ""))
        return done.stdout

    def right(self, arguments=""):
        program = str(self.current / "nexteditor.exe")
        return [program, str(self.place), f"{program},0", "NextEditor", arguments]

    def open_and_close(self, *extra, program=None):
        """The editor waits for its shortcut before it ends."""
        line = [str(program or self.current / "nexteditor.exe"), str(self.folder), *HIDDEN, "--settings", str(self.store), *extra]
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        connect(process.pid, self)
        send(process.pid, CLOSE)
        self.assertEqual(process.wait(20), 0)

    def test_shortcut_is_written_once(self):
        self.open_and_close("--start-menu", str(self.menu))
        self.assertEqual(json.loads(self.shell(self.READ)), self.right())
        os.utime(self.shortcut, (1e9, 1e9))
        self.open_and_close("--start-menu", str(self.menu))
        self.assertEqual(self.shortcut.stat().st_mtime, 1e9)

    def test_shortcut_to_another_place_is_corrected(self):
        self.menu.mkdir()
        self.shell(self.WRITE)
        self.open_and_close("--start-menu", str(self.menu))
        self.assertEqual(json.loads(self.shell(self.READ)), self.right("--empty"))  # what the person added stays

    def test_only_the_installed_editor_of_the_person_writes_it(self):
        def look():
            return self.OF_PERSON.stat().st_mtime_ns if self.OF_PERSON.exists() else None
        before = look()
        self.newer_build()
        self.open_and_close("--start-menu", str(self.menu), program=self.build / "nexteditor.exe")
        self.assertFalse(self.menu.exists())
        self.open_and_close()  # installed, but in a check
        self.assertEqual(look(), before)


if __name__ == "__main__":
    unittest.main()
