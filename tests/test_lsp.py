"""Checks the language servers with a server of the tests: the client without a window, from a part of the editor that is built here, and then the window.

Run from this folder: python -m unittest test_lsp.py
"""
import json
import os
import pathlib
import shutil
import signal
import subprocess
import sys
import time
import unittest

from editor import FolderTest, wait_until
from test_ceiling import is_running
from test_reports import link_to
from test_rulebook import ROOT, build

PLACE = ROOT / f"zig-out/tests/lsp-{os.getpid()}"
PROBE = PLACE / "probe.exe"
SOURCES = ["tests/lsp_probe.cpp", "src/lsp/edits.cpp", "src/code/text_buffer.cpp", "src/settings/settings.cpp", "src/lsp/client.cpp", "src/lsp/protocol.cpp", "src/platform/piped_program.cpp", "src/platform/process.cpp", "src/platform/places.cpp", "src/platform/files.cpp", "src/platform/json_text.cpp"]
STARTING, READY, STOPPING, ENDED = range(4)
STARTED_TOO = 2 if os.name == "nt" else 1  # Linux ends the server with a window that is killed, and not what the server started
WAITS = 250  # milliseconds: no call into the client waits for the server. A busy computer needs some of it


def setUpModule():
    PLACE.mkdir(parents=True, exist_ok=True)
    build(PROBE, SOURCES, ["-Wall", "-Wextra", "-Werror"], ["-luser32", "-lshell32", "-lole32", "-ladvapi32"])


def tearDownModule():
    shutil.rmtree(PLACE, ignore_errors=True)


def ask(what, value):
    done = subprocess.run([PROBE, what], input=json.dumps(value).encode(), capture_output=True, check=True, timeout=90)
    return json.loads(done.stdout.decode())


class ProtocolTest(unittest.TestCase):
    def test_messages_come_in_any_parts(self):
        text = "Content-Length: 2\r\n\r\n{}Content-Type: x\r\ncontent-length:3\r\nOther: 1\r\n\r\n[1]"
        for size in (1, 7, len(text)):
            with self.subTest(size=size):
                self.assertEqual(ask("frames", [text[i:i + size] for i in range(0, len(text), size)]), [["{}", "[1]"], True])

    def test_other_text_before_a_message_is_left_out(self):
        self.assertEqual(ask("frames", ["starting...\nready Content-Length: 2\n\n{}\nmore\n", "Content-Length: 1\r\n\r\n1"]), [["{}", "1"], True])

    def test_what_is_no_protocol_ends_it(self):
        for text in ("Content-Length: x\r\n\r\n", "Content-Length: -5\r\n\r\n", "Content-Length: 99999999999999999999\r\n\r\n", "Content-Length: 40000000\r\n\r\n", "x" * 70000,
                     "Content-Length: 5" + "x" * 70000):
            with self.subTest(text=text[:40]):
                self.assertEqual(ask("frames", [text]), [[], False])

    def test_places_count_in_utf_16(self):
        line = "aé€😀b"  # 1, 2, 3, 4 and 1 bytes
        places = ask("units", [[line, bytes] for bytes in range(-1, 14)])
        self.assertEqual([units for units, _ in places], [0, 0, 1, 1, 2, 2, 2, 3, 3, 3, 3, 5, 6, 6, 6])
        self.assertEqual([bytes for _, bytes in places], [0, 0, 1, 1, 3, 3, 3, 6, 6, 6, 6, 10, 11, 11, 11])
        self.assertEqual(ask("bytes", [[line, units] for units in range(-1, 9)]), [0, 0, 1, 3, 6, 6, 10, 11, 11, 11])  # never inside of a letter

    def test_an_address_and_its_file(self):
        if os.name != "nt":
            path, key = "/home/My Game/Açaí #1%.cpp", "/home/My Game/Açaí #1%.cpp"  # capital letters are other files there
            self.assertEqual(ask("address", [path]), [["file:///home/My%20Game/A%C3%A7a%C3%AD%20%231%25.cpp", key, key]])
            return self.assertEqual(ask("keys", ["file:///home/A%2Ecpp", "FILE:///home/A.cpp", "untitled:1", ""]), ["/home/A.cpp", "/home/A.cpp", "", ""])
        key = "f:/my game/açaí #1%.cpp"
        self.assertEqual(ask("address", ["F:\\My Game\\Açaí #1%.cpp", "\\\\Server\\Part\\a.py"]),
                         [["file:///F:/My%20Game/A%C3%A7a%C3%AD%20%231%25.cpp", key, key], ["file://Server/Part/a.py", "//server/part/a.py", "//server/part/a.py"]])
        self.assertEqual(ask("keys", ["file:///f%3A/A.cpp", "FILE:///F:/a.cpp", "untitled:1", ""]), ["f:/a.cpp", "f:/a.cpp", "", ""])


class ClientTest(unittest.TestCase):
    def setUp(self):
        self.log = PLACE / f"{self.id().rsplit('.', 1)[-1]}.log"
        self.file = str(PLACE / "a.cpp")
        self.key = self.file.replace("\\", "/").lower() if os.name == "nt" else self.file

    def script(self, *steps, modes=(), limits=None, **more):
        return {"program": sys.executable, "arguments": ["-B", str(ROOT / "tests/fake_lsp.py"), str(self.log), *modes], "root": str(PLACE), "limits": limits or {}, "steps": steps, **more}

    def run_client(self, *steps, **more):
        *results, longest = ask("client", self.script(*steps, **more))
        self.assertLess(longest, WAITS)
        return results

    def got(self, method=None):
        lines = [json.loads(line) for line in self.log.read_text(encoding="utf-8").splitlines()]
        return [line.get("params") for line in lines if line.get("method") == method] if method else lines

    def assert_gone(self, *processes):
        end = time.monotonic() + 5
        while any(map(is_running, processes)) and time.monotonic() < end:
            time.sleep(0.05)
        self.assertEqual([each for each in processes if is_running(each)], [])

    def test_a_file_gets_its_problems(self):
        _, _, ready, first, version, second, _, _, end = self.run_client(
            ["open", self.file, "cpp", "old"], ["change", self.file, "int a;\n  é😀 error warning"], ["ready"], ["problems"],
            ["change", self.file, "fine"], ["problems"], ["save", self.file, "fine"], ["stop"], ["ended"])
        self.assertEqual(ready, [READY, ""])
        text = "in é😀 error warning"
        self.assertEqual(first, [[self.key, 2, [[1, 6, 1, 11, 1, "error " + text, "fake"], [1, 12, 1, 19, 2, "warning " + text, "fake"]]]])
        self.assertEqual((version, second), (3, [[self.key, 3, []]]))
        self.assertEqual(end, [ENDED, ""])
        opened = self.got("textDocument/didOpen")
        self.assertEqual([(each["textDocument"]["version"], each["textDocument"]["languageId"]) for each in opened], [(2, "cpp")])  # only the last text of before
        self.assertEqual(self.got("textDocument/didSave")[0]["text"], "fine")
        self.assertEqual([line["method"] for line in self.got() if "method" in line][-2:], ["shutdown", "exit"])
        self.assert_gone(self.got()[0]["process"])

    def test_a_closed_file_has_none(self):
        *_, closed, _, again = self.run_client(["open", self.file, "cpp", "error"], ["ready"], ["problems"], ["close", self.file], ["problems", 0.5],
                                               ["open", self.file, "cpp", "error"], ["problems"])
        self.assertEqual(closed, [])
        self.assertEqual(len(again[0][2]), 1)
        self.assertEqual(len(self.got("textDocument/didClose")), 1)

    def test_a_server_that_hears_no_files_gets_none(self):
        self.run_client(["open", self.file, "cpp", "error"], ["ready"], ["change", self.file, "a"], ["save", self.file, "a"], ["close", self.file], ["ask", "test/echo", 1], ["answer"], modes=["none"])
        self.assertEqual([line["method"] for line in self.got()[1:]], ["initialize", "initialized", "test/echo"])

    def test_questions(self):
        early, _, _, echo, _, refused = self.run_client(["ask", "test/echo", 1], ["ready"], ["ask", "test/echo", {"a": ["é"]}], ["answer"], ["ask", "test/refuse", {}], ["answer"])
        self.assertEqual(early, 0)
        self.assertEqual(echo, [{"result": {"a": ["é"]}}])
        self.assertEqual(refused, [{"error": "I refuse"}])

    def test_a_late_answer_is_not_heard(self):
        """The server answers it only after it was told that nobody waits, so that no slow computer mixes the two up."""
        _, _, late, _, echo = self.run_client(["ready"], ["ask", "test/late", {}, 200], ["answer"], ["ask", "test/echo", 1], ["answer"])
        self.assertEqual(late, [{"error": "the server did not answer in time"}])
        self.assertEqual(echo, [{"result": 1}])
        self.assertEqual(len(self.got("$/cancelRequest")), 1)

    def test_a_question_that_is_taken_back(self):
        *_, asked, _, _, echo = self.run_client(["ready"], ["ask", "test/late", {}], ["cancel"], ["ask", "test/echo", 1], ["answer"])
        self.assertEqual(echo, [{"result": 1}])
        self.assertEqual(self.got("$/cancelRequest"), [{"id": asked}])

    def test_the_questions_of_a_server_are_answered(self):
        self.run_client(["ready"], ["ask", "test/ask", {}], ["answer"], ["wait", 0.3])
        answers = {line["id"]: line for line in self.got() if "method" not in line and "id" in line}
        self.assertEqual([answers[f"own-{number}"].get("result") for number in range(3)], [[None, None], {"applied": False}, None])
        self.assertEqual(answers["own-3"]["error"]["code"], -32601)

    def test_only_warnings_and_errors_are_shown(self):
        *_, messages = self.run_client(["ready"], ["ask", "test/say", {"type": 3, "text": "index 5%"}], ["answer"], ["ask", "test/say", {"type": 1, "text": "x" * 5000}], ["answer"], ["messages"])
        self.assertEqual(messages, ["x" * 2000 + "..."])

    def test_strange_messages_do_not_end_it(self):
        *_, answer, problems = self.run_client(["ready"], ["ask", "test/others", {}], ["answer"], ["problems", 0.2])
        self.assertEqual((answer, problems), ([{"result": "still here"}], []))

    def test_text_that_is_no_message_is_left_out(self):
        *_, problems = self.run_client(["open", self.file, "cpp", "error"], ["ready"], ["problems"], modes=["noise"])
        self.assertEqual(len(problems[0][2]), 1)

    def test_a_server_without_versions(self):
        *_, problems = self.run_client(["open", self.file, "cpp", "error"], ["ready"], ["problems"], modes=["old"])
        self.assertIsNone(problems[0][1])

    def test_broken_frames_end_it(self):
        *_, end, answer = self.run_client(["ready"], ["ask", "test/broken", {"text": "Content-Length: many\r\n\r\n"}], ["ended"], ["answer"])
        self.assertEqual(end, [ENDED, "what it writes is not the protocol of language servers"])
        self.assertEqual(answer, [{"error": "the server ended"}])
        self.assert_gone(self.got()[0]["process"])

    def test_a_flood_ends_it(self):
        *_, end, wakes = self.run_client(["ready"], ["wakes"], ["ask", "test/flood", {}], ["ended"], ["wakes"])
        self.assertEqual(end, [ENDED, "it sent too many messages"])
        self.assertLess(wakes, 5)  # what nobody waits for wakes nobody
        self.assert_gone(self.got()[0]["process"])

    def test_a_fall_says_its_last_line(self):
        self.assertEqual(self.run_client(["ready"], modes=["falls"]), [[ENDED, "no config found"]])
        *_, end, answer = self.run_client(["ready"], ["ask", "test/fall", {}], ["ended"], ["answer"], modes=["child"])
        self.assertEqual((end, answer), ([ENDED, "the reason of the fall"], [{"error": "the server ended"}]))
        self.assert_gone(self.got()[-1].get("process", 0), *[line["child"] for line in self.got() if "child" in line])

    def test_a_program_that_is_not_there(self):
        self.assertEqual(self.run_client(["ready"], problem="clangd is not installed"), [[ENDED, "clangd is not installed"]])
        self.assertEqual(self.run_client(["ready"], program=str(PLACE / "none.exe"))[0], [ENDED, "it did not start, Windows says error 2" if os.name == "nt" else "it did not start: No such file or directory"])

    def test_a_server_that_never_answers_is_ended(self):
        self.assertEqual(self.run_client(["ready"], modes=["silent"], limits={"start": 1500}), [[ENDED, "the server did not answer in time"]])
        self.assert_gone(self.got()[0]["process"])

    def test_a_server_that_does_not_go_is_ended(self):
        *_, end = self.run_client(["ready"], ["stop"], ["ended"], modes=["stays", "child"], limits={"stop": 500})
        self.assertEqual(end, [ENDED, ""])
        self.assert_gone(self.got()[0]["process"], self.got()[1]["child"])

    def test_a_server_that_reads_nothing_holds_nobody(self):
        _, _, unsent, _ = self.run_client(["open", self.file, "cpp", ""], ["ready"], ["large", self.file, 20], ["drop"], modes=["deaf"])
        self.assertGreater(unsent, 15 << 20)
        self.assert_gone(self.got()[0]["process"])

    def test_it_ends_with_the_window(self):
        window = subprocess.Popen([PROBE, "client"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL)
        window.stdin.write(json.dumps(self.script(["ready"], ["wait", 60], modes=["child"])).encode())
        window.stdin.close()
        end = time.monotonic() + 10
        while time.monotonic() < end and not (self.log.exists() and self.got("initialize")):
            time.sleep(0.05)
        processes = [self.got()[0]["process"], self.got()[1]["child"]]
        self.assertTrue(all(map(is_running, processes)))
        window.kill()
        window.wait()
        self.assert_gone(*processes[:STARTED_TOO])

    def test_a_window_that_goes_at_once_leaves_no_program(self):
        self.run_client(["drop"])
        time.sleep(1)
        if self.log.exists():
            self.assert_gone(self.got()[0]["process"])


def change(line, start, end, text, last=None):
    return {"range": {"start": {"line": line, "character": start}, "end": {"line": line if last is None else last, "character": end}}, "newText": text}


class RenamePlanTest(FolderTest):
    """What a server answers to a rename is data, and nothing of it leaves the folder."""

    def plan(self, changes, given=(), **more):
        answer = {"changes": {self.address(path): edits for path, edits in changes.items()}, **more}
        return ask("plan", {"folder": self.folder.as_posix(), "answer": answer, "given": [[(self.folder / path).as_posix(), lines] for path, lines in given]})

    def address(self, path):
        return pathlib.Path(self.folder / path).as_uri()

    def test_places_are_the_ones_of_the_buffer(self):
        self.write("a.cpp", "\tint é😀 = old;\r\n\told();\r\n"), self.write("b.cpp", "not this")
        self.assertEqual(self.plan({"a.cpp": [change(1, 1, 4, "new"), change(0, 11, 14, "new")], "b.cpp": [change(0, 0, 3, "new")]}, [("b.cpp", ["old text"])]), [
            ["a.cpp", "    int é😀 = old;\n    old();\n", [[0, 17, 0, 20, "new"], [1, 4, 1, 7, "new"]]], ["b.cpp", "old text", [[0, 0, 0, 3, "new"]]]])

    def test_nothing_outside_of_the_folder(self):
        away = self.folder.parent / "away"
        away.mkdir()
        (away / "a.cpp").write_text("old")
        link_to(away, self.folder / "linked")
        self.write(".git/config", "old"), self.write("in/a.cpp", "old")
        one = [change(0, 0, 3, "new")]
        for path in ("../away/a.cpp", "in/../../away/a.cpp", "linked/a.cpp", ".git/config", ".GIT/config", "not-there.cpp", "in"):
            with self.subTest(path):
                answer = {"changes": {self.folder.as_uri() + "/" + path: one, self.address("in/a.cpp"): one}}
                self.assertEqual(ask("plan", {"folder": self.folder.as_posix(), "answer": answer, "given": []}), "it would change a file outside of the folder")
        for address in ("file://computer/share/a.cpp", "file:///", "https://a.b/c", ""):
            self.assertEqual(ask("plan", {"folder": self.folder.as_posix(), "answer": {"changes": {address: one}}, "given": []}), "it would change a file outside of the folder")
        self.assertEqual(self.plan({"in/a.cpp": one})[0][0], "in/a.cpp")

    def test_an_answer_that_can_not_be_followed_changes_nothing(self):
        self.write("a.cpp", "one two\n"), self.write("b.cpp", "\0\0"), self.write("c.cpp", "x" * (1 << 20) + "yy")
        first, many = [change(0, 0, 3, "new")], {f"m{number}.cpp": [change(0, 0, 0, "x")] for number in range(101)}
        for name in many:
            self.write(name, "x")
        for changes, why in (({"a.cpp": [*first, change(0, 2, 5, "x")]}, "a.cpp: the language server changes one place twice"), ({"a.cpp": [change(7, 0, 1, "x")]}, "a.cpp: the language server read another text"),
                             ({"a.cpp": [change(0, 3, 1, "x")]}, "the answer of the language server can not be used"), ({"a.cpp": [change(0, 0, 3, 5)]}, "the answer of the language server can not be used"),
                             ({"b.cpp": first}, "b.cpp is no text"), ({"c.cpp": first}, "c.cpp is too large or can not be read"), (many, "it would change more than 100 files or 20000 places")):
            self.assertEqual(self.plan(changes), why)
        whole = [{"textDocument": {"uri": self.address("a.cpp")}, "edits": first}]
        self.assertEqual(self.plan({}, documentChanges=[*whole, {"kind": "delete", "uri": self.address("b.cpp")}]), "it would create, move or delete files")
        self.assertEqual(self.plan({}, documentChanges=whole * 2), "it changes one file twice")
        self.assertEqual((self.plan({}), self.plan({}, documentChanges=[])), ([], []))


CLOCK = ("later 3", "later 6", "later 26")  # after each fall, a little more than the pause of before the next start


class WindowTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.log = self.place / "server.log"
        self.store.mkdir()
        self.trust()
        self.settle()

    def trust(self):
        (self.store / "assistant.json").write_text(json.dumps({"trusted": [self.folder.as_posix()]}), encoding="utf-8")

    def settle(self, *modes, **more):
        own = " ".join(f'"{each}"' for each in ((ROOT / "tests/fake_lsp.py").as_posix(), self.log.as_posix(), *modes))
        (self.store / "settings.json").write_text(json.dumps({"code.cpp-server": own, "code.python-server": own, **more}), encoding="utf-8")

    def got(self, method=None):
        lines = [json.loads(line) for line in self.log.read_text(encoding="utf-8").splitlines()] if self.log.exists() else []
        return [line.get("params") for line in lines if line.get("method") == method] if method else lines

    def processes(self):
        return [line["process"] for line in self.got() if "process" in line]

    def assert_gone(self, count=1):
        self.assertEqual(len(self.processes()), count)
        wait_until(lambda: not any(map(is_running, self.processes())), 10, "a server lives on")

    def told(self, state, panel="bottom"):
        return [name for where, name, _, _ in state["names"] if where == panel]

    def test_errors_come_move_and_go(self):
        self.write("a.cpp", "int a;\n  int b; // é😀 error\nint c; // warning\n")
        first, listed, there, moved, more, gone = self.play_remembering(
            "open a.cpp", 'until "problems":2', "state", "run panel.problems", "wait 10", "names",
            'click "bottom/warning in int c; // warning"', "wait 10", "state", "key ctrl+home", "key enter", "wait 30", "state",
            "key ctrl+end", "type error", 'until "problems":3', "state",
            "key ctrl+a", "type fine", 'until "problems":0', "wait 30", "state")
        self.assertEqual((first["problems"], first["firstProblem"]), (2, "error in int b; // é😀 error"))
        self.assertEqual([(each["name"], each["stage"], each["files"], each["notice"], each["needsTrust"]) for each in first["servers"]], [("clangd", READY, 1, "", False)])
        self.assertEqual([name for name in self.told(listed) if " in int" in name], ["error in int b; // é😀 error", "warning in int c; // warning"])
        self.assertEqual((there["line"], moved["problems"], more["problems"], gone["problems"]), (3, 2, 3, 0))
        self.assert_gone()

    def test_errors_stay_with_their_lines_while_the_server_says_nothing(self):
        self.settle("first")
        self.write("a.cpp", "int a;\nint b;\nint c; // error\nint d;\n")
        look = "wait 10", 'click "bottom/error in int c; // error"', "wait 10", "state", "key ctrl+home"
        states = self.play_remembering("open a.cpp", 'until "problems":1', "run panel.problems", *look, "key enter", *look, "key enter", *look, "key ctrl+z", *look, "key ctrl+z", *look,
                                       "key ctrl+end", "key enter", *look, "key end", "key delete", *look)
        self.assertEqual([state["line"] for state in states], [3, 4, 5, 4, 3, 3, 2])
        self.assertEqual({state["lineText"] for state in states}, {"int c; // error"})

    def test_the_mouse_over_the_letters_says_all(self):
        self.write("a.cpp", "error here\n" * 60)
        go = "open a.cpp", 'until "problems":60', "wait 10"
        tab = next(x for _, name, x, _ in self.play_remembering(*go, "names")[0]["names"] if name == "##tab")  # the text begins under the end of it
        seen = self.play_remembering(*go, *(step for x in (tab + 45, tab + 600) for step in (f"move {x:.0f} 400", "wait 20", "names")))
        self.assertEqual(["error in error here" in [name for _, name, _, _ in state["names"]] for state in seen], [True, False])

    def test_a_tab_that_is_not_in_front(self):
        self.write("a.cpp", "int a;\n"), self.write("b.txt", "error\n")
        ed = self.start()
        ed.open(path="a.cpp")
        wait_until(lambda: self.got("textDocument/didOpen"))
        ed.open(path="b.txt")
        self.assertNotIn("problems", ed.code(path="a.cpp"))
        ed.change_code(path="a.cpp", changes=[{"old": "int a;", "new": "error\nwarning"}])
        self.assertEqual(wait_until(lambda: ed.code(path="a.cpp").get("problems")), ["1: error in error", "2: warning: warning in warning"])
        self.assertNotIn("problems", ed.code(path="b.txt"))
        ed.change_code(path="a.cpp", text="error\n" * 50, save=True)
        wait_until(lambda: len(ed.code(path="a.cpp").get("problems", [])) == 21)
        self.assertEqual(ed.code(path="a.cpp")["problems"][-1], "and 30 more")  # each one costs tokens
        self.assertEqual(wait_until(lambda: self.got("textDocument/didSave"))[0]["text"], "error\n" * 50)
        self.assertEqual(len(self.got("textDocument/didOpen")), 1)

    def test_a_folder_without_trust_starts_nothing(self):
        (self.store / "assistant.json").unlink()
        self.write("a.cpp", "error\n")
        before, names = self.play_remembering("open a.cpp", "wait 60", "state", "run panel.problems", "wait 10", "names")
        self.assertEqual((before["problems"], [(each["stage"], each["process"], each["needsTrust"]) for each in before["servers"]]), (0, [(-1, 0, True)]))
        self.assertIn("Trust This Folder...", self.told(names))
        self.assertEqual(self.got(), [])
        after = self.play_remembering("wait 10", 'click "Trust This Folder..."', "see Trust this folder", 'click "Trust this folder"', 'until "problems":1', "state")[0]
        self.assertFalse(after["servers"][0]["needsTrust"])
        self.assert_gone()

    def test_switched_off_it_does_nothing(self):
        self.settle(**{"code.language-servers": False})
        self.write("a.cpp", "error\n")
        state = self.play_remembering("open a.cpp", "wait 60", "state")[0]
        self.assertEqual((state["servers"], state["problems"], self.got()), ([], 0, []))

    def test_the_switch_counts_at_once(self):
        self.write("a.cpp", "error\n")
        ed = self.start()
        ed.open(path="a.cpp")
        wait_until(lambda: ed.code(path="a.cpp").get("problems"))
        ed.set_settings(values={"code.language-servers": False})
        wait_until(lambda: "problems" not in ed.code(path="a.cpp"))
        self.assert_gone()
        ed.set_settings(values={"code.language-servers": None})
        wait_until(lambda: ed.code(path="a.cpp").get("problems"))
        self.assertEqual(len(self.processes()), 2)
        with self.assertRaisesRegex(Exception, "Only the person chooses the program"):
            ed.set_settings(values={"code.cpp-server": "cmd.exe"})

    def test_a_server_that_falls_starts_again_and_then_rests(self):
        self.settle("falls")
        self.write("a.cpp", "error\n")
        steps = [step for number, later in enumerate(CLOCK, 1) for step in (f'until "falls":{number}', "state", later)]
        *falls, off, still, again = self.play_remembering("open a.cpp", *steps, 'until "falls":4', "state", "later 100", "wait 60", "state", "run code.restart-servers", 'until "falls":1', "state")
        for state in (*falls, again):
            self.assertEqual((state["servers"][0]["notice"], state["problems"]), ("clangd ended: no config found. It starts again", 0))
        for state in (off, still):
            self.assertEqual(state["servers"][0]["notice"], "clangd ended: no config found. It ended too often and stays off until the command Language Servers: Restart")
        self.assert_gone(5)

    def test_a_server_that_falls_takes_its_errors_with_it(self):
        self.write("a.cpp", "error\n")
        fallen, back = self.play_remembering("open a.cpp", 'until "problems":1', "key ctrl+end", "type end now", 'until "falls":1', "state", *["key backspace"] * 7, "later 3", 'until "problems":1', "state")
        self.assertEqual((fallen["problems"], fallen["servers"][0]["notice"]), (0, "clangd ended: the file ended it. It starts again"))
        self.assertEqual(back["servers"][0]["notice"], "")
        self.assert_gone(2)

    def test_a_program_that_is_not_there(self):
        self.settle(**{"code.cpp-server": "no-program-of-this-name --stdio"})
        self.write("a.cpp", "error\n")
        names = self.play_remembering("open a.cpp", 'until "notice":"clangd: the program of the settings was not found"', "run panel.problems", "wait 10", "names")[0]
        self.assertNotIn("Trust This Folder...", self.told(names))

    def test_it_ends_when_its_last_file_is_closed(self):
        self.write("a.cpp", "error\n")
        early, late = self.play_remembering("open a.cpp", 'until "problems":1', "run file.close", "wait 10", "later 20", "wait 10", "state", "later 11", 'until "servers":[]', "state")
        self.assertEqual(([(each["stage"], each["files"]) for each in early["servers"]], late["servers"]), ([(READY, 0)], []))
        self.assertEqual([line["method"] for line in self.got()[1:]], ["initialize", "initialized", "textDocument/didOpen", "textDocument/didClose", "shutdown", "exit"])
        self.assert_gone()

    def test_an_error_of_python_is_there_once(self):
        self.write("a.py", "def f(: # error\n")
        state = self.play_remembering("open a.py", 'until "firstProblem":"error in', "wait 40", "state")[0]
        self.assertEqual((state["problems"], state["servers"][0]["name"]), (1, "A language server for Python"))

    def ready(self, text="", *modes, name="a.cpp"):
        if modes:
            self.settle(*modes)
        self.write(name, text)
        return f"open {name}", 'until "goesToDefinitions":true', "key ctrl+end"

    def test_completion_of_the_server(self):
        listed, taken, back = self.play_remembering(*self.ready("int é; make_known\n"), "type é ma", 'until "word":"make_first(int a)"', "state", "key downarrow", "key enter", "wait 10", "state", "key ctrl+z", "wait 10", "state")
        self.assertEqual(listed["words"], ["make_first(int a)", "make_second", "make_with_header", "make_hidden", "make_known"])
        self.assertEqual((taken["lineText"], taken["words"], back["lineText"]), ("é make_second", [], "é ma"))

    def test_completion_puts_its_header_in_the_same_undo(self):
        taken, back = self.play_remembering(*self.ready("int a;\n"), "type make_w", 'until "word":"make_with_header"', "key tab", "wait 10", "state", "key ctrl+z", "wait 10", "state")
        self.assertEqual((taken["lines"], taken["line"], taken["lineText"], taken["column"]), (3, 3, "make_with_header", 17))
        self.assertEqual((back["lines"], back["lineText"]), (2, "make_w"))

    def test_completion_after_a_dot_and_by_the_mouse(self):
        after, taken = self.play_remembering(*self.ready("a"), "type .", 'until "word":"member"', "state", 'click "method()"', "wait 10", "state")
        self.assertEqual((after["words"], taken["lineText"]), (["member", "method()"], "a.method"))

    def test_an_answer_that_is_late_opens_nothing(self):
        gone, last = self.play_remembering(*self.ready("", "slow"), "type m", "wait 20", "key escape", "wait 10", "state", "type a", 'until "word":"make_first(int a)"', "wait 20", "state")
        self.assertEqual((gone["words"], last["lineText"], len(last["words"])), ([], "ma", 4))

    def test_enter_is_for_the_text_when_the_word_is_written(self):
        state = self.play_remembering(*self.ready(), "type make_second", 'until "word":"make_second"', "key enter", "wait 10", "state")[0]
        self.assertEqual((state["lines"], state["line"], state["words"]), (2, 2, []))

    def test_the_signature_follows_the_parameters(self):
        first, second, closed = self.play_remembering(*self.ready("make"), "type (", 'until "parameter":"int é"', "state", "type 1,", 'until "parameter":"int b"', "state", "key ctrl+end", "type )", 'until "signature":""', "state")
        self.assertEqual((first["signature"], second["signature"], closed["signature"]), ("make(int é, int b)", "make(int é, int b)", ""))

    def test_the_references_are_a_list_to_choose_from(self):
        self.write("other.cpp", "int a;\n\tmake(1);\n")
        listed, fewer, there = self.play_remembering(*self.ready("int é; make();\nint make"), "key shift+f12", "wait 30", "names", "type other", "wait 5", "names", "key enter", "wait 10", "state")
        shown = [[name for _, name, _, _ in state["names"] if "make" in name] for state in (listed, fewer)]
        self.assertEqual((sorted(shown[0]), shown[1]), (["int make", "int é; make();", "make(1);"], ["make(1);"]))
        self.assertEqual((there["document"], there["line"], there["column"]), ("other.cpp", 2, 5))

    def test_a_rename_shows_its_files_and_changes_them_in_the_tabs(self):
        self.write("other.cpp", "int a;\r\n\tmake(1);\r\n")
        chosen, done, back = self.play_remembering(*self.ready("int é; make();\nmake"), "key f2", 'until "stage":"name"', "wait 5", "type made", "key enter", 'until "stage":"files"', "state",
                                                   'click "Rename in These Files"', 'until "stage":"closed"', "wait 5", "state", "run edit.undo", "wait 5", "state", "run edit.redo", "wait 5", "run file.save-all", "wait 10")
        self.assertEqual((chosen["rename"]["files"], chosen["lineText"]), ([["a.cpp", 2], ["other.cpp", 1]], "make"))
        self.assertEqual((done["document"], done["lineText"], back["lineText"]), ("a.cpp", "made", "make"))
        self.assertEqual((self.folder / "a.cpp").read_text(encoding="utf-8"), "int é; made();\nmade")
        self.assertEqual((self.folder / "other.cpp").read_bytes(), b"int a;\r\n\tmade(1);\r\n")

    def test_a_rename_is_whole_or_not_at_all(self):
        self.write("other.txt", "make\n")
        before = "open other.txt", "wait 5", "type x", *self.ready("make"), "key f2", 'until "stage":"name"', "wait 5"
        refused, last = self.play_remembering(*before, "type made", "key enter", 'until "stage":"files"', 'click "Rename in These Files"', 'until "problem":"other.txt is not', "state",
                                              "key escape", "wait 5", "key f2", 'until "stage":"name"', "wait 5", "type outside", "key enter", 'until "problem":"It was not', "state")
        self.assertEqual((refused["lineText"], refused["rename"]["stage"]), ("make", "files"))
        self.assertEqual((last["rename"]["problem"], last["rename"]["files"]), ("It was not renamed: it would change a file outside of the folder", []))
        self.assertEqual((self.folder / "other.txt").read_text(), "make\n")

    def test_format_is_one_step_of_undo(self):
        done, back = self.play_remembering(*self.ready("int  é;   int b;\nint   c;"), "key shift+alt+f", 'until "lineText":"int c;"', "state", "key ctrl+z", "wait 5", "state")
        self.assertEqual((done["column"], back["lineText"]), (7, "int   c;"))
        self.assertEqual(self.got("textDocument/formatting")[0]["options"], {"tabSize": 4, "insertSpaces": True})

    def test_one_language_without_a_server(self):
        self.settle(**{"code.cpp-server": "off"})
        self.write("a.cpp", "error\n"), self.write("b.py", "# error\n")
        state = self.play_remembering("open a.cpp", "wait 10", "open b.py", 'until "problems":1', "state")[0]
        self.assertEqual([(each["stage"], each["notice"], each["needsTrust"]) for each in state["servers"]], [(-1, "", False), (READY, "", False)])

    def test_the_mouse_over_a_word_asks_the_server(self):
        self.write("a.cpp", "make_it here\n" * 60)
        go = "open a.cpp", 'until "goesToDefinitions":true', "wait 10"
        tab = next(x for _, name, x, _ in self.play_remembering(*go, "names")[0]["names"] if name == "##tab")
        over, beside = self.play_remembering(*go, f"move {tab + 45:.0f} 400", 'until "hover":"int make_it()', "state", f"move {tab + 600:.0f} 400", "wait 20", "state")
        self.assertEqual((over["hover"], beside["hover"]), ("int make_it()\nMakes it.", ""))

    def test_f12_goes_to_the_definition(self):
        self.write("made.h", "// é\nint é make();\n")
        state = self.play_remembering(*self.ready("make"), "key f12", 'until "line":2', "state")[0]
        self.assertEqual((state["document"], state["lineText"], state["column"]), ("made.h", "int é make();", 8))

    def test_a_definition_on_another_computer_is_not_opened(self):
        for target in ("file://127.0.0.1/share/a.h", "file:////127.0.0.1/share/a.h", "https://example.com/a.h", "file:///C:/no/such/file.h"):
            with self.subTest(target):
                state = self.play_remembering(*self.ready(f"// from {target}\nmake"), "key f12", "wait 40", "state")[0]
                self.assertEqual((state["document"], state["line"]), ("a.cpp", 2))

    def test_nonsense_of_a_server_does_nothing(self):
        steps = [step for letter in "make.(,x" for step in (f"type {letter}", "wait 8")]
        state = self.play_remembering(*self.ready("", "rubbish"), *steps, "key f12", "wait 20", "state")[0]
        self.assertEqual((state["words"], state["hover"], state["signature"], state["servers"][0]["stage"]), ([], "", "", READY))

    def test_a_window_that_is_killed_takes_its_server_with_it(self):
        self.settle("child")
        self.write("a.cpp", "error\n")
        ed = self.start()
        ed.open(path="a.cpp")
        wait_until(lambda: ed.code(path="a.cpp").get("problems"))
        child = next(line["child"] for line in self.got() if "child" in line)
        self.assertTrue(is_running(child))
        os.kill(ed.process, getattr(signal, "SIGKILL", signal.SIGTERM))
        self.assert_gone()
        if os.name == "nt":
            wait_until(lambda: not is_running(child), 10, "what the server started lives on")
        else:
            os.kill(child, signal.SIGKILL)


if __name__ == "__main__":
    unittest.main()
