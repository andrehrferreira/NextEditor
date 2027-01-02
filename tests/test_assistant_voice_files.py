"""The download of the files of the voice, from a server on this computer. Nothing here goes to the internet."""
import contextlib
import hashlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
import random
import signal
import tarfile
import threading
import time
import unittest

from editor import nexteditor, wait_until
from test_assistant import window_of
from test_assistant_voice import VoiceBase

INSIDE = {"library": "sherpa-x64/lib/", "text": "parakeet-int8/"}
CUT = 1_500_000


def packed(folder, files, *extra):
    """An archive with these files in its folder. Each of `extra` is an entry as it is: a name with its content, or a TarInfo."""
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode="w:bz2") as archive:
        for name, content in [*((INSIDE[folder] + name, content) for name, content in files.items()), *(each for each in extra if isinstance(each, tuple))]:
            entry = tarfile.TarInfo(name)
            entry.size = len(content)
            archive.addfile(entry, io.BytesIO(content))
        for entry in extra:
            if isinstance(entry, tarfile.TarInfo):
                archive.addfile(entry)
    return out.getvalue()


def sum_of(content):
    return hashlib.sha256(content).hexdigest()


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Answer)
        self.content, self.asked = {}, []
        self.status, self.cuts, self.holds = {}, {}, {}
        self.knows_ranges = True

    def handle_error(self, request, client_address):
        pass  # the host left in the middle, as it should in these tests


class Answer(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_):
        pass

    def do_GET(self):
        server, name = self.server, self.path.strip("/")
        asked = self.headers.get("Range")
        server.asked.append((name, asked))
        content = server.content[name]
        status, start = server.status.get(name, 200), 0
        if status != 200:
            content = b"no"
        elif asked and server.knows_ranges:
            start = int(asked.removeprefix("bytes=").removesuffix("-"))
            status = 206 if start < len(content) else 416
        self.send_response(status)
        if status == 206:
            self.send_header("Content-Range", f"bytes {start}-{len(content) - 1}/{len(content)}")
        rest = content[start:] if status != 416 else b""
        self.send_header("Content-Length", str(len(rest)))
        self.end_headers()
        if cuts := server.cuts.get(name):
            self.wfile.write(rest[:cuts.pop(0)])
            self.close_connection = True
            return
        if name in server.holds:
            first, goes_on = server.holds[name]
            self.wfile.write(rest[:first])
            self.wfile.flush()
            goes_on.wait(60)
            rest = rest[first:]
        self.wfile.write(rest)


class FilesBase(VoiceBase):
    FILES = False

    def setUp(self):
        self.server = Server()
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        chance = random.Random(7)
        self.inside = {"library": {"onnxruntime.dll": chance.randbytes(400_000), "sherpa-onnx-c-api.dll": chance.randbytes(90_000)},
                       "silence": {"silero_vad.onnx": chance.randbytes(60_000)},
                       "text": {"encoder.int8.onnx": chance.randbytes(3_000_000), "tokens.txt": b"<unk> 0\n"}}
        self.server.content = {name: packed(name, files) if name in INSIDE else files["silero_vad.onnx"] for name, files in self.inside.items()}
        super().setUp()
        self.bar.call("show_bar")

    def prepare(self):
        """For a test that changes what the server has, or what the table says, before the host begins."""

    def table(self):
        """The same form as the table of the editor."""
        return [{"name": f"The {name}", "address": f"http://127.0.0.1:{self.server.server_port}/{name}", "size": len(content), "sha256": sum_of(content), "licence": "MIT", "licence-address": "https://example.com",
                 "unpack": {"kind": "tar.bz2" if name in INSIDE else "none", "folder": name, "inside": INSIDE.get(name, ""),
                            "take": [{"name": file, "size": len(each), "sha256": sum_of(each)} for file, each in self.inside[name].items()]}}
                for name, content in self.server.content.items()]

    def host(self, *extra):
        table = self.place / "table.json"
        if not table.exists():
            self.prepare()
            table.write_text(json.dumps(self.table()), encoding="utf-8")
        return super().host(*extra, "--voice-files", str(table))

    def get(self):
        self.bar.call("get_voice_files")

    def shown(self):
        return self.state()["voiceFiles"]

    def problem(self, words):
        """Waits until the download ended with it, and gives what the bar shows."""
        shown = wait_until(lambda: (now := self.state())["microphone"] == "missing" and now["voiceFiles"]["problem"] and now["voiceFiles"], 60, lambda: f"no problem: {self.state()}")
        self.assertIn(words, shown["problem"])
        self.assertFalse((self.files / "wanted").exists(), "the next host would go on by itself")
        return shown

    def there(self):
        """Each file under voice/ that the download made, by its path."""
        ours = {"in.jsonl", "out.jsonl"}
        return {each.relative_to(self.files).as_posix() for each in self.files.rglob("*") if each.is_file() and each.name not in ours}

    def whole(self):
        return {"files.json", *(f"{folder}/{name}" for folder, files in self.inside.items() for name in files)}

    def is_whole(self):
        self.is_now("listening", seconds=60)
        self.assertEqual(self.there(), self.whole())
        for folder, files in self.inside.items():
            for name, content in files.items():
                self.assertEqual(sum_of((self.files / folder / name).read_bytes()), sum_of(content), name)

    def asked_for(self, name):
        return [asked for each, asked in self.server.asked if each == name]

    def hold(self, name, first):
        """The server waits after the first bytes of it. Gives what lets it go on."""
        goes_on = threading.Event()
        self.addCleanup(goes_on.set)
        self.server.holds[name] = (first, goes_on)
        return goes_on

    def part(self, name):
        return next(self.files.glob(f"{name}-*.part"), None)

    def waits_at(self, name, size):
        wait_until(lambda: (part := self.part(name)) and part.stat().st_size >= size, 30, f"{name} did not come to {size}")


class VoiceFilesTest(FilesBase):
    def test_nothing_is_asked_before_the_person_presses_and_then_all_of_it_comes(self):
        shown = self.is_now("missing")["voiceFiles"]
        total = sum(map(len, self.server.content.values()))
        self.assertEqual((shown["size"], shown["done"], shown["percent"], shown["problem"]), (-(-total // 1_000_000), 0, 0, ""))
        self.assertEqual([each["name"] for each in shown["pieces"]], ["The library", "The silence", "The text"])
        self.made_up_window()
        for other in (self.agent, self.lines["Site"]):
            with self.assertRaises(nexteditor.EditorError):
                other.call("get_voice_files")
        time.sleep(2)
        self.assertEqual(self.server.asked, [])
        self.assertEqual(self.there(), set())
        goes_on = self.hold("text", CUT)
        self.get()
        seen = wait_until(lambda: (now := self.state())["microphone"] == "downloading" and now["voiceFiles"]["done"] >= 1 and now["voiceFiles"], 30, "no progress")
        self.assertTrue(0 < seen["percent"] < 100, seen)
        goes_on.set()
        self.is_whole()
        self.assertEqual(self.server.asked, [("library", None), ("silence", None), ("text", None)])
        self.assertNotIn("voiceFiles", self.state())

    def test_it_goes_on_after_a_break(self):
        self.server.cuts["text"] = [CUT, 700_000]
        self.get()
        self.is_whole()
        ranges = self.asked_for("text")
        self.assertEqual(len(ranges), 3)
        starts = [int(each.removeprefix("bytes=").removesuffix("-")) for each in ranges[1:]]
        self.assertTrue(0 < starts[0] <= CUT and starts[0] < starts[1] <= CUT + 700_000, starts)

    def test_a_server_that_knows_no_ranges_begins_again(self):
        self.server.cuts["text"], self.server.knows_ranges = [CUT], False
        self.get()
        self.is_whole()
        self.assertEqual(len(self.asked_for("text")), 2)

    def test_the_next_host_goes_on_by_itself(self):
        goes_on = self.hold("text", CUT)
        self.get()
        self.waits_at("text", CUT // 2)
        before = self.host_process()
        os.kill(before, signal.SIGTERM)
        with contextlib.suppress(OSError):
            os.kill(self.bar_process, signal.SIGTERM)  # it would start a host without the table of this test
        wait_until(lambda: not window_of(self.bar_process), 10, "the bar goes on")
        had = self.part("text").stat().st_size
        self.server.holds.clear()
        goes_on.set()
        self.agent = self.host("--claude", str(self.FAKE), "--forge", str(self.folder / "gh.py"))
        self.assertNotEqual(self.host_process(), before)

        def look():
            process = self.agent.call("status")["bar"]["process"]
            return process if process and window_of(process) else None
        self.bar_process = wait_until(look, 30, "the host opened no bar")
        self.bar = self.agent.playing("bar", process=self.bar_process)
        self.is_whole()
        self.assertEqual(self.asked_for("text"), [None, f"bytes={had}-"])
        self.assertEqual(self.asked_for("library"), [None])

    def test_stop_keeps_what_came_for_the_next_press(self):
        goes_on = self.hold("text", CUT)
        self.get()
        self.waits_at("text", CUT // 2)
        self.bar.call("stop_voice_files")
        shown = self.is_now("missing")["voiceFiles"]
        self.assertEqual(shown["problem"], "")
        self.assertGreater(shown["percent"], 0)
        goes_on.set()
        self.server.holds.clear()
        time.sleep(3)
        self.assertEqual(len(self.asked_for("text")), 1, "it goes on after Stop")
        self.assertFalse((self.files / "wanted").exists())
        self.get()
        self.is_whole()
        self.assertTrue(self.asked_for("text")[1])

    def test_the_setting_off_ends_it(self):
        self.hold("text", CUT)
        self.get()
        self.waits_at("text", CUT // 2)
        self.want(True, voice="Off")
        self.is_now("none")
        wait_until(lambda: not (self.files / "wanted").exists(), 10, "the next host would go on")

    def test_a_file_that_is_gone_or_has_another_size_comes_again(self):
        self.get()
        self.is_whole()
        self.want(True, voice="Off")
        self.is_now("none")
        (self.files / "silence/silero_vad.onnx").write_bytes(b"half")
        self.want(True, voice="Only listen")
        self.assertEqual([each["name"] for each in self.is_now("missing")["voiceFiles"]["pieces"]], ["The silence"])
        self.server.asked.clear()
        self.get()
        self.is_whole()
        self.assertEqual(self.server.asked, [("silence", None)])

    def test_a_server_without_the_file(self):
        self.server.status["silence"] = 404
        self.get()
        self.problem("The server answered 404 for The silence")
        self.assertEqual(self.asked_for("silence"), [None])
        self.assertEqual(self.asked_for("text"), [])


class AccentTest(FilesBase):
    """tar reads its arguments in the letters of old programs."""

    def want(self, on, **more):
        self.store = self.place / "perfil do João"
        super().want(on, **more)

    def test_a_folder_with_an_accent(self):
        self.get()
        self.is_whole()


class RoomTest(FilesBase):
    MORE = ("--voice-room", "50000000")

    def test_no_room_on_the_disk_asks_for_nothing(self):
        self.get()
        self.problem("The disk has 50 MB free, and the voice needs 108 MB")
        self.assertEqual(self.server.asked, [])


class WrongSumTest(FilesBase):
    """The server has something else than what the table says."""

    def host(self, *extra):
        line = super().host(*extra)
        self.right = dict(self.server.content)
        self.server.content["silence"] = b"x" + self.right["silence"][1:]
        return line

    def test_another_content_is_thrown_away_and_said(self):
        for other in (self.server.content["silence"], self.right["silence"] + b"more"):
            self.server.content["silence"] = other
            self.get()
            self.problem("The silence is not the file that was expected, so it was deleted")
            self.assertEqual(self.there(), {"files.json", "library/onnxruntime.dll", "library/sherpa-onnx-c-api.dll"})
            self.bar.call("stop_voice_files")
        self.assertEqual(self.asked_for("text"), [])
        self.server.content = self.right
        self.get()
        self.is_whole()
        self.assertEqual(len(self.asked_for("library")), 1)


class BadArchiveTest(FilesBase):
    """The sum of the archive is right, and what is in it is not what it should be."""

    def prepare(self):
        self.outside = self.folder / "evil.txt"
        names = ("../evil.txt", "../../evil.txt", f"{INSIDE['library']}../../../evil.txt", self.outside.as_posix(), INSIDE["library"] + "more.dll", "readme.txt")
        self.server.content["library"] = packed("library", self.inside["library"], *((name, b"evil") for name in names))

    def test_what_the_table_does_not_name_is_put_nowhere(self):
        self.get()
        self.is_whole()
        self.assertEqual([each for each in self.place.rglob("*") if each.name in ("evil.txt", "more.dll", "readme.txt")], [])


class LinkTest(FilesBase):
    def prepare(self):
        secret = self.folder / "secret.dll"
        secret.write_bytes(self.inside["library"]["onnxruntime.dll"])  # even with the right content
        link = tarfile.TarInfo(INSIDE["library"] + "onnxruntime.dll")
        link.type, link.linkname = tarfile.SYMTYPE, secret.as_posix()
        self.server.content["library"] = packed("library", {"sherpa-onnx-c-api.dll": self.inside["library"]["sherpa-onnx-c-api.dll"]}, link)

    def test_a_link_in_the_place_of_a_file_is_refused(self):
        self.get()
        self.problem("The library")
        self.assertEqual(self.asked_for("silence"), [])
        self.assertFalse((self.files / "library/onnxruntime.dll").exists())
        self.assertFalse((self.files / "files.json").exists())


if __name__ == "__main__":
    unittest.main()
