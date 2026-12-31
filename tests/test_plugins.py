"""Checks the plugins of a folder: made, added, allowed, run, broken and removed.

Build first (zig build), then: python scripts/test.py plugins
"""
import ctypes
from ctypes import wintypes
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import os
from pathlib import Path
import re
import threading
import time
import unittest
import zipfile

from editor import ROOT, FolderTest, nexteditor, wait_until

PLUGINS = ".nexteditor/plugins"
MANIFEST = "plugin.json"


def plugin_zip(id, folder="", manifest=None, entry="main.py", code="editor.log('it runs')\n", **more):
    """A plugin as the .zip that a person makes, or with everything in one folder as GitHub sends it."""
    about = {"id": id, "name": id.title(), "description": "Made by a check", "version": "2.1.0", "entry": entry, **more} if manifest is None else manifest
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as file:
        file.writestr(folder + MANIFEST, json.dumps(about))
        file.writestr(folder + entry, code)
    return data.getvalue()


class PluginBase(FolderTest):
    """What the classes here share. It has no test of its own."""

    def put(self, files, id="try", folder=None, **about):
        """Writes a plugin into the open folder, as git would."""
        manifest = {"id": id, "name": id.title(), "description": "For a check", "version": "1.0.0", "entry": "main.py", **about}
        path = f"{PLUGINS}/{folder or id}"
        self.write(f"{path}/{MANIFEST}", json.dumps(manifest))
        for name, text in files.items():
            self.write(f"{path}/{name}", text)
        return self.folder / path

    def allow(self, *ids, isOn=True, permissions=()):
        """What the person decided on this computer."""
        self.store.mkdir(exist_ok=True)
        said = {"on": isOn, "permissions": list(permissions)} if permissions else isOn
        self.allowed().write_text(json.dumps({(self.folder / PLUGINS / id).as_posix(): said for id in ids}), encoding="utf-8")

    def allowed(self):
        return self.store / "allowed-plugins.json"

    def start_with(self, files, id="try", extra=(), **about):
        self.put(files, id, **about)
        self.allow(id, permissions=about.get("permissions", ()))
        ed = self.start(*extra)
        self.wait_for(ed, "running", id)
        return ed

    def plugin(self, ed, id="try"):
        return {plugin["id"]: plugin for plugin in ed.plugins()}.get(id)

    def wait_for(self, ed, state, id="try"):
        def look():
            plugin = self.plugin(ed, id)
            if plugin and plugin["state"] == "failed" and state != "failed":
                self.fail(plugin["error"])
            return plugin if plugin and plugin["state"] == state else None
        return wait_until(look, 40, f"{id} was never {state}")

    def github(self, answers=None):
        """The arguments of an editor for which GitHub is a server of this computer."""
        class Server(FakeGitHub):
            ANSWERS = FakeGitHub.ANSWERS if answers is None else answers
            asked = self.asked = []

        server = ThreadingHTTPServer(("127.0.0.1", 0), Server)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        return ["--github", f"http://127.0.0.1:{server.server_port}"]

    def wait_message(self, ed, text):
        return wait_until(lambda: next((str(message) for message in ed.log()["messages"] if text in str(message)), None), 30, f"The log never said {text}")

    def quick(self, ed, calls=30):
        """The longest time of an answer of the editor, which takes calls between two frames."""
        longest = 0
        for _ in range(calls):
            start = time.monotonic()
            ed.status()
            longest = max(longest, time.monotonic() - start)
        self.assertLess(longest, 1)


def memory_of(ed):
    """Memory that only this editor has, in bytes."""
    if os.name != "nt":
        told = Path(f"/proc/{ed.process}/status").read_text(encoding="ascii")
        return sum(int(line.split()[1]) << 10 for line in told.splitlines() if line.startswith(("RssAnon", "VmSwap")))
    class Counters(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD), *((name, ctypes.c_size_t) for name in ("peak", "working", "a", "b", "c", "d", "paged", "peakPaged"))]
    kernel = ctypes.WinDLL("kernel32")
    kernel.OpenProcess.restype = wintypes.HANDLE
    handle = wintypes.HANDLE(kernel.OpenProcess(0x1000, False, ed.process))
    counters = Counters(ctypes.sizeof(Counters))
    kernel.K32GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.size)
    kernel.CloseHandle(handle)
    return counters.paged


class PluginPermissionTest(PluginBase):
    CODE = {"main.py": "editor.log('it ran')\neditor.command(id='try.it', title='Try it', run=lambda: editor.log('pressed'))\n"}

    def test_plugin_that_came_with_the_folder_waits_for_the_person(self):
        self.put(self.CODE)
        ed = self.start()
        self.assertEqual((self.plugin(ed)["state"], self.plugin(ed)["commands"]), ("waiting", []))
        self.wait_message(ed, "waits for you to allow it")
        self.assertNotIn("it ran", str(ed.log()))
        with self.assertRaisesRegex(nexteditor.EditorError, "There is no command try.it"):
            ed.command("try.it")

    def test_the_person_allows_it_and_it_is_remembered(self):
        self.put(self.CODE)
        before, after = self.play_remembering("run tools.plugins", "wait 5", "state", 'click "Allow and start"', 'until "try":"running"', "state")
        self.assertEqual((before["plugins"], after["plugins"]), ({"try": "waiting"}, {"try": "running"}))
        self.assertEqual(json.loads(self.allowed().read_text(encoding="utf-8")), {(self.folder / PLUGINS / "try").as_posix(): True})
        self.assertEqual(self.play_remembering('until "try":"running"', "state")[0]["plugins"], {"try": "running"})

    def test_off_stays_off(self):
        self.put(self.CODE)
        self.allow("try")
        turned = self.play_remembering('until "try":"running"', "run tools.plugins", "wait 5", 'click "Turn off"', 'until "try":"off"', "state")[0]
        self.assertEqual(turned["plugins"], {"try": "off"})
        self.assertEqual(self.play_remembering("wait 60", "state")[0]["plugins"], {"try": "off"})
        self.play_remembering("run tools.plugins", "wait 5", 'click "Turn on"', 'until "try":"running"')

    def test_nothing_starts_when_the_person_does_not_want(self):
        self.put(self.CODE)
        self.allow("try")
        self.assertEqual(self.play_remembering("wait 60", "state", extra=["--set", "plugins.start=false"])[0]["plugins"], {"try": "off"})


class PluginRunTest(PluginBase):
    CODE = """
import nexteditor
import parts.words

def loud():
    path = next(document["path"] for document in editor.call("documents") if document.get("inFront"))
    text = editor.call("code", path=path)["text"].rstrip("\\n")
    editor.call("change_code", path=path, text=parts.words.loud(text), label="Louder")

def caught():
    try:
        editor.call("open", path="none.txt")
    except nexteditor.EditorError as problem:
        editor.warn(f"caught: {problem}")

editor.command(id="try.loud", title="Louder", detail="All in capital letters", run=loud)
editor.command(id="try.caught", title="Caught", run=caught)
print("printed", editor.folder)
"""
    PARTS = {"parts/words.py": "def loud(text):\n    return text.upper()\n"}

    def test_command_with_a_file_of_its_own_and_calls(self):
        self.write("a.txt", "red\n")
        ed = self.start_with({"main.py": self.CODE, **self.PARTS})
        self.assertEqual([command for command in ed.commands() if command.get("plugin")],
                         [{"id": "try.loud", "title": "Louder", "detail": "All in capital letters", "plugin": "try"}, {"id": "try.caught", "title": "Caught", "detail": "", "plugin": "try"}])
        ed.open(path="a.txt")
        ed.command("try.loud")
        wait_until(lambda: ed.status()["undo"] == "Louder")
        self.assertEqual(ed.read("a.txt"), "RED\n")
        ed.undo()
        self.assertEqual(ed.read("a.txt"), "red\n\n")
        self.assertEqual(list((self.folder / PLUGINS / "try").rglob("__pycache__")), [])

    def test_refusal_reaches_the_plugin_and_it_goes_on(self):
        ed = self.start_with({"main.py": self.CODE, **self.PARTS})
        self.wait_message(ed, "printed")
        ed.command("try.caught")
        self.assertIn("There is no file none.txt", self.wait_message(ed, "caught: "))
        self.assertEqual(self.plugin(ed)["state"], "running")

    def test_taken_id_is_left_out(self):
        ed = self.start_with({"main.py": "editor.command(id='edit.undo', title='Fake', run=print)\neditor.command(id='mine', title='Mine', run=print)\n"})
        self.assertEqual(self.plugin(ed)["commands"], ["mine"])
        self.wait_message(ed, "The command edit.undo was left out")

    def test_command_runs_from_the_palette(self):
        self.write("a.txt", "a\n")
        self.put({"main.py": "editor.command(id='try.it', title='Greet everybody', run=lambda: editor.call('open', path='a.txt'))\n"})
        self.allow("try")
        self.play_remembering('until "try":"running"', "key ctrl+shift+p", "wait 5", "type greet every", "see Greet everybody", "key enter", 'until "document":"a.txt"')

    def test_panel_draws_and_answers(self):
        self.write("a.txt", "a\n")
        self.put({"main.py": """
def draw(ui):
    if ui.button("Press here"):
        editor.call("open", path="a.txt")
    ui.text("some words")
    ui.value("Count", 3)
    ui.slider("Size", 5, 0, 10)

editor.panel(title="Numbers", draw=draw)
"""})
        self.allow("try")
        self.play_remembering('until "try":"running"', "wait 5", 'click "##title/Tools"', "wait 5", 'click "Numbers"', "see Press here", 'click "Press here"', 'until "document":"a.txt"')


class PluginFailTest(PluginBase):
    def test_error_names_the_file_and_the_line(self):
        cases = [({"main.py": "x = 1\nraise ValueError('broken')\n"}, "main.py", "main.py:2: ValueError: broken"),
                 ({"main.py": "import other\nother.fail()\n", "other.py": "def fail():\n    return 1 / 0\n"}, "main.py", "other.py:2: ZeroDivisionError"),
                 ({"main.py": "x = 1\nif x\n"}, "main.py", "main.py:2: SyntaxError"),
                 ({"main.py": "import part\n", "part.py": "\n\nx = (\n"}, "main.py", "part.py:3: SyntaxError"),
                 ({"main.py": "import nothing_like_it\n"}, "main.py", "main.py:1: ModuleNotFoundError"),
                 ({"main.py": "import os\nos._exit(7)\n"}, "main.py", "The process ended with code 0x00000007"),
                 ({}, "gone.py", "names gone.py, which is not there")]
        for index, (files, entry, _) in enumerate(cases):
            self.put(files, f"try{index}", entry=entry)
        self.allow(*(f"try{index}" for index in range(len(cases))))
        ed = self.start()
        for index, (_, _, text) in enumerate(cases):
            with self.subTest(text=text):
                error = self.wait_for(ed, "failed", f"try{index}")["error"]
                self.assertIn(f"{PLUGINS}/try{index}/{text}" if ".py:" in text else text, error)

    def test_error_in_a_command_opens_at_its_line(self):
        self.put({"main.py": "def fail():\n    return 1 / 0\n\n\neditor.command(id='try.fail', title='Fail', run=fail)\n"})
        self.allow("try")
        state = self.play_remembering('until "try":"running"', "run try.fail", 'until "try":"failed"', "run tools.plugins", "wait 5", 'click "Open code"', "wait 10", "state")[0]
        self.assertEqual((state["document"], state["line"]), (f"{PLUGINS}/try/main.py", 2))

    def test_saved_file_starts_it_again(self):
        self.put({"main.py": "import part\n", "part.py": "nonsense(\n"})
        self.allow("try")
        ed = self.start()
        self.wait_for(ed, "failed")
        self.write(f"{PLUGINS}/try/part.py", "x = 1\n")  # as another program does
        wait_until(lambda: self.plugin(ed)["state"] == "running", 40, "it never started again")
        ed.change_code(path=f"{PLUGINS}/try/main.py", text="import part\neditor.command(id='fixed', title='Fixed', run=print)\n", save=True)
        wait_until(lambda: self.plugin(ed)["state"] == "running" and self.plugin(ed)["commands"] == ["fixed"], 40, "it never started again")
        self.write(f"{PLUGINS}/try/notes.txt", "data of the plugin")
        time.sleep(1.5)  # it looks at the folders once a second
        self.assertEqual(sum("Try is running" in str(message) for message in ed.log()["messages"]), 2)

    def test_endless_loop_is_ended(self):
        self.put({"main.py": "def hang():\n    while True: pass\n\n\neditor.command(id='hang', title='Hang', run=hang)\n"})
        self.allow("try")
        ed = self.start("--set", "plugins.patience=1")
        self.wait_for(ed, "running")
        ed.command("hang")
        self.assertIn("No answer for 1 s, so it was ended", self.wait_for(ed, "failed")["error"])
        self.assertEqual(ed.status()["process"], ed.process)

    def test_folder_that_leaves_takes_the_plugin_out(self):
        folder = self.put({"main.py": "editor.log('x')\n"})
        self.put({"main.py": "editor.log('y')\n"}, folder="zcopy")
        self.allow("try", "zcopy")
        ed = self.start()
        self.wait_message(ed, "has the same id")
        self.assertEqual([plugin["path"] for plugin in ed.plugins()], [f"{PLUGINS}/try/main.py"])
        self.wait_for(ed, "running")
        for file in folder.iterdir():
            file.unlink()
        wait_until(lambda: (plugin := self.plugin(ed)) and "/zcopy/" in plugin["path"], 20, "the other one never took its place")


class PluginEventTest(PluginBase):
    """What happens in the editor reaches a plugin that may know it, and no plugin holds the editor up."""
    BOTH = {"permissions": ["files", "text"]}
    TELL = "for event in ({}):\n    editor.on(event, lambda path, event=event: print(f'{{event}} {{path}}'))\n"

    def said(self, ed, id="Try"):
        return [message.split(f" {id}: ", 1)[1] for message in ed.log()["messages"] if f" {id}: " in message]

    def wait_said(self, ed, *lines):
        for line in lines:
            wait_until(lambda line=line: line in self.said(ed), 20, f"it never said {line}, only this: {self.said(ed)}")

    def test_each_event_with_its_file(self):
        self.write("a.txt", "one\n")
        ed = self.start_with({"main.py": self.TELL.format("'open', 'close', 'save', 'document', 'selection'")}, **self.BOTH)
        ed.open(path="a.txt")
        self.wait_said(ed, "open a.txt", "document a.txt")
        ed.replace("a.txt", "one", "two")
        self.wait_said(ed, "selection a.txt")
        ed.save()
        self.wait_said(ed, "save a.txt")
        ed.close_document(path="a.txt")
        self.wait_said(ed, "close a.txt", "document None")
        self.assertEqual(self.plugin(ed)["state"], "running")

    def test_without_the_permission_it_stops_at_the_line(self):
        cases = [("open", [], 'needs "permissions": ["files"] in plugin.json'), ("save", ["text"], '["files"]'), ("selection", ["files"], '["text"]'),
                 ("frame", ["files", "text"], "There is no event frame for plugins"), ("opened", [], "There are: open, close, save, document, selection, unload")]
        for index, (event, permissions, _) in enumerate(cases):
            self.put({"main.py": f"\neditor.on('{event}', print)\n"}, f"try{index}", permissions=permissions)
        self.store.mkdir(exist_ok=True)
        self.allowed().write_text(json.dumps({(self.folder / PLUGINS / f"try{index}").as_posix(): {"on": True, "permissions": case[1]} for index, case in enumerate(cases)}), encoding="utf-8")
        ed = self.start()
        for index, (event, _, text) in enumerate(cases):
            with self.subTest(event=event):
                error = self.wait_for(ed, "failed", f"try{index}")["error"]
                self.assertIn(f"{PLUGINS}/try{index}/main.py:2: ", error)
                self.assertIn(text, error)

    def test_one_that_goes_around_the_check_is_told_nothing(self):
        self.write("a.txt", "one\n")
        ed = self.start_with({"main.py": "import sys\nfor event in ('open', 'selection'):\n    editor._listeners[event] = [print]\n    sys.modules['__main__'].emit('on', event)\n"}, permissions=["text"])
        ed.open(path="a.txt")
        ed.replace("a.txt", "one", "two")
        self.wait_said(ed, "a.txt")
        self.assertEqual(set(self.said(ed)), {"a.txt"})
        self.assertEqual(self.plugin(ed)["state"], "running")
        self.put({"main.py": "import sys\neditor._listeners['open'] = [print]\nsys.modules['__main__'].emit('on', 'open')\neditor.command(id='late', title='Late', run=lambda: print('late'))\n"}, permissions=["text"])
        wait_until(lambda: self.plugin(ed)["commands"] == ["late"] and self.plugin(ed)["state"] == "running", 40, "it never started again")
        before = len(self.said(ed))
        self.write("b.txt", "b\n")
        ed.open(path="b.txt")
        time.sleep(0.5)
        ed.command("late")
        self.wait_said(ed, "late")
        self.assertEqual(self.said(ed)[before:], ["late"])

    def test_a_slow_one_holds_nothing_and_hears_of_much_writing_once(self):
        self.write("a.txt", "0\n")
        ed = self.start_with({"main.py": """
import time
times = 0
def moved(path):
    global times
    times += 1
    print(f"moved {times}")
    time.sleep(2)
editor.on("selection", moved)
"""}, **self.BOTH)
        ed.open(path="a.txt")
        ed.replace("a.txt", "0", "1")
        self.wait_said(ed, "moved 1")
        start = time.monotonic()
        for number in range(1, 21):
            ed.replace("a.txt", str(number), str(number + 1))
        self.quick(ed)
        self.assertLess(time.monotonic() - start, 1.9)
        self.wait_said(ed, "moved 2")
        time.sleep(2.5)
        self.assertEqual(self.said(ed), ["moved 1", "moved 2"])

    def test_one_that_fails_or_never_answers_is_ended(self):
        self.write("a.txt", "a\n")
        self.put({"main.py": "def told(path):\n    return 1 / 0\n\neditor.on('open', told)\n"}, "breaks", permissions=["files"])
        self.put({"main.py": "def told(path):\n    while True: pass\n\neditor.on('open', told)\n"}, "hangs", permissions=["files"])
        self.allow("breaks", "hangs", permissions=["files"])
        ed = self.start("--set", "plugins.patience=1")
        self.wait_for(ed, "running", "breaks"), self.wait_for(ed, "running", "hangs")
        ed.open(path="a.txt")
        self.quick(ed)
        self.assertIn("breaks/main.py:2: ZeroDivisionError", self.wait_for(ed, "failed", "breaks")["error"])
        self.assertIn("No answer for 1 s", self.wait_for(ed, "failed", "hangs")["error"])

    def test_the_old_one_says_goodbye_before_the_new_one_starts(self):
        code = """
import time
from pathlib import Path
file = Path(editor.folder).parent.parent / "words.txt"
print("found " + (file.read_text() if file.is_file() else "nothing"))
def leave():
    time.sleep(0.3)
    file.write_text("words of {}")
    print("goodbye of {}")
editor.on("unload", leave)
"""
        ed = self.start_with({"main.py": code.replace("{}", "one")})
        self.wait_said(ed, "found nothing")
        self.write(f"{PLUGINS}/try/main.py", code.replace("{}", "two"))
        self.wait_said(ed, "goodbye of one", "found words of one")
        self.write(f"{PLUGINS}/try/main.py", "import time\neditor.on('unload', lambda: time.sleep(60))\nprint('third')\n")
        self.wait_said(ed, "goodbye of two", "third")
        self.write(f"{PLUGINS}/try/main.py", "print('fourth')\n")
        self.quick(ed)
        self.wait_said(ed, "fourth")  # the third one had its second

    def test_goodbye_when_it_is_turned_off(self):
        self.put({"main.py": "editor.on('unload', lambda: print('goodbye'))\n"})
        self.allow("try")
        self.play_remembering('until "try":"running"', "run tools.plugins", "wait 5", 'click "Turn off"', 'until "log":"goodbye"')


class PluginStatusTest(PluginBase):
    """The text of a plugin in the status bar."""

    def test_it_shows_answers_a_click_and_goes_away(self):
        self.put({"main.py": """
def press():
    editor.log("pressed")
    editor.status("Pressed", run=leave)
def leave():
    editor.status("")
    editor.log("gone")
editor.status("12 words", "Words of the file", press)
"""})
        self.allow("try")
        texts = [self.texts(state) for state in self.play_remembering('until "try":"running"', "see 12 words", "names", 'click "##status/12 words"', 'until "log":"pressed"', "see Pressed", "names",
                                                                      'click "##status/Pressed"', 'until "log":"gone"', "wait 5", "names")]
        self.assertEqual([[text for text in ("12 words", "Pressed") if text in each] for each in texts], [["12 words"], ["Pressed"], []])

    def test_long_ones_are_cut_and_leave_room_for_the_rest(self):
        self.write("a.txt", "one\n")
        for index in range(12):
            self.put({"main.py": "editor.status('W' * 100_000 + '\\n' + 'x', 'y' * 100_000)\n"}, f"long{index}")
        self.allow(*(f"long{index}" for index in range(12)))
        running = [f'until "long{index}":"running"' for index in range(12)]
        self.play_remembering("wait 20")
        without = self.play_remembering("open a.txt", "wait 60", "names", extra=["--set", "plugins.start=false"])[-1]
        crowded = self.play_remembering(*running, "open a.txt", "wait 60", "names")[-1]
        places = {item[1]: item[2] for item in self.items(crowded)}
        self.assertLessEqual({item[1]: item[2] for item in self.items(without)}.items(), places.items())  # each text of the editor is where it was
        cut = [text for text in places if text.startswith("WWW")]
        self.assertTrue(cut and all(text.endswith("...") and len(text) < 40 for text in cut), cut)
        self.assertLess(max(places[text] for text in cut), max(places.values()))

    def test_one_that_stopped_has_no_text(self):
        ed = self.start_with({"main.py": "editor.status('here')\neditor.command(id='try.fail', title='Fail', run=lambda: 1 / 0)\n"})
        self.assertEqual(self.plugin(ed)["status"], "here")
        ed.command("try.fail")
        self.assertNotIn("status", self.wait_for(ed, "failed"))

    def items(self, state):
        return [item for item in state["names"] if item[0] == "##status"]

    def texts(self, state):
        return [item[1] for item in self.items(state)]


class PluginNonsenseTest(PluginBase):
    """What a plugin writes around its module reaches the editor as it is."""
    RAW = "import os, threading, time\nraw = lambda text: os.write(1, text.encode())\ndef go():\n    time.sleep(0.5)\n{}\nthreading.Thread(target=go, daemon=True).start()\n"

    def run_raw(self, *lines, **about):
        return self.start_with({"main.py": self.RAW.format("\n".join("    " + line for line in lines))}, **about)

    def test_a_line_without_an_end(self):
        ed = self.run_raw("while True: raw('x' * 65536)")
        most = 0
        while self.plugin(ed)["state"] == "running":
            most = max(most, memory_of(ed))
        self.assertIn("a line without an end", self.plugin(ed)["error"])
        self.assertLess(most, 400 << 20)

    def test_a_flood_of_lines_leaves_the_editor_quick(self):
        ed = self.run_raw("while True: raw('status\\tnumber\\t\\t0\\nlog\\tinfo\\tflood\\n\\t\\t\\nnonsense\\n' * 500)")
        self.wait_message(ed, "flood")
        before = memory_of(ed)
        self.quick(ed, 100)
        self.assertEqual(self.plugin(ed)["status"], "number")
        self.assertLess(memory_of(ed) - before, 64 << 20)

    def test_too_many_parts(self):
        for line, words in (("raw(''.join(f'command\\tc{i}\\tC\\t\\n' for i in range(5000)))", "more than 1000 commands and panels"), ("raw(''.join(f'panel\\tp{i}\\n' for i in range(5000)))", "more than 1000 commands and panels")):
            with self.subTest(line=line):
                ed = self.run_raw(line)
                self.assertIn(words, self.wait_for(ed, "failed")["error"])

    def test_a_long_line_is_read_at_once(self):
        ed = self.start_with({"main.py": "editor.command(id='a' * 1_000_000, title='Long', run=lambda: editor.log('it ran'))\n"})
        ed.command("a" * 1_000_000)
        self.wait_message(ed, "it ran")

    def test_one_that_says_done_and_reads_nothing(self):
        """The editor goes on sending to it, more than the pipe takes."""
        code = "import os\ndef stuck():\n    while True: os.write(1, b'done\\n')\nfor letter in 'ab':\n    editor.command(id=letter * 1_000_000, title=letter, run=stuck)\n"
        ed = self.start_with({"main.py": code})
        for _ in range(8):
            ed.command("a" * 1_000_000)
        self.quick(ed)
        self.assertEqual(self.plugin(ed)["state"], "running")
        for _ in range(40):
            if self.plugin(ed)["state"] == "running":
                ed.command("a" * 1_000_000)
        self.assertIn("does not read what it is sent", self.wait_for(ed, "failed")["error"])


class MakePluginTest(PluginBase):
    OPEN = "run tools.plugins", "wait 5"

    def test_new_plugin_works_and_opens_its_code(self):
        state = self.play_remembering(*self.OPEN, 'click "New plugin"', "wait 5", "type Word tools", "key enter", 'until "word-tools":"running"', "wait 5", "state")[0]
        self.assertEqual((state["plugins"], state["document"]), ({"word-tools": "running"}, f"{PLUGINS}/word-tools/main.py"))
        about = json.loads((self.folder / PLUGINS / "word-tools" / MANIFEST).read_text(encoding="utf-8"))
        self.assertEqual((about["id"], about["name"], about["entry"]), ("word-tools", "Word tools", "main.py"))

    def test_new_plugin_of_the_person_is_there_in_every_folder(self):
        self.play_remembering(*self.OPEN, 'click "New plugin"', "wait 5", "type Mine", 'click "For you"', 'click "Make it"', 'until "mine":"running"')
        self.assertTrue((self.store / "plugins/mine/main.py").is_file())
        self.assertFalse((self.folder / ".nexteditor").exists())
        self.assertEqual(self.play_remembering('until "mine":"running"', "state")[0]["plugins"], {"mine": "running"})

    def test_name_that_is_taken_is_refused(self):
        self.put({"main.py": ""})
        state = self.play_remembering(*self.OPEN, 'click "New plugin"', "wait 5", "type Try", "key enter", "wait 5", "state")[0]
        self.assertEqual((state["new"], state["plugins"]), (True, {"try": "waiting"}))

    def test_template_does_what_it_says(self):
        self.write("a.txt", "one\n\nTODO two\n")
        ed = self.start_with({"main.py": (ROOT / "plugin_template/main.py").read_text(encoding="utf-8").replace("{id}", "try")})
        self.assertEqual((self.plugin(ed)["commands"], self.plugin(ed)["panels"]), (["try.count"], ["TODOs of the file"]))
        ed.command("try.count")
        self.wait_message(ed, "Open a file of text first")
        ed.open(path="a.txt")
        ed.command("try.count")
        self.assertIn("2 of them with text", self.wait_message(ed, "a.txt has "))
        self.assertEqual(self.plugin(ed)["state"], "running")


class GuideTest(PluginBase):
    """Each example of docs/plugins.md does what the guide says."""

    def setUp(self):
        super().setUp()
        guide = (ROOT / "docs/plugins.md").read_text(encoding="utf-8")
        self.examples = re.findall(r"^```python\n(.*?)^```$", guide, re.DOTALL | re.MULTILINE)
        self.about, = (json.loads(text) for text in re.findall(r"^```json\n(.*?)^```$", guide, re.DOTALL | re.MULTILINE))

    def test_commands(self):
        ids = [f"hello{i}" for i in range(len(self.examples))]
        for id, code in zip(ids, self.examples, strict=True):
            self.put({"main.py": code}, **{**self.about, "id": id})
        self.allow(*ids, permissions=self.about["permissions"])
        self.write("a.txt", "red\nblue\n")
        ed = self.start()
        for id in ids:
            self.wait_for(ed, "running", id)
        ed.open(path="a.txt")
        counts = ids[next(i for i, code in enumerate(self.examples) if "editor.on(" in code)]
        wait_until(lambda: self.plugin(ed, counts).get("status") == "2 words", 20, "the words were never counted")
        for command, said in (("hello.say", "Hello!"), ("hello.notes", "No notes here: "), ("hello.count", "Used 1 times"), ("hello.work", "The long work is done")):
            ed.command(command)
            self.wait_message(ed, said)
        ed.command("hello.sort")
        wait_until(lambda: ed.status()["undo"] == "Sort the lines")
        self.assertEqual(ed.read("a.txt"), "blue\nred\n\n")
        ed.command("hello.count")
        self.wait_message(ed, "Used 2 times")
        self.assertEqual({self.plugin(ed, id)["state"] for id in ids}, {"running"})

    def test_panel(self):
        code, = (each for each in self.examples if "editor.panel(" in each)
        self.put({"main.py": code}, **self.about)
        self.allow("hello", permissions=self.about["permissions"])
        self.play_remembering('until "hello":"running"', "wait 5", 'click "##title/Tools"', "wait 5", 'click "Greetings"', "see Say hello", 'click "Say hello"', 'until "log":"Hello!')


class FakeGitHub(BaseHTTPRequestHandler):
    """Stands for GitHub, with the repositories of one person."""
    ANSWERS = {
        "/someone/word-tools/HEAD/plugin.json": b"{}",
        "/someone/word-tools/zip/HEAD": plugin_zip("word-tools", "word-tools-main/"),
        "/someone/huge/HEAD/plugin.json": b"{}",
        "/someone/huge/zip/HEAD": bytes(17 << 20),
    }

    asked = []

    def do_GET(self):
        self.asked.append(self.path)
        body = self.ANSWERS.get(self.path)
        if isinstance(body, list):  # one after the other
            body = body.pop(0)
        self.send_response(200 if body else 404)
        self.send_header("Content-Length", str(len(body or b"")))
        self.end_headers()
        try:
            self.wfile.write(body or b"")
        except ConnectionError:
            pass  # the editor stops reading what is too large

    def log_message(self, *_):
        pass


class AddPluginTest(PluginBase):
    """What the person does with the button Add."""

    def add(self, source, *steps, extra=()):
        return self.play_remembering("run tools.plugins", "wait 5", 'click "center/Add"', "wait 5", f"type {source}", "key enter", *steps, extra=extra)

    def zip(self, name, data):
        file = self.place / f"{name}.zip"
        file.write_bytes(data)
        return file

    def sources(self):
        return json.loads((self.folder / PLUGINS / "sources.json").read_text(encoding="utf-8"))

    def test_zip_runs_after_the_confirmation_and_is_replaced(self):
        file = self.zip("good", plugin_zip("from-zip"))
        folder = self.folder / PLUGINS / "from-zip"
        for button in ("Add a plugin/Add", "Replace version 2.1.0"):  # the second time it replaces the first
            review, state = self.add(file, 'until "add":"review"', "wait 5", "state", f'click "{button}"', 'until "from-zip":"running"', "wait 5", "state")
            self.assertEqual((review["add"], state["plugins"], state["add"]), ("review", {"from-zip": "running"}, "closed"))
            self.assertEqual(sorted(path.name for path in folder.iterdir()), ["main.py", MANIFEST])
            (folder / "old.py").write_text("", encoding="utf-8")
        self.assertEqual(self.sources(), {"from-zip": "good.zip"})
        self.assertEqual(sorted(path.name for path in folder.parent.iterdir()), ["from-zip", "sources.json"])

    def test_nothing_is_written_before_the_confirmation(self):
        state = self.add(self.zip("good", plugin_zip("from-zip")), 'until "add":"review"', "wait 5", 'click "Back"', "wait 5", "state")[0]
        self.assertEqual((state["add"], state["plugins"]), ("ask", {}))
        self.assertFalse((self.folder / ".nexteditor").exists())

    def test_folder_is_copied_without_what_is_of_git(self):
        source = self.place / "mine"
        manifest = json.dumps({"id": "mine", "name": "Mine", "version": "1", "entry": "code/main.py"})
        for name, text in ((MANIFEST, manifest), ("code/main.py", "editor.log('x')\n"), (".git/config", "x"), ("__pycache__/a.pyc", "x")):
            (source / name).parent.mkdir(parents=True, exist_ok=True)
            (source / name).write_text(text, encoding="utf-8")
        self.add(source, 'until "add":"review"', "wait 5", 'click "Add a plugin/Add"', 'until "mine":"running"')
        self.assertEqual(sorted(path.name for path in (self.folder / PLUGINS / "mine").iterdir()), ["code", MANIFEST])

    def test_repository_is_added_and_removed(self):
        state = self.add("https://github.com/someone/word-tools", 'until "add":"review"', "wait 5", 'click "Add a plugin/Add"', 'until "word-tools":"running"', "state", extra=self.github())[0]
        self.assertEqual((state["plugins"], self.sources()), ({"word-tools": "running"}, {"word-tools": "someone/word-tools"}))
        kept, removed = self.play_remembering("run tools.plugins", "wait 5", 'click "center/Remove"', "wait 5", 'click "Keep it"', "wait 5", "state", 'click "center/Remove"', "wait 5",
                                              'click "Remove the plugin/Remove"', "wait 5", "state")
        self.assertEqual((list(kept["plugins"]), removed["plugins"]), (["word-tools"], {}))
        self.assertEqual(([path.name for path in (self.folder / PLUGINS).iterdir()], self.sources()), (["sources.json"], {}))
        self.assertEqual(json.loads(self.allowed().read_text(encoding="utf-8")), {})

    def test_what_is_not_a_plugin_is_refused_with_the_reason(self):
        cases = [("someone/huge", "too large"), ("someone/nothing", "no public repository"), (self.zip("deep", plugin_zip("x", "deep/inside/")), "no plugin.json"), ("hello", "Write the address"),
                 (self.zip("broken", b"PK not a zip" * 20), "damaged"), (self.zip("cut", plugin_zip("cut")[40:]), "damaged"),
                 (self.zip("manifest", plugin_zip("a", manifest={"id": "a", "name": "A", "version": "1"})), "entry"), (self.zip("text", plugin_zip("a", entry="main.txt")), "a .py file"),
                 (self.zip("outside", plugin_zip("bad", entry="../../bad.py")), "inside the plugin")]
        github = self.github()
        for source, reason in cases:
            with self.subTest(source=str(source), reason=reason):
                state = self.add(source, "until " + reason, "state", extra=github)[0]
                self.assertEqual((state["add"], state["plugins"]), ("ask", {}))
                self.assertIn(reason, state["addProblem"])
        self.assertFalse((self.folder / ".nexteditor").exists())
        self.assertEqual(list(self.place.rglob("bad.py")), [])


class UpdatePluginTest(PluginBase):
    """A newer version of a plugin that came from GitHub."""
    PAGE = "/someone/word-tools/HEAD/plugin.json"
    PACKAGE = "/someone/word-tools/zip/HEAD"
    OPEN = 'until "word-tools":"running"', "run tools.plugins"

    def setUp(self):
        super().setUp()
        self.put({"main.py": "editor.log('the old one')\n"}, "word-tools")
        self.write(f"{PLUGINS}/sources.json", json.dumps({"word-tools": "someone/word-tools"}))
        self.allow("word-tools")

    def answers(self, version="1.10.0", **more):
        about = {"id": "word-tools", "name": "Word tools", "version": version, "entry": "main.py", **more}
        return {self.PAGE: json.dumps(about).encode(), self.PACKAGE: plugin_zip("", "word-tools-main/", about, code="editor.log('the new one')\n")}

    def version(self):
        return json.loads((self.folder / PLUGINS / "word-tools" / MANIFEST).read_text(encoding="utf-8"))["version"]

    def test_one_click_updates_and_nothing_before_it(self):
        github = self.github(self.answers())
        self.play_remembering('until "word-tools":"running"', "wait 60", extra=github)
        self.assertEqual(self.asked, [])  # the page was not open
        self.play_remembering(*self.OPEN, "see Update to 1.10.0", "wait 90", extra=github)
        self.assertEqual((self.asked, self.version()), ([self.PAGE], "1.0.0"))
        state = self.play_remembering(*self.OPEN, "see Update to 1.10.0", 'click "Update to 1.10.0"', "until the new one", 'until "word-tools":"running"', "state", extra=github)[0]
        self.assertEqual((self.version(), state["add"], state["updateProblem"]), ("1.10.0", "closed", ""))
        self.assertEqual(json.loads(self.allowed().read_text(encoding="utf-8")), {(self.folder / PLUGINS / "word-tools").as_posix(): True})

    def test_the_person_looks_again(self):
        answers = {self.PAGE: [self.answers(version)[self.PAGE] for version in ("1.2.0", "1.10.0")]}
        self.play_remembering(*self.OPEN, "see Update to 1.2.0", 'click "Look for new versions on GitHub"', "see Update to 1.10.0", extra=self.github(answers))
        self.assertEqual(self.asked, [self.PAGE] * 2)

    def test_what_is_newer(self):
        cases = [("1.0.0", "1.0.0", False), ("1.10.0", "1.9.9", True), ("1.9.9", "1.10.0", False), ("v2", "1.99", True), ("1.0", "1.0.0", False), ("1.0.1", "1.0", True), ("2.0", "2.0-beta", True),
                 ("2.0-beta", "2.0", False), ("1.0+7", "1.0+5", False), ("99999999999999999999999", "99999999999999999999998", True), ("new", "old", True), ("same", "same", False)]
        answers, sources = {}, {}
        for index, (there, here, _) in enumerate(cases):
            id = f"try{index}"
            self.put({"main.py": ""}, id, version=here)
            sources[id] = f"someone/{id}"
            answers[f"/someone/{id}/HEAD/plugin.json"] = json.dumps({"id": id, "name": id, "version": there, "entry": "main.py"}).encode()
        self.write(f"{PLUGINS}/sources.json", json.dumps(sources))
        self.allow(*sources, isOn=False)
        ed = self.start(*self.github(answers))
        ed.command("tools.plugins")
        self.assertEqual(wait_until(lambda: (plugin := self.plugin(ed, "try1")) and plugin.get("newer")), "1.10.0")
        self.assertEqual([self.plugin(ed, id).get("newer") for id in sources], [there if isNewer else None for there, _, isNewer in cases])

    def test_one_that_is_off_stays_off(self):
        self.allow("word-tools", isOn=False)
        state = self.play_remembering("run tools.plugins", "see Update to 1.10.0", 'click "Update to 1.10.0"', "until is version 1.10.0 now", "wait 30", "state", extra=self.github(self.answers()))[0]
        self.assertEqual((self.version(), state["plugins"]), ("1.10.0", {"word-tools": "off"}))

    def test_one_that_asks_for_more_asks_the_person(self):
        github = self.github(self.answers(permissions=["files"]))
        ask = (*self.OPEN, "see Update to 1.10.0", 'click "Update to 1.10.0"', 'until "add":"review"', "wait 5")
        state = self.play_remembering(*ask, 'click "Keep the old one"', "wait 5", "state", extra=github)[0]
        self.assertEqual((state["add"], state["plugins"], self.version()), ("closed", {"word-tools": "running"}, "1.0.0"))
        self.play_remembering(*ask, 'click "Replace version 1.0.0"', "until the new one", 'until "word-tools":"running"', extra=github)
        self.assertEqual(json.loads(self.allowed().read_text(encoding="utf-8")), {(self.folder / PLUGINS / "word-tools").as_posix(): {"on": True, "permissions": ["files"]}})

    def test_files_that_ask_for_more_wait_too(self):
        ed = self.start()
        self.wait_for(ed, "running", "word-tools")
        self.put({"main.py": "editor.log('the new one')\n"}, "word-tools", permissions=["text"])  # as git pull does
        self.wait_for(ed, "waiting", "word-tools")
        self.wait_message(ed, "asks for more than you gave it")
        self.assertNotIn("the new one", str(ed.log()))

    def test_no_network_is_no_error(self):
        state = self.play_remembering(*self.OPEN, "wait 60", "state", extra=["--github", "off"])[0]
        self.assertEqual((state["plugins"], state["updateProblem"]), ({"word-tools": "running"}, ""))
        self.assertNotIn("GitHub", str(state["lines"]))

    def test_what_a_stranger_wrote_is_not_followed(self):
        self.write(f"{PLUGINS}/sources.json", json.dumps({"word-tools": "someone/word-tools/../../else"}))
        self.play_remembering(*self.OPEN, "wait 60", extra=self.github(self.answers()))
        self.allowed().unlink()  # a folder of someone else, whose plugins nobody allowed
        self.write(f"{PLUGINS}/sources.json", json.dumps({"word-tools": "someone/word-tools"}))
        self.play_remembering("run tools.plugins", "wait 60", extra=self.github(self.answers()))
        self.assertEqual(self.asked, [])

    def test_another_plugin_does_not_take_its_place(self):
        answers = self.answers()
        about = {"id": "other", "name": "Other", "version": "9", "entry": "main.py"}
        answers[self.PACKAGE] = plugin_zip("", "word-tools-main/", about)
        state = self.play_remembering(*self.OPEN, "see Update to 1.10.0", 'click "Update to 1.10.0"', "until has another plugin now", "state", extra=self.github(answers))[0]
        self.assertEqual((state["plugins"], self.version()), ({"word-tools": "running"}, "1.0.0"))

    def test_unknown_permission_is_refused_with_its_name(self):
        self.put({"main.py": ""}, "word-tools", permissions=["everything"])
        ed = self.start()
        self.assertIn("asks for the permission everything", self.wait_for(ed, "failed", "word-tools")["error"])


if __name__ == "__main__":
    unittest.main()
