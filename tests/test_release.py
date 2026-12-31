"""A newer release on GitHub: the look, the button Upgrade, the download, the checks and the installation. GitHub is a server of this
computer, and the releases are invented. See "A release from GitHub" in docs/specs/update-and-reopen.md."""
import ctypes
from ctypes import wintypes
import hashlib
import http.server
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import threading
import time
import unittest
import zipfile

from editor import HIDDEN, PROGRAM, ROOT, wait_until
from test_update import NOT_COPIED, InstalledTest

sys.path.insert(0, str(ROOT / "scripts"))
from tools import find_zig

if os.name == "nt":
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.BeginUpdateResourceW.restype = wintypes.HANDLE
    kernel.UpdateResourceW.argtypes = [wintypes.HANDLE, ctypes.c_void_p, ctypes.c_void_p, wintypes.WORD, ctypes.c_char_p, wintypes.DWORD]
    kernel.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
RAW, VERSION = 10, 16
NEWS = "Installer text\n\n## What is new\n\n- **Upgrade button:** a newer release is one click away.\n- **Faster search** in large folders.\n\n## More\n\nLinks"


def put_resource(program, kind, name, content, language=0):
    """What the release workflow puts into the program while it builds it."""
    handle = kernel.BeginUpdateResourceW(str(program), False)
    name = name if isinstance(name, int) else ctypes.cast(ctypes.c_wchar_p(name), ctypes.c_void_p)
    if not (handle and kernel.UpdateResourceW(handle, kind, name, language, content, len(content)) and kernel.EndUpdateResourceW(handle, False)):
        raise ctypes.WinError(ctypes.get_last_error())


def set_version(program, version):
    """Changes the numbers of the version in the properties of a program."""
    size = ctypes.windll.version.GetFileVersionInfoSizeW(str(program), None)
    room = ctypes.create_string_buffer(size)
    ctypes.windll.version.GetFileVersionInfoW(str(program), 0, size, room)
    raw = bytearray(room.raw[:struct.unpack_from("<H", room.raw)[0]])
    at = raw.index(struct.pack("<I", 0xFEEF04BD))
    major, minor, patch = version
    struct.pack_into("<II", raw, at + 8, major << 16 | minor, patch << 16)
    put_resource(program, VERSION, 1, bytes(raw), 1033)


class GitHub(http.server.ThreadingHTTPServer):
    """Answers as GitHub does, with the releases that a test puts in `release` and `files`."""

    def __init__(self):
        super().__init__(("127.0.0.1", 0), Answer)
        self.asked, self.release, self.files, self.elsewhere, self.breaks = [], None, {}, None, False
        self.address = f"http://127.0.0.1:{self.server_port}/releases/"
        threading.Thread(target=self.serve_forever, daemon=True).start()

    def publish(self, version, archive, kind="zip", **changes):
        name = f"NextEditor-{version}-windows-x64.{kind}"
        digest = hashlib.sha256(archive).hexdigest()
        self.files = {f"/releases/download/v{version}/{name}": archive, f"/releases/download/v{version}/SHA256SUMS.txt": f"{digest}  {name}\n".encode()}
        file = {"name": name, "size": len(archive), "state": "uploaded", "digest": f"sha256:{digest}"} | changes
        self.release = {"tag_name": f"v{version}", "draft": False, "prerelease": False, "body": NEWS, "assets": [file]}

    def looks(self):
        return [path for path, _ in self.asked if path.endswith("/latest")]

    def downloads(self):
        return [path for path, _ in self.asked if path.endswith((".zip", ".msi"))]


class Answer(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.server.asked.append((self.path, dict(self.headers)))
        body = self.server.files.get(self.path)
        if self.path.endswith("/latest") and self.server.release:
            body = json.dumps(self.server.release).encode()
        if self.server.elsewhere and self.path.endswith(".zip"):
            self.send_response(302)
            self.send_header("Location", self.server.elsewhere)
            self.send_header("Content-Length", "0")
            return self.end_headers()
        self.send_response(200 if body is not None else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.end_headers()
        half = self.server.breaks and self.path.endswith(".zip")
        self.wfile.write((body or b"")[:len(body or b"") // 2 if half else None])
        self.close_connection = True

    def log_message(self, *_):
        pass


class ReleaseTest(InstalledTest):
    def setUp(self):
        super().setUp()
        self.github = GitHub()
        self.addCleanup(self.github.server_close)
        self.addCleanup(self.github.shutdown)

    def make_release(self):
        """As the workflow makes the program, but with this server in the place of GitHub."""
        put_resource(self.current / "nexteditor.exe", RAW, "RELEASES", self.github.address.encode())

    def archive(self, version=(9, 9, 9), program=None, more=None):
        folder = self.place / "made"
        shutil.copytree(PROGRAM.parent, folder, ignore=NOT_COPIED, dirs_exist_ok=True)
        if program:
            shutil.copy(program, folder / "nexteditor.exe")
        put_resource(folder / "nexteditor.exe", RAW, "RELEASES", self.github.address.encode())
        set_version(folder / "nexteditor.exe", version)
        room = io.BytesIO()
        with zipfile.ZipFile(room, "w", zipfile.ZIP_DEFLATED, compresslevel=1) as file:
            for each in folder.rglob("*"):
                if each.is_file():
                    file.write(each, "app/current/" + each.relative_to(folder).as_posix())
            for name, text in (more or {}).items():
                file.writestr(name, text)
        return room.getvalue()

    def found(self, editor):
        return wait_until(lambda: editor.status().get("newRelease"), 20, "the release was not seen")

    def times_said(self, editor, words):
        return sum(words in line for line in editor.log()["messages"])

    def said(self, editor, words, before=0):
        wait_until(lambda: self.times_said(editor, words) > before, 60, f"nobody said: {words}")

    def click_upgrade(self, editor):
        """The button, as the person presses it. The operation command refuses app.upgrade."""
        editor.window_input(steps=['click "Upgrade to 9.9.9"'])

    def refused(self, editor, words):
        """The click ends with these words, and the editor of now is as before."""
        before, said = (self.current / "nexteditor.exe").read_bytes(), self.times_said(editor, words)
        self.click_upgrade(editor)
        self.said(editor, words, said)
        self.assertEqual((self.current / "nexteditor.exe").read_bytes(), before)
        self.assertFalse((self.place / "app/next").exists() or (self.store / "updates").exists())

    def test_click_brings_the_windows_back_in_the_new_release(self):
        self.make_release()
        self.github.publish("9.9.9", self.archive())
        editor = self.open()
        self.leave_unsaved(editor)
        release = self.found(editor)
        self.assertEqual(release["version"], "9.9.9")
        self.assertIn("Upgrade button", release["news"])
        self.assertNotIn("Links", release["news"])
        self.assertNotIn("**", release["news"])
        self.assertEqual(self.github.downloads(), [], "nothing comes before the click")
        with self.assertRaisesRegex(Exception, "Only the person upgrades the editor"):
            editor.command("app.upgrade")
        time.sleep(2)
        self.assertEqual(self.github.downloads(), [], "an agent or a script starts nothing")
        self.click_upgrade(editor)
        again = self.opened_again([editor])
        self.assertIn("not saved", again.read("notes.txt"))
        self.assertEqual((self.current / "nexteditor.exe").read_bytes(), (self.place / "made/nexteditor.exe").read_bytes())
        self.assertTrue((self.place / "app/previous/nexteditor.exe").exists())
        time.sleep(1)
        self.assertNotIn("newRelease", again.status())
        self.assertEqual(len(self.github.looks()), 1, "one look a day")
        for _, headers in self.github.asked:
            self.assertEqual({name.lower() for name in headers}, {"connection", "user-agent", "host"})
            self.assertEqual(headers["User-Agent"], "release-look")

    def test_build_of_this_computer_asks_nobody(self):
        """The same folder and the same setting, and even an answer that was kept: only the program is another one."""
        self.github.publish("9.9.9", b"never")
        self.store.mkdir(parents=True, exist_ok=True)
        (self.store / "settings.json").write_text('{"updates.look": true}')
        (self.store / "release.json").write_text(json.dumps({"next": 0, "answer": json.dumps(self.github.release)}))
        kept = (self.store / "release.json").read_bytes()
        editor = self.open()
        editor.command("app.look-for-release")
        self.said(editor, "was built on this computer")
        time.sleep(3)
        self.assertNotIn("newRelease", editor.status())
        self.assertEqual((self.store / "release.json").read_bytes(), kept)
        self.assertEqual(self.github.asked, [])

    def test_setting_off_asks_nobody_but_the_person_can(self):
        self.make_release()
        self.github.publish("0.0.1", b"old")
        self.store.mkdir(parents=True, exist_ok=True)
        (self.store / "settings.json").write_text('{"updates.look": false}')
        editor = self.open()
        time.sleep(3)
        self.assertEqual(self.github.asked, [])
        editor.command("app.look-for-release")
        self.said(editor, "There is no newer release")  # 0.0.1 is older
        self.assertNotIn("newRelease", editor.status())

    def test_what_does_not_fit_is_not_installed(self):
        self.make_release()
        good = self.archive()
        self.github.publish("9.9.9", good)
        editor = self.open()
        self.found(editor)
        name = "/releases/download/v9.9.9/NextEditor-9.9.9-windows-x64.zip"

        with self.subTest("changed after the release"):
            self.github.files[name] = good[:-1] + b"!"
            self.refused(editor, "its SHA-256 is another one")
        with self.subTest("half of it"):
            self.github.files[name] = good[:len(good) // 2]
            self.refused(editor, "it did not come whole")
        with self.subTest("the network breaks in the middle"):
            self.github.files[name], self.github.breaks = good, True
            self.refused(editor, "it did not come whole")
            self.github.breaks = False
        with self.subTest("another window is at it"):
            with open(self.store / "updates.lock", "wb"):
                self.refused(editor, "another window downloads or installs it now")
        with self.subTest("more than it said"):
            self.github.files[name] = good + b"more"
            self.refused(editor, "it did not come whole")
        with self.subTest("other sums"):
            self.github.files[name] = good
            sums = self.github.files.pop("/releases/download/v9.9.9/SHA256SUMS.txt")
            self.refused(editor, "SHA256SUMS.txt: the answer was 404")
            self.github.files["/releases/download/v9.9.9/SHA256SUMS.txt"] = b"0" * 64 + sums[64:]
            self.refused(editor, "do not name the same SHA-256")
            self.github.files["/releases/download/v9.9.9/SHA256SUMS.txt"] = sums
        with self.subTest("sent to another server"):
            other = GitHub()
            self.addCleanup(other.server_close)
            self.addCleanup(other.shutdown)
            self.github.elsewhere = other.address + "file"
            self.refused(editor, "an address that is not of GitHub")
            self.assertEqual(other.asked, [])
            self.github.elsewhere = None

    def test_archive_that_lies_is_not_installed(self):
        self.make_release()
        for version, more, words in (((9, 9, 9), {"../../outside.txt": "bad"}, "would leave its folder"), ((9, 9, 8), {}, "is not the version 9.9.9")):
            with self.subTest(words):
                self.github.publish("9.9.9", self.archive(version, more=more))
                (self.store / "release.json").unlink(missing_ok=True)
                editor = self.open()
                self.found(editor)
                self.refused(editor, words)
                self.assertFalse(list(self.place.rglob("outside.txt")))
                self.close(editor)

    def test_release_that_does_not_open_is_taken_out(self):
        self.make_release()
        self.github.publish("9.9.9", self.archive(program=PROGRAM.parent / "nextupdate.exe"))
        before = (self.current / "nexteditor.exe").read_bytes()
        editor = self.open()
        self.found(editor)
        self.click_upgrade(editor)
        again = self.opened_again([editor])
        self.said(again, "The new build was taken out")
        self.assertEqual((self.current / "nexteditor.exe").read_bytes(), before)

    def test_installer_of_windows(self):
        """The updater with an MSI. The one that installs it is a program of the test (fake_msiexec.cpp), because no test installs
        anything on this computer. Not a .cmd: cmd.exe takes the first and the last quote off a line that has more than two."""
        installer = self.place / "install.exe"
        subprocess.run([find_zig(), "c++", "-target", "x86_64-windows-gnu", "-std=c++23", "-O1", "-DUNICODE", "-D_UNICODE", "-municode", "tests/fake_msiexec.cpp", "-o", installer], cwd=ROOT, check=True)
        for code, wanted in ((0, b"new"), (1603, None)):
            with self.subTest(code=code):
                keep = self.store / "updates"
                shutil.rmtree(keep, ignore_errors=True)
                keep.mkdir(parents=True)
                shutil.copy(PROGRAM.parent / "nextupdate.exe", keep)
                (self.place / "code").write_text(str(code))
                (self.place / "puts").write_text(str(self.current / "LICENSE"), encoding="utf-8")
                (self.current / "LICENSE").write_bytes(b"old")
                editor = self.open()
                if not code:  # the second time it is there from the first
                    self.leave_unsaved(editor)
                line = ["--app", self.place / "app", "--msi", keep / "new.msi", "--keep", keep / "before", "--windows", self.store / "windows", "--quiet", "yes", "--installer", installer]
                for each in [*HIDDEN, "--settings", str(self.store)]:
                    line += ["--with", each]
                updater = subprocess.Popen([str(keep / "nextupdate.exe"), *map(str, line)])
                self.addCleanup(updater.wait)
                self.updater_ended = lambda updater=updater: updater.poll() is not None
                again = self.opened_again([editor])
                self.assertEqual(updater.wait(60), 0)
                self.assertIn("not saved", again.read("notes.txt"))
                self.assertEqual((self.current / "LICENSE").read_bytes().strip(), wanted or b"old")
                self.assertEqual((keep / "before/LICENSE").read_bytes(), b"old")
                given = (self.place / "given.txt").read_text()
                self.assertEqual(given, f'"{installer}" /i "{keep / "new.msi"}" /qn /norestart')
                if code:
                    self.said(again, "ended with the code 1603")
                self.close(again)


if __name__ == "__main__":
    sys.exit(unittest.main())
