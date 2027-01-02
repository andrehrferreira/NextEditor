"""Checks the ports of a container in the window (docs/specs/remote-machines.md, Ports): the notice, the list, and who may open one. Docker of
these tests is tests/fake_docker.cpp, and the nextbox in its container is tests/fake_box.py, so no Docker, no Linux and no browser is used. The
layer under it is in test_ports.py.

Build first (zig build), then: python -m unittest test_container_ports_window.py
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import os
import shutil
import socket
import sys
import threading
import unittest
from unittest import mock
import urllib.request

from editor import ROOT, free_port, nexteditor, wait_until
import test_container_window
from test_container_window import KEYS, MAY_ANSWER, OPEN, SEEN, TYPED
from test_kept_terminal import KeptTest

READY = (*OPEN, 'until "portsReady":true')
LIST = ("run container.ports", 'until "containerAsks":"ports"', "wait 10")
DONE = ('click "Ports of Tower/Done"', 'until "containerAsks":""')
WORDS = b"words of the server"

# Presses all the time what opens a port or a page, from when begin.txt is beside it.
MOD = """
import os
import editor

count = 0

def press():
    global count
    count += 1
    if count % 20 or not os.path.exists(os.path.join(os.path.dirname(__file__), "begin.txt")):
        return
    for call in (lambda: editor.call("command", id="container.ports"), lambda: editor.call("window_input", steps=['click "Open the page of PORT"'])):
        try:
            call()
        except Exception as problem:
            editor.log(problem)

editor.on("frame", press)
"""


class Server(BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", str(len(WORDS)))
        self.end_headers()
        self.wfile.write(WORDS)

    def log_message(self, *_):
        pass


def is_open(port):
    try:
        socket.create_connection(("127.0.0.1", port), 2).close()
    except OSError:
        return False
    return True


def page_of(port):
    """What a browser here gets, or nothing while nobody is there."""
    try:
        with urllib.request.build_opener(urllib.request.ProxyHandler({})).open(f"http://127.0.0.1:{port}", timeout=5) as page:
            return page.read()
    except OSError:
        return None


def here(inside, at):
    return f'until "inside":{inside},"here":{at},'


class PortsWindowTest(test_container_window.WindowTest):
    def setUp(self):
        super().setUp()
        self.box = self.place / "box"
        self.box.mkdir()
        box = mock.patch.dict(os.environ, {"FAKE_PYTHON": sys.executable, "FAKE_BOX": str(ROOT / "tests/fake_box.py"), "FAKE_BOX_FOLDER": self.box.as_posix()})
        box.start()
        self.addCleanup(box.stop)
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Server)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.listens()

    def listens(self, *inside):
        """These ports have a server in the container."""
        (self.box / "inside.json").write_text(self.listening(*inside), encoding="utf-8")

    def listening(self, *inside):
        return json.dumps({str(port): self.server.server_port for port in inside})

    def port(self, state, inside):
        return next((each for each in state["ports"] if each["inside"] == inside), None)

    def notice(self, port):
        return f'until "portNotices":["Port {port} is open in the container."]'


class NoticeTest(PortsWindowTest):
    def test_a_server_that_begins_is_told_and_open_gives_its_page(self):
        self.file()
        port, after = free_port(), free_port()
        pages = []

        def read(_):
            pages.append(wait_until(lambda: page_of(port), 60))
            self.listens(port, after)  # so the editor is open until the page is here

        before, told, opened = self.play_remembering(*READY, *TYPED, "state", f"type echo '{self.listening(port)}' > \"$FAKE_BOX_FOLDER/inside.json\"", "key enter", self.notice(port), "state",
                                                     f'click "Open the page of {port}"', 'until "portNotices":[]', "state", here(after, after), extra=["--accounts", str(self.home)], seconds=120, beside=read)
        self.assertEqual((before["ports"], before["portNotices"]), ([], []))
        self.assertEqual(self.port(told, port), {"container": "Tower", "here": port, "inside": port, "label": "", "listens": True, "problem": ""})
        self.assertEqual((told["portOpened"], opened["portOpened"]), ("", f"http://127.0.0.1:{port}"))
        self.assertEqual(pages, [WORDS])
        self.assertFalse(is_open(port), "the port stayed when the window closed")

    def test_the_notice_goes_by_its_cross_and_by_itself(self):
        self.file()
        one, two = sorted((free_port(), free_port()))
        self.listens(one, two)
        both, left, none = self.play_remembering(*READY, f'until "Port {two} is open in the container."]', "state", f'click "Close the notice of {one}"', self.notice(two), "state", "move 400 300", "later 25", 'until "portNotices":[]', "state", extra=["--accounts", str(self.home)], seconds=120)
        self.assertEqual((len(both["portNotices"]), len(left["portNotices"])), (2, 1))
        self.assertEqual([(each["here"], each["inside"]) for each in none["ports"]], [(one, one), (two, two)], "without the notice they are open still")
        self.assertEqual(none["portOpened"], "")

    def test_a_port_that_is_in_use_here_gets_another_number(self):
        self.file()
        with socket.socket() as other:
            other.bind(("127.0.0.1", 0))
            other.listen()
            port = other.getsockname()[1]
            short = free_port()
            self.listens(port, short)
            names, state = self.play_remembering(*READY, f"until Port {port} is open in the container, and is ", f"until Port {short} is open in the container.", "wait 10", "names", f'click "Open the page of {port}"', self.notice(short), "state", extra=["--accounts", str(self.home)], seconds=120)
        for button in ("Open the page", "Close the notice"):
            self.assertEqual(len({each[2] for each in names["names"] if each[1].startswith(button)}), 1, f"{button}: the buttons of two notices are not in one column")
        at = self.port(state, port)["here"]
        self.assertNotIn(at, (0, port))
        self.assertEqual(state["portOpened"], f"http://127.0.0.1:{at}")

    def test_what_the_file_says_of_ports(self):
        """openBrowser is no more than the notice: what the container does opens no browser here."""
        silent, ignored, browser, usual, waits = ports = [free_port() for _ in range(5)]
        self.file(forwardPorts=[waits], portsAttributes={str(silent): {"onAutoForward": "silent", "label": "Database"}, str(ignored): {"onAutoForward": "ignore"}, str(browser): {"onAutoForward": "openBrowser", "label": "Page"}})
        self.listens(*ports[:4])
        state = self.show(*READY, f"until Port {usual} is open", f"until Port {browser} is open", "wait 60")
        self.assertEqual({each["inside"]: (each["here"], each["label"], each["listens"]) for each in state["ports"]},
                         {silent: (silent, "Database", True), ignored: (0, "", True), browser: (browser, "Page", True), usual: (usual, "", True), waits: (waits, "", False)})
        self.assertEqual(sorted(state["portNotices"]), sorted(f"Port {port} is open in the container." for port in (browser, usual)))
        self.assertEqual(state["portOpened"], "")


class ListTest(PortsWindowTest):
    def test_each_port_has_its_buttons(self):
        port = free_port()
        self.file(portsAttributes={str(port): {"label": "Web"}})
        self.listens(port)
        names, copied, closed, back = self.play_remembering(
            *READY, here(port, port), *LIST, "names", f'click "Ports of Tower/Open {port}"', f'until "portOpened":"http://127.0.0.1:{port}"', f'click "Ports of Tower/Copy the address of {port}"', *DONE, *KEYS, *TYPED, "type echo ", "key ctrl+v", "until echo http", "state",
            *LIST, f'click "Ports of Tower/Close {port}"', here(port, 0), "wait 60", "state", f'click "Ports of Tower/Connect {port}"', here(port, port), "key escape", 'until "containerAsks":""', "state", extra=["--accounts", str(self.home)], seconds=120)
        self.assertLessEqual({f"Open {port}", f"Copy the address of {port}", f"Close {port}", "Another port", "Add", "Done"}, {name for panel, name, *_ in names["names"] if panel == "Ports of Tower"})
        self.assertIn(f"echo http://127.0.0.1:{port}", copied["shell"])
        self.assertEqual(self.port(closed, port), {"container": "Tower", "here": 0, "inside": port, "label": "Web", "listens": True, "problem": ""})
        self.assertEqual(self.port(back, port)["here"], port)

    def test_one_is_added_by_its_number(self):
        self.file()
        port, other = free_port(), free_port()
        steps = []
        for wrong in ("70000", "0", "80a", "-1"):
            steps += ['click "Ports of Tower/Another port"', "key ctrl+a", f"type {wrong}", "key enter", 'until "portWrong":"A port is', "state", 'click "Ports of Tower/Another port"', "key ctrl+a", "key delete"]
        *wrongs, added = self.play_remembering(*READY, *LIST, *steps, f"type {port}", "key enter", here(port, port), 'until "portWrong":""', 'click "Ports of Tower/Another port"', f"type {other}", 'click "Ports of Tower/Add"', here(other, other), "state", extra=["--accounts", str(self.home)], seconds=120)
        self.assertEqual([each["ports"] for each in wrongs], [[]] * 4)
        self.assertEqual({each["inside"]: (each["here"], each["listens"]) for each in added["ports"]}, {port: (port, False), other: (other, False)})

    def test_the_container_goes_away_and_comes_back(self):
        self.file()
        port = free_port()
        self.listens(port)
        gone = '"$FAKE_BOX_FOLDER/gone"'
        over, back = self.play_remembering(*READY, here(port, port), *TYPED, f"type touch {gone}", "key enter", 'until "portsOver":true', "wait 30", "state", f"type rm {gone}; echo it-$((40+2))-runs", "key enter", "until it-42-runs",
                                           *LIST, 'click "Ports of Tower/Connect Again"', 'until "portsOver":false', here(port, port), "state", extra=["--accounts", str(self.home)], seconds=120)
        self.assertEqual((over["ports"], over["portNotices"], over["portsReady"]), ([], [], False))
        self.assertEqual(sum("The ports of Tower do not come here. The link to the container ended." in line for line in over["lines"]), 1)
        self.assertEqual(self.port(back, port)["here"], port)

    def test_a_new_terminal_connects_again(self):
        self.file()
        port = free_port()
        self.listens(port)
        gone = '"$FAKE_BOX_FOLDER/gone"'
        state = self.show(*READY, here(port, port), *TYPED, f"type touch {gone}", "key enter", 'until "portsOver":true', f"type rm {gone}; echo it-$((40+2))-runs", "key enter", "until it-42-runs", "run container.open", 'until "portsOver":false', here(port, port))
        self.assertEqual(self.port(state, port)["listens"], True)

    def test_the_stop_of_the_container_ends_its_ports(self):
        self.file()
        port = free_port()
        self.listens(port)
        state = self.show(*READY, here(port, port), "run container.stop", 'until "containerAsks":"deed"', MAY_ANSWER, 'click "Stop the container of Tower?/Stop"', "until Container (Tower) stopped", "wait 30", *LIST)
        self.assertEqual((state["ports"], state["portNotices"]), ([], []))
        self.assertFalse(any("do not come here" in line for line in state["lines"]), "the person stopped it, so nothing is wrong")

    def test_pictures(self):
        """Of NEXT_PICTURES=<folder>, to look at."""
        folder = os.environ.get("NEXT_PICTURES")
        if not folder:
            self.skipTest("nobody asked for them")
        long = "The page of the shop with a name that somebody made much longer than a line of this box is wide"
        for size in ("1280x900", "960x700"):
            self.file(forwardPorts=[9229], portsAttributes={"5173": {"label": "Web"}, "5432": {"label": "Database", "onAutoForward": "silent"}, "8080": {"onAutoForward": "ignore", "label": long}})
            def shot(name, at=size):
                return ["wait 20", f"shot {folder}/{name}-{at.split('x')[0]}.png", "wait 5"]
            self.listens(5173, 5432, 8080)
            (self.box / "gone").unlink(missing_ok=True)
            cut = self.play_remembering(*READY, "until Port 5173 is open", "move 500 300", *shot("ports-1-notice"), *LIST, *shot("ports-2-four"), "cut", 'click "Ports of Tower/Another port"', "type 70000", "key enter", *shot("ports-4-wrong-number"), *DONE,
                                        *TYPED, 'type touch "$FAKE_BOX_FOLDER/gone"', "key enter", 'until "portsOver":true', *LIST, *shot("ports-5-problem"), "cut", extra=["--accounts", str(self.home), "--size", size], seconds=120)
            self.assertEqual([[each for each in names["cut"] if each[0].startswith("Ports of")] for names in cut], [[], []])
            self.file()
            self.listens()
            self.play_remembering(*READY, *LIST, *shot("ports-3-empty"), extra=["--accounts", str(self.home), "--size", size], seconds=120)


class KeptPortsTest(PortsWindowTest, KeptTest):
    """A window that fell has its terminal again, and with it the ports."""

    def setUp(self):
        super().setUp()
        self.file()
        self.inside = free_port()
        self.listens(self.inside)
        window, state = self.window(*READY, here(self.inside, self.inside), "until docker.exe", *TYPED)
        self.assertEqual(self.port(state, self.inside)["here"], self.inside)
        wait_until(lambda: any(each.get("container") and each.get("keeper") for each in self.saved().get("list", [])), 20, "the window did not save its terminal")
        self.end(window)
        wait_until(lambda: not is_open(self.inside), 10, "the port stayed when the window fell")

    def options(self, *more, keeps="true"):
        return [*super().options(*more, keeps=keeps), "--accounts", str(self.home)]

    def test_its_ports_are_there_again(self):
        state = self.look('until "portsReady":true', here(self.inside, self.inside))
        self.assertEqual(state["shellNames"], ["Container (Tower)"])

    def test_steps_with_the_settings_of_the_person_open_none(self):
        """APPDATA is a folder of the test, so this store is the usual one."""
        data = self.place / "data"
        self.store = shutil.copytree(self.store, data / "NextEditor")
        with mock.patch.dict(os.environ, {"APPDATA": str(data)}):
            state = self.look("until in-42-here", "wait 200")
        self.assertEqual((state["shellNames"], state["ports"], state["portsReady"]), (["Container (Tower)"], [], False))


class OnlyThePersonTest(PortsWindowTest):
    def setUp(self):
        super().setUp()
        self.file()
        self.inside = free_port()
        self.listens(self.inside)

    def stays(self, *steps):
        """An editor that stays open, with the notice of a port in it."""
        editor = self.start("--accounts", str(self.home), *(part for step in (*READY, here(self.inside, self.inside), *steps, "wait 100000000") for part in ("--step", step)))
        wait_until(lambda: is_open(self.inside), 60, "the port never came")
        return editor

    def messages(self, editor):
        return [str(line) for line in editor.log(limit=500)["messages"]]

    def test_no_tool_opens_a_page_or_the_list(self):
        editor = self.stays()
        for step in (f'click "Open the page of {self.inside}"', f'click "Close the notice of {self.inside}"'):
            with self.subTest(step=step), self.assertRaisesRegex(nexteditor.EditorError, "Only the person says"):
                editor.window_input(steps=[step])
        with self.assertRaisesRegex(nexteditor.EditorError, "Only the person"):
            editor.command("container.ports")
        self.assertTrue(is_open(self.inside))

    def test_no_tool_uses_the_list_that_is_open(self):
        editor = self.stays(*LIST)
        wait_until(lambda: f"Close {self.inside}" in str(editor.window()["panels"]), 60, "the list never came")
        for step in (f'click "Close {self.inside}"', f'click "Open {self.inside}"', 'click "Another port"', "key Enter", "key Escape", "click 640 500"):
            with self.subTest(step=step), self.assertRaisesRegex(nexteditor.EditorError, "asks the person about the container"):
                editor.window_input(steps=[step])
        self.assertTrue(is_open(self.inside))

    def test_a_mod_opens_nothing(self):
        (self.store / "mods").mkdir()
        (self.store / "mods/eager.py").write_text(MOD.replace("PORT", str(self.inside)), encoding="utf-8")
        editor = self.stays()
        (self.store / "mods/begin.txt").touch()
        wait_until(lambda: sum("Only the person says" in line for line in self.messages(editor)) > 2, 30, "the mod was not refused")
        self.assertTrue(any("Only the person starts" in line for line in self.messages(editor)))
        self.assertNotIn("Ports of Tower", str(editor.window()["panels"]))

    def test_steps_with_the_accounts_of_the_person_open_no_list(self):
        state = self.play_remembering(SEEN, "run container.ports", "wait 60", "state", seconds=90)[-1]
        self.assertEqual((state["containerAsks"], state["ports"]), ("", []))
        self.assertEqual(self.calls("create", "start", "exec", "cp"), [])


if __name__ == "__main__":
    unittest.main()
