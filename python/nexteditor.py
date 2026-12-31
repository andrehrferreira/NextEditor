"""Controls an open NextEditor from Python.

    import nexteditor

    ed = nexteditor.connect()
    for path in ed.files(search=".py")["files"]:
        if "print(" in ed.read(path):
            ed.replace(path, "print(", "log(", all=True)
    ed.save()

Scripts that the editor runs talk to that editor, and those of a Claude Code that goes on without its window to the window that has
its conversation now. Others talk to the one that is open, or to the one that has the folder
that they name. What changes a text can be undone in the editor. Nothing here needs more than Python itself.
"""
import base64
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import socket
import stat
import threading
import time

PIPES = r"\\.\pipe"  # of Windows. Linux has sockets in a folder of the person
PREFIX = "NextEditor-"
BUSY = 231  # code of Windows for a pipe whose next place is not ready yet
PLACE_FOR_PIPES = 1 << 21  # bytes for the names of all pipes: a full computer has a thousand of them, with 150 bytes each
ALL_LINES = 1 << 30
ANSWERS_IN = 5  # seconds for an editor to say what it has open


class EditorError(Exception):
    """What the editor said about something that it did not do."""


class EditorGone(EditorError):
    """The editor closed, or broke, before it answered. was_asked: it had the whole question, so it may have done it."""

    was_asked = False


def socket_folder():
    """Folder of the sockets of Linux, by the rule of the editor. None when it is not there, or is not only of this person: in /tmp
    anybody can make a folder with that name first."""
    runtime = os.environ.get("XDG_RUNTIME_DIR", "")
    folder = Path(runtime, "nexteditor") if os.path.isabs(runtime) else Path(f"/tmp/nexteditor-{os.getuid()}")
    try:
        found = folder.lstat()
    except OSError:
        return None
    is_own = stat.S_ISDIR(found.st_mode) and found.st_uid == os.getuid() and stat.S_IMODE(found.st_mode) == 0o700
    return folder if is_own else None


def channels():
    """Names of what takes requests: the pipes of Windows, or the sockets of Linux."""
    if os.name == "nt":
        return pipe_names()
    folder = socket_folder()
    return os.listdir(folder) if folder else []


def open_channel(name):
    """The channel with this name, as a file that is read and written. Raises OSError."""
    if os.name == "nt":
        return open(f"{PIPES}\\{name}", "r+b", buffering=0)
    folder = socket_folder()
    if not folder:
        raise FileNotFoundError(name)
    with socket.socket(socket.AF_UNIX) as connection:
        connection.connect(str(folder / name))
        return connection.makefile("rwb", buffering=0)  # which keeps the socket open until it is closed


def is_running(process):
    """Always true on Windows, which takes a pipe away with its process. The file of a socket stays after an editor that was killed."""
    if os.name == "nt":
        return True
    try:
        os.kill(process, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        pass  # it runs, and is of another person
    return True


def pipe_names():
    """The pipes of all programs. os.listdir gets a long list in parts, and Windows continues after as many names as it gave: when a pipe
    of any program goes away between two parts, one that is still there is left out. So the place here holds all of them at once."""
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateFileW.restype = wintypes.HANDLE
    kernel.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel.GetFileInformationByHandleEx.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    folder = kernel.CreateFileW(PIPES + "\\", 0x80000000, 3, None, 3, 0x02000000, None)  # reads a folder that is there and shares it
    if folder == wintypes.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    names, found = [], ctypes.create_string_buffer(PLACE_FOR_PIPES)
    try:
        while kernel.GetFileInformationByHandleEx(folder, 14, found, PLACE_FOR_PIPES):  # FILE_FULL_DIR_INFO of each
            at, step = ctypes.addressof(found), 1
            while step:
                step, size = (wintypes.DWORD.from_address(at + place).value for place in (0, 60))
                names.append(ctypes.wstring_at(at + 68, size // 2))
                at += step
    finally:
        kernel.CloseHandle(folder)
    return names


def processes():
    """Processes of the editors that are open."""
    found = sorted(int(name[len(PREFIX):]) for name in channels() if name.startswith(PREFIX) and name[len(PREFIX):].isdigit())
    return [process for process in found if is_running(process)]


def is_same(one, other):
    """If two paths are the same folder. An editor without a folder has none."""
    return bool(one and other) and Path(one).resolve() == Path(other).resolve()


def ask_all(client):
    """The editors that are open, each with its state. One that hangs or closes is left out, so that it does not stop the others."""
    answers = {}

    def ask(process):
        try:
            editor = Editor(process, client)
            answers[process] = editor, editor.status()
        except EditorError:
            pass  # it is closing, or does not let others in

    asking = [threading.Thread(target=ask, args=(process,), daemon=True) for process in processes()]
    for each in asking:
        each.start()
    give_up = time.monotonic() + ANSWERS_IN
    for each in asking:
        each.join(max(0, give_up - time.monotonic()))
    return [answers[process] for process in sorted(answers.copy())]


def window_of(session, client):
    """The editor that has this conversation now. The one that started this program may be gone, and its number can be of another."""
    editor = None
    try:
        editor = Editor(int(os.environ["NEXTEDITOR"]), client)
        editor.status()
        if session in editor.keeps:
            return editor
    except (KeyError, ValueError, EditorError):
        pass
    if editor:
        editor.disconnect()
    found = None
    for editor, _ in ask_all(client):
        if found is None and session in editor.keeps:
            found = editor
        else:
            editor.disconnect()
    if found is None:
        raise EditorError("No window of the editor has this conversation now")
    return found


def connect(folder=None, process=None, client="Python"):
    """The editor to talk to: the one of this process, the one that has this folder open, or the only one that is open."""
    session = os.environ.get("NEXTEDITOR_SESSION")
    if session and not folder and not process:
        return window_of(session, client)
    process = process or (None if folder else os.environ.get("NEXTEDITOR"))
    if process:
        return Editor(int(process), client)
    found = []
    for editor, state in ask_all(client):
        if is_same(state["folder"], folder) if folder else not state.get("hidden"):
            found.append((state["folder"] or "one without a folder", editor))
        else:
            editor.disconnect()
    if len(found) == 1:
        return found[0][1]
    for _, editor in found:
        editor.disconnect()
    if found:
        raise EditorError("More than one editor is open: " + ", ".join(name for name, _ in found) + ". Name the folder")
    raise EditorError(f"No editor has {folder} open" if folder else "No editor is open")


class Editor:
    """An open editor. Every operation of 'nexteditor --operations' works as a method, also the ones not written here:
    ed.open(path="src/main.cpp", line=10)."""

    def __init__(self, process, client="Python"):
        self.process = process
        self._client = client
        self.conversation = ""  # id of the one whose own server this is, which starts agents
        self.keeps = []  # after status: the conversations whose programs go on without this window
        self._pipe = self._open()

    def _open(self):
        for _ in range(100):
            try:
                return open_channel(f"{PREFIX}{self.process}")
            except OSError as problem:
                if getattr(problem, "winerror", None) != BUSY and problem.errno != 22:  # 22 is how Python shows a busy pipe
                    raise EditorGone(f"No editor runs in process {self.process}") from None
                time.sleep(0.02)
        raise EditorGone(f"The editor in process {self.process} does not take connections")

    def disconnect(self):
        self._pipe.close()

    def call(self, operation, **parameters):
        """Asks for an operation by its name, and returns what it answers."""
        parameters = {name: value for name, value in parameters.items() if value is not None}
        was_asked = False
        asked = {"method": operation, "client": self._client, "parameters": parameters}
        if self.conversation:
            asked["conversation"] = self.conversation
        line = json.dumps(asked, ensure_ascii=False).encode() + b"\n"
        try:
            while line:
                line = line[self._pipe.write(line):]
            answer, was_asked = bytearray(), True
            while not answer.endswith(b"\n"):
                block = self._pipe.read(1 << 16)
                if not block:
                    raise OSError("the other end closed")
                answer += block
        except (OSError, ValueError):
            gone = EditorGone(f"The editor closed while it did {operation}")
            gone.was_asked = was_asked
            raise gone from None
        answer = json.loads(answer)
        if "error" in answer:
            raise EditorError(answer["error"])
        result = answer["result"]
        if isinstance(result, dict):
            self.keeps = result.pop("keeps", [])  # for connect, and not for who asked
        return result

    def __getattr__(self, name):
        if name.startswith("_"):
            raise AttributeError(name)
        return lambda **parameters: self.call(name, **parameters)

    # ─── Shorter ways ────────────────────────────────────────────────────────

    def command(self, id):
        return self.call("command", id=id)

    def undo(self):
        return self.command("edit.undo")

    def read(self, path):
        """All the text of a file as it is in the editor, also with what was not saved."""
        return self.call("code", path=path, to=ALL_LINES)["text"]

    def replace(self, path, old, new, all=False, save=False):
        """Puts a text in the place of another, as one step of undo: ed.replace("src/main.cpp", "Colour", "Color", all=True)."""
        return self.call("change_code", path=path, changes=[{"old": old, "new": new, "all": all}], save=save)

    def screenshot(self, file, **options):
        """Saves a picture of the window. Returns its path."""
        file = Path(file)
        file.write_bytes(base64.b64decode(self.call("screenshot", **options)["png"]))
        return file
