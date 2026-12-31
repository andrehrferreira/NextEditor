"""Checks the pictures in their tab: which files, the zoom, what follows the disk, and what is wrong with a file.

Build first (zig build), then: python -m unittest test_pictures.py
"""
import base64
import ctypes
from ctypes import wintypes
import functools
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import threading
import time
import unittest
import zlib

from editor import ROOT, FolderTest, on_windows, wait_until
from test_agent import ENDS, SEND, AgentTest
from test_rulebook import zig

GIF = base64.b64decode("R0lGODlhAQABAIAAAAAAAP///yH5BAEAAAAALAAAAAABAAEAAAIBRAA7")
WEBP = base64.b64decode("UklGRhoAAABXRUJQVlA4TA0AAAAvAAAAEAcQERGIiP4HAA==")
# A red, a green and a blue square beside each other in 40 x 20, one after the other for 100, 300 and 50 milliseconds. The file has only the squares.
MOVES = base64.b64decode("UklGRswAAABXRUJQVlA4WAoAAAASAAAAJwAAEwAAQU5JTQYAAAAAAAAAAABBTk1GMAAAAAAAAAIAAAgAAAgAAGQAAANWUDhMGAAAAC8IAAIQDxDzH/MfDCEBwf/RogsR/Q/IEUFOTUYwAAAABQAAAgAACAAACAAALAEAAVZQOEwYAAAA"
                         "LwgAAhAPMP8R8x8MIQHB/9GiCxH9D8gRQU5NRjAAAAAKAAACAAAIAAAIAAAyAAAAVlA4TBgAAAAvCAACEA8QMf/zHwwhAcH/0aILEf0PyBE=")
SVG = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 40 20"><rect width="20" height="20" fill="#c33"/></svg>'
READY = 'until "versions":1'
SLOWEST = 250  # milliseconds of the processor for one frame. A busy computer changes them little
LONGEST = 3000  # milliseconds until a frame is over, with what other programs take. More is a wait that no processor time shows


def png(width, height, color=(200, 60, 60), bits=8):
    """All of one color, transparent when the color has a fourth number that says so. With 1 bit it is black."""
    def part(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    kind = 0 if bits == 1 else {3: 2, 4: 6}[len(color)]
    row = b"\0" + (bytes((width + 7) // 8) if bits == 1 else bytes(color) * width)
    return b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", width, height, bits, kind, 0, 0, 0)) + part(b"IDAT", zlib.compress(row * height, 1)) + part(b"IEND", b"")


def jpeg(width, height, turn=1):
    """A grey one, whose blocks have two bits each. `turn` is how the camera was held."""
    def part(mark, data):
        return b"\xff" + bytes([mark]) + struct.pack(">H", len(data) + 2) + data
    exif = b"Exif\0\0II*\0" + struct.pack("<IHHHIII", 8, 1, 0x112, 3, 1, turn, 0)
    blocks = ((width + 7) // 8) * ((height + 7) // 8)
    bits = "00" * blocks
    bits += "1" * (-len(bits) % 8)
    one_code = bytes([1] + [0] * 15 + [0])  # one code of one bit, for nothing
    return (b"\xff\xd8" + part(0xE1, exif) + part(0xDB, b"\0" + b"\1" * 64) + part(0xC0, struct.pack(">BHHBBBB", 8, height, width, 1, 1, 0x11, 0)) + part(0xC4, b"\0" + one_code)
            + part(0xC4, b"\x10" + one_code) + part(0xDA, b"\1\1\0\0\x3f\0") + int(bits, 2).to_bytes(len(bits) // 8, "big") + b"\xff\xd9")


def bmp(width, height):
    rows = bytes((width * 3 + 3) // 4 * 4 * height)
    return b"BM" + struct.pack("<IHHI", 54 + len(rows), 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(rows), 0, 0, 0, 0) + rows


def tiff(width, height):
    tags = [(256, width), (257, height), (258, 8), (259, 1), (262, 1), (273, 8 + 2 + 9 * 12 + 4), (277, 1), (278, height), (279, width * height)]
    return b"II*\0" + struct.pack("<IH", 8, len(tags)) + b"".join(struct.pack("<HHII", tag, 4, 1, value) for tag, value in tags) + bytes(4) + bytes(width * height)


def ico(*sides):
    pictures = [png(side, side, (60, 120, 200, 255)) for side in sides]
    at, head = 6 + 16 * len(sides), struct.pack("<HHH", 0, 1, len(sides))
    for side, picture in zip(sides, pictures, strict=True):
        head += struct.pack("<BBBBHHII", side % 256, side % 256, 0, 0, 1, 32, len(picture), at)
        at += len(picture)
    return head + b"".join(pictures)


def gif(width, height, *frames, colors=((0, 0, 0), (255, 0, 0), (0, 255, 0), (0, 0, 255))):
    """Each frame is left, top, width, height, color, time in hundredths, what happens to it after, and the color that is seen
    through, or None. The color is its number, or what gives the number for x and y."""
    data = b"GIF89a" + struct.pack("<HHBBB", width, height, 0x91, 0, 0) + b"".join(bytes(color) for color in colors) + b"\x21\xff\x0bNETSCAPE2.0\x03\x01\0\0\0"
    for left, top, wide, high, color, delay, after, clear in frames:
        data += b"\x21\xf9\x04" + struct.pack("<BHB", after << 2 | (clear is not None), delay, clear or 0) + b"\0" + b"\x2c" + struct.pack("<HHHHB", left, top, wide, high, 0) + b"\x02"
        codes = []
        for at in range(wide * high):  # code 4 forgets the words before they need more than three bits, and 5 is the end
            codes += [4] * (at % 2 == 0) + [color(at % wide, at // wide) if callable(color) else color]
        bits = "".join(format(code, "03b")[::-1] for code in [*codes, 5])
        packed = bytes(int(bits[at:at + 8][::-1], 2) for at in range(0, len(bits), 8))
        data += b"".join(bytes([len(packed[at:at + 255])]) + packed[at:at + 255] for at in range(0, len(packed), 255)) + b"\0"
    return data + b"\x3b"


def blink(*times, size=(30, 20), after=1):
    """A red picture and then a green one, and so on, each one for its time in hundredths of a second."""
    return gif(*size, *((0, 0, *size, 1 + i % 2, time, after, None) for i, time in enumerate(times)))


@functools.cache
def reads_webp():
    """Windows reads WebP with an extension of the Microsoft Store, which a Windows Server, such as the one of the CI, does not have."""
    if os.name != "nt":
        return False
    done = subprocess.run(["powershell.exe", "-NoProfile", "-Command", "@(Get-AppxPackage Microsoft.WebpImageExtension).Count"], capture_output=True, encoding="utf-8", timeout=120, check=False)
    return done.stdout.strip() not in ("", "0")


class PictureTest(FolderTest):
    def put(self, name, content):
        file = self.folder / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(content if isinstance(content, bytes) else content.encode())
        return file

    def show(self, content, *steps, name="one.png"):
        """The last state after the steps with this picture open."""
        self.put(name, content)
        return self.play(f"open {name}", READY, "wait 3", *steps, "wait 3", "state")[-1]

    def assert_fast(self, state):
        self.assertLess(state["slowestWork"], SLOWEST)
        self.assertLess(state["slowest"], LONGEST)

    def refusal(self, name, content, begins="This"):
        self.put(name, content)
        state = self.play(f"open {name}", 'until "pictureProblem":"' + begins, "state")[0]
        self.assert_fast(state)
        self.assertEqual((state["versions"], state["textureSize"]), (0, [0, 0]))
        return state["pictureProblem"], state["pictureDetail"]


class KindTest(PictureTest):
    def test_all_the_kinds_open_as_a_picture(self):
        for name, content, size in (("a.png", png(30, 20), [30, 20]), ("a.JPG", jpeg(40, 24), [40, 24]), ("a.jpeg", jpeg(24, 40), [24, 40]), ("a.gif", GIF, [1, 1]), ("a.bmp", bmp(30, 20), [30, 20]),
                                    ("a.webp", WEBP, [1, 1]), ("a.ico", ico(16, 48, 32), [48, 48]), ("a.tif", tiff(30, 20), [30, 20]), ("a.tiff", tiff(20, 30), [20, 30]), ("a.svg", SVG, [40, 20])):
            with self.subTest(name):
                if os.name != "nt" and name in ("a.webp", "a.tif", "a.tiff", "a.svg"):
                    kind = {"a.webp": "WebP", "a.svg": "SVG"}.get(name, "TIFF")
                    self.assertEqual(self.refusal(name, content, kind)[0], f"{kind} is not shown on Linux yet")
                    continue
                if name == "a.webp" and not reads_webp():
                    self.assertEqual(self.refusal(name, content, "Windows"), ("Windows cannot read WebP here", "It needs the WebP Image Extensions of the Microsoft Store"))
                    continue
                state = self.show(content, name=name)
                self.assertEqual((state["picture"], state["pictureSize"], state["pictureProblem"]), (name, size, ""))

    def test_photo_is_as_the_camera_was_held(self):
        self.assertEqual(self.show(jpeg(40, 24, turn=6), name="a.jpg")["pictureSize"], [24, 40])

    @on_windows
    def test_drawing_shows_its_text_and_goes_back(self):
        self.put("a.svg", SVG)
        shown, text, back = self.play("open a.svg", READY, "state", "key ctrl+shift+v", "wait 10", "state", "key ctrl+shift+v", READY, "state")
        self.assertEqual((shown["document"], shown["transparent"]), ("preview:a.svg", True))
        self.assertEqual((text["document"], text["lineText"]), ("a.svg", SVG))
        self.assertEqual(back["document"], "preview:a.svg")

    @on_windows
    def test_drawing_with_the_head_that_programs_write(self):
        head = '<?xml version="1.0"?>\n<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">\n'
        state = self.show(head + '<svg xmlns="http://www.w3.org/2000/svg" width="24px" height="12px"><circle r="5"/><text>Hi</text></svg>', name="a.svg")
        self.assertEqual(state["pictureSize"], [24, 12])
        self.assertIn("Shown without its text", state["pictureStatus"])

    def test_it_opens_from_everywhere(self):
        self.put("art/icon.png", png(30, 20))
        for steps in (["see side/art", 'click "side/art"', "see side/icon.png", 'click "side/icon.png"'], ["key ctrl+p", "wait 5", "type icon.png", "see icon.png", "key enter"]):
            with self.subTest(steps[0]):
                self.assertEqual(self.play(*steps, READY, "state")[-1]["document"], "art/icon.png")

    def test_an_agent_opens_it_and_reads_no_text(self):
        self.put("one.png", png(30, 20))
        editor = self.start()
        editor.open(path="one.png")
        with self.assertRaisesRegex(Exception, "is a picture"):
            editor.code(path="one.png")


class ZoomTest(PictureTest):
    def test_large_one_fits_and_small_one_keeps_its_size(self):
        large, small = self.show(png(4000, 1000)), self.show(png(16, 16))
        self.assertTrue(large["fits"] and small["fits"])
        self.assertLess(large["zoom"], 0.5)
        self.assertEqual(small["zoom"], 1)
        self.assertRegex(large["pictureStatus"], r"^4000 x 1000    [\d.]+ KB    [\d.]+%$")

    def test_click_goes_between_all_of_it_and_its_own_size(self):
        self.put("one.png", png(4000, 3000))
        own, all_of_it = self.play("open one.png", READY, "wait 3", 'click "Picture"', "wait 3", "state", 'click "Picture"', "wait 3", "state")
        self.assertEqual((own["zoom"], own["fits"]), (1, False))
        self.assertTrue(all_of_it["fits"])

    def test_click_on_a_small_one_makes_it_as_large_as_the_tab(self):
        state = self.show(png(16, 16), 'click "Picture"')
        self.assertGreaterEqual(state["zoom"], 16)

    def test_dragging_moves_it_and_is_no_click(self):
        state = self.show(png(4000, 3000), 'click "Picture"', "wait 3", 'drag "Picture" 700 300')
        self.assertEqual(state["zoom"], 1)
        self.assertNotEqual(state["place"], [0.5, 0.5])

    def test_wheel_with_ctrl_keeps_what_is_under_the_mouse(self):
        steps = ['click "Picture"', "wait 3", "move 700 400", "hold ctrl", "wheel 1", "wait 3", "wheel 1", "wait 3", "release ctrl"]
        own, larger = self.show(png(4000, 3000), 'click "Picture"', "move 700 400"), self.show(png(4000, 3000), *steps)
        self.assertEqual(larger["zoom"], 2)
        moved = [(a - b) * side for a, b, side in zip(larger["place"], own["place"], (4000, 3000), strict=True)]
        middle = [self.middle[0] - 700, self.middle[1] - 400]
        for by, away in zip(moved, middle, strict=True):
            self.assertAlmostEqual(by, -away * (1 - 1 / 2), delta=2)

    @property
    def middle(self):
        names = self.play("open one.png", READY, "names")[0]["names"]
        return next(each[2:] for each in names if each[1] == "Picture")

    def test_keys_are_for_the_picture_only_under_the_mouse(self):
        keys = ["key ctrl+=", "wait 3", "key ctrl+=", "wait 3"]
        over = self.show(png(16, 16), 'move "Picture"', "wait 3", *keys)
        self.assertEqual((over["zoom"], over["settings"].get("appearance.scale")), (2, None))
        beside = self.show(png(16, 16), "move 100 990", "wait 3", *keys)
        self.assertEqual(beside["zoom"], 1)
        self.assertGreater(beside["settings"]["appearance.scale"], 100)
        back = self.show(png(16, 16), 'move "Picture"', "wait 3", *keys, "key ctrl+-", "wait 3", "key ctrl+0", "wait 3")
        self.assertEqual((back["fits"], back["settings"].get("appearance.scale")), (True, None))

    def test_zoom_and_place_come_back_after_a_restart(self):
        self.put("one.png", png(4000, 3000))
        before = self.play_remembering("open one.png", READY, 'click "Picture"', "wait 3", 'drag "Picture" 700 300', "wait 5", "state")[0]
        after = self.play_remembering(READY, "wait 3", "state")[0]
        self.assertEqual((after["document"], after["zoom"]), ("one.png", 1))
        for now, then in zip(after["place"], before["place"], strict=True):
            self.assertAlmostEqual(now, then, delta=0.002)


NEXT, BEFORE, PAUSE, PLAY, COPY = (f'click "{name}"' for name in ("Next picture", "Previous picture", "Pause", "Play", "Copy the picture"))


class FolderOrderTest(PictureTest):
    """The arrows, from one picture of a folder to the next."""

    # Linux does not draw an .svg yet, so nothing there counts as shown.
    fourth, fourth_tab = ("art/d.svg", "preview:art/d.svg") if os.name == "nt" else ("art/d.bmp", "art/d.bmp")

    def walk(self, *steps, first="art/b.png"):
        """The names in the tab at the start and after each step."""
        turned = [each for i, step in enumerate(steps) for each in (step, f'until "versions":{i + 2}', "state")]
        states = self.play(f"open {first}", READY, "wait 3", "state", *turned)
        self.assertTrue(all(len(state["documents"]) == 1 for state in states))
        return [state["document"] for state in states]

    def put_folder(self):
        """In the order of the explorer: b, C, d and e. The others are no pictures, or in another folder."""
        for name in ("art/C.png", "art/e.png", "art/b.png", "art/a.txt", "art/deep/bb.png"):
            self.put(name, png(30, 20) if name.endswith("png") else "a")
        self.put(self.fourth, SVG if os.name == "nt" else png(30, 20))
        (self.folder / "art/cc.png").mkdir()

    def test_keys_go_on_and_back_and_round_the_end(self):
        self.put_folder()
        self.assertEqual(self.walk(*["key rightarrow"] * 4), ["art/b.png", "art/C.png", self.fourth_tab, "art/e.png", "art/b.png"])
        self.assertEqual(self.walk(*["key leftarrow"] * 2, "key rightarrow"), ["art/b.png", "art/e.png", self.fourth_tab, "art/e.png"])

    def test_buttons_do_the_same_while_the_mouse_is_there(self):
        self.put_folder()
        states = self.play("open art/b.png", READY, 'move "Picture"', "wait 5", NEXT, 'until "versions":2', "state", NEXT, 'until "versions":3', "state", BEFORE, 'until "versions":4', "state", "key rightarrow", 'until "versions":5', "state")
        self.assertEqual([state["document"] for state in states], ["art/C.png", self.fourth_tab, "art/C.png", self.fourth_tab])
        self.assertTrue(all(state["fits"] for state in states))  # a press on a button is none on the picture
        over, beside = self.play("open art/b.png", READY, 'move "Picture"', "wait 5", "names", "move 100 990", "wait 5", "names")
        self.assertEqual([[name[1] for name in state["names"] if name[1] == "Next picture"] for state in (over, beside)], [["Next picture"], []])

    def test_zoom_starts_again_with_each_one(self):
        self.put("a.png", png(4000, 3000))
        self.put("b.png", png(4000, 3000))
        state = self.play("open a.png", READY, 'click "Picture"', "wait 3", "key rightarrow", 'until "versions":2', "state")[0]
        self.assertEqual((state["document"], state["fits"]), ("b.png", True))

    def test_one_that_has_a_tab_comes_to_the_front(self):
        for name in ("a.png", "b.png", "c.png"):
            self.put(name, png(30, 20))
        there, on = self.play("open b.png", READY, "open a.png", READY, "key rightarrow", 'until "document":"b.png"', "wait 5", "state", "key rightarrow", 'until "document":"c.png"', "state")
        self.assertEqual(sorted(there["documents"]), ["a.png", "b.png"])
        self.assertEqual(sorted(on["documents"]), ["a.png", "c.png"])

    def test_past_a_broken_one_and_from_one_that_is_gone(self):
        self.put("a.png", png(30, 20))
        self.put("b.png", b"no picture")
        self.put("c.png", png(40, 20))
        broken, good = self.play("open a.png", READY, "key rightarrow", 'until "pictureProblem":"This file is not', "state", "key rightarrow", 'until "versions":2', "state")
        self.assertEqual((broken["document"], good["document"], good["pictureSize"]), ("b.png", "c.png", [40, 20]))
        gone = threading.Timer(4, (self.folder / "a.png").unlink)
        gone.start()
        self.addCleanup(gone.join)
        state = self.play("open a.png", READY, 'until "pictureProblem":"This file is not there', "key leftarrow", 'until "versions":2', "state")[0]
        self.assertEqual(state["document"], "c.png")

    def test_a_drawing_is_never_the_end(self):
        self.put("a.png", png(30, 20))
        self.put("b.svg", SVG)
        self.put("c.png", png(40, 20))
        drawing, after = self.play("open a.png", READY, "key rightarrow", 'until "document":"preview:b.svg"', "wait 20", "state", "key rightarrow", 'until "pictureSize":[40,20]', "state")
        self.assertEqual((drawing["document"], after["document"]), ("preview:b.svg", "c.png"))

    def test_the_only_one_stays(self):
        self.put("a.png", png(30, 20))
        state = self.play("open a.png", READY, "key rightarrow", "wait 20", "state")[0]
        self.assertEqual((state["document"], state["versions"]), ("a.png", 1))

    def test_arrows_with_other_keys_are_something_else(self):
        self.put("a.png", png(30, 20))
        self.put("b.png", png(30, 20))
        state = self.play("open a.png", READY, "key ctrl+rightarrow", "wait 10", "key shift+rightarrow", "wait 20", "state")[0]
        self.assertEqual(state["document"], "a.png")


class CopyTest(PictureTest):
    def test_key_and_button_copy(self):
        self.put("one.png", png(30, 20))
        states = self.play("open one.png", READY, "wait 3", "key ctrl+c", 'until "copies":1', "state", 'move "Picture"', "see Copy the picture", COPY, 'until "copies":2', "see Copied", "state", seconds=120)
        self.assertEqual([state["copies"] for state in states], [1, 2])
        self.assertTrue(states[1]["fits"])

    def test_a_large_one_does_not_hold_the_window(self):
        state = self.show(png(6000, 4000), "key ctrl+c", 'until "copies":1')
        print(f"copy of 24 million pixels: {state['slowestWork']} ms of the processor, {state['slowest']} ms in all")
        self.assert_fast(state)


class PasteTest(AgentTest, PictureTest):
    """Copied in its tab and pasted in a message."""

    def paste(self, content, *steps):
        self.put("one.png", content)
        self.scripts(t="say seen")
        done = self.play("open one.png", READY, "wait 3", "key ctrl+c", 'until "copies":1', "run agent.focus", "wait 5", *steps, extra=self.options())[-1]
        self.assertEqual(done["agentLast"], "seen")
        parts = self.parts(done["agentSession"])
        return [struct.unpack(">II", base64.b64decode(part["source"]["data"])[16:24]) for part in parts if part["type"] == "image"]

    def test_a_message_takes_a_copy(self):
        self.assertEqual(self.paste(png(30, 20), "type do t", "wait 5", "key ctrl+v", "see Pasted picture", SEND, ENDS, "state"), [(30, 20)])

    def test_a_message_sent_at_once_waits_for_its_picture(self):
        self.assertEqual(self.paste(png(6000, 4000), "type do t", "wait 5", "key ctrl+v", SEND, 'until "agentLast":"seen"', ENDS, "state"), [(1568, 1045)])


class MovingTest(PictureTest):
    def test_it_goes_round_and_space_stops_it(self):
        self.put("a.gif", blink(5, 5, 5))
        going, stopped, still, on = self.play("open a.gif", READY, 'until "steps">=7', "state", "key space", "wait 3", "state", "wait 400", "state", "key space", "wait 400", "state")
        self.assertEqual((going["moments"], going["round"], going["held"], going["paused"]), (3, 3, 3, False))
        self.assertIn("3 pictures", going["pictureStatus"])
        self.assertTrue(stopped["paused"])
        self.assertIn(f"Picture {stopped['moment'] + 1} of 3", stopped["pictureStatus"])
        self.assertEqual((still["steps"], still["moment"]), (stopped["steps"], stopped["moment"]))
        self.assertGreater(on["steps"], still["steps"])

    def test_buttons_stop_and_play(self):
        self.put("a.gif", blink(5, 5))
        stopped, going = self.play("open a.gif", READY, 'move "Picture"', "wait 5", PAUSE, "wait 3", "state", PLAY, "wait 3", "state")
        self.assertEqual((stopped["paused"], going["paused"], going["fits"]), (True, False, True))

    def test_webp_moves_too(self):
        if not reads_webp():
            self.skipTest("Windows cannot read WebP here")
        self.put("a.webp", MOVES)
        state = self.play("open a.webp", READY, 'until "steps">=4', "state")[0]
        self.assertEqual((state["pictureSize"], state["moments"], state["round"]), ([40, 20], 3, 3))

    def test_nothing_goes_on_behind_another_tab(self):
        self.put("a.gif", blink(2, 2, 2))
        self.put("b.gif", blink(2, 2, 2, 2))  # counts the time, because how long some frames take is up to the computer
        seen, other, back = (state["steps"] for state in self.play("open a.gif", 'until "round":3', "state", "open b.gif", 'until "steps">=60', "state", "open a.gif", "wait 3", "state"))
        self.assertGreaterEqual(other, 60)
        self.assertLess(back - seen, 30)

    def test_a_long_one_holds_only_a_few_of_its_pictures(self):
        """Together they would take 1.3 GB. Each one changes a small part of a large picture, so the file is small."""
        parts = [(0, 0, 8, 8, 1, 2, 1, None), *((i % 200 * 8, 100, 8, 8, 1 + i % 3, 2, 1, None) for i in range(1, 200))]
        self.put("long.gif", gif(1600, 1000, *parts))
        state = self.play("open long.gif", READY, 'until "steps">=12', "state")[0]
        self.assertEqual((state["moments"], state["pictureProblem"]), (200, ""))
        self.assertLessEqual(state["held"], 8)
        self.assert_fast(state)

    def test_one_that_is_too_large_to_play_is_shown_still(self):
        self.put("large.gif", gif(6000, 5000, (0, 0, 8, 8, 1, 2, 1, None), (9, 9, 8, 8, 2, 2, 1, None)))
        state = self.play("open large.gif", READY, "wait 20", "state")[0]
        self.assertEqual((state["pictureSize"], state["moments"], state["steps"], state["held"]), ([6000, 5000], 2, 0, 0))
        self.assertIn("Shown still", state["pictureStatus"])

    @unittest.skipIf(os.name == "nt", "Windows reads it with its own program")
    def test_parts_that_are_far_larger_than_the_picture_take_no_memory(self):
        """Each one says that it has 9000 x 9000, which would be 324 MB, in a small file."""
        part = b"\x21\xf9\x04\x04\x02\0\0\0\x2c" + struct.pack("<HHHHB", 0, 0, 9000, 9000, 0) + b"\x02\x02\x0c\x0a\0"
        self.put("b.txt", "b")
        self.put("a.gif", gif(8, 8, (0, 0, 8, 8, 1, 2, 1, None))[:-1] + part * 6 + b"\x3b")
        most = []
        for name in ("b.txt", "a.gif"):
            editor = self.start(remembers=False)
            editor.open(path=name)
            editor.window_input(steps=["wait 300"])
            most.append(int(re.search(r"VmHWM:\s*(\d+)", Path(f"/proc/{editor.process}/status").read_text(encoding="utf-8"))[1]))
        self.assertLess(most[1] - most[0], 100_000, "KB for a picture of 8 x 8")

    def test_the_file_changes_while_it_plays(self):
        file = self.put("a.gif", blink(2, 2, 2))
        writer = threading.Timer(4, lambda: file.write_bytes(blink(2, 2, 2, 2, 2, size=(50, 40))))
        writer.start()
        self.addCleanup(writer.join)
        state = self.play("open a.gif", 'until "versions":2', 'until "round":5', "state")[0]
        self.assertEqual((state["pictureSize"], state["moments"]), ([50, 40], 5))

    def test_it_plays_again_after_the_card_was_reset(self):
        self.put("a.gif", blink(2, 2, 2))
        state = self.play("open a.gif", 'until "steps">=3', "lose-card", 'until "versions":2', 'until "round":3', "state")[0]
        self.assertEqual(state["pictureProblem"], "")


PROBE = ROOT / f"zig-out/tests/pictures-{os.getpid()}"  # each class runs in a process of its own
LETTERS = {"ff0000ff": "R", "00ff00ff": "G", "0000ffff": "B", "c80000ff": "R", "00000000": "."}


class PixelTest(unittest.TestCase):
    """What the pictures are made of, read by a program of its own that has no window."""

    @classmethod
    def setUpClass(cls):
        PROBE.mkdir(parents=True, exist_ok=True)
        cls.addClassCleanup(shutil.rmtree, PROBE)
        sources = ["tests/picture_probe.cpp", "tests/picture_copy_probe.cpp", "src/platform/read_picture.cpp", "src/platform/clipboard.cpp"]
        options = ["-target", "x86_64-windows-gnu", "-DUNICODE", "-D_UNICODE", "-DNOMINMAX", "-DWIN32_LEAN_AND_MEAN", "-ld2d1", "-lole32", "-luser32", "-lshell32"]
        if os.name != "nt":
            sources = [source.replace(".cpp", "_linux.cpp") if "probe.cpp" not in source or "copy" in source else source for source in sources]
            sources += [f"src/platform/{name}.cpp" for name in ("gif_linux", "ico_linux", "files_linux", "stb")]
            options = ["-isystem", "thirdparty/stb", *subprocess.run(["pkg-config", "--cflags", "--libs", "glfw3", "x11", "xcb"], capture_output=True, encoding="utf-8", check=True).stdout.split()]
        subprocess.run([zig(), "c++", "-std=c++23", "-O1", "-Isrc", "-Itests", "-isystem", "thirdparty/nlohmann", *sources, *options, "-o", PROBE / "probe.exe"], cwd=ROOT, check=True)

    def ask(self, what, content, *arguments, screen=()):
        file = PROBE / "picture"
        file.write_bytes(content)
        done = subprocess.run([*screen, PROBE / "probe.exe", what, file, *map(str, arguments)], capture_output=True, encoding="utf-8", check=True, timeout=60)
        return json.loads(done.stdout)

    def rows(self, rows):
        return ["".join(LETTERS.get(row[at:at + 8], "?") for at in range(0, len(row), 8)) for row in rows]

    def play(self, content, steps):
        """Which picture, its time, and the letters of its rows."""
        shown = self.ask("play", content, steps)
        return shown["count"], [(at, time, self.rows(rows)) for at, time, rows in shown["shown"]]

    def test_parts_of_a_gif_are_put_together(self):
        content = gif(6, 2, (0, 0, 6, 2, 1, 10, 1, None), (1, 0, 2, 1, lambda x, _: 2 if x else 0, 30, 3, 0), (3, 0, 2, 1, 3, 5, 2, None), (5, 1, 1, 1, 2, 0, 1, None))
        first, second, third, fourth = (0, 100, ["RRRRRR", "RRRRRR"]), (1, 300, ["RRGRRR", "RRRRRR"]), (2, 50, ["RRRBBR", "RRRRRR"]), (3, 100, ["RRR..R", "RRRRRG"])
        self.assertEqual(self.play(content, 6), (4, [first, second, third, fourth, first, second]))

    def test_gif_starts_clear_where_its_first_picture_is_not(self):
        count, shown = self.play(gif(4, 2, (1, 1, 2, 1, 1, 10, 2, None), (0, 0, 1, 1, 3, 10, 1, None)), 2)
        self.assertEqual((count, [rows for _, _, rows in shown]), (2, [["....", ".RR."], ["B...", "...."]]))

    def test_part_over_the_edge_is_cut(self):
        shown = self.play(gif(3, 2, (0, 0, 3, 2, 1, 10, 1, None), (2, 1, 5, 5, 2, 10, 3, None), (9, 9, 5, 5, 3, 10, 2, None), (0, 0, 1, 1, 3, 10, 1, None)), 4)[1]
        self.assertEqual([rows for _, _, rows in shown], [["RRR", "RRR"], ["RRR", "RRG"], ["RRR", "RRR"], ["BRR", "RRR"]])

    def test_what_a_damaged_gif_still_has_goes_round(self):
        whole = gif(2, 1, (0, 0, 2, 1, 1, 10, 1, None), (0, 0, 2, 1, 2, 10, 1, None), (0, 0, 1, 1, 3, 10, 1, None))
        at = whole.rindex(b"\x2c")
        lies = whole[:at + 5] + b"\xff\xff\xff\xff" + whole[at + 9:]  # it says that it has 65535 x 65535 pixels
        count, shown = self.play(lies, 5)
        self.assertEqual((count, [at for at, _, _ in shown]), (2, [0, 1, 0, 1, 0]))
        for end in range(13, len(whole)):
            with self.subTest(end=end):
                self.ask("play", whole[:end], 4)
                self.ask("read", whole[:end], 2)

    def test_screen_of_a_gif_that_no_computer_has_room_for(self):
        self.assertEqual(self.ask("read", gif(65535, 65535, (0, 0, 1, 1, 1, 10, 1, None), (0, 0, 1, 1, 2, 10, 1, None)), 0)["problem"], "This picture is too large to show")

    @unittest.skipUnless(shutil.which("xvfb-run"), "the clipboard of the person is left alone, and there is no xvfb-run for another one")
    def test_clipboard_of_linux(self):
        size = 512 * 682 * 3  # of noise, which no PNG makes smaller, so that it goes in parts
        large = b"BM" + struct.pack("<IHHI", 54 + size, 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, 512, 682, 1, 24, 0, 0, 0, 0, 0, 0) + os.urandom(size)
        files = ["/tmp/with space/100% ação.txt", "/tmp/b"]
        for content in (png(3, 2, (10, 20, 30, 128)), large):
            said = self.ask("copy", content, screen=("xvfb-run", "-a"))
            self.assertEqual(said, {"given": True, "back": True, "twice": True, "copies": True, "copied": [{"files": files, "cut": False}] * 2, "cuts": True,
                                    "cut": [{"files": files, "cut": True}, {"files": [], "cut": False}], "noPicture": True})

    def test_webp_is_whole_at_each_step(self):
        if not reads_webp():
            self.skipTest("Windows cannot read WebP here")
        count, shown = self.play(MOVES, 4)
        self.assertEqual((count, [time for _, time, _ in shown]), (3, [100, 300, 50, 100]))
        self.assertEqual([rows[6] for _, _, rows in shown], ["R" * 9 + "." * 31, "." * 10 + "G" * 9 + "." * 21, "." * 20 + "B" * 9 + "." * 11, "R" * 9 + "." * 31])

    def test_one_of_them_is_read_for_a_copy(self):
        content = gif(3, 1, *((i, 0, 1, 1, i + 1, 10, 1, None) for i in range(3)))
        self.assertEqual([self.rows(self.ask("read", content, i)["rows"]) for i in (0, 1, 2, 9)], [["R.."], ["RG."], ["RGB"], ["RGB"]])

    @on_windows
    def test_copy_comes_back_the_same(self):
        content = gif(3, 2, (0, 0, 3, 2, lambda x, y: (x + y) % 4, 10, 1, None))
        rows = self.ask("read", content, 0)["rows"]
        copied = self.ask("copy", content)
        for way in ("png", "bmp"):
            with self.subTest(way):
                self.assertEqual({name: copied[way][name] for name in ("given", "bitmap", "dib", "problem", "rows")}, {"given": True, "bitmap": True, "dib": True, "problem": "", "rows": rows})
        self.assertEqual((copied["held"], copied["again"]), (True, True))

    @on_windows
    def test_copy_arrives_after_a_program_that_hung(self):
        """Windows waits until the one that copied before heard that its copy is gone, so the editor copies outside of its window."""
        copied = self.ask("hung", png(3, 2), 500)
        self.assertEqual((copied["owned"], copied["given"], copied["copied"]["rows"]), (True, True, ["c83c3cff" * 3] * 2), copied)

    @on_windows
    def test_copy_keeps_what_is_seen_through(self):
        copied = self.ask("copy", png(2, 1, (10, 20, 30, 128)))
        self.assertEqual(copied["png"]["rows"], ["0a141e80" * 2])


class DiskTest(PictureTest):
    """An editor that stays open while somebody else writes the file. What it shows is read in its status bar."""

    def open(self, content):
        self.file = self.put("one.png", content)
        self.editor = self.start()
        self.editor.open(path="one.png")

    def wait_status(self, start):
        def look():
            names = [item[0] for panel in self.editor.window()["panels"].values() for item in panel]
            return next((name for name in names if name.startswith(start)), None)
        return wait_until(look, 30, f"the status bar never said {start}")

    def test_it_changes_with_the_file_at_the_same_zoom(self):
        file = self.put("one.png", png(2000, 2000))
        writer = threading.Timer(6, lambda: file.write_bytes(png(3000, 2000, (60, 200, 60))))
        writer.start()
        self.addCleanup(writer.join)
        before, after = self.play("open one.png", READY, 'click "Picture"', "wait 3", "state", 'until "versions":2', "state")
        self.assertEqual((before["pictureSize"], before["zoom"]), ([2000, 2000], 1))
        self.assertEqual((after["pictureSize"], after["zoom"], after["place"]), ([3000, 2000], 1, before["place"]))

    def test_the_old_one_stays_while_the_new_one_is_written(self):
        self.open(png(300, 200))
        self.wait_status("300 x 200")
        whole = png(500, 400, (60, 200, 60, 128))
        with self.file.open("wb") as file:
            file.write(whole[:60])
            file.flush()
            time.sleep(1.2)
            self.assertTrue(self.wait_status("300 x 200"))
            file.write(whole[60:])
        self.wait_status("500 x 400")

    def test_who_writes_the_file_is_not_held(self):
        self.open(png(4000, 4000))
        for side in range(3000, 3010):
            new = self.put("new.png", png(side, side))
            wait_until(lambda new=new: self.replace(new), 2, "the editor held the file")
        self.wait_status("3009 x 3009")

    def replace(self, new):
        try:
            os.replace(new, self.file)
        except PermissionError:
            return False
        return True

    def test_memory_goes_back_with_the_tab(self):
        self.put("two.txt", "two")
        self.open(png(8000, 6000))  # 192 MB of pixels
        self.wait_status("8000 x 6000")
        opened = self.memory()
        self.editor.close_document(path="one.png")
        self.editor.open(path="two.txt")
        wait_until(lambda: self.memory() < opened - (192 << 20), 20, "the memory of the picture never went back")

    def memory(self):
        """Memory that only this editor has, in bytes."""
        if os.name != "nt":
            told = Path(f"/proc/{self.editor.process}/status").read_text(encoding="ascii")
            return sum(int(line.split()[1]) << 10 for line in told.splitlines() if line.startswith(("RssAnon", "VmSwap")))
        class Counters(ctypes.Structure):
            _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD), *((name, ctypes.c_size_t) for name in ("peak", "working", "a", "b", "c", "d", "paged", "peakPaged"))]
        kernel = ctypes.WinDLL("kernel32")
        kernel.OpenProcess.restype = wintypes.HANDLE
        handle = wintypes.HANDLE(kernel.OpenProcess(0x1000, False, self.editor.process))
        counters = Counters(ctypes.sizeof(Counters))
        self.assertTrue(kernel.K32GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.size))
        kernel.CloseHandle(handle)
        return counters.paged


class BrokenTest(PictureTest):
    def test_what_is_no_picture_says_so(self):
        for name, content, problem in (("empty.png", b"", "This file is empty"), ("words.png", b"Some words", "This file is not a picture"), ("words.svg", b"Some words", "This file is not a picture"),
                                       ("half.png", png(300, 200)[:60], "This picture is not complete"), ("half.jpg", jpeg(400, 200)[:200], "This picture is not complete"),
                                       ("odd.png", png(300, 200).replace(b"IHDR", b"IHDX"), "This picture is damaged"), *([("open.svg", SVG[:70].encode() + b">", "This drawing is damaged")] if os.name == "nt" else [])):
            with self.subTest(name):
                self.assertEqual(self.refusal(name, content)[0], problem)

    def test_picture_with_the_name_of_another_kind_is_shown(self):
        self.assertEqual(self.show(png(30, 20), name="one.jpg")["pictureSize"], [30, 20])

    def test_one_of_200_megapixels_is_refused_before_it_is_read(self):
        problem, detail = self.refusal("huge.png", png(20000, 10000, bits=1))
        self.assertEqual(problem, "This picture is too large to show")
        self.assertIn("20000 x 10000", detail)

    def test_one_that_is_longer_than_the_card_takes(self):
        state = self.show(png(400, 20000))
        self.assertEqual((state["pictureSize"], state["textureSize"]), ([400, 20000], [327, 16384]))

    @on_windows
    def test_drawing_with_too_many_parts_inside_of_each_other(self):
        self.assertEqual(self.refusal("deep.svg", '<svg xmlns="http://www.w3.org/2000/svg">' + "<g>" * 100000 + "</g>" * 100000 + "</svg>")[0], "This drawing cannot be shown")


if __name__ == "__main__":
    unittest.main()
