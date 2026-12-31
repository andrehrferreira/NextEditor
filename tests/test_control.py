"""Checks what scripts and agents do with an open editor: the operations through the module nexteditor, what is refused
to them, the tools of the folder in Python and the MCP server.

Build first (zig build), then: python scripts/test.py control
"""
import base64
import ctypes
import json
import os
import signal
import struct
import subprocess
import sys
import unittest

from editor import (
    HIDDEN,
    PROGRAM,
    FolderTest,
    nexteditor,
    on_windows,
    remove,
    wait_until,
)

SCRIPT = "import nexteditor\ned = nexteditor.connect()\n"


def size_of(png):
    return struct.unpack(">II", png[16:24])


class ControlTest(FolderTest):
    """What the classes here share. It has no test of its own."""

    def refuses(self, reason, call, /, *arguments, **parameters):
        with self.assertRaises(nexteditor.EditorError) as raised:
            call(*arguments, **parameters)
        self.assertIn(reason, str(raised.exception))

    def wait_message(self, ed, text, since=0):
        """The messages of the log, when one of them has the text."""
        def look():
            messages = [message if isinstance(message, str) else str(message) for message in ed.log(since=since, limit=500)["messages"]]
            return messages if any(text in message for message in messages) else None
        return wait_until(look, 30, f"The log never said {text}")

    def text_of(self, name):
        return (self.folder / name).read_bytes().decode("utf-8")


class EditorOperationTest(ControlTest):
    def test_status_and_open(self):
        self.write("src/main.txt", "one\ntwo\nthree\n")
        ed = self.start()
        state = ed.status()
        self.assertEqual((state["project"], state["folder"], state["document"], state["unsaved"], state["undo"], state["hidden"]), ("folder", self.folder.as_posix(), None, [], None, True))
        self.assertNotIn("branch", state)
        self.assertEqual(ed.open(path="src/main.txt", line=3)["document"], "src/main.txt")
        wait_until(lambda: ed.code(path="src/main.txt")["cursor"] == 3)
        self.refuses("There is no file none.txt", ed.open, path="none.txt")
        self.refuses("There is no file src", ed.open, path="src")

    def test_save_writes_every_file(self):
        self.write("a.txt", "a\n"), self.write("b.txt", "b\n")
        ed = self.start()
        for name in ("a.txt", "b.txt"):
            ed.replace(name, name[0], name[0].upper())
        self.assertEqual((sorted(ed.status()["unsaved"]), self.text_of("a.txt")), (["a.txt", "b.txt"], "a\n"))
        self.assertEqual(ed.save()["unsaved"], [])
        self.assertEqual((self.text_of("a.txt"), self.text_of("b.txt")), ("A\n", "B\n"))

    def test_close_refuses_with_unsaved_work(self):
        self.write("a.txt", "a\n")
        ed = self.start()
        ed.replace("a.txt", "a", "A")
        self.refuses("a.txt would lose changes", ed.close)
        self.assertEqual(ed.close(discard=True), {"closing": True})
        wait_until(lambda: ed.process not in nexteditor.processes(), 20, "it never closed")
        self.assertEqual(self.text_of("a.txt"), "a\n")
        with self.assertRaises(nexteditor.EditorGone):
            ed.status()

    def test_commands_are_listed_and_run(self):
        self.write("a.txt", "a\n")
        ed = self.start()
        commands = {command["id"]: command for command in ed.commands()}
        self.assertLessEqual({"file.save", "edit.undo", "side.search", "panel.problems", "tools.settings"}, set(commands))
        self.assertIs(commands["file.save"]["available"], False)
        self.assertIs(commands["view.bottom"]["on"], False)
        self.refuses("There is no command file.nothing", ed.command, "file.nothing")
        self.refuses("file.save is not available now", ed.command, "file.save")
        ed.command("view.bottom")
        self.assertIs({command["id"]: command for command in ed.commands()}["view.bottom"]["on"], True)
        ed.replace("a.txt", "a", "A")
        answer = ed.command("file.save-all")
        self.assertEqual((answer["unsaved"], self.text_of("a.txt")), ([], "A\n"))

    def test_log_gives_only_the_new_messages(self):
        self.write(".nexteditor/tools/say.py", "import sys\nprint('first')\nprint('second')\nsys.exit(3)\n")
        ed = self.start()
        since = ed.log()["next"]
        ed.command(".nexteditor/tools/say.py")
        self.wait_message(ed, "ended with code 3", since)
        everything = ed.log(since=since)
        self.assertTrue(any("second" in str(message) for message in everything["messages"]))
        self.assertEqual(ed.log(since=everything["next"])["messages"], [])
        errors = ed.log(since=since, level="error")["messages"]
        self.assertEqual([("ended with code 3" in str(message)) for message in errors], [True])
        self.assertEqual(len(ed.log(limit=1)["messages"]), 1)

    def test_files_are_found_also_just_made_ones(self):
        self.write("src/main.txt", ""), self.write("src/other.txt", ""), self.write("notes.md", "")
        ed = self.start()
        self.assertEqual(ed.files(), {"found": 3, "files": ["notes.md", "src/main.txt", "src/other.txt"]})
        self.write("src/new.txt", "")
        self.assertEqual(ed.files(search="src/")["files"], ["src/main.txt", "src/new.txt", "src/other.txt"])
        self.assertEqual({**ed.files(limit=1), "files": 1}, {"found": 4, "files": 1})
        self.assertEqual(ed.files(search="nothing"), {"found": 0, "files": []})

    def test_what_does_not_fit_the_schema_is_refused(self):
        ed = self.start()
        for reason, operation, parameters in (("There is no operation jump", "jump", {}), ("has no parameter", "status", {"path": "x"}), ("needs", "open", {}), ("has to be of the type", "open", {"path": 3}),
                                              ("has to be of the type", "change_code", {"path": "a.txt", "changes": "x"})):
            with self.subTest(operation=operation, reason=reason):
                self.refuses(reason, ed.call, operation, **parameters)

    def test_editor_that_lets_nobody_in(self):
        self.store.mkdir()
        (self.store / "settings.json").write_text('{"remote.enabled": false}', encoding="utf-8")
        with self.assertRaises(nexteditor.EditorError) as raised:
            self.start().status()
        self.assertIn("do not let other programs control it", str(raised.exception))

    def test_letters_of_every_language_come_back_the_same(self):
        self.write("ação.txt", "olá 日本 🙂\n")
        ed = self.start()
        self.assertEqual((ed.files()["files"], ed.read("ação.txt")), (["ação.txt"], "olá 日本 🙂\n\n"))
        ed.replace("ação.txt", "日本", "Japão", save=True)
        self.assertEqual(self.text_of("ação.txt"), "olá Japão 🙂\n")


class DocumentOperationTest(ControlTest):
    def setUp(self):
        super().setUp()
        self.write("a.txt", "red green\nred blue\n"), self.write("front.txt", "in front\n")
        self.ed = self.start()

    def test_text_without_a_file_waits_for_the_person(self):
        name = "untitled:Untitled-1"
        self.refuses("The command file.new makes one", self.ed.change_code, path=name, text="x")
        self.ed.command("file.new")
        self.ed.change_code(path=name, text="new")
        self.refuses("the person chooses its place", self.ed.change_code, path=name, text="other", save=True)
        self.ed.change_code(path="a.txt", changes=[{"old": "green", "new": "white"}])
        self.assertEqual(self.ed.save()["withoutFile"], [name])
        self.assertEqual((self.text_of("a.txt"), self.ed.code(path=name)["text"]), ("red white\nred blue\n", "new\n"))
        self.assertEqual({file.name for file in self.folder.iterdir() if file.is_file()}, {"a.txt", "front.txt"})

    def documents(self):
        return {each["path"]: each for each in self.ed.documents()}

    def test_text_that_is_not_saved_is_read_and_changed(self):
        self.ed.open(path="front.txt")
        answer = self.ed.change_code(path="a.txt", changes=[{"old": "green", "new": "black"}], label="Darker")
        self.assertEqual(answer, {"path": "a.txt", "changed": True, "lines": 3, "unsaved": True})
        self.assertEqual(self.text_of("a.txt"), "red green\nred blue\n")
        read = self.ed.code(path="a.txt", to=1)
        self.assertEqual((read["text"], read["unsaved"], read["from"], read["to"], read["lines"]), ("red black\n", True, 1, 1, 3))
        self.assertEqual(self.ed.status()["document"], "front.txt", "the person was taken from the file in front")
        documents = self.documents()
        self.assertEqual((documents["a.txt"].get("unsaved"), documents["front.txt"].get("inFront")), (True, True))
        self.ed.change_code(path="a.txt", changes=[{"old": "blue", "new": "white"}], save=True)
        self.assertEqual(self.text_of("a.txt"), "red black\nred white\n")

    def test_change_is_one_step_of_undo_with_its_name(self):
        self.ed.change_code(path="a.txt", changes=[{"old": "red", "new": "pink", "all": True}, {"old": "blue", "new": "grey"}], label="Softer", show=True)
        self.assertEqual((self.ed.status()["undo"], self.ed.status()["document"], self.ed.read("a.txt")), ("Softer", "a.txt", "pink green\npink grey\n\n"))
        self.ed.undo()
        self.assertEqual((self.ed.status()["undo"], self.ed.status()["unsaved"], self.ed.read("a.txt")), (None, [], "red green\nred blue\n\n"))

    def test_wrong_change_changes_nothing_and_says_why(self):
        for reason, parameters in (("in 2 places", {"changes": [{"old": "green", "new": "x"}, {"old": "red", "new": ""}]}), ("is not in the file as it is in the editor", {"changes": [{"old": "nothing like this", "new": ""}]}),
                                 ("old is empty", {"changes": [{"old": "", "new": "x"}]}), ("Each change has old and new", {"changes": ["x"]}), ("Pass changes, or text", {}),
                                 ("Pass changes, or text", {"text": "", "changes": []}), ("is not in the open folder", {"path": "../out.txt", "text": ""}),
                                 ("is not in the open folder", {"path": "C:/Windows/win.ini" if os.name == "nt" else "/etc/hosts", "text": ""}), ("There is no file none.txt. Pass text to make it", {"path": "none.txt", "changes": []})):
            with self.subTest(reason=reason):
                self.refuses(reason, self.ed.call, "change_code", **{"path": "a.txt", **parameters})
        self.assertEqual((self.ed.read("a.txt"), self.ed.status()["unsaved"], (self.place / "out.txt").exists()), ("red green\nred blue\n\n", [], False))

    def test_file_out_of_the_folder_is_not_read(self):
        (self.place / "secret.txt").write_text("secret", encoding="utf-8")
        for path in ("../secret.txt", (self.place / "secret.txt").as_posix(), "", "."):
            with self.subTest(path=path):
                self.refuses("is not in the open folder", self.ed.code, path=path)
        self.refuses("There is no file none.txt", self.ed.code, path="none.txt")

    def test_new_file_is_written_at_once(self):
        answer = self.ed.change_code(path="deep/er/new.txt", text="one\r\ntwo\n")
        self.assertEqual((answer["unsaved"], self.text_of("deep/er/new.txt")), (False, "one\ntwo\n"))
        self.assertIn("deep/er/new.txt", self.ed.files()["files"])

    def test_whole_text_and_parts_of_a_long_file(self):
        self.ed.change_code(path="a.txt", text="".join(f"line {number}\n" for number in range(1, 1001)))
        read = self.ed.code(path="a.txt")
        self.assertEqual((read["lines"], read["from"], read["to"]), (1001, 1, 400))
        self.assertEqual(self.ed.code(path="a.txt", **{"from": 999}, to=5000)["text"], "line 999\nline 1000\n\n")
        self.assertEqual(self.ed.code(path="a.txt", **{"from": 9000})["from"], 1001)

    def test_document_closes_only_when_nothing_is_lost(self):
        self.ed.open(path="front.txt")
        self.ed.replace("a.txt", "green", "black")
        self.refuses("a.txt is not saved", self.ed.close_document, path="a.txt")
        self.assertEqual([each["path"] for each in self.ed.close_document(path="a.txt", discard=True)], ["front.txt"])
        self.assertEqual(self.ed.read("a.txt"), "red green\nred blue\n\n")
        self.refuses("a.txt is not open", self.ed.close_document, path="a.txt")

    def test_file_changed_by_another_program_is_read_again(self):
        self.ed.open(path="a.txt"), self.ed.open(path="front.txt")
        self.write("a.txt", "from outside\n")
        self.assertEqual(self.ed.read("a.txt"), "from outside\n\n")
        self.ed.replace("a.txt", "outside", "inside", save=True)
        self.assertEqual(self.text_of("a.txt"), "from inside\n")

    def test_deleted_file_that_is_open_keeps_its_text(self):
        self.ed.open(path="a.txt"), self.ed.open(path="front.txt")
        (self.folder / "a.txt").unlink()
        self.assertEqual(self.ed.read("a.txt"), "red green\nred blue\n\n")
        self.ed.change_code(path="a.txt", changes=[{"old": "green", "new": "black"}], save=True)
        self.assertEqual(self.text_of("a.txt"), "red black\nred blue\n")

    def test_selection_of_the_person_is_told(self):
        self.ed.open(path="a.txt", line=2)
        self.ed.window_input(steps=["key ctrl+a"])
        self.assertEqual(self.ed.code(path="a.txt")["selected"]["text"], "red green\nred blue\n")


class SettingOperationTest(ControlTest):
    def listed(self, ed, search=""):
        return {each["id"]: each for section in ed.settings(search=search).values() for each in section}

    def saved(self, file):
        return json.loads(file.read_text(encoding="utf-8")) if file.exists() else {}

    def test_settings_are_changed_all_or_none(self):
        ed = self.start()
        size = self.listed(ed)["code.text-size"]
        self.assertEqual((size["type"], size["from"]), ("number", "default"))
        self.assertEqual(ed.set_settings(values={"code.text-size": 15}), {"code.text-size": 15})
        now = self.listed(ed, "code.text-size")["code.text-size"]
        self.assertEqual((now["value"], now["from"], now["default"]), (15, "user", size["value"]))
        wait_until(lambda: self.saved(self.store / "settings.json") == {"code.text-size": 15}, 10, "it never reached the file")
        for reason, values in (("is a number from", {"code.text-size": 9000}), ("is a number from", {"code.text-size": "big"}), ("There is no setting nothing.here", {"nothing.here": 1})):
            with self.subTest(values=values):
                self.refuses(reason, ed.set_settings, values={"plugins.patience": 9, **values})
        self.assertEqual((self.listed(ed)["plugins.patience"]["from"], self.listed(ed)["code.text-size"]["value"]), ("default", 15))
        self.assertEqual(ed.set_settings(values={"code.text-size": None}), {"code.text-size": size["value"]})

    def test_settings_of_the_folder(self):
        ed = self.start()
        ed.set_settings(values={"code.text-size": 15}), ed.set_settings(values={"code.text-size": 17}, of="folder")
        self.assertEqual((self.listed(ed)["code.text-size"]["value"], self.listed(ed)["code.text-size"]["from"]), (17, "folder"))
        wait_until(lambda: self.saved(self.folder / ".nexteditor/settings.json") == {"code.text-size": 17}, 10, "it never reached the file")
        self.refuses("of has to be", ed.set_settings, values={"code.text-size": 15}, of="everyone")

    def test_file_that_cannot_be_read_is_not_written_over(self):
        broken = self.write(".nexteditor/settings.json", "{ broken")
        ed = self.start()
        self.refuses("cannot be read, so nothing is written over it", ed.set_settings, values={"code.text-size": 17}, of="folder")
        self.assertEqual(broken.read_text(encoding="utf-8"), "{ broken")

    def test_what_agents_may_do_is_changed_only_by_the_person(self):
        ed = self.start()
        listed = self.listed(ed)
        own = sorted(id for id in listed if id.startswith(("agent.", "remote.", "storage.")) or id == "terminal.shell")
        self.assertLessEqual({"agent.permission", "agent.bypass", "remote.enabled", "terminal.shell", "storage.temp-folder", "storage.build-folder", "storage.folders"}, set(own))
        for id in own:
            for of in ("user", "folder"):
                with self.subTest(id=id, of=of):
                    self.refuses("Only the person", ed.set_settings, values={"code.text-size": 15, id: listed[id]["value"]}, of=of)
                    self.refuses("Only the person", ed.set_settings, values={id: None}, of=of)
        self.assertEqual(self.listed(ed), listed)


class WindowOperationTest(ControlTest):
    def test_window_is_read_and_used(self):
        self.write("a.txt", "a\n")
        ed = self.start()
        window = ed.window(search="a.txt")
        self.assertEqual([each[0] for each in window["panels"]["side"]], ["a.txt"])
        answer = ed.window_input(steps=['double "side/a.txt"', "until center/a.txt", "wait 5", "type x"])
        self.assertEqual((answer["document"], ed.read("a.txt")), ("a.txt", "xa\n\n"))
        ed.window_input(steps=['click "##title/Edit"', "until Redo", "key escape"])
        ed.window_input(steps=["key ctrl+s"])
        self.assertEqual(self.text_of("a.txt"), "xa\n")

    def test_step_that_cannot_be_done_says_which_one(self):
        ed = self.start()
        for reason, steps in (('Step 2, click "Nobody": nothing on the window is named Nobody', ["wait 1", 'click "Nobody"']), ("there is no step jump", ["jump 3"]), ("there is no key q9", ["key ctrl+q9"]),
                              ("steps has to have", []), ("steps has to be a list of texts", [3])):
            with self.subTest(steps=steps):
                self.refuses(reason, ed.window_input, steps=steps)

    def test_agent_is_refused(self):
        ed = self.start()
        ed.command("agent.focus")
        place = self.play("run agent.focus", "wait 5", "names")[0]
        # Under the row of tabs, the conversation that takes the empty window.
        name, x, y = [(name, x, y) for where, name, x, y in place["names"] if where == "center" and y > 120][-1]
        self.assertNotIn(name, [each[0] for each in ed.window()["panels"].get("center", [])])
        for step in (f"click {x} {y}", f"double {x} {y}", f"right {x} {y}"):
            with self.subTest(step=step):
                self.refuses("only the person uses", ed.window_input, steps=[step])

    def test_terminal_is_refused(self):
        ed = self.start()
        ed.window()  # a panel that opens in the first frames leaves the keys to the document
        ed.command("panel.terminal")

        def is_refused():
            try:
                ed.window_input(steps=["type dir"])
            except nexteditor.EditorError as error:
                return "Commands for the terminal" in str(error)
            return False  # it takes the keyboard when its program is there

        wait_until(is_refused, problem="the terminal was never refused")
        self.refuses("Commands for the terminal", ed.window_input, steps=["key enter"])
        width, height = ed.window()["size"]
        self.refuses("Commands for the terminal", ed.window_input, steps=[f"click {width // 2} {height - 80}"])

    def test_terminal_of_the_first_frames_has_the_keys(self):
        """The editor takes calls before its first frame, which is long without a graphics card."""
        process = subprocess.Popen([PROGRAM, self.folder, *HIDDEN], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        ed = None
        while not ed:  # without a pause, which would let some frames go by
            self.assertIsNone(process.poll())
            try:
                ed = nexteditor.connect(process=process.pid, client="Test")
            except nexteditor.EditorError:
                pass
        self.addCleanup(ed.disconnect)
        ed.command("panel.terminal")
        self.refuses("Commands for the terminal", ed.window_input, steps=["wait 60", "type dir"])

    def test_settings_and_plugins_are_refused(self):
        ed = self.start()
        width, height = ed.window()["size"]
        for command, reason in (("tools.settings", "set_settings"), ("tools.plugins", "only the person allows")):
            with self.subTest(command=command):
                ed.command(command)
                self.refuses(reason, ed.window_input, steps=[f"click {width // 2} {height // 3}"])

    def test_screenshot(self):
        ed = self.start()
        picture = ed.screenshot(self.place / "window.png", width=640).read_bytes()
        self.assertEqual((picture[:4], size_of(picture)[0]), (b"\x89PNG", 640))
        before = base64.b64decode(ed.call("screenshot")["png"])
        self.assertEqual(size_of(before)[0], 1280)
        ed.command("tools.settings")
        self.assertNotEqual(base64.b64decode(ed.call("screenshot")["png"]), before)


class PluginOperationTest(ControlTest):
    CODE = "editor.command(id='try.it', title='Try it', run=lambda: editor.log('it ran'))\n"

    def setUp(self):
        super().setUp()
        self.write(".nexteditor/plugins/try/plugin.json", json.dumps({"id": "try", "name": "Try", "version": "1.0.0", "entry": "main.py"}))
        self.write(".nexteditor/plugins/try/main.py", self.CODE)

    def allow(self, isOn=True):
        self.store.mkdir()
        (self.store / "allowed-plugins.json").write_text(json.dumps({(self.folder / ".nexteditor/plugins/try").as_posix(): isOn}), encoding="utf-8")

    def state(self, plugins):
        return {plugin["id"]: plugin["state"] for plugin in plugins}

    def test_only_the_person_allows_one(self):
        ed = self.start()
        for what in ("restart", "off"):
            self.refuses("Only the person allows a plugin to run", ed.plugin, id="try", do=what)
        self.refuses("There is no command try.it", ed.command, "try.it")
        self.refuses("There is no plugin other", ed.plugin, id="other", do="off")
        self.assertEqual(self.state(ed.plugins()), {"try": "waiting"})

    def test_one_is_restarted_turned_off_and_removed(self):
        self.allow()
        ed = self.start()
        self.assertEqual(self.state(ed.plugin(id="try", do="restart")), {"try": "running"})
        ed.command("try.it")
        self.wait_message(ed, "it ran")
        self.assertEqual(self.state(ed.plugin(id="try", do="off")), {"try": "off"})
        self.refuses("only the person turns it on", ed.plugin, id="try", do="restart")
        self.assertEqual(ed.plugin(id="try", do="remove"), [])
        self.assertFalse((self.folder / ".nexteditor/plugins/try").exists())

    @on_windows  # Linux removes a file that is open
    def test_message_of_windows_keeps_its_accents(self):
        """In a Windows in another language the message has letters that are not UTF-8, and the answer has to stay JSON."""
        self.allow()
        ed = self.start()
        with open(self.folder / ".nexteditor/plugins/try/main.py", encoding="utf-8"):
            ed.plugin(id="try", do="remove")
            messages = self.wait_message(ed, "was not removed")
        self.assertTrue(any("was not removed" in line and ctypes.FormatError(32).strip(" .\r\n") in line for line in messages), messages)


class ToolTest(ControlTest):
    """Scripts of the folder .nexteditor/tools, which the editor runs."""

    def tool(self, name, text):
        self.write(".nexteditor/tools/" + name, text)
        return ".nexteditor/tools/" + name

    def test_tool_changes_a_file_of_its_editor(self):
        self.write("a.txt", "a\n")
        tool = self.tool("make_it_louder.py", '"""Writes in capital letters."""\n' + SCRIPT + "ed.replace('a.txt', 'a', 'A', save=True)\nprint('olá')\n")
        ed = self.start()
        listed = {command["id"]: command for command in ed.commands()}[tool]
        self.assertEqual((listed["title"], listed["detail"], listed["on"]), ("Make it louder", "Writes in capital letters.", False))
        ed.command(tool)
        self.wait_message(ed, "Make it louder is done")
        self.wait_message(ed, "olá")
        self.assertEqual(self.text_of("a.txt"), "A\n")

    def test_error_names_the_line_of_the_folder(self):
        self.tool("_help.py", "def fail():\n    return 1 / 0\n")
        ed = self.start()
        for name, text, place in (("broken.py", "import json\n\njson.loads('{')\n", "broken.py:3"), ("shared.py", "import _help\n_help.fail()\n", "_help.py:2"), ("wrong.py", "x = 1\nif x\n", "wrong.py:2")):
            with self.subTest(name=name):
                since = ed.log()["next"]
                ed.command(self.tool(name, text))
                messages = self.wait_message(ed, "ended with code 1", since)
                self.assertTrue(any("Error" in message and f"in .nexteditor/tools/{place}" in message for message in messages), messages)
        self.assertNotIn(".nexteditor/tools/_help.py", [command["id"] for command in ed.commands()])
        self.assertEqual([path.name for path in (self.folder / ".nexteditor/tools").iterdir() if path.is_dir()], [])

    def test_second_run_stops_it(self):
        path = self.tool("endless.py", "print('goes on')\nwhile True: pass\n")
        ed = self.start()
        ed.command(path)
        self.wait_message(ed, "goes on")
        self.assertTrue({command["id"]: command for command in ed.commands()}[path]["on"])
        ed.command(path)
        self.wait_message(ed, "Endless was stopped")


class McpTest(ControlTest):
    def setUp(self):
        super().setUp()
        self.server = self.serve()
        self.number, self.notices = 0, []

    def serve(self, *arguments, **environment):
        """The server that is beside the program, which starts that program."""
        environment = {**{name: value for name, value in os.environ.items() if name != "NEXTEDITOR"}, "APPDATA": str(self.store), "NEXTBROWSER": "none", "NEXTHOST": "none", **environment}  # not the Chrome and the host of the person
        server = subprocess.Popen([sys.executable, str(PROGRAM.parent / "python/nexteditor_mcp.py"), *arguments], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", env=environment)
        self.addCleanup(server.stdout.close)
        self.addCleanup(server.wait)
        self.addCleanup(server.stdin.close)
        return server

    def tell(self, line):
        self.server.stdin.write(line + "\n")
        self.server.stdin.flush()

    def ask(self, method, **parameters):
        self.number += 1
        self.tell(json.dumps({"jsonrpc": "2.0", "id": self.number, "method": method, "params": parameters}))
        while True:
            answer = json.loads(self.server.stdout.readline())
            if "id" in answer:
                self.assertEqual(answer["id"], self.number)
                return answer
            self.notices.append(answer["method"])

    def use(self, tool, **arguments):
        result = self.ask("tools/call", name=tool, arguments=arguments)["result"]
        return result["isError"], result["content"]

    def good(self, tool, **arguments):
        is_error, content = self.use(tool, **arguments)
        self.assertFalse(is_error, content)
        return content

    def open_hidden(self):
        return json.loads(self.good("editor_open", folder=str(self.folder), hidden=True)[0]["text"])

    def test_agent_opens_a_folder_changes_it_and_sees_it(self):
        self.write("a.txt", "red\n")
        start = self.ask("initialize", protocolVersion="2025-06-18", capabilities={}, clientInfo={"name": "check", "version": "1"})["result"]
        self.assertEqual((start["protocolVersion"], start["serverInfo"]["name"]), ("2025-06-18", "nexteditor"))
        self.tell('{"jsonrpc": "2.0", "method": "notifications/initialized"}')
        tools = {tool["name"]: tool for tool in self.ask("tools/list")["result"]["tools"]}
        operations = json.loads(subprocess.run([PROGRAM, "--operations"], capture_output=True, encoding="utf-8", check=True, timeout=30).stdout)
        self.assertEqual(set(tools), {"editor_open", "python"} | {each["name"] for each in operations} - {"hand_in", "agent_start", "agent_status", "agent_message", "agent_stop"}, "only a smaller model has these")
        self.assertEqual((tools["status"]["annotations"], tools["change_code"]["annotations"]), ({"readOnlyHint": True}, {"readOnlyHint": False}))
        self.assertEqual(self.open_hidden()["folder"], self.folder.as_posix())
        self.good("change_code", path="a.txt", changes=[{"old": "red", "new": "blue"}])
        self.assertEqual(self.good("python", code=SCRIPT + "print(ed.read('a.txt').strip())")[0]["text"], "blue\n")
        image, text = self.good("screenshot", width=640)
        self.assertEqual((image["type"], image["mimeType"], size_of(base64.b64decode(image["data"]))[0]), ("image", "image/png", 640))
        self.assertNotIn("png", json.loads(text["text"]))
        for tool, arguments, reason in (("open", {"path": "none.txt"}, "There is no file none.txt"), ("nothing", {}, "There is no operation nothing"), ("python", {"code": "1/0"}, "ZeroDivisionError"),
                                        ("python", {"code": "print('so far', flush=True)\nwhile True: pass", "seconds": 1}, "so far"), ("python", {"text": ""}, "text")):
            with self.subTest(tool=tool, arguments=arguments):
                is_error, content = self.use(tool, **arguments)
                self.assertTrue(is_error)
                self.assertIn(reason, content[0]["text"])

    def test_what_is_not_a_request_is_answered_with_its_code(self):
        self.assertEqual(self.ask("server/discover")["error"]["code"], -32601)
        self.tell("not json")
        self.assertEqual(json.loads(self.server.stdout.readline())["error"]["code"], -32700)
        self.assertEqual(self.ask("ping")["result"], {})
        self.assertNotEqual(self.ask("initialize", protocolVersion="1999-01-01")["result"]["protocolVersion"], "1999-01-01")

    def test_server_goes_on_after_the_editor_ends(self):
        process = self.open_hidden()["process"]
        os.kill(process, signal.SIGTERM if os.name == "nt" else signal.SIGKILL)  # both end it at once
        another = PROGRAM.parent / "reports-of-checks/crashes/2026-01-01_00-00-00_1"
        another.mkdir(parents=True, exist_ok=True)
        self.addCleanup(remove, another)
        (another / "crash.txt").write_text("another editor broke now", encoding="utf-8")
        is_error, content = self.use("status")
        self.assertTrue(is_error)
        self.assertIn("editor_open", content[0]["text"])
        self.assertNotEqual(self.open_hidden()["process"], process)
        self.assertEqual(json.loads(self.good("close")[0]["text"]), {"closing": True})

    def test_server_says_what_the_report_of_the_editor_says(self):
        process = self.open_hidden()["process"]
        os.kill(process, signal.SIGTERM if os.name == "nt" else signal.SIGKILL)  # both end it at once
        own = PROGRAM.parent / f"reports-of-checks/crashes/2026-01-01_00-00-00_{process}"
        own.mkdir(parents=True)
        self.addCleanup(remove, own)
        (own / "crash.txt").write_text("NextEditor, crash report\n\nWhat:    Something ended its process\n", encoding="utf-8")
        text = self.use("status")[1][0]["text"]
        for part in ("Something ended its process", "crash.txt", "editor_open"):
            self.assertIn(part, text)
        self.assertNotIn("It broke", text)

    def test_hidden_editor_ends_with_the_server(self):
        process = self.open_hidden()["process"]
        self.server.stdin.close()
        self.server.wait(10)
        wait_until(lambda: process not in nexteditor.processes(), 10, "the hidden editor stayed")

    def test_server_inside_an_editor_works_only_with_it(self):
        ed = self.start()
        self.server = self.serve("--inside", NEXTEDITOR=str(ed.process))
        self.assertNotIn("editor_open", [tool["name"] for tool in self.ask("tools/list")["result"]["tools"]])
        self.assertEqual(json.loads(self.good("status")[0]["text"])["process"], ed.process)
        self.assertTrue(self.use("editor_open", folder=str(self.folder))[0])

    def test_agent_of_another_maker_only_looks_and_sends_messages(self):
        """Only the agent knows which calls it asks the person about, so what else changes something is not there for it, also when it calls it by name."""
        self.write("a.txt", "as it was\n")
        ed = self.start()
        self.server = self.serve("--inside", "--looks", NEXTEDITOR=str(ed.process))
        for tool, arguments in (("python", {"code": "print(1)"}), ("change_code", {"path": "a.txt", "text": "changed", "save": True}), ("set_settings", {"values": {"agent.bypass": True}}),
                                ("command", {"id": "file.save"}), ("save", {}), ("window_input", {}), ("push_all", {}), ("generate_image", {}), ("take_message", {}), ("browser_tabs", {})):
            with self.subTest(tool=tool):
                is_error, content = self.use(tool, **arguments)
                self.assertTrue(is_error)
                self.assertIn("only looks", content[0]["text"])
        self.assertEqual(self.text_of("a.txt"), "as it was\n")
        self.assertEqual(json.loads(self.good("status")[0]["text"])["process"], ed.process)
        tools = {tool["name"]: tool["annotations"]["readOnlyHint"] for tool in self.ask("tools/list")["result"]["tools"]}
        self.assertLessEqual({"status", "code", "files", "open", "screenshot"}, set(tools))
        self.assertEqual({name for name, only_reads in tools.items() if not only_reads}, {"open", "screenshot", "send_message"})
        # This server is of no conversation of the window.
        is_error, content = self.use("send_message", folder="nowhere", text="hello")
        self.assertTrue(is_error)
        self.assertIn("cannot say who the message is from", content[0]["text"])

    def test_only_kimi_gets_the_instructions_with_a_tool(self):
        """Kimi drops the instructions of a server. The others would pay for them twice."""
        for client, has in (("kimi-code", True), ("grok", False)):
            with self.subTest(client=client):
                self.server = self.serve("--inside", "--looks", NEXTEDITOR="0")
                start = self.ask("initialize", clientInfo={"name": client})["result"]
                for part in ("send_message writes to one of them", "is shown in the chat: do not call open"):
                    self.assertIn(part, start["instructions"])
                tools = self.ask("tools/list")["result"]["tools"]
                self.assertEqual([start["instructions"] in tool["description"] for tool in tools], [has] + [False] * (len(tools) - 1))


class OperationListTest(unittest.TestCase):
    def test_operations_are_complete(self):
        operations = json.loads(subprocess.run([PROGRAM, "--operations"], capture_output=True, encoding="utf-8", check=True, timeout=30).stdout)
        self.assertEqual(len({each["name"] for each in operations}), len(operations))
        self.assertLessEqual({"status", "open", "save", "close", "commands", "command", "plugins", "plugin", "log", "files", "documents", "close_document", "code", "change_code", "settings", "set_settings", "window", "window_input",
                              "screenshot"}, {each["name"] for each in operations})
        for each in operations:
            with self.subTest(operation=each["name"]):
                self.assertRegex(each["name"], "^[a-z_]+$")
                self.assertGreater(len(each["description"]), 20)
                self.assertEqual(each["inputSchema"]["type"], "object")
                self.assertLessEqual(set(each["inputSchema"].get("required", [])), set(each["inputSchema"]["properties"]))


if __name__ == "__main__":
    unittest.main()
