"""What a release has to have: each program of the editor, with nothing that a fresh Windows lacks, and the licenses of all that is in it.

    NEXTEDITOR_PROGRAM=zig-out/release/app/current/nexteditor.exe python tests/test_release_files.py

Nothing is built and no window opens. Without a release in NEXTEDITOR_PROGRAM only build.zig and the script of the licenses are looked
at. See docs/specs/release.md.
"""
import re
import struct
import sys
import unittest

from editor import PROGRAM, ROOT, FolderTest

sys.path.insert(0, str(ROOT / "scripts"))
import link_licenses

RELEASE = PROGRAM.parent
# What comes with the tools that build a program, and not with Windows.
NOT_IN_WINDOWS = re.compile(r"(vcruntime|msvcp|msvcr\d|concrt|vcomp|libgcc|libstdc|libc\+\+|libunwind|libwinpthread).*", re.IGNORECASE)
LINK_LICENSES = ("nextlink.txt", "nextlink-rust.html")
# The library and the models of the voice. The host downloads them when the person turns the voice on.
VOICE_FILE = re.compile(r".*(\.onnx|\.weights|onnxruntime.*|sherpa.*\.dll)", re.IGNORECASE)


def programs():
    """What the source calls a program of the editor."""
    files = [file for kind in ("*.h", "*.cpp") for file in (ROOT / "src").rglob(kind)]
    return {name for file in files for name in re.findall(r'"(next[a-z]+\.exe)', file.read_text(encoding="utf-8"))}


def imports(program):
    """The names of the DLLs that Windows has to find before the program starts."""
    data = program.read_bytes()
    head = struct.unpack_from("<I", data, 0x3C)[0]
    count, size = struct.unpack_from("<H", data, head + 6)[0], struct.unpack_from("<H", data, head + 20)[0]
    sections = [struct.unpack_from("<4I", data, head + 24 + size + 40 * number + 8) for number in range(count)]

    def place(address):
        return next(address - start + raw for room, start, kept, raw in sections if start <= address < start + max(room, kept))

    found, entry = [], place(struct.unpack_from("<I", data, head + 24 + 120)[0])
    while name := struct.unpack_from("<I", data, entry + 12)[0]:
        name = place(name)
        found.append(data[name:data.index(b"\0", name)].decode())
        entry += 20
    return found


class WhatTheBuildPutsInTest(unittest.TestCase):
    def test_no_program_is_forgotten(self):
        build = (ROOT / "build.zig").read_text(encoding="utf-8")
        built = dict(re.findall(r'const (\w+) = b\.addExecutable\(\.\{ \.name = "(next\w+)"', build))
        given = {f"{built[name]}.exe" for name in re.findall(r"b\.installArtifact\((\w+)\)", build)}  # the release copies all of these
        given |= set(re.findall(r'release_app, "(next\w+\.exe)"', build))
        self.assertLessEqual({"nextlink.exe", "nextvoice.exe"}, programs())
        self.assertEqual(programs() - given, set(), "the source starts them, and the step `release` of build.zig does not have them")

    def test_nextlink_is_for_every_processor(self):
        for file in (ROOT / "build.zig", ROOT / "link/.cargo/config.toml", ROOT / "link/Cargo.toml"):
            self.assertNotIn("target-cpu", file.read_text(encoding="utf-8"), file)


class LicensesOfCratesTest(FolderTest):
    """The script, with crates that are invented."""

    def setUp(self):
        super().setUp()
        self.metadata = {"packages": [], "resolve": {"nodes": []}}
        self.crate("nextlink", None, needs={"one": None, "builder": "build", "tester": "dev"}, source=None)
        self.crate("one", "MIT", {"LICENSE-MIT": "Copyright One"}, needs={"two": None})
        self.crate("two", "MIT", {"license.md": "Copyright One\r\n"})
        self.crate("builder", "MIT OR Apache-2.0")
        self.crate("tester", "GPL-3.0")
        self.crate("nobody", "GPL-3.0")

    def crate(self, name, license, files=(), needs=(), source="registry"):
        folder = self.place / name
        folder.mkdir()
        for file, text in dict(files).items():
            (folder / file).write_bytes(text.encode())
        self.metadata["packages"].append({"id": name, "name": name, "version": "1.2.3", "license": license, "license_file": None, "source": source, "manifest_path": str(folder / "Cargo.toml")})
        self.metadata["resolve"]["nodes"].append({"id": name, "deps": [{"pkg": each, "dep_kinds": [{"kind": kind}]} for each, kind in dict(needs).items()]})

    def text(self):
        return link_licenses.whole(link_licenses.used(self.metadata), "The text of Apache")

    def test_each_crate_that_is_used_has_its_text(self):
        text = self.text()
        self.assertEqual([each["name"] for each in link_licenses.used(self.metadata)], ["builder", "one", "two"])
        self.assertRegex(text, r"=\none 1\.2\.3, two 1\.2\.3\n=+\n\nCopyright One\n")
        self.assertRegex(text, r"=\nbuilder 1\.2\.3\n=+\n\nThe text of Apache\n")

    def test_a_crate_without_a_text_ends_it(self):
        (self.place / "two/license.md").unlink()
        with self.assertRaisesRegex(link_licenses.NoText, r"two 1\.2\.3 has no text of its license, MIT"):
            self.text()


@unittest.skipUnless(RELEASE.parts[-3:] == ("release", "app", "current"), "NEXTEDITOR_PROGRAM names no release")
class FilesTest(unittest.TestCase):
    def test_every_program_is_in_it_and_starts_on_a_fresh_windows(self):
        self.assertEqual({name for name in programs() if not (RELEASE / name).is_file()}, set())
        self.assertTrue((RELEASE.parent / "nextupdate.exe").is_file())
        for program in RELEASE.glob("next*.exe"):
            with self.subTest(program.name):
                names = imports(program)
                self.assertIn("kernel32.dll", [name.lower() for name in names])
                self.assertEqual([name for name in names if NOT_IN_WINDOWS.fullmatch(name)], [])

    def test_the_voice_comes_without_its_library_and_its_models(self):
        self.assertEqual([file.name for file in RELEASE.rglob("*") if VOICE_FILE.fullmatch(file.name)], [])
        self.assertEqual([name for name in imports(RELEASE / "nextvoice.exe") if VOICE_FILE.fullmatch(name)], [], "it would not start before the download")
        self.assertIn("Apache License", (RELEASE / "licenses/sherpa-onnx.txt").read_text(encoding="utf-8"))

    def test_the_licenses_name_every_crate_in_nextlink(self):
        """By the paths that Rust leaves in the program, so not by what the script asked cargo."""
        text, rust = ((RELEASE / "licenses" / name).read_text(encoding="utf-8") for name in LINK_LICENSES)
        self.assertIn("Copyright", rust)
        crates = {(name.decode(), version.decode()) for name, version in re.findall(rb"index\.crates\.io-[0-9a-f]+[\\/]([\w-]+?)-(\d+\.\d+\.\d+[\w.+-]*)[\\/]", (RELEASE / "nextlink.exe").read_bytes())}
        self.assertGreater(len(crates), 20)
        self.assertEqual({f"{name} {version}" for name, version in crates if f"\n{name} {version}: " not in text}, set())
        locked = set(re.findall(r'name = "([^"]+)"\nversion = "([^"]+)"\nsource', (ROOT / "link/Cargo.lock").read_text(encoding="utf-8").replace("\r\n", "\n")))
        self.assertEqual({f"{name} {version}" for name, version in re.findall(r"^([\w-]+) (\d+\.\d+\.\d+\S*): ", text, re.MULTILINE)} - {f"{name} {version}" for name, version in locked}, set(), "the text is of another Cargo.lock")


if __name__ == "__main__":
    unittest.main()
