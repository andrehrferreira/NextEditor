"""Checks that Claude Code goes on in a keeper when the window restarts or falls (docs/specs/nexthost.md, Keepers).

Build first (zig build), then in this folder: python -m unittest test_kept_chat
"""
import ctypes
from ctypes import wintypes
import json
import os
import subprocess
import sys
import threading
import time
from unittest import mock

from editor import command, connect, nexteditor, on_windows, wait_until
import nexteditor_mcp
import old_keeper
from test_agent import ASKS, BASH, CLAUDE, ENDS, OPEN, PICTURE, SEND, AgentTest, say
from test_ceiling import is_running
from test_update import UNSIZED, InstalledTest, hold

DONE = 4  # Rest::Done in src/agent/work.h
NOBODY = "No window of the editor has this conversation now"
# The window that a script gets, by its process and its folder.
WHO = "import nexteditor; state = nexteditor.connect().status(); print(state['process'], state['folder'], 'keeps' in state)"


def process_of_keeper(name):
    import msvcrt  # only Windows has it
    process = wintypes.DWORD()
    with open(f"{nexteditor.PIPES}\\NextKeep-{name}", "r+b", buffering=0) as pipe:
        ctypes.windll.kernel32.GetNamedPipeServerProcessId(wintypes.HANDLE(msvcrt.get_osfhandle(pipe.fileno())), ctypes.byref(process))
    return process.value


def open_two(test, words, *steps, extra=()):
    """Opens two windows at the same moment, and gives what each has when these words are in one of them."""
    windows = [subprocess.Popen(command("wait 20", *steps, *["wait 60", "state"] * 400, folder=test.folder, extra=extra), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8") for _ in range(2)]
    for window in windows:
        test.addCleanup(window.stdout.close)
        test.addCleanup(test.end, window)
    while True:
        states = [json.loads(window.stdout.readline() or test.fail(f"never saw {words}")) for window in windows]
        if any(words in json.dumps(state) for state in states):
            return states


@on_windows  # Linux has no keeper yet
class KeptTest(AgentTest):
    def setUp(self):
        super().setUp()
        self.new_owner()

    def new_owner(self):
        """The keepers end with this one, so none is left over from a test that fails."""
        self.owner = subprocess.Popen([sys.executable, "-c", "input()"], stdin=subprocess.PIPE)
        self.addCleanup(self.end_owner)
        self.kept = "--set", "keep.programs=true", "--host", f"--owner {self.owner.pid}"

    def end_owner(self):
        self.owner.kill()
        self.owner.wait()
        self.owner.stdin.close()

    def keepers(self):
        """The copies of the program that keeps others. There is none before the first keeper."""
        return list(self.store.glob("host/*/nexthost.exe"))

    def saved(self):
        """What the file says of the first conversation."""
        return next(iter(next(iter(self.stored().get("projects", {}).values()), {}).get("open") or []), {})

    def begin(self, script, *then, is_saved=lambda saved: saved["keeper"]["ready"]):
        """Sends the script, does the rest, and gives the window when its file has what it should."""
        self.scripts(t=script)
        return self.window(*say("do t"), *then, is_saved=is_saved)

    def window(self, *steps, is_saved=lambda saved: True):
        """A window that stays until something ends it."""
        window = subprocess.Popen(command("wait 20", *OPEN, *steps, "state", 'until "never":true', folder=self.folder, extra=self.options(*self.kept)), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8")
        self.addCleanup(window.stdout.close)
        self.addCleanup(self.end, window)
        self.assertTrue(window.stdout.readline().startswith('{"'))
        wait_until(lambda: self.saved().get("keeper") and is_saved(self.saved()), 20, "the window did not save it")
        return window

    def end(self, window):
        window.kill()
        window.wait()

    def fall(self, script, *then, is_saved=lambda saved: True):
        """The same, and then the window is killed."""
        self.settle({})
        self.end(self.begin(script, *then, is_saved=lambda saved: saved["keeper"]["ready"] and is_saved(saved)))

    def hold_keeper(self, seconds):
        """Stops the keeper of the first conversation for a while, and not its program. Gives its process."""
        process = process_of_keeper(self.saved()["keeper"]["id"])
        holder = threading.Thread(target=hold, args=(process, seconds))
        holder.start()
        self.addCleanup(holder.join)
        return process

    def claudes(self):
        """The processes of the conversations that still run, in the order in which they began."""
        file = self.home / ".claude/steps.txt"
        steps = file.read_text(encoding="utf-8").splitlines() if file.is_file() else []  # the first one makes it when it is asked to begin
        return [process for process in dict.fromkeys(int(line.split()[1]) for line in steps if line.endswith("was asked to begin")) if is_running(process)]

    def parts(self, session, folder=".claude"):
        """Claude makes the file with the first message, some time after it was asked to begin and its keeper is ready."""
        return super().parts(session, folder) if any((self.home / folder).glob(f"projects/*/{session}.jsonl")) else []

    def as_program(self, session, window):
        """This process has what a program of that conversation has, whose window had this number."""
        return mock.patch.dict(os.environ, {"NEXTEDITOR": str(window), "NEXTEDITOR_SESSION": session})

    def people(self, state):
        return [line for line in state["agentLines"] if line.startswith("person")]


class KeptChatTest(KeptTest):
    def test_the_answer_that_went_on_is_there_when_the_window_opens_again(self):
        self.fall("say first|pause 4|say second", 'until "agentLast":"first"')
        done = self.panel('until "agentLast":"second"', ENDS, extra=self.kept)[-1]
        self.assertEqual((done["agentLines"], self.processes()), (["person: do t", "text: first", "text: second"], 1))
        self.assertEqual(self.texts(done["agentSession"]), ["do t", "first", "second"], "nothing was said to Claude again")

    def test_a_question_that_nobody_answered_is_there_again(self):
        self.fall(BASH + "|say went on", ASKS)
        asked, done = self.panel(ASKS, "state", 'click "Yes"', ENDS, extra=self.kept)
        self.assertEqual((asked["agentWaiting"], done["agentLast"], self.people(done), self.processes()), (1, "went on", ["person: do t"], 1))

    def test_a_question_that_was_answered_is_not_asked_again(self):
        # The file has the answer to the hook of the tool long before, so only the frames after the click give time to save that of the person.
        self.fall('ask Bash {"command": "npm test", "seconds": 5}|say went on', ASKS, "wait 90", 'click "Yes"', 'until "agentHears":false', "wait 5", is_saved=lambda saved: saved["keeper"]["answered"])
        back, done = self.panel('until "agentAnswering":true', "state", ENDS, extra=self.kept)
        self.assertEqual((back["agentWaiting"], done["agentWaiting"], done["agentLast"], self.processes()), (0, 0, "went on", 1))

    def test_a_message_that_waited_is_read_once(self):
        self.fall("say first|pause 5|say second", 'until "agentLast":"first"', *say("say third"), is_saved=lambda saved: saved["keeper"]["queue"])
        done = self.panel('until "agentLast":"third"', ENDS, extra=self.kept)[-1]
        self.assertEqual((self.people(done), done["agentDraft"], done["agentQueue"], self.processes()), (["person: do t", "person: say third"], "", 0, 1))
        self.assertEqual(self.texts(done["agentSession"]).count("say third"), 1)

    def test_a_conversation_at_rest_goes_on_in_the_same_process(self):
        self.fall("say first", ENDS, is_saved=lambda saved: saved["keeper"]["line"] > 0 and not saved.get("working"))
        done = self.panel('until "agentLast":"first"', *say("say second"), 'until "agentLast":"second"', ENDS, extra=self.kept)[-1]
        self.assertEqual((done["agentLines"], self.processes()), (["person: do t", "text: first", "person: say second", "text: second"], 1))
        names = (self.home / ".claude/requests.txt").read_text(encoding="utf-8").splitlines()
        self.assertEqual(len(names), len(set(names)))

    def test_without_its_keeper_the_conversation_goes_on_in_a_new_process(self):
        self.fall("say first|pause 30|say second", 'until "agentLast":"first"', is_saved=lambda saved: saved.get("session"))
        self.end_owner()
        back = self.panel('until "agentLast":"I know', ENDS, extra=(*self.kept[:-1], f"--owner {os.getpid()}"))[-1]
        self.assertIn("notice: The editor started again. Going on from where it stopped", back["agentLines"])
        self.assertEqual((self.people(back), self.processes()), (["person: do t"], 2))

    def test_a_keeper_that_answers_late_is_waited_for(self):
        self.fall("say first|pause 12|say second", 'until "agentLast":"first"', is_saved=lambda saved: saved.get("session"))
        self.hold_keeper(9)
        waits, done = self.panel('until "agentAwaited":true', "wait 60", "state", 'until "agentLast":"second"', ENDS, extra=self.kept)
        self.assertTrue(waits["agentAwaited"], "the window did not draw while it waited, or waited no more")
        self.assertEqual((done["agentLines"], self.processes()), (["person: do t", "text: first", "text: second"], 1))

    def test_the_person_stops_the_wait_and_that_ends_the_program(self):
        self.fall("say first|pause 60|say second", 'until "agentLast":"first"', is_saved=lambda saved: saved.get("session"))
        before, = self.claudes()
        self.hold_keeper(15)
        stopped, done = self.panel('until "agentAwaited":true', "key escape", 'until "agentAwaited":false', "wait 30", "state", *say("say third"), 'until "agentLast":"third"', ENDS, extra=self.kept)
        self.assertEqual((stopped["agentAnswering"], self.people(stopped)), (False, ["person: do t"]))
        self.assertEqual((self.people(done), self.processes()), (["person: do t", "person: say third"], 2))
        self.assertFalse(is_running(before))

    def test_a_keeper_that_falls_while_it_is_awaited_leads_to_a_new_process(self):
        self.fall("say first|pause 60|say second", 'until "agentLast":"first"', is_saved=lambda saved: saved.get("session"))
        end = threading.Timer(8, os.kill, (self.hold_keeper(15), 9))
        end.start()
        self.addCleanup(end.join)
        back = self.panel('until "agentAwaited":true', "type later", 'until "agentAwaited":false', 'until "agentLast":"I know', ENDS, extra=self.kept)[-1]
        self.assertIn("notice: The editor started again. Going on from where it stopped", back["agentLines"])
        self.assertEqual((self.people(back), back["agentDraft"], self.processes()), (["person: do t"], "later", 2))

    def test_a_keeper_that_refuses_the_window_ends_with_the_next_message(self):
        self.settle({})
        self.begin("say first|pause 60", 'until "agentLast":"first"', is_saved=lambda saved: saved["keeper"]["ready"] and saved.get("session"))
        before, = self.claudes()
        store = self.stored()
        for project in store["projects"].values():
            project["open"][0]["keeper"].update(window=1, line=9000)  # no window has that number, and no program said so much
        self.settle(store)
        back, after = self.panel("wait 60", "state", *say("say third"), 'until "agentLast":"third"', ENDS, "wait 60", extra=self.kept)
        self.assertEqual((back["agentAwaited"], back["agentAnswering"]), (False, False), "it does not go on by itself beside the old one")
        self.assertIn("still works here. Your next message ends that one", json.dumps(back["agentLines"]))
        self.assertEqual((self.people(after), self.processes()), (["person: do t", "person: say third"], 2))
        self.assertFalse(is_running(before), "two processes write the same conversation")

    def test_the_keeper_of_an_editor_of_before(self):
        self.fall("say first", ENDS, is_saved=lambda saved: saved["keeper"]["line"] > 0 and not saved.get("working"))
        saved = self.saved()
        self.end_owner()
        wait_until(lambda: not self.claudes(), 20, "the program went on without its keeper")
        self.new_owner()
        tools = json.dumps({"mcpServers": {"nexteditor": {"command": sys.executable, "args": ["-B", nexteditor_mcp.__file__, str(self.folder)]}}})
        old = old_keeper.start(self, saved["keeper"]["id"], sys.executable, "-B", str(CLAUDE), "--resume", saved["session"], "--mcp-config", tools, env={"CLAUDE_CONFIG_DIR": str(self.home / ".claude")}, cwd=self.folder)
        done = self.panel(*say("say second"), 'until "agentLast":"second"', ENDS, extra=self.kept)[-1]
        self.assertEqual((self.people(done), done["agentSession"]), (["person: do t", "person: say second"], saved["session"]))
        self.assertEqual(self.processes(), 1, "the window started another one beside that of the old keeper")
        self.assertEqual(old.wait(20), 0, "the person closed the window, and the keeper was not told")

    def test_a_keeper_that_falls_while_the_window_looks_on_ends_only_its_own_answer(self):
        self.settle({})
        self.scripts(t="say first|pause 60", other="say there|pause 12|say still there")
        end = threading.Thread(target=lambda: os.kill(process_of_keeper(wait_until(lambda: len(self.claudes()) == 2 and self.saved().get("keeper", {}).get("id"), 40, "the two did not begin")), 9))
        end.start()
        self.addCleanup(end.join)
        both = *say("do t"), 'until "agentLast":"first"', "run agent.new", "wait 5", *say("do other"), 'until "agentLast":"there"'
        _, on, other = self.panel(*both, "run view.previous-tab", 'until "agentAnswering":false', "wait 60", "state", "run agent.focus", "wait 5", *say("say third"), 'until "agentLast":"third"', ENDS, "wait 5", "state", "run view.next-tab", 'until "agentLast":"still there"', ENDS, extra=self.kept)
        self.assertEqual(self.people(on), ["person: do t", "person: say third"])
        self.assertEqual((other["agentLines"], self.processes()), (["person: do other", "text: there", "text: still there"], 3))

    def test_two_windows_that_open_at_once_after_a_fall_have_one_program(self):
        self.fall("say first|pause 15|say second", 'until "agentLast":"first"', is_saved=lambda saved: saved.get("session"))
        states = open_two(self, '"agentLast": "second"', *OPEN, extra=self.options(*self.kept))
        self.assertEqual((self.processes(), sorted(each["agentLast"] for each in states)), (1, ["first", "second"]))

    def test_agents_behind_the_answer_go_on(self):
        castle = json.dumps({"name": "castle", "seconds": 6})
        self.fall(f"agent {castle}|say begun", 'until "agentLast":"begun"', ENDS)
        back, done = self.panel('until "agentRunning":["castle', "state", 'until "agentLast":"castle ended"', ENDS, extra=self.kept)
        self.assertEqual((len(back["agentRunning"]), done["agentRunning"], self.people(done), self.processes()), (1, [], ["person: do t"], 1))
        self.assertNotIn("ended before their work was done", json.dumps(self.parts(done["agentSession"])))

    def test_pictures_of_a_message_that_waits_stay_with_it(self):
        self.settle({"projects": {self.folder.as_posix(): {"active": 0, "open": [{"draft": "say seen", "attachments": [{"kind": "picture", "name": "Pasted picture", "text": "", "data": PICTURE, "media": "image/png"}]}]}}})
        holds = self.home / ".claude/holds"
        holds.touch()
        self.end(self.window(SEND, "wait 5", *say("say third"), is_saved=lambda saved: saved["keeper"]["ready"] and len(saved["keeper"]["queue"]) == 2))
        self.assertEqual([each["attachments"] for each in self.saved()["keeper"]["queue"]], [1, 0])
        self.end(self.window(is_saved=lambda saved: len(saved["keeper"]["queue"]) == 2 and saved["attachments"]))
        holds.unlink()
        done = self.panel('until "agentLast":"third"', ENDS, extra=self.kept)[-1]
        self.assertEqual((self.people(done), done["agentDraft"], self.processes()), (["person: say seen", "person: say third"], "", 1))
        self.assertEqual([part["source"]["data"] for part in self.parts(done["agentSession"]) if part["type"] == "image"], [PICTURE])
        self.assertNotIn("attachments", self.saved())

    def test_a_process_that_was_not_ready_ends_and_its_message_is_in_the_box(self):
        self.settle({})
        sleeps = self.home / ".claude/sleeps"
        sleeps.touch()
        window = self.begin("say first", is_saved=lambda saved: not saved["keeper"]["ready"])
        before, = wait_until(self.claudes, 20, "Claude was not asked to begin")  # the window saves its keeper before that
        self.end(window)
        back = self.panel("wait 30", extra=self.kept)[-1]
        sleeps.unlink()
        wait_until(lambda: before not in self.claudes(), 10, "the process that got nothing goes on")
        self.assertEqual((back["agentDraft"], back["agentAnswering"], self.processes()), ("do t", False, 1))
        self.assertEqual(self.panel(SEND, 'until "agentLast":"first"', ENDS, extra=self.kept)[-1]["agentLines"], ["person: do t", "text: first"])

    def test_after_too_long_alone_the_answer_ends_and_the_next_message_goes_to_a_new_process(self):
        self.kept = *self.kept[:-1], self.kept[-1] + " --idle 6"
        self.fall("say first|pause 11|say second", 'until "agentLast":"first"')
        time.sleep(7)
        done = self.panel(*say("say third"), 'until "agentLast":"third"', ENDS, extra=self.kept)[-1]
        self.assertEqual((done["agentLines"], done["agentQueue"], self.processes()), (["person: do t", "text: first", "person: say third", "text: second", "text: third"], 0, 2))
        self.assertEqual(self.texts(done["agentSession"]).count("say third"), 1)

    def test_a_question_after_too_long_alone_waits_for_the_person(self):
        self.kept = *self.kept[:-1], self.kept[-1] + " --idle 6"
        self.fall(BASH + "|say went on", ASKS)
        time.sleep(7)
        done = self.panel("wait 60", extra=self.kept)[-1]
        self.assertEqual((done["agentWaiting"], done["agentAnswering"], self.people(done), self.processes()), (0, False, ["person: do t"], 1))
        wait_until(lambda: not self.claudes(), 10, "the process whose question nobody can answer goes on")

    def test_what_ended_alone_after_too_long_waits_for_the_person(self):
        self.kept = *self.kept[:-1], self.kept[-1] + " --idle 3"
        self.fall("say first|pause 5|say second|pause 60", 'until "agentLast":"first"', is_saved=lambda saved: saved.get("session"))
        wait_until(lambda: list(self.store.glob("host/keep/*.alone")), 20, "the keeper did not say that it was alone")
        for _ in range(2):  # and the window after that one does the same
            back = self.panel("wait 60", extra=self.kept)[-1]
            self.assertEqual((back["agentAnswering"], self.people(back), self.processes()), (False, ["person: do t"], 1))
            self.assertEqual([line for line in back["agentLines"] if "without a window for too long" in line], back["agentLines"][-1:])
        done = self.panel(*say("say third"), 'until "agentLast":"third"', ENDS, extra=self.kept)[-1]
        self.assertEqual((self.people(done), self.processes()), (["person: do t", "person: say third"], 2))
        self.assertNotIn("The editor", json.dumps(self.texts(done["agentSession"])))

    def test_a_second_window_leaves_the_conversation_to_the_first(self):
        self.settle({})
        first = self.begin("say first|pause 12|say second", 'until "agentLast":"first"', is_saved=lambda saved: saved["keeper"]["ready"] and not saved["keeper"]["queue"])  # Claude has the message
        kept = self.saved()["keeper"]
        second = self.panel("type later", "wait 80", extra=self.kept)[-1]
        self.assertEqual((second["agentAnswering"], self.processes()), (False, 1))
        self.assertEqual((self.saved()["draft"], self.saved()["keeper"]), ("later", kept), "the next window has to find the process")
        self.end(first)
        done = self.panel('until "agentLast":"second"', ENDS, extra=self.kept)[-1]
        self.assertEqual((self.people(done), self.processes()), (["person: do t"], 1))

    def test_a_message_in_the_second_window_goes_to_a_copy(self):
        self.settle({})
        self.begin("say first", ENDS, is_saved=lambda saved: saved["keeper"]["line"] > 0 and not saved.get("working"))
        kept = self.saved()["session"]
        copy = self.panel(*say("say there"), 'until "agentLast":"there"', ENDS, extra=self.kept)[-1]
        self.assertNotEqual(copy["agentSession"], kept)
        self.assertIn("notice: Another window has this conversation, so it goes on here as a copy", copy["agentLines"])
        self.assertEqual(self.texts(kept), ["do t", "first"])

    def test_another_window_with_the_number_of_the_one_that_fell_is_not_that_one(self):
        self.fall("say first|pause 6|say second", 'until "agentLast":"first"')
        other = subprocess.Popen(command("wait 5", "state", 'until "never":true'), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, encoding="utf-8")
        self.addCleanup(other.stdout.close)
        self.addCleanup(self.end, other)
        self.assertTrue(other.stdout.readline().startswith('{"'))
        store = self.stored()
        for project in store["projects"].values():
            project["open"][0]["keeper"]["window"] = other.pid
        self.settle(store)
        done = self.panel('until "agentLast":"second"', ENDS, extra=self.kept)[-1]
        self.assertEqual((self.people(done), self.processes()), (["person: do t"], 1))

    def test_a_process_that_another_window_took_is_left_to_it(self):
        self.settle({})
        # The first window writes its file once more when its work is done, and that would take back what the test writes there.
        first = self.begin("say first", ENDS, "state", "until Another window has this conversation now", *say("say there"), 'until "agentLast":"there"', ENDS, is_saved=lambda saved: saved["keeper"]["line"] > 0 and saved["work"]["rest"] == DONE)
        kept, (before,) = self.saved(), self.claudes()
        store = self.stored()
        for project in store["projects"].values():
            project["open"][0]["keeper"].update(window=1, born="")  # so that the next window does not know that the first is there
        self.settle(store)
        self.window("until Claude Code went on without the window, which has it again")
        copy = json.loads(first.stdout.readline())
        self.assertNotIn("error", copy)
        self.assertIn("notice: Another window has this conversation, so it goes on here as a copy", copy["agentLines"])
        self.assertNotEqual(copy["agentSession"], kept["session"])
        self.assertEqual(self.texts(kept["session"]), ["do t", "first"])
        self.assertTrue(is_running(before), "the message ended the program of the other window")

    def test_a_window_that_the_person_closes_ends_its_program(self):
        done = self.talk("say first|pause 60", 'until "agentLast":"first"', extra=self.kept)[-1]
        self.assertTrue(done["agentAnswering"])
        wait_until(lambda: not self.claudes(), 10, "the program went on without its window")

    def test_a_tab_that_the_person_closes_ends_only_its_own_program(self):
        self.scripts(t="say first|pause 10|say second", other="say there|pause 60")
        steps = *say("do t"), 'until "agentLast":"first"', "run agent.new", "wait 5", *say("do other"), 'until "agentLast":"there"', "run file.close"
        done = self.panel(*steps, 'until "agentLast":"second"', ENDS, extra=self.kept)[-1]
        self.assertEqual((done["agentLines"], self.processes()), (["person: do t", "text: first", "text: second"], 2))

    def test_claude_answers_through_a_keeper(self):
        done = self.talk("say first|pause 1|say second", ENDS, extra=self.kept)[-1]
        self.assertEqual((done["agentLast"], len(self.keepers()), self.processes()), ("second", 1, 1))

    def test_without_the_setting_there_is_no_keeper(self):
        done = self.talk("say first", ENDS)[-1]
        self.assertEqual((done["agentLast"], self.keepers(), self.processes()), ("first", [], 1))


class KeptToolsTest(KeptTest):
    """The tools of the editor and the scripts of a Claude Code that went on find the window that has its conversation."""

    def setUp(self):
        super().setUp()
        self.answer = self.folder / "who.txt"
        self.write("who.py", WHO + f"\nopen({str(self.answer)!r}, 'w').write(str(state['process']))\n")
        self.scripts(u="use python " + json.dumps({"code": WHO}) + "|program who.py")

    def other_window(self):
        """A window with another folder, whose number is not that of any conversation here."""
        folder = self.place / "another folder"
        folder.mkdir()
        process = subprocess.Popen(command(folder=folder), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(self.end, process)
        return connect(process.pid, self)

    def asked_who(self):
        """A window that opens now, what a tool of the conversation says of it, and the number that a script from its shell found."""
        self.answer.unlink(missing_ok=True)
        window = self.window(*say("do u"), ASKS, 'click "Yes"')
        wait_until(lambda: self.answer.is_file() and self.answer.read_text(encoding="utf-8"), 30, "the script found no window")
        said = wait_until(lambda: (told := [text for text in self.texts(self.saved()["session"]) if text.startswith("It answered")])[1:] and told[1], 20, "the tool did not answer")
        return window, said, self.answer.read_text(encoding="utf-8")

    def test_after_two_windows_that_fell_its_tools_and_scripts_get_the_window_of_now(self):
        self.other_window()
        rests = {"is_saved": lambda saved: saved["keeper"]["line"] > 0 and not saved.get("working")}
        self.fall("use status {}|say first", 'until "agentLast":"first"', ENDS, **rests)
        second = self.window(**rests)
        with self.as_program(self.saved()["keeper"]["session"], 1):
            found = nexteditor.connect()
        self.addCleanup(found.disconnect)
        self.assertEqual(found.process, second.pid)
        self.end(second)
        window, said, script = self.asked_who()
        self.assertIn(self.folder.as_posix(), said.replace("\\\\", "/").replace("\\", "/"))
        self.assertEqual(int(script), window.pid)
        self.assertIn(f"{script} ", said)
        self.assertIn("False", said, "the names of conversations cost tokens")
        self.assertEqual(self.processes(), 1)

    def test_a_program_never_gets_a_window_that_does_not_have_its_conversation(self):
        other = self.other_window()
        self.settle({})
        first = self.begin("say first", ENDS, is_saved=lambda saved: saved["keeper"]["ready"] and not saved.get("working"))
        session = self.saved()["keeper"]["session"]
        with self.as_program(session, other.process):  # its number is of another window now
            found = nexteditor.connect()
            self.addCleanup(found.disconnect)
            self.assertEqual(found.process, first.pid)
            self.end(first)
            with self.assertRaises(nexteditor.EditorError) as problem:
                nexteditor.connect()
        self.assertEqual(str(problem.exception), NOBODY)

    def test_a_tool_waits_once_for_the_window_that_opens_again(self):
        self.fall("say first", ENDS, is_saved=lambda saved: not saved.get("working"))
        with self.as_program(self.saved()["keeper"]["session"], 1):
            server = nexteditor_mcp.Server(inside=True)
            self.addCleanup(server.disconnect)
            with mock.patch.object(nexteditor_mcp, "OPENS_AGAIN_IN", 1):
                for least, most in ((1, 8), (0, 0.9)):
                    began = time.monotonic()
                    with self.assertRaises(nexteditor.EditorError) as problem:
                        server.use("status", {})
                    self.assertEqual(str(problem.exception), NOBODY)
                    self.assertTrue(least <= time.monotonic() - began < most, time.monotonic() - began)
            server.waits = True
            answers = []
            asking = threading.Thread(target=lambda: answers.append(server.use("status", {})))
            asking.start()
            window = self.window()
            asking.join(30)
            state = json.loads(answers[0][0]["text"])
            self.assertEqual((state["process"], nexteditor.is_same(state["folder"], self.folder), "keeps" in state), (window.pid, True, False))
            self.end(window)
            again = self.window()  # it closed between two calls
            self.assertEqual(json.loads(server.use("status", {})[0]["text"])["process"], again.pid)

    def test_a_call_that_was_cut_is_not_done_again(self):
        gone = nexteditor.EditorGone("The editor closed while it did save")
        gone.was_asked = True
        editor = mock.Mock(process=1, **{"call.side_effect": gone})
        with self.as_program("none", 1):
            server = nexteditor_mcp.Server(inside=True)
        server.editor = editor
        with self.assertRaises(nexteditor.EditorError) as problem:
            server.call_editor("save", {})
        self.assertEqual(str(problem.exception), "The editor closed while it did save. Look at what was done before you ask again")
        editor.call.assert_called_once()


class KeptRestartTest(InstalledTest, KeptTest):
    """The editor restarts by itself, in a place of its own, and the updater opens it again."""

    def restarted(self):
        """The window after the restart, and the program that both had."""
        self.scripts(t="say first|pause 12|say second")
        steps = [part for step in ("wait 20", *OPEN, *say("do t"), "wait 1000000") for part in ("--step", step)]
        process = subprocess.Popen([str(self.current / "nexteditor.exe"), str(self.folder), *UNSIZED, *self.options(*self.kept), *steps], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        editor = connect(process.pid, self)
        wait_until(lambda: (self.store / "assistant.json").exists() and self.saved().get("keeper", {}).get("ready") and "first" in self.texts(self.saved()["keeper"]["session"]), 30, "Claude did not begin")
        if self.build.exists():
            wait_until(lambda: "newBuild" in editor.status(), 10, "the new build was not seen")
        claude = self.claudes()
        editor.command("app.restart")
        return self.opened_again([editor]), claude

    def found(self):
        try:
            return nexteditor.connect()
        except nexteditor.EditorError:
            return None  # the window has the folder already, and not yet the conversation

    def went_on(self, claude):
        session = self.saved()["keeper"]["session"]
        self.assertNotIn("second", self.texts(session), "the answer was over before the restart, so this shows nothing")
        wait_until(lambda: "second" in self.texts(session), 40, "the answer did not go on")
        self.assertEqual((self.texts(session), self.claudes(), self.processes()), (["do t", "first", "second"], claude, 1))

    def test_an_answer_goes_on_through_restarts_and_ends_with_the_window(self):
        again, claude = self.restarted()
        self.went_on(claude)
        again.command("app.restart")
        third = self.opened_again([again])
        with self.as_program(self.saved()["keeper"]["session"], again.process):
            found = wait_until(self.found, 20, "a script did not find the window after two restarts")
        found.disconnect()
        self.assertEqual((found.process, self.claudes()), (third.process, claude))
        third.call("close")
        wait_until(lambda: not self.claudes(), 20, "the program went on after the person closed the window")

    def test_an_answer_goes_on_through_a_new_build(self):
        self.newer_build()
        _, claude = self.restarted()
        self.assertEqual((self.current / "nexteditor.exe").stat().st_mtime, (self.build / "nexteditor.exe").stat().st_mtime)
        self.went_on(claude)
