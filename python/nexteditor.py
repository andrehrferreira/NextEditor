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
import errno
import json
import os
from pathlib import Path
import socket
import struct
import threading
import time

IS_WINDOWS = os.name == "nt"
if IS_WINDOWS:
    from ctypes import wintypes

PIPES = r"\\.\pipe"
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


def runtime_dir():
    """Folder holding the Unix domain sockets of NextEditor on POSIX, matching src/remote/channel_linux.cpp."""
    if xdg := os.environ.get("XDG_RUNTIME_DIR"):
        return Path(xdg) / "nexteditor"
    return Path("/tmp") / f"nexteditor-{os.getuid()}"


def pipe_path(name):
    """Windows named pipe path or POSIX Unix domain socket path for a channel name."""
    if IS_WINDOWS:
        return f"{PIPES}\\{name}"
    clean = name.replace("/", "_").replace("\\", "_")
    return runtime_dir() / f"{clean}.sock"


def open_pipe(name, tries=100, delay=0.02):
    """Opens a bidirectional binary stream to a named pipe (Windows) or Unix domain socket (POSIX)."""
    target = pipe_path(name)
    for _ in range(tries):
        if IS_WINDOWS:
            try:
                return open(target, "r+b", buffering=0)
            except OSError as problem:
                if getattr(problem, "winerror", None) != BUSY and problem.errno != errno.EINVAL:
                    raise EditorGone(f"No channel at {name}") from None
                time.sleep(delay)
        else:
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                sock.connect(str(target))
                return sock.makefile("rwb", buffering=0)
            except OSError as problem:
                sock.close()
                if problem.errno not in (errno.EAGAIN, errno.EWOULDBLOCK, errno.EINTR):
                    raise EditorGone(f"No channel at {name}") from None
                time.sleep(delay)
    raise EditorGone(f"The channel {name} does not take connections")


def peer_pid(stream):
    """PID of the process on the other end of a pipe or Unix domain socket, or 0 if unknown."""
    if IS_WINDOWS:
        import msvcrt
        kernel = ctypes.WinDLL("kernel32")
        handle = wintypes.HANDLE(msvcrt.get_osfhandle(stream.fileno()))
        process = wintypes.ULONG()
        if kernel.GetNamedPipeServerProcessId(handle, ctypes.byref(process)):
            return process.value
        return 0
    try:
        raw = stream.raw._sock.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i"))
        pid, _, _ = struct.unpack("3i", raw)
        return pid if pid > 0 else 0
    except (AttributeError, OSError):
        return 0


def pipe_names():
    """The pipes of all programs (or NextEditor Unix domain socket names on POSIX). On Windows, os.listdir gets a long list
    in parts, and Windows continues after as many names as it gave: when a pipe of any program goes away between two parts,
    one that is still there is left out. So the place here holds all of them at once."""
    if not IS_WINDOWS:
        folder = runtime_dir()
        if not folder.is_dir():
            return []
        try:
            return sorted(entry.name[:-5] for entry in os.scandir(folder) if entry.name.endswith(".sock"))
        except OSError:
            return []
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
    return sorted(int(name[len(PREFIX):]) for name in pipe_names() if name.startswith(PREFIX) and name[len(PREFIX):].isdigit())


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
        try:
            return open_pipe(f"{PREFIX}{self.process}")
        except EditorGone:
            raise EditorGone(f"No editor runs in process {self.process}") from None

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
