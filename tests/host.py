"""What the tests of the host share: they start one for a store of their own and talk to it through its pipe.

    class ServicesTest(HostTest):
        def test_what_a_part_does(self):
            host = self.host()                        # nexthost.exe, which ends with this process
            host.call("my_operation", name="value")   # as an agent
            bar = host.playing("bar")                 # as the bar; also "window", "voice" and "assistant"

Build first (zig build). NEXTEDITOR_PROGRAM names another build: nexthost.exe is beside it.
"""
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess

from editor import (
    HIDDEN,
    PROGRAM,
    FolderTest,
    connect,
    nexteditor,
    on_windows,
    wait_until,
)

HOST = PROGRAM.parent / "nexthost.exe"
ON = ("--set", "host.enabled=true")


def pipe_of(store):
    """The name of the pipe of the host of this folder of settings, as the editor makes it."""
    return "NextHost-" + hashlib.sha256(Path(store).resolve().as_posix().lower().encode()).hexdigest()[:16]


def is_open(store):
    return pipe_of(store) in os.listdir(nexteditor.PIPES)


class HostLine:
    """One end of the pipe. A call waits for its answer, so a long wait needs one of its own: `playing` gives it."""

    def __init__(self, store, role=None, process=None):
        self.store, self.role, self.process = store, role, process
        self.folder = None  # the project that it says it is in, as the MCP server does
        wait_until(lambda: is_open(store), 30, "the host never opened")
        self.pipe = wait_until(self._open, 10, "the host does not take connections")

    def _open(self):
        try:
            return open(f"{nexteditor.PIPES}\\{pipe_of(self.store)}", "r+b", buffering=0)
        except OSError:
            return None  # its next place is not ready yet

    def playing(self, role, process=None):
        """Another end, as this program of the editor. The host believes it only from the process that is its owner.
        `process` stands for a window that is not this process."""
        return HostLine(self.store, role, process)

    def call(self, method, /, **parameters):
        """What the host answers. Raises nexteditor.EditorError with the reason of a no."""
        message = {"method": method, "client": "Test", "parameters": parameters}
        if self.folder:
            message["from"] = {"folder": self.folder.as_posix()}
        if self.role:
            message["as"] = {"role": self.role, **({"process": self.process} if self.process else {})}
        line = json.dumps(message, ensure_ascii=False).encode() + b"\n"
        while line:
            line = line[self.pipe.write(line):]
        answer = bytearray()
        while not answer.endswith(b"\n"):
            block = self.pipe.read(1 << 16)
            if not block:
                raise nexteditor.EditorGone(f"The host ended while it did {method}")
            answer += block
        answer = json.loads(answer)
        if "error" in answer:
            raise nexteditor.EditorError(answer["error"])
        return answer["result"]

    def disconnect(self):
        self.pipe.close()


@on_windows
class HostTest(FolderTest):
    """A test with a store of its own, and so with a host of its own. Nothing of it meets the host of the person."""

    def start_host(self, *extra):
        """The process of a new host. It ends with the test, and with this process if the test does not come to its end."""
        line = [str(HOST), "--store", str(self.store), "--editor", str(PROGRAM), "--owner", str(os.getpid()), "--hidden", *ON, *extra]
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process

    def line(self, role=None, process=None):
        line = HostLine(self.store, role, process)
        self.addCleanup(line.disconnect)
        return line

    def host(self, *extra):
        """Starts a host and gives an end of its pipe."""
        self.start_host(*extra)
        return self.line()

    def window(self, folder=None, *extra, idle=60, program=PROGRAM):
        """An editor that nobody sees, which starts the host when there is none. That host ends with this process, and not with
        the window, as one of the person. Gives the process and the editor."""
        line = [str(program), str(folder or self.folder), *HIDDEN, "--settings", str(self.store), *ON, "--host", f"--owner {os.getpid()} --idle {idle}", *extra]
        process = subprocess.Popen(line, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end_host)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return process, connect(process.pid, self)

    def host_process(self):
        """The process of the host of this store, 0 when it ended as it should or never ran."""
        try:
            return json.loads((self.store / "host/running.json").read_text(encoding="utf-8"))["process"]
        except (OSError, ValueError):
            return 0

    def end_host(self):
        if (process := self.host_process()) and is_open(self.store):
            os.kill(process, signal.SIGTERM)
            wait_until(lambda: not is_open(self.store), 10, "the host did not end")

    def log(self):
        return self.kept("log.txt")

    def life(self):
        """What the windows wrote of the falls of the host and of its builds."""
        return self.kept("life.json")

    def kept(self, name):
        try:
            return (self.store / "host" / name).read_text(encoding="utf-8")
        except OSError:  # it is not there yet, or is being written
            return ""

    def refuses(self, reason, call, /, *arguments, **parameters):
        with self.assertRaises(nexteditor.EditorError) as raised:
            call(*arguments, **parameters)
        self.assertIn(reason, str(raised.exception))
