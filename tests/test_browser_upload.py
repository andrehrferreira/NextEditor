"""Checks how files get from this computer into a page of Chrome, on pages that hide their field for files as real ones do.

Build first (zig build), then: python scripts/test.py browser_upload
"""
import hashlib
import json
import random
import re
import time
import unittest

from chrome import Pages
from editor import ROOT, wait_until
import nextbrowser
import test_browser
from test_browser import BrowserTest

# Each page writes what it got in its title: the name, size and hash of each file, and how it came.
GOT = """<script>
    const hex = async file => [...new Uint8Array(await crypto.subtle.digest('SHA-256', await file.arrayBuffer()))].map(each => each.toString(16).padStart(2, '0')).join('');
    async function got(how, files) { const all = [...files]; window.result = {how, files: all.map(({name, size, type}) => ({name, size, type}))}; if (window.isSecureContext) for (const [i, file] of all.entries()) result.files[i].hash = await hex(file); else result.data = all; document.title = how + ' ' + all.map(each => each.name).join('+'); }
</script>"""
BUTTON = "display:inline-block;margin:20px;padding:20px;cursor:pointer;background:#ddd"
PAGES = {
    "/made": f"""<title>Made</title>{GOT}<span id="media" style="{BUTTON}">Upload media files</span><span id="one" style="{BUTTON}">Upload</span><span id="film" style="{BUTTON}">Video Clip</span><span id="slow" style="{BUTTON}">Slow one</span>
        <script>const make = (id, accept, isMultiple, wait = 0) => document.getElementById(id).addEventListener('click', () => setTimeout(() => {{
            const field = document.createElement('input');
            field.type = 'file', field.accept = accept, field.multiple = isMultiple, field.onchange = () => got(id, field.files);
            field.click();
        }}, wait));
        make('media', 'image/*', true), make('one', 'image/*', false), make('film', 'video/mp4', false), make('slow', '', false, 1200);</script>""",
    "/hidden": f"""<title>Hidden</title>{GOT}<input type="file" id="field" name="cover" accept="image/png" style="display:none" onchange="got('field', files)"><button onclick="field.click()">Choose a cover</button>
        <div style="visibility:hidden"><p>Not seen</p><input type="file" aria-label="Second field" onchange="got('second', files)"></div>
        <label style="{BUTTON}">Take a film<input type="file" accept="video/mp4" hidden onchange="got('label', files)"></label>
        <div id="both" title="Both of them" style="{BUTTON}">Two fields<input type="file" hidden aria-label="Left"><input type="file" hidden aria-label="Right"></div>""",
    "/drop": f"""<title>Drop</title>{GOT}<div id="box" style="{BUTTON};cursor:auto">or drag and drop here</div><div id="deaf" style="{BUTTON}">Nothing here</div>
        <script>window.heard = [];
        for (const name of ['dragenter', 'dragover', 'drop']) box.addEventListener(name, event => {{ event.preventDefault(); heard.push(name); if (name === 'drop') got('drop', event.dataTransfer.files); }});</script>""",
    "/frame-with-upload": "<title>Outer</title><iframe src='http://elsewhere.example:PORT/made' style='width:900px;height:200px'></iframe><iframe src='http://shop.example:PORT/made' style='width:900px;height:200px'></iframe>",
}
test_browser.WRITTEN.update(PAGES)
Pages.pages.update(PAGES)


class UploadTest(BrowserTest):
    def file(self, name, size, seed=1):
        file = self.place / name
        file.write_bytes(random.Random(seed).randbytes(size))
        return file

    def found(self, words):
        """The ref of the first thing that find gives for these words."""
        return next(line for line in self.read("find", query=words).splitlines() if words in line).removeprefix("> ").split()[0]

    def give(self, ref, *files):
        return self.do({"do": "upload", "ref": ref, "files": [str(each) for each in files]})

    def result(self, page, *files, how):
        """Makes sure that the page got these files, and byte for byte."""
        session = self.chrome.page(page)
        wait_until(lambda: self.chrome.run(session, "!!window.result"), 15, "the page got nothing")
        got = self.chrome.run(session, """(async () => { const {how, files, data} = result; const bytes = async file => { let text = ''; const all = new Uint8Array(await file.arrayBuffer());
            for (let i = 0; i < all.length; i += 32768) text += String.fromCharCode(...all.subarray(i, i + 32768)); return btoa(text); };
            return {how, files, inside: data ? await Promise.all(data.map(bytes)) : []}; })()""")
        self.assertEqual(got["how"], how)
        self.assertEqual([each["name"] for each in got["files"]], [each.name for each in files])
        for index, file in enumerate(files):
            told = got["files"][index].get("hash") or hashlib.sha256(nextbrowser.base64.b64decode(got["inside"][index])).hexdigest()
            self.assertEqual((got["files"][index]["size"], told), (file.stat().st_size, hashlib.sha256(file.read_bytes()).hexdigest()))
        return got["files"]

    def test_a_button_that_makes_its_field_at_the_click(self):
        self.go("/made")
        pictures = [self.file("one.png", 1_300_000), self.file("two.png", 500_000, 2)]
        self.give(self.found("Upload media files"), *pictures)
        self.assertEqual({each["type"] for each in self.result("/made", *pictures, how="media")}, {"image/png"})

    def test_a_button_for_one_picture_and_one_for_a_film(self):
        self.go("/made")
        ref, film = self.found("Video Clip"), self.file("clip.mp4", 900_000)
        self.refuses("takes one file", self.give, ref, film, self.file("clip2.mp4", 10))
        self.give(ref, film)
        self.assertEqual(self.result("/made", film, how="film")[0]["type"], "video/mp4")
        self.go("/other")
        self.go("/made")
        small = self.file("small.png", 1000)
        self.give(self.found("Slow one"), small)
        self.result("/made", small, how="slow")

    def test_hidden_fields_are_listed_and_take_files(self):
        self.go("/hidden")
        for text in (self.read(), self.read("controls"), self.read("find", query="file")):
            self.assertRegex(text, r'file "cover" 0 files, takes image/png \(hidden\)')
            self.assertRegex(text, r'file "Second field" 0 files \(hidden\)')
            self.assertNotIn("Not seen", text)
        cover = self.file("cover.png", 2000)
        self.give(self.ref("cover"), cover)
        self.result("/hidden", cover, how="field")
        self.go("/other")
        self.go("/hidden")
        self.give(self.ref("Choose a cover"), cover)
        self.result("/hidden", cover, how="field")

    def test_a_label_and_a_thing_with_more_than_one_field(self):
        self.go("/hidden")
        film = self.file("film.mp4", 3000)
        self.give(self.found("Take a film"), film)
        self.result("/hidden", film, how="label")
        said = self.refuses("more than one field", self.give, self.found("Two fields"), film)
        self.assertRegex(said, r'\d+ file "Left"')
        self.assertRegex(said, r'\d+ file "Right"')

    def test_a_box_to_drop_files_on(self):
        self.go("/drop")
        files = [self.file("a.png", 800_000), self.file("b.png", 5, 2)]
        self.give(self.found("or drag and drop here"), *files)
        self.result("/drop", *files, how="drop")
        heard = self.chrome.run(self.chrome.page("/drop"), "heard")
        self.assertEqual(heard.count("drop"), 1)
        self.assertLess(heard.index("dragenter"), heard.index("dragover"))
        said = self.refuses("asked for no file", self.give, self.found("Nothing here"), files[1])
        self.assertIn("browser_read with find", said)

    def test_large_files_arrive_as_they_are(self):
        for size in (10_000_000, 25 << 20):
            self.go("/made")
            film = self.file(f"film-{size}.mp4", size)
            self.give(self.found("Video Clip"), film)
            self.result("/made", film, how="film")
            film.unlink()
            self.go("/other")

    def test_files_with_keys_stay_here_on_both_sides(self):
        self.go("/made")
        ref = self.found("Upload media files")
        # The words lie across the border of two parts, where neither of them has them whole.
        parted = self.place / "notes.png"
        parted.write_bytes(b"x" * (nextbrowser.MOST_SENT - 10) + b"-----BEGIN OPENSSH PRIVATE KEY-----" + b"y" * 1000)
        named = self.file("server.pem", 10)
        for file in (parted, named):
            self.refuses("keys and passwords", self.give, ref, file)
        # Without the rule of this side, the extension says no by itself.
        look, nextbrowser.content_of = nextbrowser.content_of, lambda file: file.read_bytes()
        try:
            for file in (parted, named):
                self.refuses("keys and passwords", self.give, ref, file)
        finally:
            nextbrowser.content_of = look
        self.assertFalse(self.chrome.run(self.chrome.page("/made"), "!!window.result"))
        script = (ROOT / "extension/guard.js").read_text(encoding="utf-8")
        rule = "".join(json.loads(each) for each in re.findall(r'"(?:[^"\\]|\\.)*"', script.split("const KEY_FILES = new RegExp(")[1].split(', "i")')[0]))
        self.assertEqual(rule, nextbrowser.KEY_FILES.pattern)

    def test_no_window_for_files_opens_at_a_click(self):
        self.go("/made")
        ref = self.found("Upload media files")
        self.refuses("Give the files with the step upload", self.do, {"do": "click", "ref": ref})
        small = self.file("small.png", 10)
        self.give(ref, small)
        self.result("/made", small, how="media")

    def test_the_window_for_files_is_soon_for_the_person_again_and_a_closed_site_hears_nothing(self):
        self.go("/plain")
        worker = self.chrome.worker
        self.chrome.run(worker, "globalThis.holds = [], globalThis.sendNow = chrome.debugger.sendCommand.bind(chrome.debugger), chrome.debugger.sendCommand = (...all) => { if (/Intercept/.test(all[1])) holds.push([all[0].tabId, all[2].enabled]); return sendNow(...all); }, 1")
        self.addCleanup(self.chrome.run, worker, "chrome.debugger.sendCommand = sendNow, 1")

        def mine():
            return [is_on for tab, is_on in self.chrome.run(worker, "holds") if tab == self.tab]
        self.do({"do": "scroll"})
        self.assertEqual(mine(), [])
        press = {"do": "click", "ref": self.ref("Press me")}
        self.do(press)
        wait_until(lambda: mine() == [True, False], 30, "the window is held back for good")  # about 6 s, and more on a busy computer
        self.do(press)
        self.chrome.run(worker, f"chrome.tabs.update({self.tab}, {{url: '{self.address('/pay', 'pay.exemplo.b.br')}'}}).then(() => 1)")
        time.sleep(6.5)
        self.assertEqual(mine(), [True, False, True])

    def test_a_frame_of_another_site_is_not_clicked(self):
        self.go("/frame-with-upload")
        lines = [line.removeprefix("> ").split()[0] for line in self.read("find", query="Upload media files").splitlines() if '"Upload media files"' in line]
        self.assertEqual(len(lines), 2)
        small, said = self.file("small.png", 10), []
        for ref in lines:
            try:
                self.give(ref, small)
                said.append("")
            except nextbrowser.nexteditor.EditorError as problem:
                said.append(str(problem))
        self.assertEqual(said.count(""), 1, said)
        self.assertIn("frame of another site", "".join(said))

    def test_what_is_wrong_is_said_before_anything_moves(self):
        self.go("/made")
        small = self.file("small.png", 10)
        self.refuses("not on the page any more", self.give, "99999", small)
        self.refuses("There is no file", self.give, "1", self.place / "none.png")
        largest, nextbrowser.LARGEST = nextbrowser.LARGEST, 5
        try:
            self.refuses("Give them in more calls", self.give, "1", small)
        finally:
            nextbrowser.LARGEST = largest


if __name__ == "__main__":
    unittest.main()
