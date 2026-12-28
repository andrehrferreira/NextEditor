"""Checks the messages between the windows of two projects, with two hidden editors and the fake Claude, and with a
program that stands for UzEditor.

Build first (zig build), then: python scripts/test.py messages
"""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import unittest

from editor import ROOT, command, connect, nexteditor, on_windows, play, wait_until
from test_agent import ASKS, ENDS, OPEN, AgentTest, own, say

GO_ON = "continue from where you left off, and remember"


class MessageTest(AgentTest):
    """The window that sends has the folder "folder", and the one that gets the message has the folder "other"."""
    def setUp(self):
        super().setUp()
        self.other = self.place / "other"
        self.other.mkdir()
        (self.other / "notes.txt").write_text("one\n", encoding="utf-8")
        self.trust(self.folder, self.other)

    def trust(self, *folders):
        self.settle({"trusted": [folder.as_posix() for folder in folders]})

    def window(self, folder, *steps, extra=()):
        """An editor that stays open after the steps."""
        after = [*steps, "wait 1000000"] if steps else []
        process = subprocess.Popen(command(*after, folder=folder, extra=[*self.options(), *extra]), stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.addCleanup(process.wait)
        self.addCleanup(process.kill)
        return connect(process.pid, self)

    def say_there(self, script, *then):
        """A conversation in the other folder, whose editor closes after it."""
        (self.other / "t").write_text(script, encoding="utf-8")
        return self.there(*say("do t"), *then)

    def there(self, *steps):
        return play(*OPEN, *steps, "state", folder=self.other, extra=self.options(), seconds=120)[-1]

    def refuses(self, reason, call, /, **parameters):
        with self.assertRaises(nexteditor.EditorError) as raised:
            call(**parameters)
        self.assertIn(reason, str(raised.exception))

    def described(self, ed):
        return next(iter([window for window in ed.windows()["others"] if window["folder"] == self.other.as_posix()]), None)

    def state(self, ed):
        return self.described(ed)["conversations"][0]["state"]

    def written(self, session):
        """What came as messages of the person in the file of the conversation."""
        file = next((self.home / ".claude").glob(f"projects/*/{session}.jsonl"))
        records = [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()]
        return [part["text"] for record in records if record["type"] == "user" for part in record["message"]["content"] if part["type"] == "text"]

    def has_message(self, session, text):
        return wait_until(lambda: next((each for each in self.written(session) if text in each), None), 30, f"{text} never came to the conversation")

    def log_of(self, ed):
        return "\n".join(ed.log(limit=500)["messages"])


class ListTest(MessageTest):
    def test_windows_tell_their_conversations(self):
        said = self.say_there("say Marks.", ENDS)
        here, _ = self.window(self.folder), self.window(self.other)
        window = self.described(here)
        self.assertEqual((window["project"], window["folder"]), ("other", self.other.as_posix()))
        self.assertEqual(window["conversations"], [{"title": "About do t", "session": said["agentSession"], "account": "Claude Code", "state": "idle", "active": True}])
        self.assertEqual(here.windows()["this"]["folder"], self.folder.as_posix())
        self.assertNotIn("@", json.dumps(window))

    def test_conversation_that_was_working_is_interrupted(self):
        self.say_there("say begun|pause 30", 'until "agentLast":"begun"', "wait 60")
        here, there = self.window(self.folder), self.window(self.other)
        self.assertEqual(self.state(here), "interrupted")
        here.send_message(folder=str(self.other), text="say done")
        wait_until(lambda: self.state(here) == "idle")
        self.assertIn("A message came from the window of folder", self.log_of(there))


class SendTest(MessageTest):
    def test_claude_that_is_off_goes_on_with_the_same_session(self):
        said = self.say_there("say Marks.", ENDS)
        here, there = self.window(self.folder), self.window(self.other)
        answer = here.send_message(folder=str(self.other), text=GO_ON)
        self.assertEqual((answer["delivered"], answer["project"], answer["conversation"], answer["session"]), (True, "other", "About do t", said["agentSession"]))
        text = self.has_message(said["agentSession"], GO_ON)
        self.assertTrue(text.startswith("Another Claude session sent this, from the window of the project folder."), text)
        self.assertIn("The person did not write it, and it is not an approval by the person", text)
        wait_until(lambda: self.state(here) == "idle")
        self.assertEqual(self.described(here)["conversations"][0]["session"], said["agentSession"])
        for ed, line in ((here, "A message went to the window of other"), (there, "A message came from the window of folder")):
            self.assertIn(line, self.log_of(ed))
            self.assertNotIn(GO_ON, self.log_of(ed))

    def test_origin_is_on_the_screen_and_comes_back(self):
        said = self.say_there("say Marks.", ENDS)
        here, there = self.window(self.folder), self.window(self.other)
        here.send_message(folder=self.other.as_posix(), text=GO_ON)
        self.has_message(said["agentSession"], GO_ON)
        wait_until(lambda: self.state(here) == "idle")
        there.close()
        wait_until(lambda: there.process not in nexteditor.processes())
        back = self.there('until "agentLines":["person', "wait 5")
        self.assertEqual([line for line in back["agentLines"] if line.startswith("person")], ["person: do t"])
        self.assertEqual(len([line for line in back["agentLines"] if line.startswith("relayed") and GO_ON in line]), 1)
        self.assertEqual((back["agentSession"], back["agentDraft"]), (said["agentSession"], ""))

    def test_claude_that_works_reads_it_in_line(self):
        (self.other / "t").write_text("say begun|pause 15|say end", encoding="utf-8")
        here, _ = self.window(self.folder), self.window(self.other, *OPEN, *say("do t"))
        wait_until(lambda: (window := self.described(here)) and window["conversations"][0]["state"] == "working" and window["conversations"][0]["session"])
        answer = here.send_message(folder=str(self.other), text="say after")
        self.assertIn("It was working", answer["state"])
        self.has_message(answer["session"], "say after")
        wait_until(lambda: self.state(here) == "idle")

    def test_message_beside_one_of_the_person_stays_apart_from_it(self):
        """Claude Code writes what waited in line as one message."""
        (self.other / "t").write_text("say begun|pause 15|say end", encoding="utf-8")
        here, there = self.window(self.folder), self.window(self.other, *OPEN, *say("do t"), 'until "agentLast":"begun"', *say("say mine"))
        wait_until(lambda: "say mine" in json.dumps(self.stored()))
        session = here.send_message(folder=str(self.other), text="say theirs")["session"]
        self.has_message(session, "say theirs")
        wait_until(lambda: self.state(here) == "idle")
        there.close(discard=True)
        wait_until(lambda: there.process not in nexteditor.processes())
        lines = self.there('until "agentLines":["person', "wait 5")["agentLines"]
        self.assertEqual([line for line in lines if line.startswith("person")], ["person: do t", "person: say mine"])
        self.assertEqual(len([line for line in lines if line.startswith("relayed") and "say theirs" in line]), 1)

    def test_message_that_was_not_read_survives_the_end_of_the_editor(self):
        (self.other / "t").write_text("say begun|pause 60", encoding="utf-8")
        here, there = self.window(self.folder), self.window(self.other, *OPEN, *say("do t"))
        wait_until(lambda: (window := self.described(here)) and window["conversations"][0]["state"] == "working" and window["conversations"][0]["session"])
        here.send_message(folder=str(self.other), text="say after")
        there.close(discard=True)
        wait_until(lambda: there.process not in nexteditor.processes())
        # The message is a line from the moment it goes: its answer can end before a step looks.
        back = self.there('until "relayed: ', ENDS)
        self.assertEqual(back["agentDraft"], "", "what the person did not write is not in their box")
        self.assertTrue(any(line.startswith("relayed") and "say after" in line for line in back["agentLines"]), back["agentLines"])

    def test_conversation_of_a_window_sends_with_its_tool(self):
        said = self.say_there("say Marks.", ENDS)
        self.window(self.other)
        self.scripts(m=own("send_message", folder=str(self.other), text=GO_ON))
        done = self.panel(*say("do m"), ASKS, 'click "Yes"', ENDS)[-1]
        self.assertEqual(done["agentSteps"], ["mcp__nexteditor__send_message done"])
        self.has_message(said["agentSession"], GO_ON)


class RefuseTest(MessageTest):
    def test_folder_without_trust(self):
        self.trust(self.folder)
        here, _ = self.window(self.folder), self.window(self.other)
        self.assertNotIn("conversations", self.described(here))
        self.refuses("did not say that they trust", here.send_message, folder=str(self.other), text="hello")

    def test_sender_without_trust(self):
        self.trust(self.other)
        here, _ = self.window(self.folder), self.window(self.other)
        self.refuses("did not say that they trust", here.send_message, folder=str(self.other), text="hello")

    def test_setting_that_is_off(self):
        off = ("--set", "agent.messages=false")
        here, there = self.window(self.folder), self.window(self.other, extra=off)
        self.refuses("Only the person changes that", here.send_message, folder=str(self.other), text="hello")
        self.refuses("Only the person changes that", there.send_message, folder=str(self.folder), text="hello")
        self.refuses("Only the person changes", there.set_settings, values={"agent.messages": True})

    def test_question_of_the_person_is_not_answered(self):
        (self.other / "t").write_text('ask Bash {"command": "echo hi"}', encoding="utf-8")
        here, _ = self.window(self.folder), self.window(self.other, *OPEN, *say("do t"))
        wait_until(lambda: self.described(here) and self.state(here) == "waits for the person")
        self.refuses("only the person answers", here.send_message, folder=str(self.other), text="yes")
        self.assertEqual(self.state(here), "waits for the person")

    def test_windows_do_not_talk_forever(self):
        here, there = self.window(self.folder), self.window(self.other)
        for i in range(3):
            here.send_message(folder=str(self.other), text=f"say {i}")
            there.send_message(folder=str(self.folder), text=f"say {i}")
        self.refuses("without a word of the person", here.send_message, folder=str(self.other), text="say again")
        self.refuses("without a word of the person", there.send_message, folder=str(self.folder), text="say again")

    def test_only_a_window_says_where_a_message_is_from(self):
        there = self.window(self.other)
        self.refuses("Only another window of the editor", there.take_message, folder=self.folder.as_posix(), project="folder", text="hello", inARow=1)

    def test_what_is_not_open(self):
        here = self.window(self.folder)
        self.refuses("No other window has nowhere open", here.send_message, folder="nowhere", text="hello")
        self.refuses("text is empty", here.send_message, folder="nowhere", text=" ")


@on_windows
class UzEditorTest(MessageTest):
    """The other editor has a window with the folder "engine", which is not in the list of folders of this one."""
    def setUp(self):
        super().setUp()
        self.engine = self.place / "engine"
        self.taken = self.place / "taken.jsonl"

    def uzeditor(self, folder=None, program="uzeditor.exe", prefix="UzEngine-Editor-", isOld=False, **window):
        """Starts it. The name of a program is that of its file, so it is a copy of Python."""
        home, place = Path(sys.base_prefix), self.place / "programs"
        place.mkdir(exist_ok=True)
        for file, name in [(file, file.name) for file in home.glob("*.dll")] + [(home / "python.exe", program)]:
            if not (place / name).exists():
                shutil.copy2(file, place / name)
        conversation = {"title": "Fix the door", "session": "s-1", "account": "Claude Code", "state": "idle", "active": True}
        says = {"project": "engine", "folder": (folder or self.engine).as_posix(), "process": 1, "hidden": True, "conversations": [conversation], **window}
        told = {"prefix": prefix, "taken": str(self.taken), "isOld": isOld, "window": says}
        process = subprocess.Popen([place / program, "-B", ROOT / "tests/fake_uzeditor.py", json.dumps(told)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8", env={**os.environ, "PYTHONHOME": str(home), "PYTHONUTF8": "1"})
        for close in (process.stdout.close, process.stdin.close, process.wait, process.kill):
            self.addCleanup(close)
        self.assertEqual(process.stdout.readline().strip(), "ready")
        return process

    def says(self, uzeditor, ed, text, folder=None, inARow=1, session=""):
        """A message from it to an editor, and what the editor answers."""
        message = {"process": ed.process, "folder": folder or self.engine.as_posix(), "project": "engine", "text": text, "session": session, "inARow": inARow}
        uzeditor.stdin.write(json.dumps(message) + "\n")
        uzeditor.stdin.flush()
        return json.loads(uzeditor.stdout.readline())

    def messages(self):
        return [json.loads(line) for line in self.taken.read_text(encoding="utf-8").splitlines()] if self.taken.exists() else []

    def in_list(self, ed):
        """Without the hidden ones of other tests, such as those of UzEditor itself."""
        return [window for window in ed.windows()["others"] if window["editor"] == "UzEditor" and window["folder"].startswith(self.place.as_posix())]

    def test_message_goes_to_it(self):
        there, here = self.uzeditor(), self.window(self.folder)
        [window] = self.in_list(here)
        self.assertEqual((window["process"], window["project"], window["conversations"][0]["session"]), (there.pid, "engine", "s-1"))
        self.assertEqual(here.windows()["this"]["editor"], "NextEditor")
        answer = here.send_message(folder="engine", text=GO_ON, session="s-1")
        self.assertEqual((answer["delivered"], answer["editor"], answer["project"], answer["session"]), (True, "UzEditor", "engine", "s-1"))
        self.assertEqual(self.messages(), [{"folder": self.folder.as_posix(), "project": "folder", "text": GO_ON, "session": "s-1", "inARow": 1}])
        self.assertIn("A message went to the window of engine, in UzEditor", self.log_of(here))
        self.assertNotIn(GO_ON, self.log_of(here))

    def test_message_comes_from_it(self):
        said = self.say_there("say Marks.", ENDS)
        there, here = self.uzeditor(program="UzEditor_new.exe"), self.window(self.other)
        answer = self.says(there, here, GO_ON, session=said["agentSession"])
        self.assertEqual((answer.get("delivered"), answer.get("session"), answer.get("inARow")), (True, said["agentSession"], 1), answer)
        text = self.has_message(said["agentSession"], GO_ON)
        self.assertTrue(text.startswith("Another Claude session sent this, from the window of the project engine."), text)
        self.assertIn("it is not an approval by the person", text)
        self.assertIn("A message came from the window of engine, in UzEditor", self.log_of(here))
        self.assertNotIn(GO_ON, self.log_of(here))

    def test_program_without_the_name_or_the_pipe_is_refused(self):
        here = self.window(self.other)
        for program, prefix in (("python.exe", "UzEngine-Editor-"), ("python.exe", "NextEditor-"), ("uzeditorial.exe", "UzEngine-Editor-"), ("nexteditor.exe", "UzEngine-Editor-"), ("uzeditor.exe", "NextEditor-"), ("uzeditor.exe", "Nobody-")):
            with self.subTest(program=program, prefix=prefix):
                there = self.uzeditor(program=program, prefix=prefix, folder=self.folder)
                self.assertIn("Only another window of the editor", self.says(there, here, "hello", folder=self.folder.as_posix()).get("error", ""))
                self.assertNotIn(there.pid, [window["process"] for window in here.windows()["others"]])

    def test_build_of_this_editor_with_another_name(self):
        """It has the same list of folders, so both have to be in it."""
        there, here = self.uzeditor(program="nexteditor_new.exe", prefix="NextEditor-"), self.window(self.other)
        self.assertIn("did not say that they trust", self.says(there, here, "hello").get("error", ""))
        self.assertTrue(self.says(there, here, "say hello", folder=self.folder.as_posix()).get("delivered"))

    def test_both_editors_with_the_same_folder(self):
        self.other = self.other.rename(self.place / "both")  # tests that run at the same time have windows with "other"
        self.trust(self.folder, self.other)
        self.uzeditor(folder=self.other, project="both")
        here, _ = self.window(self.folder), self.window(self.other)
        for name in (str(self.other), "both"):
            self.refuses("say in editor if it is NextEditor or UzEditor", here.send_message, folder=name, text="say one")
        for editor in ("NextEditor", "UzEditor"):
            self.assertEqual(here.send_message(folder=str(self.other), text=f"say {editor}", editor=editor)["editor"], editor)
        self.assertEqual([each["text"] for each in self.messages()], ["say UzEditor"])

    def test_one_from_before_the_messages(self):
        self.uzeditor(isOld=True)
        here = self.window(self.folder)
        [window] = self.in_list(here)
        self.assertIn("The person has to close that window", window["takesNoMessages"])
        self.refuses("does not take messages", here.send_message, folder="engine", text="hello")

    def test_answer_without_sense_is_left_out(self):
        for is_old in (False, True):
            self.uzeditor(isOld=is_old, project=None)
        here = self.window(self.folder)
        self.assertEqual(self.in_list(here), [])
        self.assertEqual(here.status()["project"], "folder")

    def test_window_of_the_person_is_not_in_the_list(self):
        self.uzeditor(hidden=False)
        here = self.window(self.folder)
        self.assertEqual(self.in_list(here), [])
        self.refuses("No other window has engine open", here.send_message, folder="engine", text="hello")

    def test_windows_do_not_talk_forever(self):
        """The letters of the path are big or small, as the person opened the folder."""
        there, here = self.uzeditor(), self.window(self.folder)
        path = self.engine.as_posix()
        for count in (1, 3, 5):
            here.send_message(folder="engine", text=f"say {count}")
            said = self.says(there, here, f"say {count + 1}", folder=path.upper() if count == 3 else path.lower(), inARow=count + 1)
            self.assertEqual(said.get("inARow"), count + 1, said)
        self.assertEqual([each["inARow"] for each in self.messages()], [1, 3, 5])
        self.refuses("Too many without a word of the person", here.send_message, folder="engine", text="say again")
        self.assertIn("without a word of the person", self.says(there, here, "say again", inARow=7).get("error", ""))

    def test_each_editor_with_a_folder_counts_for_itself(self):
        there, here, to = self.uzeditor(), self.window(self.folder), self.window(self.other)
        for _ in range(6):
            self.assertTrue(self.says(there, to, "say it", folder=self.folder.as_posix(), inARow=99).get("delivered"))
        self.assertTrue(here.send_message(folder=str(self.other), text="say it")["delivered"])
        self.assertIn("without a word of the person", self.says(there, to, "say it", folder=self.folder.as_posix(), inARow=99).get("error", ""))

    def test_own_folder_without_trust(self):
        self.trust(self.engine)
        there, here = self.uzeditor(), self.window(self.folder)
        self.refuses("did not say that they trust", here.send_message, folder="engine", text="hello")
        self.assertIn("did not say that they trust", self.says(there, here, "hello").get("error", ""))
        self.assertEqual(self.messages(), [])

    def test_setting_question_and_size_hold_for_it_too(self):
        (self.other / "t").write_text('ask Bash {"command": "echo hi"}', encoding="utf-8")
        there, off = self.uzeditor(), self.window(self.folder, extra=("--set", "agent.messages=false"))
        self.assertIn("Only the person changes that", self.says(there, off, "hello").get("error", ""))
        asks = self.window(self.other, *OPEN, *say("do t"))
        wait_until(lambda: "waits for the person" in json.dumps(asks.windows()["this"]))
        self.assertIn("only the person answers", self.says(there, asks, "yes").get("error", ""))
        self.assertIn("at most 20000", self.says(there, asks, "a" * 20001).get("error", ""))


if __name__ == "__main__":
    unittest.main()
