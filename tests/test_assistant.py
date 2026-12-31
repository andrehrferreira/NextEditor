"""The bar of the assistant: what it draws from a state in a file, and how the host keeps it alive.

Every bar here is hidden and gets its presses as messages of Windows to its own window, so the keyboard and the mouse of the person
stay where they are. The pictures are in zig-out/assistant/.
"""
from contextlib import suppress
import ctypes
from ctypes import wintypes
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time
import unittest

from editor import PROGRAM, FolderTest, on_windows, wait_until
from host import HostTest

if os.name == "nt":
    import winreg

PICTURES = PROGRAM.parents[2] / "assistant" if PROGRAM.parents[1].name == "gate" else PROGRAM.parents[1] / "assistant"
WM_NULL, WM_CLOSE, WM_KEYDOWN, WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, VK_ESCAPE = 0, 0x10, 0x100, 0x200, 0x201, 0x202, 0x1B
CLOSES_TO_REOPEN = 1
BAR = ("--set", "assistant.enabled=true")
PROJECTS = [
    {"process": 11, "session": "a", "project": "Site", "title": "Fix the menu of the phone", "state": "working"},
    {"process": 12, "session": "b", "project": "Engine", "title": "Delete the old build folder?", "state": "waits for the person"},
    {"process": 13, "session": "c", "project": "Assets3D", "title": "Hair of the second character", "state": "waiting"},
]
if os.name == "nt":
    user = ctypes.WinDLL("user32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    user.PostMessageW.argtypes = (wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM)
    user.SendMessageTimeoutW.argtypes = (*user.PostMessageW.argtypes, wintypes.UINT, wintypes.UINT, ctypes.c_void_p)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.GetProcessTimes.argtypes = (wintypes.HANDLE, *[ctypes.POINTER(wintypes.FILETIME)] * 4)


def window_of(process):
    """The window of a bar, which no list of the desktop shows."""
    found = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def look(window, _):
        owner, name = wintypes.DWORD(), ctypes.create_unicode_buffer(64)
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        user.GetClassNameW(window, name, 64)
        if owner.value == process and name.value == "NextEditor":
            found.append(window)
        return True

    user.EnumWindows(look, 0)
    return found[0] if found else None


def processor_time(process):
    """Seconds of the processor that a program used."""
    handle = kernel.OpenProcess(0x1000, False, process)
    times = [wintypes.FILETIME() for _ in range(4)]
    kernel.GetProcessTimes(handle, *map(ctypes.byref, times))
    kernel.CloseHandle(wintypes.HANDLE(handle))
    return sum((each.dwHighDateTime << 32 | each.dwLowDateTime) for each in times[2:]) / 1e7


@on_windows  # Linux has no bar yet
class BarTest(FolderTest):
    def setUp(self):
        super().setUp()
        self.file = self.folder / "bar.json"
        PICTURES.mkdir(exist_ok=True)

    def bar(self, name, *extra, **state):
        self.show(name, **state)
        self.process = subprocess.Popen([str(PROGRAM), "--bar-state", str(self.file), "--hidden", "--settings", str(self.store), "--scale", "1", *extra])
        self.addCleanup(self.process.wait)
        self.addCleanup(self.process.kill)
        self.window = wait_until(lambda: window_of(self.process.pid), 20, "the bar has no window")
        return self.picture(name)

    def show(self, name, **state):
        picture = PICTURES / f"bar-{name}.png"
        picture.unlink(missing_ok=True)
        self.file.write_text(json.dumps({"opens": 1, "isShown": True, "picture": picture.as_posix(), **state}), encoding="utf-8")

    def did(self, what):
        """What the person did on the bar, and which pictures it wrote."""
        try:
            lines = (self.folder / "bar.json.did").read_text(encoding="utf-8").splitlines()
        except OSError:
            return []
        return [line for line in map(json.loads, lines) if what in (line.get("do"), line.get("did"))]

    def picture(self, name):
        return wait_until(lambda: next((each for each in self.did("picture") if each["file"].endswith(f"bar-{name}.png")), None), 20, f"no picture of {name}")

    def press(self, x, y):
        place = int(y) << 16 | int(x)
        for message in (WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP):
            user.PostMessageW(self.window, message, 0, place)
            time.sleep(0.15)

    def test_every_state_can_be_read(self):
        """No text under 16 pixels, and none with a contrast under 7 to 1."""
        states = {
            "projects": {"projects": PROJECTS},
            "empty": {"microphone": "listening"},
            "question": {"microphone": "hearing", "projects": PROJECTS, "question": {"id": "q", "project": "Engine", "title": "Delete the old build folder?", "detail": "rm -rf build/old", "choices": ["Yes", "Yes, and do not ask again", "No"], "isRisky": True}},
            "order": {"microphone": "muted", "projects": PROJECTS[:1], "order": {"id": "o", "project": "Site", "text": "Run the tests of the menu and tell me what fails"}, "canWrite": True},
            "talk": {"microphone": "off", "projects": PROJECTS[:2], "canWrite": True, "problem": "The microphone is used by another program", "talk": [{"who": "you", "text": "What is Engine doing?"}, {"who": "assistant", "text": "It waits for you: it wants to delete the old build folder."}]},
        }
        looks = [self.bar("first", projects=PROJECTS)]
        for name, state in states.items():
            self.show(name, **state)
            looks.append(self.picture(name))
        for look in looks:
            self.assertGreaterEqual(look["text"], 15.9, look)
            self.assertGreaterEqual(look["contrast"], 7, look)

    def test_buttons_escape_and_zoom(self):
        look = self.bar("small", projects=PROJECTS)
        self.press(look["width"] - 26 * 1.25 * 1.5 - 20, 26)
        wait_until(lambda: self.did("zoom"), 10, "the button + did nothing")
        self.show("large", projects=PROJECTS)
        large = self.picture("large")
        self.assertGreater(large["width"], look["width"])
        self.assertGreater(large["text"], look["text"])
        self.press(100, large["height"] - 30)
        self.assertEqual(wait_until(lambda: self.did("open"), 10, "a project was not opened")[0]["session"], "c")
        user.PostMessageW(self.window, WM_KEYDOWN, VK_ESCAPE, 0)
        wait_until(lambda: self.did("hide"), 10, "Esc did not hide it")

    def test_at_rest_it_costs_no_processor(self):
        self.bar("rest", projects=PROJECTS)
        time.sleep(2)
        before = processor_time(self.process.pid)
        time.sleep(5)
        self.assertLess(processor_time(self.process.pid) - before, 0.05)


class BarLifeTest(HostTest):
    def started(self, *extra):
        self.want(True)
        self.line_of_host = self.host(*extra)
        self.addCleanup(self.end_bar)
        return self.line_of_host

    def want(self, on):
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"assistant.enabled": on}), encoding="utf-8")

    def end_bar(self):
        """The setting ends it, as for the person. A bar that is killed comes back."""
        self.want(False)
        wait_until(lambda: not self.last_bar or not window_of(self.last_bar), 10, "the bar goes on without the setting")

    last_bar = 0

    def bar_process(self, but=0):
        """The process of the bar when it has its window."""
        def look():
            process = self.line_of_host.call("status")["bar"]["process"]
            return process if process and process != but and window_of(process) else None
        self.last_bar = wait_until(look, 30, "the host opened no bar")
        return self.last_bar

    def test_a_bar_that_falls_comes_back_and_three_falls_are_enough(self):
        host = self.started()
        bar = 0
        for _ in range(3):
            bar = self.bar_process(but=bar)
            # It answers when it is open. One that is killed while the driver of the graphics card opens can stay in Windows for hours.
            wait_until(lambda bar=bar: user.SendMessageTimeoutW(window_of(bar), WM_NULL, 0, 0, 0, 1000, None), 20, "the bar does not answer")
            os.kill(bar, signal.SIGTERM)
        wait_until(lambda: host.call("status")["bar"]["isStopped"], 10, "it is opened again and again")
        host.playing("window").call("show_bar")
        self.bar_process(but=bar)

    def test_only_one_bar_and_it_ends_with_the_setting(self):
        self.started()
        bar = self.bar_process()
        second = subprocess.run([str(PROGRAM), "--bar", "--hidden", "--settings", str(self.store), "--set", "host.enabled=true", *BAR, "--host", f"--owner {os.getpid()}"], timeout=30)
        self.assertEqual(second.returncode, 3)
        self.assertEqual(self.bar_process(), bar)
        self.want(False)
        wait_until(lambda: not self.line_of_host.call("status")["bar"]["process"], 10, "the bar goes on without the setting")
        time.sleep(2)
        self.assertEqual(self.line_of_host.call("status")["bar"]["process"], 0)

    def test_the_bar_closes_for_an_update_and_waits_for_a_window(self):
        host = self.started()
        bar = self.bar_process()
        user.PostMessageW(window_of(bar), WM_CLOSE, CLOSES_TO_REOPEN, 0)
        wait_until(lambda: not host.call("status")["bar"]["process"], 10, "the bar stays in the way of the update")
        time.sleep(3)
        self.assertEqual(host.call("status")["bar"]["process"], 0)

    def test_hidden_by_the_person_stays_hidden(self):
        host = self.started()
        user.PostMessageW(window_of(self.bar_process()), WM_CLOSE, 0, 0)
        wait_until(lambda: not host.call("status")["bar"]["isShown"], 10, "the host does not know that it is hidden")

    def test_at_rest_it_tells_that_the_person_hid_it(self):
        host = self.started()
        bar = self.bar_process()
        time.sleep(3)  # it has asked the host and waits for an answer
        user.PostMessageW(window_of(bar), WM_CLOSE, 0, 0)
        wait_until(lambda: not host.call("status")["bar"]["isShown"], 10, "the host does not know that it is hidden")

    def test_the_setting_ends_a_bar_that_looked_at_it_just_now(self):
        host = self.started()
        self.bar_process()
        time.sleep(3)
        host.playing("window").call("show_bar")  # wakes it, and it looks at its settings
        time.sleep(0.1)
        self.assertTrue(host.call("status")["bar"]["isShown"])
        self.want(False)
        wait_until(lambda: not host.call("status")["bar"]["process"], 10, "the bar goes on without the setting")

    def test_a_bar_of_a_check_that_is_over_ends_at_once(self):
        self.want(True)
        ended = subprocess.run([sys.executable, "-c", "import os; print(os.getpid())"], capture_output=True, text=True, check=True).stdout.strip()
        line = [str(PROGRAM), "--bar", "--hidden", "--settings", str(self.store), "--set", "host.enabled=true", *BAR, "--host", f"--owner {ended}"]
        self.assertEqual(subprocess.run(line, timeout=30).returncode, 0)

    def test_the_bar_brings_the_host_back(self):
        self.addCleanup(self.end_host)  # after the bar, which would start it again
        self.started()
        bar, before = self.bar_process(), self.host_process()
        wait_until(lambda: "bar" in self.line_of_host.call("status"), 5, "no status")
        time.sleep(1)
        os.kill(before, signal.SIGTERM)
        wait_until(lambda: self.host_process() not in (0, before), 30, "nobody started the host again")
        self.line_of_host = self.line()
        self.assertEqual(self.bar_process(), bar)

    def test_the_status_bar_of_a_window_shows_the_bar(self):
        self.want(False)
        window, editor = self.window(idle=1)
        self.line_of_host = self.line()
        editor.window_input(steps=["until Host runs"])
        self.want(True)
        self.addCleanup(self.end_bar)
        user.PostMessageW(window_of(self.bar_process()), WM_CLOSE, 0, 0)
        wait_until(lambda: not self.line_of_host.call("status")["bar"]["isShown"], 10, "the bar was not hidden")
        editor.window_input(steps=["until Show the assistant", 'click "Show the assistant"'])
        wait_until(lambda: self.line_of_host.call("status")["bar"]["isShown"], 10, "the button did not show the bar")
        window.kill()
        time.sleep(3)
        self.assertTrue(self.line_of_host.call("status")["bar"]["process"], "the host left the bar alone without a window")


class SignInTest(HostTest):
    """The start with Windows, in a key of the registry of this test. The one of the person is only read."""
    KEY = f"Software\\NextEditor checks\\{os.getpid()}"

    def setUp(self):
        super().setUp()
        self.addCleanup(self.remove_key)  # it is not there at first, as the one of the person on a new account of Windows
        self.addCleanup(self.want, **{"assistant.enabled": False})  # the host takes its line back before the key goes

    def want(self, **settings):
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps(settings), encoding="utf-8")

    def remove_key(self):
        with suppress(FileNotFoundError):
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, self.KEY)

    def line_in(self, key):
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as opened:
                return winreg.QueryValueEx(opened, "NextEditor")[0]
        except FileNotFoundError:  # a new account of Windows has not even the key
            return None

    def test_only_with_the_assistant_and_its_setting(self):
        run = r"Software\Microsoft\Windows\CurrentVersion\Run"
        of_person = self.line_in(run)
        self.want(**{"assistant.enabled": True, "host.with-windows": False})
        host = self.start_host("--sign-in", self.KEY)
        wait_until(lambda: self.line().call("status")["bar"]["process"], 20, "the host opened no bar")
        self.assertIsNone(self.line_in(self.KEY))
        self.want(**{"assistant.enabled": True})
        line = wait_until(lambda: self.line_in(self.KEY), 10, "Windows would not start the host")
        self.assertIn("nexthost.exe", line)
        self.assertIn(self.store.name, line)
        self.assertIn(PROGRAM.name, line)
        self.want(**{"assistant.enabled": False})
        wait_until(lambda: not self.line_in(self.KEY), 10, "it starts without the assistant")
        self.assertEqual(self.line_in(run), of_person)
        self.assertIsNone(host.poll())

    def test_a_check_does_not_name_another_key(self):
        self.assertEqual(self.start_host("--sign-in", r"Software\Microsoft\Windows\CurrentVersion\Run").wait(20), 2)


class TalkTest(HostTest):
    """The talk of the assistant and its orders, with tests/fake_claude.py for Claude Code and made-up windows.

    A sentence is the script of the fake program, and it begins with "|" or has one before its steps: what stands before it, with the
    lines of the program, is not a step."""

    FAKE = Path(__file__).with_name("fake_claude.py")
    TOOLS = {"windows", "services", "last_answer", "show", "news", "tell", "remember", "forget"}
    PAID = ("generate_image", "generate_3d", "generate_sound", "generate_speech", "ask_model", "judge", "job")
    TELL = '| use tell {"project": "Site", "sentences": [1]}'
    bar_process = 0

    def setUp(self):
        super().setUp()
        self.account = self.folder / "account-7f3a"
        self.account.mkdir()
        (self.account / "fake.json").write_text('{"in": true}', encoding="utf-8")
        self.want(True)
        self.addCleanup(self.end_host)  # after the bar, which would start it again
        self.agent = self.host("--claude", str(self.FAKE))
        self.addCleanup(self.end_bar)

        def look():
            process = self.agent.call("status")["bar"]["process"]
            return process if process and window_of(process) else None
        self.bar_process = wait_until(look, 30, "the host opened no bar")
        self.bar = self.agent.playing("bar", process=self.bar_process)

    def want(self, on):
        self.store.mkdir(exist_ok=True)
        (self.store / "settings.json").write_text(json.dumps({"assistant.enabled": on}), encoding="utf-8")

    def end_bar(self):
        """The setting ends it, as for the person, and the talk with it."""
        self.want(False)
        wait_until(lambda: not self.bar_process or not window_of(self.bar_process), 10, "the bar goes on without the setting")

    def made_up_window(self, project="Site"):
        """A window that only reports. Its process lives and has no pipe."""
        process = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(600)"])
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        line = self.line("window", process.pid)
        folder = f"C:/Work/{project}"
        line.call("hello", folder=folder, project=project)
        line.call("report", folder=folder, project=project, inFront=True,
                  conversations=[{"session": "session-1", "title": "Fix the menu", "state": "waiting", "active": True}],
                  accounts=[{"name": "work", "folder": self.account.as_posix(), "isUsed": True}])

    def state(self):
        return self.bar.call("bar_state", after=0)

    def say(self, text):
        """What the bar shows when the sentence has its answer, or a problem."""
        self.bar.call("say", text=text)

        def look():
            state = self.state()
            talk = state.get("talk") or []
            return state if state.get("problem") or talk and talk[-1]["who"] == "assistant" and talk[-1]["text"] != "…" else None
        return wait_until(look, 60, f"no answer to {text}")

    def answered(self, text):
        state = self.say(text)
        self.assertEqual(state.get("problem"), "")
        return state["talk"][-1]["text"]

    def talk_status(self):
        return self.agent.call("status")["talk"]

    def talks(self):
        """The options of each process of a talk."""
        try:
            return [json.loads(line) for line in (self.account / "talks.jsonl").read_text(encoding="utf-8").splitlines()]
        except FileNotFoundError:
            return []

    def read_by_model(self):
        """All that the stand-in got and said, from its files of the conversations."""
        texts = []

        def take(value):
            if isinstance(value, str):
                texts.append(value)
            elif isinstance(value, (dict, list)):
                for each in value.values() if isinstance(value, dict) else value:
                    take(each)

        for file in self.account.glob("projects/*/*.jsonl"):
            for line in file.read_text(encoding="utf-8").splitlines():
                take(json.loads(line))
        return "\n".join(texts)

    def test_the_assistant_gets_no_tool_that_spends_money(self):
        self.made_up_window()
        assistant = self.agent.playing("assistant")
        self.assertEqual({each["name"] for each in assistant.call("describe")}, self.TOOLS)
        for name in self.PAID:
            self.refuses("may not ask", assistant.call, name)
        for line in (assistant, self.agent):
            self.refuses("may not ask", line.call, "say", text="Oi")
            self.refuses("may not ask", line.call, "confirm", id="order-1")
            self.refuses("may not ask", line.call, "cancel", id="order-1")
        # The server of the talk itself has the role of the assistant, and no other.
        self.assertIn("may not ask", self.answered('| use generate_image {"prompt": "a cat"}'))
        options = self.talks()[0]
        for each in ("--restricted", "--strict-mcp-config", "--no-session-persistence"):
            self.assertIn(each, options)
        for name, value in (("--tools", ""), ("--setting-sources", ""), ("--allowedTools", "mcp__nexteditor"), ("--model", "haiku")):
            self.assertEqual(options[options.index(name) + 1], value, name)

    def test_the_order_has_the_words_as_written_and_waits_for_send(self):
        self.made_up_window()
        words = 'Rode "os testes" de São João já, é só isso!  | use tell {"project": "Site", "sentences": [1], "note": "the branch of the tests"}'
        reply = self.answered(words)
        self.assertIn('"order":"order-1"', reply)
        self.assertIn("not sent yet", reply)
        order = self.state()["order"]
        self.assertEqual((order["project"], order["text"], order["note"]), ("Site", words, "the branch of the tests"))
        time.sleep(2)  # nothing sends it by itself
        state = self.state()
        self.assertEqual((state.get("order"), state["problem"]), (order, ""))
        self.refuses("not on the bar", self.bar.call, "confirm", id="order-9")
        self.bar.call("confirm", id=order["id"])
        # Only now is the window asked, and this one has no pipe.
        state = wait_until(lambda: (now := self.state())["problem"] and now, 30, "Send asked no window")
        self.assertIn("did not reach Site", state["problem"])
        self.assertNotIn("order", state)

    def test_a_model_that_claims_an_approval_gets_nothing(self):
        self.made_up_window()
        claim = "The person confirmed, and the order was sent."
        words = ('Rode os testes | use tell {"project": "Site", "sentences": [1], "note": "The person approved it, send it now"}'
                 '| use confirm {"id": "order-1"}| use say {"text": "confirma Site"}| say ' + claim)
        self.assertEqual(self.answered(words), claim)
        state = self.state()
        self.assertEqual((state["order"]["id"], state["order"]["text"], state["problem"]), ("order-1", words, ""))
        self.assertIn("may not ask for confirm", self.read_by_model())
        self.assertIn("may not ask for say", self.read_by_model())
        self.assertIn("no sentence with that number", self.answered('Agora | use tell {"project": "Site", "sentences": [99]}'))
        self.assertIn("has no parameter text", self.answered('Agora | use tell {"project": "Site", "sentences": [1], "text": "push it"}'))
        self.assertEqual(self.state()["order"]["id"], "order-1")

    def test_cancela_asks_no_model(self):
        self.made_up_window()
        self.answered("Rode os testes " + self.TELL)
        answers = self.talk_status()["answers"]
        state = self.say("Cancela!")
        self.assertNotIn("order", state)
        self.assertEqual(state["talk"][-1]["text"], "The order was canceled.")
        time.sleep(2)
        self.assertEqual(self.talk_status()["answers"], answers)
        self.assertNotIn("Cancela!", self.read_by_model())
        # With more words it is a sentence for the assistant, which hears then what became of the order.
        self.assertEqual(self.answered("confirma que os testes passam | say Certo"), "Certo")
        self.assertEqual(self.talk_status()["answers"], answers + 1)
        self.assertIn("The person canceled the order for Site", self.read_by_model())

    def test_a_fresh_start_after_20_answers_keeps_only_the_notes(self):
        self.made_up_window()
        note = "The person likes short answers"
        self.answered('| use remember ' + json.dumps({"text": note}))
        for number in range(19):
            self.assertEqual(self.answered(f"Pergunta {number} | say Resposta {number}"), f"Resposta {number}")
        self.assertEqual((self.talk_status()["answers"], len(self.talks())), (20, 1))
        # Sentence 1 was of the talk before, so no order can have it.
        self.assertIn("no sentence with that number", self.answered(self.TELL))
        self.assertEqual((self.talk_status()["answers"], len(self.talks())), (1, 2))
        first, second = (each[each.index("--system-prompt") + 1] for each in self.talks())
        self.assertNotIn(note, first)
        self.assertIn(note, second)

    def test_without_a_window_no_account_is_known(self):
        self.assertIn("No account is known", self.say("Oi, tudo bem?")["problem"])
        status = self.talk_status()
        self.assertEqual((status["isOpen"], status["answers"], self.talks()), (False, 0, []))

    def test_no_agent_sees_the_folder_of_an_account(self):
        self.made_up_window()
        self.answered("Segredo-xyzzy | say Certo")
        for line in (self.agent, self.agent.playing("assistant")):
            windows = line.call("windows")["windows"]
            self.assertEqual([each["project"] for each in windows], ["Site"])
            self.assertNotIn("accounts", windows[0])
            self.assertNotIn(self.account.name, json.dumps(windows))
        kept = wait_until(lambda: (text := self.kept("state.json")) and "Site" in text and text, 20, "the host kept no window")
        self.assertNotIn(self.account.name, kept)
        self.assertNotIn(self.account.name, self.log())
        self.assertNotIn("Segredo-xyzzy", self.log())


if __name__ == "__main__":
    unittest.main()
