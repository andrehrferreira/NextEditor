"""The Docker of test_ports.py, with one container and nextbox in it, as src/nextbox/wire.zig says. No Docker and no Linux is used.

What it has is in the folder of the variable FAKE_BOX_FOLDER. inside.json gives each port that "listens in the container" its true number on
127.0.0.1 of this PC. Each call is a line of calls.jsonl. Files there that change what it does: copied (nextbox is in the container), gone
(the container stopped), die (nextbox dies at once, once), no-start (it cannot run), no-answer, garbage (its bytes come after the hello), instead
(its bytes come in the place of the hello), runs (the ends of runs wait as long as it is there), left (something of a run is left).
"""
import json
import os
import pathlib
import socket
import struct
import sys
import threading
import time

FOLDER = pathlib.Path(os.environ["FAKE_BOX_FOLDER"])
WINDOW, LIMIT, HEAD = 256 * 1024, 32 * 1024, 9


def has(name):
    return (FOLDER / name).exists()


def fail(text, code=1):
    print(text, file=sys.stderr, flush=True)
    os._exit(code)


def inside():
    while True:
        try:
            return {int(port): at for port, at in json.loads((FOLDER / "inside.json").read_text("utf-8")).items()}
        except (OSError, ValueError):  # the test writes it just now
            time.sleep(0.01)


class Connection:
    def __init__(self, box, number, port):
        self.box, self.number = box, number
        self.room = threading.Condition()
        self.credit, self.waiting, self.taken, self.hasEnd, self.isGone = WINDOW, [], 0, False, False
        self.size = 0  # of what waits
        threading.Thread(target=self.live, args=(port,), daemon=True).start()

    def live(self, port):
        try:
            self.socket = socket.create_connection(("127.0.0.1", inside()[port]), 5)
            self.socket.settimeout(None)
        except (OSError, KeyError):
            return self.leave(b"nothing listens there")
        writer = threading.Thread(target=self.write, daemon=True)
        writer.start()
        try:
            while True:
                with self.room:
                    self.room.wait_for(lambda: self.credit or self.isGone)
                    most = min(self.credit, LIMIT)
                if self.isGone:
                    return
                part = self.socket.recv(most)
                if not part:
                    break
                self.credit_by(-len(part))
                self.box.send(b"D", self.number, part)
            self.box.send(b"E", self.number)
            writer.join()
            self.box.connections.pop(self.number, None)
        except OSError:
            self.leave(b"the server closed it")

    def write(self):
        try:
            while True:
                with self.room:
                    self.room.wait_for(lambda: self.waiting or self.hasEnd or self.isGone)
                    if self.isGone:
                        return
                    if not self.waiting:
                        return self.socket.shutdown(socket.SHUT_WR)
                    part = self.waiting.pop(0)
                self.socket.sendall(part)
                with self.room:
                    self.size -= len(part)
                    self.taken += len(part)
                    taken = self.taken if self.taken >= WINDOW // 4 else 0
                    self.taken -= taken
                if taken:
                    self.box.send(b"W", self.number, struct.pack("<I", taken))
        except OSError:
            self.leave(b"the server closed it")

    def credit_by(self, count):
        with self.room:
            self.credit += count
            self.room.notify_all()

    def take(self, part):
        with self.room:
            self.size += len(part)
            if self.hasEnd or self.size + self.taken > WINDOW:
                fail("nextbox: more data than was asked for", 2)
            self.waiting.append(part)
            self.room.notify_all()

    def end(self, isGone=False):
        with self.room:
            self.hasEnd, self.isGone = True, self.isGone or isGone
            self.room.notify_all()
        if isGone and hasattr(self, "socket"):
            try:
                self.socket.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.socket.close()

    def leave(self, why):
        if not self.isGone and self.box.connections.pop(self.number, None):
            self.box.send(b"C", self.number, why)
        self.end(True)


class Box:
    def __init__(self):
        self.turn, self.connections, self.used = threading.Lock(), {}, set()

    def send(self, kind, number, text=b""):
        with self.turn:
            sys.stdout.buffer.write(struct.pack("<cII", kind, number, len(text)) + text)
            sys.stdout.buffer.flush()

    def look(self):
        before = None
        while True:
            if has("gone"):
                fail("", 137)
            if has("die"):
                try:
                    (FOLDER / "die").unlink()
                except PermissionError:  # the test writes it still
                    time.sleep(0.02)
                    continue
                fail("nextbox: a fault", 3)
            if (now := sorted(inside())) != before:
                before = now
                self.send(b"L", 0, struct.pack(f"<{len(now)}H", *now))
            time.sleep(0.02)

    def run(self, number):
        while has("runs"):
            time.sleep(0.02)
        self.send(b"R", number, bytes([has("left"), 0]))

    def live(self):
        if has("no-answer"):
            time.sleep(600)
        if has("instead"):
            sys.stdout.buffer.write((FOLDER / "instead").read_bytes())
            sys.stdout.buffer.flush()
            time.sleep(600)
        self.send(b"H", 0, struct.pack("<I", 1))
        if has("garbage"):
            sys.stdout.buffer.write((FOLDER / "garbage").read_bytes())
            sys.stdout.buffer.flush()
        threading.Thread(target=self.look, daemon=True).start()
        read = sys.stdin.buffer.read
        while len(head := read(HEAD)) == HEAD:
            kind, number, size = struct.unpack("<cII", head)
            text = read(size)
            one = self.connections.get(number)
            if size > LIMIT or kind not in (b"O", b"D", b"W", b"E", b"C", b"R"):
                fail("nextbox: a frame has no such kind", 2)
            if kind == b"O":
                if number in self.used or size != 2:
                    fail("nextbox: a connection is not opened so", 2)
                self.used.add(number)
                self.connections[number] = Connection(self, number, struct.unpack("<H", text)[0])
            elif kind == b"R":
                record({"run": text.decode()})
                threading.Thread(target=self.run, args=(number,), daemon=True).start()
            elif one and kind == b"D":
                one.take(text)
            elif one and kind == b"W":
                one.credit_by(struct.unpack("<I", text)[0])
            elif one and kind == b"E":
                one.end()
            elif one:
                self.connections.pop(number, None)
                one.end(True)
        os._exit(0)


def record(event):
    with open(FOLDER / "calls.jsonl", "a", encoding="utf-8") as calls:
        calls.write(json.dumps(event) + "\n")


def main():
    words = sys.argv[1:]
    record(words)
    if words[0] == "--context":
        words = words[2:]
    if words[0] == "version":
        print("amd64")
    elif words[0] == "cp":
        (FOLDER / "copied").write_text(words[-1], "utf-8")
    elif words[0] == "exec" and has("gone"):
        fail("Error response from daemon: container is not running")
    elif words[0] == "exec" and "-c" in words:
        fail("", 1) if has("left") else None
    elif words[0] == "exec" and (has("no-start") or not has("copied") or not (FOLDER / "copied").read_text("utf-8").endswith(words[-1])):
        print(f'OCI runtime exec failed: exec: "{words[-1]}": no such file or directory')  # as the true one, not among the errors
        sys.exit(127)
    elif words[0] == "exec":
        Box().live()


main()
